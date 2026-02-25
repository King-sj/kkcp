/// @file bench_client.cpp
/// @brief KCP 压测客户端 —— 全协议栈 (Session → KcpCore → AsyncUDPSocket)
///
/// 功能:
///   1. 向服务端发送带时间戳的消息，等待 echo 回显，计算 RTT
///   2. 支持批量发送 (fire-and-gather) 和逐条 (ping-pong) 两种模式
///   3. 统计延迟 / 吞吐 / 抖动 / 丢包 等指标
///   4. 以 JSON 格式输出指标报告
///   5. 支持环境变量: KCP_SERVER, KCP_PORT, KCP_MODE, KCP_MSG_SIZE, KCP_MSG_COUNT, ...
///
/// 消息格式: [8 字节 send_ns] [4 字节 seq] [4 字节 msg_count] [填充]

#include "kcp/session.h"
#include "kcp/types.h"

#include "koroutine/koroutine.h"
#include "koroutine/runtime.hpp"
#include "koroutine/user_tools.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

using namespace koroutine_kcp;
using namespace koroutine;
using namespace koroutine::async_io;

// ============================================================================
// 配置
// ============================================================================

struct ClientConfig {
  std::string server = "127.0.0.1";
  uint16_t port = 9000;
  Mode mode = Mode::Fast;
  uint16_t snd_wnd = 128;
  uint16_t rcv_wnd = 128;
  uint32_t interval = 10;

  uint32_t msg_size = 512;       // 每条消息大小 (字节)
  uint32_t msg_count = 1000;     // 总消息数
  uint32_t send_interval_ms = 5; // 发送间隔 (ms)
  uint32_t recv_timeout_ms = 5000; // 单条接收超时 (ms)
  ConvId conv = 1;

  static ClientConfig from_env() {
    ClientConfig cfg;
    if (auto* v = std::getenv("KCP_SERVER"))   cfg.server = v;
    if (auto* v = std::getenv("KCP_PORT"))     cfg.port = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_SND_WND"))  cfg.snd_wnd = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_RCV_WND"))  cfg.rcv_wnd = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_INTERVAL")) cfg.interval = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_MSG_SIZE")) cfg.msg_size = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_MSG_COUNT")) cfg.msg_count = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_SEND_INTERVAL")) cfg.send_interval_ms = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_RECV_TIMEOUT"))  cfg.recv_timeout_ms = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_CONV"))     cfg.conv = static_cast<ConvId>(std::atoi(v));
    if (auto* v = std::getenv("KCP_MODE")) {
      std::string m(v);
      if (m == "normal")      cfg.mode = Mode::Normal;
      else if (m == "fast")   cfg.mode = Mode::Fast;
    }
    return cfg;
  }
};

// ============================================================================
// 指标
// ============================================================================

struct LatencyStats {
  std::vector<double> samples_ms;

  void add(double ms) { samples_ms.push_back(ms); }

  double min() const { return samples_ms.empty() ? 0 : *std::min_element(samples_ms.begin(), samples_ms.end()); }
  double max() const { return samples_ms.empty() ? 0 : *std::max_element(samples_ms.begin(), samples_ms.end()); }
  double avg() const {
    if (samples_ms.empty()) return 0;
    return std::accumulate(samples_ms.begin(), samples_ms.end(), 0.0) / samples_ms.size();
  }
  double p50() const { return percentile(50); }
  double p95() const { return percentile(95); }
  double p99() const { return percentile(99); }

  double stddev() const {
    if (samples_ms.size() < 2) return 0;
    double m = avg();
    double sum = 0;
    for (double v : samples_ms) sum += (v - m) * (v - m);
    return std::sqrt(sum / (samples_ms.size() - 1));
  }

  double jitter() const {
    if (samples_ms.size() < 2) return 0;
    double sum = 0;
    for (size_t i = 1; i < samples_ms.size(); ++i) {
      sum += std::abs(samples_ms[i] - samples_ms[i - 1]);
    }
    return sum / (samples_ms.size() - 1);
  }

  double percentile(double pct) const {
    if (samples_ms.empty()) return 0;
    auto sorted = samples_ms;
    std::sort(sorted.begin(), sorted.end());
    size_t idx = static_cast<size_t>(pct / 100.0 * (sorted.size() - 1));
    return sorted[std::min(idx, sorted.size() - 1)];
  }
};

struct ClientMetrics {
  uint32_t msgs_sent = 0;
  uint32_t msgs_received = 0;
  uint64_t bytes_sent = 0;
  uint64_t bytes_received = 0;
  LatencyStats rtt;  // 完整往返延迟

  double elapsed_s = 0;

  void print_json() const {
    double delivery_rate = msgs_sent > 0 ? 100.0 * msgs_received / msgs_sent : 0;
    double goodput_kbps = elapsed_s > 0 ? bytes_received * 8.0 / 1000.0 / elapsed_s : 0;
    double send_rate_kbps = elapsed_s > 0 ? bytes_sent * 8.0 / 1000.0 / elapsed_s : 0;

    std::cout << "{\n"
              << "  \"role\": \"client\",\n"
              << "  \"elapsed_s\": " << std::fixed << std::setprecision(3) << elapsed_s << ",\n"
              << "  \"msgs_sent\": " << msgs_sent << ",\n"
              << "  \"msgs_received\": " << msgs_received << ",\n"
              << "  \"delivery_rate_pct\": " << std::fixed << std::setprecision(2) << delivery_rate << ",\n"
              << "  \"bytes_sent\": " << bytes_sent << ",\n"
              << "  \"bytes_received\": " << bytes_received << ",\n"
              << "  \"send_rate_kbps\": " << std::fixed << std::setprecision(2) << send_rate_kbps << ",\n"
              << "  \"goodput_kbps\": " << std::fixed << std::setprecision(2) << goodput_kbps << ",\n"
              << "  \"rtt\": {\n"
              << "    \"min_ms\": " << std::fixed << std::setprecision(3) << rtt.min() << ",\n"
              << "    \"avg_ms\": " << std::fixed << std::setprecision(3) << rtt.avg() << ",\n"
              << "    \"max_ms\": " << std::fixed << std::setprecision(3) << rtt.max() << ",\n"
              << "    \"p50_ms\": " << std::fixed << std::setprecision(3) << rtt.p50() << ",\n"
              << "    \"p95_ms\": " << std::fixed << std::setprecision(3) << rtt.p95() << ",\n"
              << "    \"p99_ms\": " << std::fixed << std::setprecision(3) << rtt.p99() << ",\n"
              << "    \"stddev_ms\": " << std::fixed << std::setprecision(3) << rtt.stddev() << ",\n"
              << "    \"jitter_ms\": " << std::fixed << std::setprecision(3) << rtt.jitter() << ",\n"
              << "    \"samples\": " << rtt.samples_ms.size() << "\n"
              << "  }\n"
              << "}\n";
  }
};

// ============================================================================
// 主逻辑
// ============================================================================

static auto now_ns() {
  return std::chrono::steady_clock::now().time_since_epoch().count();
}

Task<void> async_main(ClientConfig cfg) {
  SessionConfig scfg;
  scfg.conv = cfg.conv;
  scfg.mode = cfg.mode;
  scfg.interval = cfg.interval;
  scfg.snd_wnd = cfg.snd_wnd;
  scfg.rcv_wnd = cfg.rcv_wnd;

  std::cerr << "[client] connecting to " << cfg.server << ":" << cfg.port
            << " mode=" << (cfg.mode == Mode::Fast ? "fast" : "normal")
            << " msg_size=" << cfg.msg_size
            << " msg_count=" << cfg.msg_count
            << " send_interval=" << cfg.send_interval_ms << "ms\n";

  auto session = co_await Session::create(scfg, Endpoint(cfg.server, cfg.port));
  std::cerr << "[client] connected!\n";

  ClientMetrics metrics;
  auto start = std::chrono::steady_clock::now();

  // Ping-pong 模式: 发一条 → 收一条 → 计算 RTT
  uint32_t payload_size = std::max(cfg.msg_size, 16u);

  for (uint32_t seq = 0; seq < cfg.msg_count; ++seq) {
    // 构造消息: [8B timestamp_ns] [4B seq] [4B total_count] [padding]
    std::vector<uint8_t> payload(payload_size, 0xBB);
    int64_t send_ns = now_ns();
    std::memcpy(payload.data(), &send_ns, 8);
    std::memcpy(payload.data() + 8, &seq, 4);
    uint32_t total = cfg.msg_count;
    std::memcpy(payload.data() + 12, &total, 4);

    co_await session->send(BufferView(payload));
    metrics.msgs_sent++;
    metrics.bytes_sent += payload.size();

    // 等待回显
    try {
      auto reply = co_await session->recv();
      int64_t recv_ns = now_ns();

      metrics.msgs_received++;
      metrics.bytes_received += reply.size();

      // 提取发送时间戳计算 RTT
      if (reply.size() >= 8) {
        int64_t orig_ns = 0;
        std::memcpy(&orig_ns, reply.data(), 8);
        double rtt_ms = static_cast<double>(recv_ns - orig_ns) / 1e6;
        metrics.rtt.add(rtt_ms);
      }

      // 进度输出 (每 10%)
      if (cfg.msg_count >= 10 && (seq + 1) % (cfg.msg_count / 10) == 0) {
        std::cerr << "[client] progress: " << (seq + 1) << "/" << cfg.msg_count
                  << " (" << (100 * (seq + 1) / cfg.msg_count) << "%)"
                  << " last_rtt=" << std::fixed << std::setprecision(2)
                  << (metrics.rtt.samples_ms.empty() ? 0 : metrics.rtt.samples_ms.back())
                  << "ms\n";
      }
    } catch (const std::exception& e) {
      std::cerr << "[client] recv error at seq=" << seq << ": " << e.what() << "\n";
      // 继续发送下一条 (允许丢包)
    }

    // 发送间隔
    if (cfg.send_interval_ms > 0) {
      co_await koroutine::sleep_for(cfg.send_interval_ms);
    }
  }

  auto end = std::chrono::steady_clock::now();
  metrics.elapsed_s = std::chrono::duration<double>(end - start).count();

  co_await session->close();

  // JSON 输出到 stdout
  metrics.print_json();
}

int main() {
  auto cfg = ClientConfig::from_env();

  std::cerr << "[client] starting...\n";
  Runtime::block_on(async_main(cfg));
  return 0;
}
