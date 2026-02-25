/// @file engine.cpp
/// @brief KCP 引擎实现 (服务器端多会话管理)

#include "kcp/engine.h"
#include "kcp/types.h"

#include "koroutine/runtime.hpp"
#include "koroutine/async_io/socket.h"

#include <functional>

namespace koroutine_kcp {

using namespace koroutine;
using namespace koroutine::async_io;

// ============================================================================
// 构造 / 析构
// ============================================================================

Engine::Engine(std::shared_ptr<AsyncUDPSocket> socket, EngineConfig config)
    : config_(std::move(config)), socket_(std::move(socket)) {}

Engine::~Engine() {
  running_ = false;
}

// ============================================================================
// 工厂方法
// ============================================================================

Task<Engine::Ptr> Engine::create(Endpoint bind_ep, EngineConfig config) {
  auto socket = co_await AsyncUDPSocket::create();
  co_await socket->bind(bind_ep);

  auto engine = Ptr(new Engine(std::move(socket), std::move(config)));
  co_return engine;
}

// ============================================================================
// 公共接口
// ============================================================================

Task<void> Engine::serve(AcceptCallback handler) {
  running_ = true;
  co_await dispatch_loop(std::move(handler));
}

Task<void> Engine::stop() {
  running_ = false;
  // 关闭所有会话
  for (auto& [key, session] : sessions_) {
    if (session->is_active()) {
      co_await session->close();
    }
  }
  sessions_.clear();
  co_await socket_->close();
}

size_t Engine::session_count() const {
  return sessions_.size();
}

Endpoint Engine::local_endpoint() const {
  return socket_->local_endpoint();
}

// ============================================================================
// 内部方法
// ============================================================================

Task<void> Engine::dispatch_loop(AcceptCallback handler) {
  std::vector<uint8_t> buf(config_.recv_buffer_size);

  while (running_) {
    try {
      auto [n, sender] = co_await socket_->recv_from(buf.data(), buf.size());
      if (n == 0) continue;

      BufferView data(buf.data(), n);

      // 提取 conv
      auto conv = extract_conv(data);
      if (!conv.has_value()) continue;

      // 构造 session key
      SessionKey key{
          .address = sender.address().to_string(),
          .port = sender.port(),
          .conv = *conv,
      };

      // 查找或创建会话
      auto it = sessions_.find(key);
      if (it == sessions_.end()) {
        // 检查最大会话数限制
        if (config_.max_sessions > 0 && sessions_.size() >= config_.max_sessions) {
          continue;  // 拒绝新连接
        }

        // 创建新会话
        auto session_config = config_.default_session_config;
        session_config.conv = *conv;

        auto session = co_await Session::create(session_config, socket_, sender);
        sessions_[key] = session;

        // 在新协程中处理会话
        Runtime::spawn(handler(session));

        it = sessions_.find(key);
      }

      // 将数据喂给会话的 KCP
      if (it != sessions_.end()) {
        co_await it->second->input_packet(data);
      }

    } catch (...) {
      if (!running_) break;
    }
  }
}

std::optional<ConvId> Engine::extract_conv(BufferView data) {
  if (data.size() < 4) {
    return std::nullopt;
  }

  // KCP 头部前 4 字节是 conv (小端)
  ConvId conv = static_cast<ConvId>(data[0]) |
                (static_cast<ConvId>(data[1]) << 8) |
                (static_cast<ConvId>(data[2]) << 16) |
                (static_cast<ConvId>(data[3]) << 24);
  return conv;
}

size_t Engine::SessionKeyHash::operator()(const SessionKey& k) const {
  size_t h1 = std::hash<std::string>{}(k.address);
  size_t h2 = std::hash<uint16_t>{}(k.port);
  size_t h3 = std::hash<ConvId>{}(k.conv);
  // FNV-inspired combine
  return h1 ^ (h2 * 2654435761u) ^ (h3 * 40503u);
}

}  // namespace koroutine_kcp
