/// @file session.cpp
/// @brief KCP 会话实现

#include "kcp/session.h"
#include "kcp/types.h"

#include "koroutine/runtime.hpp"
#include "koroutine/async_io/socket.h"
#include "koroutine/user_tools.h"

#include <cstring>

namespace koroutine_kcp {

using namespace koroutine;
using namespace koroutine::async_io;

// ============================================================================
// 构造 / 析构
// ============================================================================

Session::Session(SessionConfig config,
                 std::shared_ptr<AsyncUDPSocket> socket,
                 Endpoint remote)
    : config_(std::move(config)),
      socket_(std::move(socket)),
      remote_ep_(std::move(remote)),
      recv_chan_(config_.recv_channel_size) {
  init();
}

Session::~Session() {
  active_ = false;
}

void Session::init() {
  // 创建 KCP 核心，绑定输出回调
  kcp_ = std::make_unique<KcpCore>(
      config_.conv,
      [this](const uint8_t* data, size_t size) -> int {
        return this->output(data, size);
      });

  // 应用配置
  kcp_->set_mode(config_.mode);
  kcp_->set_mtu(config_.mtu);
  kcp_->set_wndsize(config_.snd_wnd, config_.rcv_wnd);
}

// ============================================================================
// 工厂方法
// ============================================================================

Task<Session::Ptr> Session::create(
    SessionConfig config,
    Endpoint remote_ep) {
  // 创建 UDP socket
  auto socket = co_await AsyncUDPSocket::create();
  // 客户端模式：connect 到远端
  co_await socket->connect(remote_ep);

  auto session = Ptr(new Session(std::move(config), std::move(socket), std::move(remote_ep)));
  session->active_ = true;

  // 启动后台协程
  Runtime::spawn(session->recv_loop());
  Runtime::spawn(session->update_loop());

  co_return session;
}

Task<Session::Ptr> Session::create(
    SessionConfig config,
    std::shared_ptr<AsyncUDPSocket> socket,
    Endpoint remote) {
  auto session = Ptr(new Session(std::move(config), std::move(socket), std::move(remote)));
  session->active_ = true;
  session->engine_managed_ = true;  // 由 Engine 管理，不运行自己的 recv_loop

  // 只启动 update 循环，recv_loop 由 Engine 通过 input_packet 替代
  Runtime::spawn(session->update_loop());

  co_return session;
}

// ============================================================================
// 公共接口
// ============================================================================

Task<void> Session::send(BufferView data) {
  co_await mutex_.lock();
  kcp_->send(data);
  kcp_->flush();  // 立即尝试刷新
  mutex_.unlock();
  co_return;
}

Task<Buffer> Session::recv() {
  auto data = co_await recv_chan_.read();
  co_return data;
}

Task<void> Session::close() {
  active_ = false;
  recv_chan_.close();
  co_await socket_->close();
  co_return;
}

Endpoint Session::local_endpoint() const {
  return socket_->local_endpoint();
}

Endpoint Session::remote_endpoint() const {
  return remote_ep_;
}

Task<void> Session::input_packet(BufferView data) {
  co_await mutex_.lock();
  kcp_->input(data);
  drain_recv_queue();
  auto msgs = std::move(pending_msgs_);
  pending_msgs_.clear();
  mutex_.unlock();

  // 在协程上下文中写入 channel (锁外)
  for (auto& msg : msgs) {
    try {
      co_await recv_chan_.write(std::move(msg));
    } catch (...) {
      break;  // channel 已关闭
    }
  }
}

// ============================================================================
// 内部协程
// ============================================================================

int Session::output(const uint8_t* data, size_t size) {
  // 注意：此函数在 KcpCore::flush() 中同步调用
  // 由于 koroutine 的 UDP socket send_to 是异步的，
  // 这里我们将数据缓存并在协程中发送
  // 简化实现：直接通过 socket 底层发送
  // TODO: 可以改为异步队列方式
  Buffer buf(data, data + size);

  // 通过 Runtime::spawn 异步发送
  auto sock = socket_;
  auto ep = remote_ep_;
  Runtime::spawn([](std::shared_ptr<AsyncUDPSocket> s, Buffer d,
                     Endpoint e) -> Task<void> {
    co_await s->send_to(d.data(), d.size(), e);
  }(sock, std::move(buf), ep));

  return static_cast<int>(size);
}

Task<void> Session::recv_loop() {
  constexpr size_t kBufSize = 65536;
  std::vector<uint8_t> buf(kBufSize);

  while (active_) {
    try {
      auto [n, sender] = co_await socket_->recv_from(buf.data(), buf.size());
      if (n == 0) continue;

      co_await mutex_.lock();
      kcp_->input(BufferView(buf.data(), n));
      drain_recv_queue();
      // 取出 pending 消息 (在锁内)
      auto msgs = std::move(pending_msgs_);
      pending_msgs_.clear();
      mutex_.unlock();

      // 在协程上下文中写入 channel (锁外)
      for (auto& msg : msgs) {
        try {
          co_await recv_chan_.write(std::move(msg));
        } catch (...) {
          // channel 已关闭
          break;
        }
      }
    } catch (...) {
      if (!active_) break;
      // 发生错误，继续尝试
    }
  }
}

Task<void> Session::update_loop() {
  while (active_) {
    co_await mutex_.lock();
    kcp_->update(current_ms());
    mutex_.unlock();

    co_await koroutine::sleep_for(config_.interval);
  }
}

void Session::drain_recv_queue() {
  while (true) {
    int size = kcp_->peek_size();
    if (size < 0) break;

    Buffer msg(static_cast<size_t>(size));
    int n = kcp_->recv(MutableBufferView(msg));
    if (n > 0) {
      msg.resize(static_cast<size_t>(n));
      // 将消息放入待投递队列，由协程上下文异步写入 channel
      // 由于 drain_recv_queue 在持锁期间同步调用，
      // 而 Channel::write 是异步操作，这里将数据缓存到
      // pending 队列中，在 recv_loop 的协程上下文中投递
      pending_msgs_.push_back(std::move(msg));
    }
  }
}

}  // namespace koroutine_kcp
