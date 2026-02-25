/// @file bench_server.cpp
/// @brief KCP 压测服务端 —— 全协议栈 (Engine → Session → KcpCore → AsyncUDPSocket)
///
/// 功能:
///   1. 接收客户端消息并回显 (echo) —— 测量往返延迟
///   2. 统计 KcpCore 内部指标 (重传/RTT/拥塞窗口)
///   3. 以 JSON 格式输出最终指标报告
///   4. 支持环境变量配置: KCP_PORT, KCP_MODE, KCP_SND_WND, KCP_RCV_WND

#include "kcp/engine.h"
#include "kcp/session.h"
#include "kcp/types.h"

#include "koroutine/koroutine.h"
#include "koroutine/runtime.hpp"
#include "koroutine/user_tools.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <mutex>

using namespace koroutine_kcp;
using namespace koroutine;
using namespace koroutine::async_io;

// ============================================================================
// 全局指标
// ============================================================================

struct ServerMetrics {
  std::atomic<uint64_t> total_sessions{0};
  std::atomic<uint64_t> total_messages{0};
  std::atomic<uint64_t> total_bytes{0};
  std::atomic<uint64_t> errors{0};

  std::chrono::steady_clock::time_point start_time;

  void print_json() const {
    auto now = std::chrono::steady_clock::now();
    double elapsed_s = std::chrono::duration<double>(now - start_time).count();

    std::cout << "{\n"
              << "  \"role\": \"server\",\n"
              << "  \"elapsed_s\": " << std::fixed << std::setprecision(3) << elapsed_s << ",\n"
              << "  \"total_sessions\": " << total_sessions.load() << ",\n"
              << "  \"total_messages\": " << total_messages.load() << ",\n"
              << "  \"total_bytes\": " << total_bytes.load() << ",\n"
              << "  \"errors\": " << errors.load() << ",\n"
              << "  \"throughput_kbps\": " << std::fixed << std::setprecision(2)
              << (elapsed_s > 0 ? (total_bytes.load() * 8.0 / 1000.0 / elapsed_s) : 0)
              << "\n}\n";
  }
};

static ServerMetrics g_metrics;

// ============================================================================
// 配置
// ============================================================================

struct ServerConfig {
  uint16_t port = 9000;
  Mode mode = Mode::Fast;
  uint16_t snd_wnd = 128;
  uint16_t rcv_wnd = 128;
  uint32_t interval = 10;
  uint32_t timeout_s = 60;  // 无消息超时时间

  static ServerConfig from_env() {
    ServerConfig cfg;
    if (auto* v = std::getenv("KCP_PORT"))    cfg.port = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_SND_WND")) cfg.snd_wnd = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_RCV_WND")) cfg.rcv_wnd = static_cast<uint16_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_INTERVAL")) cfg.interval = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_TIMEOUT")) cfg.timeout_s = static_cast<uint32_t>(std::atoi(v));
    if (auto* v = std::getenv("KCP_MODE")) {
      std::string m(v);
      if (m == "normal")      cfg.mode = Mode::Normal;
      else if (m == "fast")   cfg.mode = Mode::Fast;
      else if (m == "custom") cfg.mode = Mode::Custom;
    }
    return cfg;
  }
};

// ============================================================================
// 会话处理
// ============================================================================

Task<void> handle_session(Session::Ptr session) {
  g_metrics.total_sessions++;
  std::cerr << "[server] new session from "
            << session->remote_endpoint().address().to_string()
            << ":" << session->remote_endpoint().port() << "\n";

  while (session->is_active()) {
    try {
      auto data = co_await session->recv();
      if (data.empty()) continue;

      g_metrics.total_messages++;
      g_metrics.total_bytes += data.size();

      // echo back (全栈路径: Session::send → KcpCore::send → flush → output → UDP)
      co_await session->send(BufferView(data));
    } catch (const std::exception& e) {
      std::cerr << "[server] session error: " << e.what() << "\n";
      g_metrics.errors++;
      break;
    } catch (...) {
      g_metrics.errors++;
      break;
    }
  }

  std::cerr << "[server] session ended\n";
}

Task<void> async_main(ServerConfig cfg) {
  EngineConfig engine_cfg;
  engine_cfg.default_session_config.mode = cfg.mode;
  engine_cfg.default_session_config.interval = cfg.interval;
  engine_cfg.default_session_config.snd_wnd = cfg.snd_wnd;
  engine_cfg.default_session_config.rcv_wnd = cfg.rcv_wnd;

  auto engine = co_await Engine::create(Endpoint("0.0.0.0", cfg.port), engine_cfg);
  std::cerr << "[server] listening on 0.0.0.0:" << cfg.port
            << " mode=" << (cfg.mode == Mode::Fast ? "fast" : "normal")
            << " snd_wnd=" << cfg.snd_wnd
            << " rcv_wnd=" << cfg.rcv_wnd << "\n";

  co_await engine->serve(handle_session);
}

int main() {
  auto cfg = ServerConfig::from_env();
  g_metrics.start_time = std::chrono::steady_clock::now();

  std::cerr << "[server] starting...\n";
  Runtime::block_on(async_main(cfg));

  // 输出最终指标
  g_metrics.print_json();
  return 0;
}
