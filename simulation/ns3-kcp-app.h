#pragma once
/// @file ns3-kcp-app.h
/// @brief ns-3 Application 封装 —— 将 KcpCore 集成到 ns-3 仿真环境
///
/// 通过 ns-3 的 UdpSocket 发送/接收 KCP 数据包，
/// 使用 ns-3 的 Simulator::Schedule 驱动 KcpCore::update()。

#include "ns3/application.h"
#include "ns3/event-id.h"
#include "ns3/ipv4-address.h"
#include "ns3/nstime.h"
#include "ns3/ptr.h"
#include "ns3/socket.h"
#include "ns3/traced-callback.h"

// KCP 核心头文件 (纯逻辑，无 I/O 依赖)
#include "kcp/kcp_core.h"
#include "kcp/types.h"

#include <functional>
#include <memory>
#include <vector>

namespace ns3 {

// ============================================================================
// 指标收集结构
// ============================================================================

/// @brief KCP 仿真指标
struct KcpMetrics {
  // ---- 吞吐量 ----
  uint64_t total_bytes_sent = 0;       ///< 应用层总发送字节数
  uint64_t total_bytes_received = 0;   ///< 应用层总接收字节数
  uint64_t total_udp_bytes_sent = 0;   ///< UDP 层总发送字节数 (含重传)
  uint64_t total_messages_sent = 0;    ///< 应用层总发送消息数
  uint64_t total_messages_received = 0;///< 应用层总接收消息数

  // ---- 延迟 ----
  double min_latency_ms = 1e9;         ///< 最小端到端延迟 (ms)
  double max_latency_ms = 0;           ///< 最大端到端延迟 (ms)
  double sum_latency_ms = 0;           ///< 延迟总和 (用于计算平均)
  uint64_t latency_samples = 0;        ///< 延迟样本数

  // ---- 抖动 ----
  double prev_latency_ms = -1;         ///< 上一次延迟
  double sum_jitter_ms = 0;            ///< 抖动总和
  uint64_t jitter_samples = 0;         ///< 抖动样本数

  // ---- 重传 ----
  uint64_t total_retransmissions = 0;  ///< 总重传次数
  uint64_t fast_retransmissions = 0;   ///< 快速重传次数
  uint64_t timeout_retransmissions = 0;///< 超时重传次数

  // 辅助方法
  double avg_latency_ms() const {
    return latency_samples > 0 ? sum_latency_ms / latency_samples : 0;
  }
  double avg_jitter_ms() const {
    return jitter_samples > 0 ? sum_jitter_ms / jitter_samples : 0;
  }
  double goodput_kbps(double duration_s) const {
    return duration_s > 0 ? (total_bytes_received * 8.0 / 1000.0 / duration_s) : 0;
  }
  double throughput_kbps(double duration_s) const {
    return duration_s > 0 ? (total_udp_bytes_sent * 8.0 / 1000.0 / duration_s) : 0;
  }
  double retransmission_rate() const {
    return total_udp_bytes_sent > 0
               ? static_cast<double>(total_retransmissions) /
                     (total_messages_sent + total_retransmissions)
               : 0;
  }

  void record_latency(double ms) {
    if (ms < min_latency_ms) min_latency_ms = ms;
    if (ms > max_latency_ms) max_latency_ms = ms;
    sum_latency_ms += ms;
    latency_samples++;

    if (prev_latency_ms >= 0) {
      double j = std::abs(ms - prev_latency_ms);
      sum_jitter_ms += j;
      jitter_samples++;
    }
    prev_latency_ms = ms;
  }
};

// ============================================================================
// KCP 发送端应用
// ============================================================================

/// @brief KCP 发送端 ns-3 Application
///
/// 定时生成应用层数据，通过 KcpCore 编码后发送 UDP 数据包。
/// 每条消息头部附加 8 字节时间戳 (ns 精度)，供接收端计算延迟。
class KcpSenderApp : public Application {
 public:
  static TypeId GetTypeId();
  KcpSenderApp();
  ~KcpSenderApp() override;

  /// 设置远端地址
  void SetRemote(Ipv4Address addr, uint16_t port);

  /// 设置 KCP 模式
  void SetKcpMode(koroutine_kcp::Mode mode);

  /// 设置 KCP 参数 (nodelay, interval, resend, nc)
  void SetKcpParams(int nodelay, int interval, int resend, int nc);

  /// 设置窗口大小
  void SetWindowSize(uint16_t snd_wnd, uint16_t rcv_wnd);

  /// 设置发送参数
  /// @param msg_size   每条消息大小 (字节)
  /// @param msg_count  总消息数 (0 = 持续发送直到 StopApplication)
  /// @param interval   发送间隔 (ms)
  void SetSendParams(uint32_t msg_size, uint32_t msg_count, uint32_t interval_ms);

  /// 获取指标
  const KcpMetrics& GetMetrics() const { return metrics_; }

 protected:
  void StartApplication() override;
  void StopApplication() override;

 private:
  /// KCP update 定时回调
  void KcpUpdate();

  /// 发送一条应用层消息
  void SendMessage();

  /// KCP 输出回调 (KcpCore → UDP socket)
  int KcpOutput(const uint8_t* data, size_t size);

  /// UDP 接收回调 (用于接收 ACK 等)
  void HandleRead(Ptr<Socket> socket);

  /// 获取当前仿真时间 (ms)
  uint32_t CurrentMs() const;

  // ---- 成员 ----
  Ptr<Socket> socket_;
  Ipv4Address remote_addr_;
  uint16_t remote_port_ = 0;

  std::unique_ptr<koroutine_kcp::KcpCore> kcp_;
  koroutine_kcp::ConvId conv_ = 1;

  // KCP 配置
  koroutine_kcp::Mode kcp_mode_ = koroutine_kcp::Mode::Fast;
  int nodelay_ = -1, interval_param_ = -1, resend_ = -1, nc_ = -1;
  uint16_t snd_wnd_ = koroutine_kcp::constants::kDefaultSndWnd;
  uint16_t rcv_wnd_ = koroutine_kcp::constants::kDefaultRcvWnd;

  // 发送参数
  uint32_t msg_size_ = 1024;
  uint32_t msg_count_ = 100;
  uint32_t send_interval_ms_ = 10;
  uint32_t msgs_sent_ = 0;

  // 定时器
  EventId update_event_;
  EventId send_event_;
  uint32_t update_interval_ms_ = 10;

  bool running_ = false;
  KcpMetrics metrics_;
};

// ============================================================================
// KCP 接收端应用
// ============================================================================

/// @brief KCP 接收端 ns-3 Application
///
/// 接收 UDP 数据包 → KcpCore::input() → 提取应用层消息 → 统计指标。
class KcpReceiverApp : public Application {
 public:
  static TypeId GetTypeId();
  KcpReceiverApp();
  ~KcpReceiverApp() override;

  /// 设置本地监听端口
  void SetLocal(uint16_t port);

  /// 设置 KCP 模式
  void SetKcpMode(koroutine_kcp::Mode mode);

  /// 设置 KCP 参数
  void SetKcpParams(int nodelay, int interval, int resend, int nc);

  /// 设置窗口大小
  void SetWindowSize(uint16_t snd_wnd, uint16_t rcv_wnd);

  /// 获取指标
  const KcpMetrics& GetMetrics() const { return metrics_; }

  /// 设置接收完成回调 (可选，用于仿真结束通知)
  using RecvCallback = std::function<void(const KcpMetrics&)>;
  void SetRecvDoneCallback(RecvCallback cb) { recv_done_cb_ = std::move(cb); }

 protected:
  void StartApplication() override;
  void StopApplication() override;

 private:
  void KcpUpdate();
  int KcpOutput(const uint8_t* data, size_t size);
  void HandleRead(Ptr<Socket> socket);
  void DrainRecvQueue();
  uint32_t CurrentMs() const;

  Ptr<Socket> socket_;
  uint16_t local_port_ = 9000;
  Address peer_address_;  // 从第一个收到的包中获取

  std::unique_ptr<koroutine_kcp::KcpCore> kcp_;
  koroutine_kcp::ConvId conv_ = 1;

  koroutine_kcp::Mode kcp_mode_ = koroutine_kcp::Mode::Fast;
  int nodelay_ = -1, interval_param_ = -1, resend_ = -1, nc_ = -1;
  uint16_t snd_wnd_ = koroutine_kcp::constants::kDefaultSndWnd;
  uint16_t rcv_wnd_ = koroutine_kcp::constants::kDefaultRcvWnd;

  EventId update_event_;
  uint32_t update_interval_ms_ = 10;

  bool running_ = false;
  bool peer_known_ = false;
  KcpMetrics metrics_;
  RecvCallback recv_done_cb_;
};

}  // namespace ns3
