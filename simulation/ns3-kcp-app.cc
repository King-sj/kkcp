/// @file ns3-kcp-app.cc
/// @brief ns-3 KCP Application 实现

#include "ns3-kcp-app.h"

#include "ns3/inet-socket-address.h"
#include "ns3/log.h"
#include "ns3/packet.h"
#include "ns3/simulator.h"
#include "ns3/uinteger.h"
#include "ns3/udp-socket-factory.h"

#include <cstring>

NS_LOG_COMPONENT_DEFINE("KcpApp");

namespace ns3 {

// ============================================================================
// KcpSenderApp
// ============================================================================

NS_OBJECT_ENSURE_REGISTERED(KcpSenderApp);

TypeId KcpSenderApp::GetTypeId() {
  static TypeId tid =
      TypeId("ns3::KcpSenderApp")
          .SetParent<Application>()
          .SetGroupName("Kkcp")
          .AddConstructor<KcpSenderApp>();
  return tid;
}

KcpSenderApp::KcpSenderApp() = default;
KcpSenderApp::~KcpSenderApp() = default;

void KcpSenderApp::SetRemote(Ipv4Address addr, uint16_t port) {
  remote_addr_ = addr;
  remote_port_ = port;
}

void KcpSenderApp::SetKcpMode(koroutine_kcp::Mode mode) {
  kcp_mode_ = mode;
}

void KcpSenderApp::SetKcpParams(int nodelay, int interval, int resend, int nc) {
  nodelay_ = nodelay;
  interval_param_ = interval;
  resend_ = resend;
  nc_ = nc;
}

void KcpSenderApp::SetWindowSize(uint16_t snd_wnd, uint16_t rcv_wnd) {
  snd_wnd_ = snd_wnd;
  rcv_wnd_ = rcv_wnd;
}

void KcpSenderApp::SetSendParams(uint32_t msg_size, uint32_t msg_count,
                                  uint32_t interval_ms) {
  msg_size_ = msg_size;
  msg_count_ = msg_count;
  send_interval_ms_ = interval_ms;
}

uint32_t KcpSenderApp::CurrentMs() const {
  return static_cast<uint32_t>(
      Simulator::Now().GetMilliSeconds() & 0xFFFFFFFF);
}

void KcpSenderApp::StartApplication() {
  NS_LOG_FUNCTION(this);
  running_ = true;

  // 创建 UDP socket
  socket_ = Socket::CreateSocket(GetNode(), UdpSocketFactory::GetTypeId());
  socket_->Bind();
  socket_->Connect(InetSocketAddress(remote_addr_, remote_port_));
  socket_->SetRecvCallback(MakeCallback(&KcpSenderApp::HandleRead, this));

  // 初始化 KcpCore
  kcp_ = std::make_unique<koroutine_kcp::KcpCore>(
      conv_,
      [this](const uint8_t* data, size_t size) -> int {
        return KcpOutput(data, size);
      });

  // 应用 KCP 配置
  if (nodelay_ >= 0) {
    kcp_->set_nodelay(nodelay_, interval_param_, resend_, nc_);
    update_interval_ms_ = static_cast<uint32_t>(
        interval_param_ > 0 ? interval_param_ : 10);
  } else {
    kcp_->set_mode(kcp_mode_);
    update_interval_ms_ = (kcp_mode_ == koroutine_kcp::Mode::Fast) ? 10 : 100;
  }
  kcp_->set_wndsize(snd_wnd_, rcv_wnd_);

  // 启动定时器
  update_event_ = Simulator::Schedule(
      MilliSeconds(update_interval_ms_), &KcpSenderApp::KcpUpdate, this);
  send_event_ = Simulator::Schedule(
      MilliSeconds(0), &KcpSenderApp::SendMessage, this);
}

void KcpSenderApp::StopApplication() {
  NS_LOG_FUNCTION(this);
  running_ = false;
  Simulator::Cancel(update_event_);
  Simulator::Cancel(send_event_);
  if (socket_) {
    socket_->Close();
  }
}

void KcpSenderApp::KcpUpdate() {
  if (!running_) return;
  kcp_->update(CurrentMs());
  update_event_ = Simulator::Schedule(
      MilliSeconds(update_interval_ms_), &KcpSenderApp::KcpUpdate, this);
}

void KcpSenderApp::SendMessage() {
  if (!running_) return;
  if (msg_count_ > 0 && msgs_sent_ >= msg_count_) return;

  // 构造消息: [8 字节时间戳(ns)] + [4 字节序号] + [填充数据]
  uint32_t payload_size = std::max(msg_size_, 12u);
  std::vector<uint8_t> payload(payload_size, 0xAA);

  // 写入发送时间戳 (ns 精度)
  uint64_t now_ns = Simulator::Now().GetNanoSeconds();
  std::memcpy(payload.data(), &now_ns, sizeof(now_ns));

  // 写入消息序号
  uint32_t seq = msgs_sent_;
  std::memcpy(payload.data() + 8, &seq, sizeof(seq));

  koroutine_kcp::BufferView view(payload.data(), payload.size());
  int ret = kcp_->send(view);
  if (ret == 0) {
    metrics_.total_bytes_sent += payload.size();
    metrics_.total_messages_sent++;
    msgs_sent_++;
    NS_LOG_INFO("[Sender] msg #" << seq << " size=" << payload.size()
                                 << " t=" << Simulator::Now().As(Time::MS));
  }

  // 立即 flush 以降低延迟
  kcp_->flush();

  // 调度下一次发送
  if (msg_count_ == 0 || msgs_sent_ < msg_count_) {
    send_event_ = Simulator::Schedule(
        MilliSeconds(send_interval_ms_), &KcpSenderApp::SendMessage, this);
  }
}

int KcpSenderApp::KcpOutput(const uint8_t* data, size_t size) {
  Ptr<Packet> packet = Create<Packet>(data, static_cast<uint32_t>(size));
  int ret = socket_->Send(packet);
  if (ret > 0) {
    metrics_.total_udp_bytes_sent += size;
  }
  return static_cast<int>(size);
}

void KcpSenderApp::HandleRead(Ptr<Socket> socket) {
  Ptr<Packet> packet;
  Address from;
  while ((packet = socket->RecvFrom(from))) {
    // 接收对端的 ACK / 窗口探测等
    std::vector<uint8_t> buf(packet->GetSize());
    packet->CopyData(buf.data(), buf.size());
    kcp_->input(koroutine_kcp::BufferView(buf.data(), buf.size()));
  }
}

// ============================================================================
// KcpReceiverApp
// ============================================================================

NS_OBJECT_ENSURE_REGISTERED(KcpReceiverApp);

TypeId KcpReceiverApp::GetTypeId() {
  static TypeId tid =
      TypeId("ns3::KcpReceiverApp")
          .SetParent<Application>()
          .SetGroupName("Kkcp")
          .AddConstructor<KcpReceiverApp>();
  return tid;
}

KcpReceiverApp::KcpReceiverApp() = default;
KcpReceiverApp::~KcpReceiverApp() = default;

void KcpReceiverApp::SetLocal(uint16_t port) {
  local_port_ = port;
}

void KcpReceiverApp::SetKcpMode(koroutine_kcp::Mode mode) {
  kcp_mode_ = mode;
}

void KcpReceiverApp::SetKcpParams(int nodelay, int interval, int resend,
                                   int nc) {
  nodelay_ = nodelay;
  interval_param_ = interval;
  resend_ = resend;
  nc_ = nc;
}

void KcpReceiverApp::SetWindowSize(uint16_t snd_wnd, uint16_t rcv_wnd) {
  snd_wnd_ = snd_wnd;
  rcv_wnd_ = rcv_wnd;
}

uint32_t KcpReceiverApp::CurrentMs() const {
  return static_cast<uint32_t>(
      Simulator::Now().GetMilliSeconds() & 0xFFFFFFFF);
}

void KcpReceiverApp::StartApplication() {
  NS_LOG_FUNCTION(this);
  running_ = true;

  socket_ = Socket::CreateSocket(GetNode(), UdpSocketFactory::GetTypeId());
  socket_->Bind(InetSocketAddress(Ipv4Address::GetAny(), local_port_));
  socket_->SetRecvCallback(MakeCallback(&KcpReceiverApp::HandleRead, this));

  // KcpCore 初始化延迟到收到第一个包时 (需要知道 conv)
}

void KcpReceiverApp::StopApplication() {
  NS_LOG_FUNCTION(this);
  running_ = false;
  Simulator::Cancel(update_event_);
  if (socket_) {
    socket_->Close();
  }
}

void KcpReceiverApp::KcpUpdate() {
  if (!running_ || !kcp_) return;
  kcp_->update(CurrentMs());
  DrainRecvQueue();
  update_event_ = Simulator::Schedule(
      MilliSeconds(update_interval_ms_), &KcpReceiverApp::KcpUpdate, this);
}

int KcpReceiverApp::KcpOutput(const uint8_t* data, size_t size) {
  if (!peer_known_) return -1;
  Ptr<Packet> packet = Create<Packet>(data, static_cast<uint32_t>(size));
  socket_->SendTo(packet, 0, peer_address_);
  return static_cast<int>(size);
}

void KcpReceiverApp::HandleRead(Ptr<Socket> socket) {
  Ptr<Packet> packet;
  Address from;
  while ((packet = socket->RecvFrom(from))) {
    std::vector<uint8_t> buf(packet->GetSize());
    packet->CopyData(buf.data(), buf.size());

    // 惰性初始化 KCP (从第一个包中提取 conv)
    if (!kcp_ && buf.size() >= 4) {
      uint32_t conv = static_cast<uint32_t>(buf[0]) |
                      (static_cast<uint32_t>(buf[1]) << 8) |
                      (static_cast<uint32_t>(buf[2]) << 16) |
                      (static_cast<uint32_t>(buf[3]) << 24);
      conv_ = conv;
      peer_address_ = from;
      peer_known_ = true;

      kcp_ = std::make_unique<koroutine_kcp::KcpCore>(
          conv_,
          [this](const uint8_t* data, size_t size) -> int {
            return KcpOutput(data, size);
          });

      if (nodelay_ >= 0) {
        kcp_->set_nodelay(nodelay_, interval_param_, resend_, nc_);
        update_interval_ms_ = static_cast<uint32_t>(
            interval_param_ > 0 ? interval_param_ : 10);
      } else {
        kcp_->set_mode(kcp_mode_);
        update_interval_ms_ =
            (kcp_mode_ == koroutine_kcp::Mode::Fast) ? 10 : 100;
      }
      kcp_->set_wndsize(snd_wnd_, rcv_wnd_);

      // 启动 update 定时器
      update_event_ = Simulator::Schedule(
          MilliSeconds(update_interval_ms_), &KcpReceiverApp::KcpUpdate, this);

      NS_LOG_INFO("[Receiver] Initialized with conv=" << conv_);
    }

    if (kcp_) {
      kcp_->input(koroutine_kcp::BufferView(buf.data(), buf.size()));
      DrainRecvQueue();
    }
  }
}

void KcpReceiverApp::DrainRecvQueue() {
  while (kcp_) {
    int size = kcp_->peek_size();
    if (size < 0) break;

    std::vector<uint8_t> msg(static_cast<size_t>(size));
    int n = kcp_->recv(koroutine_kcp::MutableBufferView(msg));
    if (n <= 0) break;

    metrics_.total_bytes_received += n;
    metrics_.total_messages_received++;

    // 提取发送时间戳计算延迟
    if (static_cast<size_t>(n) >= 12) {
      uint64_t send_ns = 0;
      std::memcpy(&send_ns, msg.data(), sizeof(send_ns));
      uint64_t now_ns = Simulator::Now().GetNanoSeconds();
      double latency_ms = static_cast<double>(now_ns - send_ns) / 1e6;
      metrics_.record_latency(latency_ms);

      uint32_t seq = 0;
      std::memcpy(&seq, msg.data() + 8, sizeof(seq));
      NS_LOG_INFO("[Receiver] msg #" << seq
                                     << " latency=" << latency_ms << "ms"
                                     << " t=" << Simulator::Now().As(Time::MS));
    }
  }
}

}  // namespace ns3
