/// @file kcp-simulation.cc
/// @brief KCP ns-3 仿真主程序 —— 支持多种网络场景
///
/// 使用方式:
///   ./ns3 run "scratch/kcp-simulation
///       --scenario=lossy
///       --loss=5
///       --delay=50
///       --bandwidth=10Mbps
///       --msg_count=1000
///       --msg_size=512
///       --kcp_mode=fast"
///
/// 支持的场景 (--scenario):
///   baseline  : 理想网络 (无丢包/延迟)
///   lossy     : 随机丢包
///   delayed   : 高延迟链路
///   jitter    : 延迟抖动
///   congested : 带宽受限 + 队列溢出
///   lossy_asym: 非对称丢包 (上行/下行不同)
///   burst     : 突发丢包
///   mobile    : 模拟移动网络 (高延迟 + 丢包 + 抖动)
///   satellite : 模拟卫星链路 (极高延迟)
///   custom    : 所有参数自定义

#include "ns3-kcp-app.h"

#include "ns3/applications-module.h"
#include "ns3/command-line.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"

#include <fstream>
#include <iomanip>
#include <iostream>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("KcpSimulation");

// ============================================================================
// 场景参数
// ============================================================================

struct ScenarioParams {
  std::string name = "baseline";

  // 链路参数
  std::string bandwidth = "10Mbps";
  std::string delay = "10ms";
  uint32_t queue_size = 100;  // 队列大小 (包数)

  // 丢包 (%)
  double loss_rate = 0.0;
  double loss_rate_reverse = -1;  // 反向丢包率 (-1 = 同正向)

  // 抖动
  std::string jitter = "0ms";

  // KCP 参数
  std::string kcp_mode = "fast";  // "normal", "fast", "custom"
  int nodelay = -1, interval = -1, resend = -1, nc = -1;
  uint16_t snd_wnd = 128, rcv_wnd = 128;

  // 流量参数
  uint32_t msg_size = 512;
  uint32_t msg_count = 1000;
  uint32_t send_interval_ms = 10;

  // 仿真时长 (秒)
  double duration = 30.0;

  // 输出
  std::string output_file = "";   // CSV 输出文件
  bool verbose = false;
};

/// 预设场景
void ApplyPreset(const std::string& scenario, ScenarioParams& p) {
  if (scenario == "baseline") {
    p.name = "baseline";
    p.bandwidth = "100Mbps";
    p.delay = "1ms";
    p.loss_rate = 0;
    p.jitter = "0ms";
  } else if (scenario == "lossy") {
    p.name = "lossy";
    p.bandwidth = "10Mbps";
    p.delay = "30ms";
    p.loss_rate = 5.0;
  } else if (scenario == "lossy_heavy") {
    p.name = "lossy_heavy";
    p.bandwidth = "10Mbps";
    p.delay = "30ms";
    p.loss_rate = 20.0;
  } else if (scenario == "delayed") {
    p.name = "delayed";
    p.bandwidth = "10Mbps";
    p.delay = "200ms";
    p.loss_rate = 0;
  } else if (scenario == "jitter") {
    p.name = "jitter";
    p.bandwidth = "10Mbps";
    p.delay = "50ms";
    p.loss_rate = 1.0;
    p.jitter = "30ms";
  } else if (scenario == "congested") {
    p.name = "congested";
    p.bandwidth = "1Mbps";
    p.delay = "20ms";
    p.loss_rate = 0;
    p.queue_size = 10;  // 很小的队列，容易溢出
  } else if (scenario == "lossy_asym") {
    p.name = "lossy_asym";
    p.bandwidth = "10Mbps";
    p.delay = "30ms";
    p.loss_rate = 2.0;
    p.loss_rate_reverse = 10.0;  // ACK 通道丢包更严重
  } else if (scenario == "mobile") {
    p.name = "mobile";
    p.bandwidth = "5Mbps";
    p.delay = "80ms";
    p.loss_rate = 3.0;
    p.jitter = "40ms";
  } else if (scenario == "satellite") {
    p.name = "satellite";
    p.bandwidth = "2Mbps";
    p.delay = "300ms";
    p.loss_rate = 1.0;
    p.jitter = "10ms";
  } else if (scenario == "custom") {
    p.name = "custom";
    // 所有参数由命令行指定
  } else {
    NS_FATAL_ERROR("Unknown scenario: " << scenario);
  }
}

/// 打印结果
void PrintResults(const ScenarioParams& params,
                  const KcpMetrics& sender_m,
                  const KcpMetrics& receiver_m,
                  double duration_s) {
  std::cout << "\n"
            << "╔══════════════════════════════════════════════════════════╗\n"
            << "║            KCP Simulation Results                       ║\n"
            << "╚══════════════════════════════════════════════════════════╝\n"
            << "\n";

  std::cout << "  Scenario      : " << params.name << "\n"
            << "  Bandwidth     : " << params.bandwidth << "\n"
            << "  Base Delay    : " << params.delay << "\n"
            << "  Jitter        : " << params.jitter << "\n"
            << "  Loss Rate     : " << params.loss_rate << "%\n"
            << "  KCP Mode      : " << params.kcp_mode << "\n"
            << "  Msg Size      : " << params.msg_size << " bytes\n"
            << "  Msg Count     : " << params.msg_count << "\n"
            << "  Send Interval : " << params.send_interval_ms << " ms\n"
            << "\n";

  std::cout << "  ── Throughput ──\n"
            << "    Messages Sent     : " << sender_m.total_messages_sent << "\n"
            << "    Messages Received : " << receiver_m.total_messages_received << "\n"
            << "    Delivery Rate     : "
            << std::fixed << std::setprecision(2)
            << (sender_m.total_messages_sent > 0
                    ? 100.0 * receiver_m.total_messages_received /
                          sender_m.total_messages_sent
                    : 0)
            << "%\n"
            << "    App Goodput       : "
            << std::fixed << std::setprecision(2)
            << receiver_m.goodput_kbps(duration_s) << " kbps\n"
            << "    UDP Throughput    : "
            << std::fixed << std::setprecision(2)
            << sender_m.throughput_kbps(duration_s) << " kbps\n"
            << "\n";

  std::cout << "  ── Latency (end-to-end) ──\n"
            << "    Min               : "
            << std::fixed << std::setprecision(2)
            << receiver_m.min_latency_ms << " ms\n"
            << "    Avg               : "
            << std::fixed << std::setprecision(2)
            << receiver_m.avg_latency_ms() << " ms\n"
            << "    Max               : "
            << std::fixed << std::setprecision(2)
            << receiver_m.max_latency_ms << " ms\n"
            << "    Avg Jitter        : "
            << std::fixed << std::setprecision(2)
            << receiver_m.avg_jitter_ms() << " ms\n"
            << "\n";

  std::cout << "  ── Retransmission ──\n"
            << "    UDP Bytes Sent    : " << sender_m.total_udp_bytes_sent << "\n"
            << "    App Bytes Sent    : " << sender_m.total_bytes_sent << "\n"
            << "    Overhead Ratio    : "
            << std::fixed << std::setprecision(2)
            << (sender_m.total_bytes_sent > 0
                    ? static_cast<double>(sender_m.total_udp_bytes_sent) /
                          sender_m.total_bytes_sent
                    : 0)
            << "x\n"
            << "\n";
}

/// 追加 CSV
void WriteCsv(const std::string& file,
              const ScenarioParams& params,
              const KcpMetrics& sender_m,
              const KcpMetrics& receiver_m,
              double duration_s) {
  bool file_exists = std::ifstream(file).good();
  std::ofstream ofs(file, std::ios::app);
  if (!file_exists) {
    ofs << "scenario,bandwidth,delay,jitter,loss_rate,kcp_mode,"
        << "msg_size,msg_count,send_interval_ms,"
        << "snd_wnd,rcv_wnd,"
        << "msgs_sent,msgs_received,delivery_rate,"
        << "goodput_kbps,throughput_kbps,"
        << "lat_min_ms,lat_avg_ms,lat_max_ms,avg_jitter_ms,"
        << "udp_bytes_sent,app_bytes_sent,overhead_ratio\n";
  }

  double delivery = sender_m.total_messages_sent > 0
                        ? 100.0 * receiver_m.total_messages_received /
                              sender_m.total_messages_sent
                        : 0;
  double overhead = sender_m.total_bytes_sent > 0
                        ? static_cast<double>(sender_m.total_udp_bytes_sent) /
                              sender_m.total_bytes_sent
                        : 0;

  ofs << params.name << ","
      << params.bandwidth << ","
      << params.delay << ","
      << params.jitter << ","
      << params.loss_rate << ","
      << params.kcp_mode << ","
      << params.msg_size << ","
      << params.msg_count << ","
      << params.send_interval_ms << ","
      << params.snd_wnd << ","
      << params.rcv_wnd << ","
      << sender_m.total_messages_sent << ","
      << receiver_m.total_messages_received << ","
      << std::fixed << std::setprecision(2) << delivery << ","
      << std::fixed << std::setprecision(2)
      << receiver_m.goodput_kbps(duration_s) << ","
      << sender_m.throughput_kbps(duration_s) << ","
      << receiver_m.min_latency_ms << ","
      << receiver_m.avg_latency_ms() << ","
      << receiver_m.max_latency_ms << ","
      << receiver_m.avg_jitter_ms() << ","
      << sender_m.total_udp_bytes_sent << ","
      << sender_m.total_bytes_sent << ","
      << std::fixed << std::setprecision(3) << overhead
      << "\n";
}

// ============================================================================
// 主函数
// ============================================================================

int main(int argc, char* argv[]) {
  ScenarioParams params;
  std::string scenario = "baseline";

  CommandLine cmd;
  cmd.AddValue("scenario", "Scenario preset name", scenario);
  cmd.AddValue("bandwidth", "Link bandwidth", params.bandwidth);
  cmd.AddValue("delay", "Link delay", params.delay);
  cmd.AddValue("jitter", "Delay jitter", params.jitter);
  cmd.AddValue("loss", "Loss rate (%)", params.loss_rate);
  cmd.AddValue("loss_reverse", "Reverse loss rate (%)", params.loss_rate_reverse);
  cmd.AddValue("queue_size", "Queue size (packets)", params.queue_size);
  cmd.AddValue("kcp_mode", "KCP mode: normal/fast", params.kcp_mode);
  cmd.AddValue("nodelay", "KCP nodelay", params.nodelay);
  cmd.AddValue("interval", "KCP interval", params.interval);
  cmd.AddValue("resend", "KCP fast resend", params.resend);
  cmd.AddValue("nc", "KCP no congestion", params.nc);
  cmd.AddValue("snd_wnd", "KCP send window", params.snd_wnd);
  cmd.AddValue("rcv_wnd", "KCP recv window", params.rcv_wnd);
  cmd.AddValue("msg_size", "Message size (bytes)", params.msg_size);
  cmd.AddValue("msg_count", "Number of messages", params.msg_count);
  cmd.AddValue("send_interval", "Send interval (ms)", params.send_interval_ms);
  cmd.AddValue("duration", "Simulation duration (s)", params.duration);
  cmd.AddValue("output", "CSV output file", params.output_file);
  cmd.AddValue("verbose", "Enable verbose logging", params.verbose);
  cmd.Parse(argc, argv);

  // 先应用预设，再覆盖命令行参数
  ApplyPreset(scenario, params);
  // 重新解析以覆盖预设
  cmd.Parse(argc, argv);

  if (params.verbose) {
    LogComponentEnable("KcpApp", LOG_LEVEL_INFO);
    LogComponentEnable("KcpSimulation", LOG_LEVEL_INFO);
  }

  // ---- 创建网络拓扑 ----
  // 简单点对点: Sender ──── [link] ──── Receiver
  NodeContainer nodes;
  nodes.Create(2);

  PointToPointHelper p2p;
  p2p.SetDeviceAttribute("DataRate", StringValue(params.bandwidth));
  p2p.SetChannelAttribute("Delay", StringValue(params.delay));
  p2p.SetQueue("ns3::DropTailQueue<Packet>",
               "MaxSize", StringValue(std::to_string(params.queue_size) + "p"));

  NetDeviceContainer devices = p2p.Install(nodes);

  // 添加丢包模型
  if (params.loss_rate > 0) {
    Ptr<RateErrorModel> em = CreateObject<RateErrorModel>();
    em->SetAttribute("ErrorRate", DoubleValue(params.loss_rate / 100.0));
    em->SetAttribute("ErrorUnit", StringValue("ERROR_UNIT_PACKET"));
    devices.Get(1)->SetAttribute("ReceiveErrorModel", PointerValue(em));
  }

  // 反向丢包
  double reverse_loss = (params.loss_rate_reverse >= 0)
                            ? params.loss_rate_reverse
                            : params.loss_rate;
  if (reverse_loss > 0) {
    Ptr<RateErrorModel> em_rev = CreateObject<RateErrorModel>();
    em_rev->SetAttribute("ErrorRate", DoubleValue(reverse_loss / 100.0));
    em_rev->SetAttribute("ErrorUnit", StringValue("ERROR_UNIT_PACKET"));
    devices.Get(0)->SetAttribute("ReceiveErrorModel", PointerValue(em_rev));
  }

  // 安装协议栈
  InternetStackHelper stack;
  stack.Install(nodes);

  Ipv4AddressHelper address;
  address.SetBase("10.1.1.0", "255.255.255.0");
  Ipv4InterfaceContainer interfaces = address.Assign(devices);

  // ---- 安装 KCP 应用 ----
  uint16_t port = 9000;

  // 接收端
  Ptr<KcpReceiverApp> receiver = CreateObject<KcpReceiverApp>();
  receiver->SetLocal(port);
  if (params.kcp_mode == "fast") {
    receiver->SetKcpMode(koroutine_kcp::Mode::Fast);
  } else if (params.kcp_mode == "normal") {
    receiver->SetKcpMode(koroutine_kcp::Mode::Normal);
  }
  if (params.nodelay >= 0) {
    receiver->SetKcpParams(params.nodelay, params.interval,
                            params.resend, params.nc);
  }
  receiver->SetWindowSize(params.snd_wnd, params.rcv_wnd);
  nodes.Get(1)->AddApplication(receiver);
  receiver->SetStartTime(Seconds(0.0));
  receiver->SetStopTime(Seconds(params.duration));

  // 发送端
  Ptr<KcpSenderApp> sender = CreateObject<KcpSenderApp>();
  sender->SetRemote(interfaces.GetAddress(1), port);
  if (params.kcp_mode == "fast") {
    sender->SetKcpMode(koroutine_kcp::Mode::Fast);
  } else if (params.kcp_mode == "normal") {
    sender->SetKcpMode(koroutine_kcp::Mode::Normal);
  }
  if (params.nodelay >= 0) {
    sender->SetKcpParams(params.nodelay, params.interval,
                          params.resend, params.nc);
  }
  sender->SetWindowSize(params.snd_wnd, params.rcv_wnd);
  sender->SetSendParams(params.msg_size, params.msg_count,
                         params.send_interval_ms);
  nodes.Get(0)->AddApplication(sender);
  sender->SetStartTime(Seconds(0.5));  // 让 receiver 先启动
  sender->SetStopTime(Seconds(params.duration));

  // ---- 运行仿真 ----
  Simulator::Stop(Seconds(params.duration + 1.0));
  Simulator::Run();

  // ---- 收集结果 ----
  const auto& sm = sender->GetMetrics();
  const auto& rm = receiver->GetMetrics();
  PrintResults(params, sm, rm, params.duration);

  if (!params.output_file.empty()) {
    WriteCsv(params.output_file, params, sm, rm, params.duration);
    std::cout << "  Results appended to: " << params.output_file << "\n";
  }

  Simulator::Destroy();
  return 0;
}
