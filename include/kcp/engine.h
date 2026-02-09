#pragma once
/// @file engine.h
/// @brief KCP 引擎 —— 管理多个 KCP 会话的服务器端组件
///
/// Engine 负责：
///   - 在单个 UDP 端口上监听
///   - 根据 (源地址, conv) 路由数据包到对应 Session
///   - 管理 Session 的生命周期

#include "session.h"
#include "types.h"

#include "koroutine/koroutine.h"
#include "koroutine/async_io/async_io.hpp"
#include "koroutine/channel.hpp"

#include <functional>
#include <memory>
#include <unordered_map>

namespace koroutine_kcp {

/// 新会话回调
using AcceptCallback = std::function<koroutine::Task<void>(Session::Ptr)>;

/// 引擎配置
struct EngineConfig {
  /// 默认会话配置 (新会话使用)
  SessionConfig default_session_config;

  /// 接收缓冲区大小
  size_t recv_buffer_size = 65536;

  /// 最大并发会话数 (0 = 无限制)
  size_t max_sessions = 0;
};

/// @brief KCP 引擎 (服务器端)
///
/// 使用方式：
/// ```cpp
/// auto engine = co_await Engine::create(Endpoint("0.0.0.0", 9000), config);
/// co_await engine->serve([](Session::Ptr session) -> Task<void> {
///     auto data = co_await session->recv();
///     co_await session->send(data);  // echo
/// });
/// ```
class Engine : public std::enable_shared_from_this<Engine> {
 public:
  using Ptr = std::shared_ptr<Engine>;

  /// @brief 创建引擎并绑定到指定端点
  static koroutine::Task<Ptr> create(
      koroutine::async_io::Endpoint bind_ep,
      EngineConfig config = {});

  ~Engine();

  // 禁止拷贝
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  /// @brief 启动服务，对每个新会话调用 handler
  /// @param handler 新会话处理协程
  koroutine::Task<void> serve(AcceptCallback handler);

  /// @brief 停止引擎
  koroutine::Task<void> stop();

  /// @brief 获取当前活跃会话数
  [[nodiscard]] size_t session_count() const;

  /// @brief 获取绑定端点
  [[nodiscard]] koroutine::async_io::Endpoint local_endpoint() const;

 private:
  Engine(std::shared_ptr<koroutine::async_io::AsyncUDPSocket> socket,
         EngineConfig config);

  /// 主接收循环 —— 从 UDP 读取数据并路由到对应 Session
  koroutine::Task<void> dispatch_loop(AcceptCallback handler);

  /// 从原始数据包中提取 conv
  static std::optional<ConvId> extract_conv(BufferView data);

  /// 会话 Key (源地址哈希 + conv)
  struct SessionKey {
    std::string address;
    uint16_t port;
    ConvId conv;

    bool operator==(const SessionKey&) const = default;
  };

  struct SessionKeyHash {
    size_t operator()(const SessionKey& k) const;
  };

  // ---- 成员 ----

  EngineConfig config_;
  std::shared_ptr<koroutine::async_io::AsyncUDPSocket> socket_;
  std::unordered_map<SessionKey, Session::Ptr, SessionKeyHash> sessions_;
  bool running_ = false;
};

}  // namespace koroutine_kcp
