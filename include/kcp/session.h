#pragma once
/// @file session.h
/// @brief KCP 会话 —— 将 KCP 核心与 koroutine 异步 I/O 集成
///
/// Session 是用户与 KCP 交互的主要接口。
/// 它在内部管理：
///   - 一个 KcpCore 实例 (协议逻辑)
///   - 一个 UDP socket (底层 I/O)
///   - 一个协程驱动的 update 循环
///   - 一个协程驱动的接收循环

#include "kcp_core.h"
#include "types.h"

#include "koroutine/koroutine.h"
#include "koroutine/async_io/async_io.hpp"
#include "koroutine/channel.hpp"
#include "koroutine/sync/async_mutex.h"

#include <memory>

namespace koroutine_kcp {

/// 会话配置
struct SessionConfig {
  /// 会话 ID
  ConvId conv = 1;

  /// 工作模式
  Mode mode = Mode::Fast;

  /// MTU
  size_t mtu = constants::kDefaultMTU;

  /// 发送窗口
  uint16_t snd_wnd = constants::kDefaultSndWnd;

  /// 接收窗口
  uint16_t rcv_wnd = constants::kDefaultRcvWnd;

  /// update 间隔 (毫秒)
  uint32_t interval = 10;

  /// 接收通道缓冲区大小
  size_t recv_channel_size = 256;
};

/// @brief KCP 会话
///
/// 使用方式：
/// ```cpp
/// auto session = co_await Session::create(config, local_ep, remote_ep);
/// co_await session->send(data);
/// auto msg = co_await session->recv();
/// co_await session->close();
/// ```
class Session : public std::enable_shared_from_this<Session> {
 public:
  using Ptr = std::shared_ptr<Session>;

  /// @brief 创建会话 (客户端模式 —— 主动连接)
  /// @param config     会话配置
  /// @param remote_ep  远端地址
  /// @return 创建好的会话
  static koroutine::Task<Ptr> create(
      SessionConfig config,
      koroutine::async_io::Endpoint remote_ep);

  /// @brief 创建会话 (从已有 socket —— 服务器端使用)
  /// @param config   会话配置
  /// @param socket   已绑定的 UDP socket
  /// @param remote   远端地址
  /// @return 创建好的会话
  static koroutine::Task<Ptr> create(
      SessionConfig config,
      std::shared_ptr<koroutine::async_io::AsyncUDPSocket> socket,
      koroutine::async_io::Endpoint remote);

  ~Session();

  // 禁止拷贝
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  /// @brief 发送数据
  /// @param data 要发送的数据
  koroutine::Task<void> send(BufferView data);

  /// @brief 接收一条完整消息
  /// @return 接收到的数据
  koroutine::Task<Buffer> recv();

  /// @brief 关闭会话
  koroutine::Task<void> close();

  /// @brief 会话是否活跃
  [[nodiscard]] bool is_active() const { return active_; }

  /// @brief 获取本地端点
  [[nodiscard]] koroutine::async_io::Endpoint local_endpoint() const;

  /// @brief 获取远端端点
  [[nodiscard]] koroutine::async_io::Endpoint remote_endpoint() const;

  /// @brief 从外部注入收到的 UDP 数据包 (由 Engine 调用)
  ///
  /// 当 Session 由 Engine 管理时，Engine 是唯一的 socket reader，
  /// 它将收到的数据包路由给对应 Session 的 KcpCore。
  koroutine::Task<void> input_packet(BufferView data);

 private:
  Session(SessionConfig config,
          std::shared_ptr<koroutine::async_io::AsyncUDPSocket> socket,
          koroutine::async_io::Endpoint remote);

  /// 初始化内部状态
  void init();

  /// UDP 输出回调 (同步，由 KcpCore 调用)
  int output(const uint8_t* data, size_t size);

  /// 接收循环协程 —— 从 UDP 读取数据并喂给 KcpCore
  koroutine::Task<void> recv_loop();

  /// 更新循环协程 —— 定时调用 KcpCore::update
  koroutine::Task<void> update_loop();

  /// 从 KcpCore 提取已就绪的消息并推送到 channel
  void drain_recv_queue();

  // ---- 成员 ----

  SessionConfig config_;
  std::unique_ptr<KcpCore> kcp_;
  std::shared_ptr<koroutine::async_io::AsyncUDPSocket> socket_;
  koroutine::async_io::Endpoint remote_ep_;

  /// 接收到的完整消息通道
  koroutine::Channel<Buffer> recv_chan_;

  /// 保护 KcpCore 的互斥锁
  koroutine::AsyncMutex mutex_;

  /// 会话是否活跃
  bool active_ = false;

  /// 待投递到 channel 的消息 (由 drain_recv_queue 填充，recv_loop 投递)
  std::vector<Buffer> pending_msgs_;

  /// 是否由 Engine 管理 (true = 不运行自己的 recv_loop，由 Engine 注入数据)
  bool engine_managed_ = false;
};

}  // namespace koroutine_kcp