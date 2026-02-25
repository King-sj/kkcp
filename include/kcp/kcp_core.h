#pragma once
/// @file kcp_core.h
/// @brief KCP 协议核心状态机 —— 纯逻辑层，不涉及 I/O
///
/// 设计理念：将 KCP 的协议逻辑（分段、重传、拥塞控制、窗口管理）
/// 封装为一个纯状态机，通过回调输出数据。上层（Session）负责
/// 将回调连接到真正的 UDP I/O。

#include "segment.h"
#include "types.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <optional>
#include <vector>

namespace koroutine_kcp {

/// 输出回调：当 KCP 需要发送 UDP 数据包时调用
/// @param data  要发送的数据
/// @param size  数据长度
/// @return 实际发送的字节数，< 0 表示错误
using OutputCallback = std::function<int(const uint8_t* data, size_t size)>;

/// @brief KCP 内部统计信息 (可供仿真/调试使用)
struct KcpStats {
  // ---- 重传统计 ----
  uint64_t total_retransmissions = 0;   ///< 总重传次数
  uint64_t fast_retransmissions = 0;    ///< 快速重传次数
  uint64_t timeout_retransmissions = 0; ///< 超时重传次数
  uint64_t total_segments_sent = 0;     ///< 总发送段数 (含重传)
  uint64_t total_segments_received = 0; ///< 总接收段数
  uint64_t total_acks_sent = 0;        ///< 总发送 ACK 数

  // ---- 协议状态快照 ----
  uint32_t srtt = 0;            ///< 平滑 RTT (ms)
  uint32_t rttvar = 0;          ///< RTT 偏差 (ms)
  uint32_t rto = 0;             ///< 当前 RTO (ms)
  uint16_t cwnd = 0;            ///< 拥塞窗口
  uint16_t ssthresh = 0;        ///< 慢启动阈值
  uint16_t rmt_wnd = 0;         ///< 远端接收窗口
  uint32_t snd_una = 0;         ///< 发送未确认序号
  uint32_t snd_nxt = 0;         ///< 下一个发送序号
  uint32_t rcv_nxt = 0;         ///< 期望接收序号

  // ---- 队列长度 ----
  size_t snd_queue_size = 0;    ///< 发送队列长度
  size_t snd_buf_size = 0;      ///< 发送缓冲区长度
  size_t rcv_queue_size = 0;    ///< 接收队列长度
  size_t rcv_buf_size = 0;      ///< 接收缓冲区长度
};

/// @brief KCP 协议核心状态机
///
/// 提供可靠传输的核心逻辑，包括：
/// - 发送/接收队列与窗口管理
/// - ARQ 自动重传
/// - 快速重传
/// - 拥塞控制 (可选)
/// - 窗口探测
///
/// 线程安全性：不保证线程安全，需要调用方自行加锁或保证单线程访问。
class KcpCore {
 public:
  /// @brief 构造 KCP 核心
  /// @param conv   会话 ID
  /// @param output 输出回调 (发送 UDP 数据包)
  explicit KcpCore(ConvId conv, OutputCallback output);
  ~KcpCore();

  // 禁止拷贝
  KcpCore(const KcpCore&) = delete;
  KcpCore& operator=(const KcpCore&) = delete;

  // ============================================================================
  // 上层接口
  // ============================================================================

  /// @brief 上层发送数据 (应用层 → KCP)
  /// @param data 要发送的数据
  /// @return 0 成功，< 0 错误
  int send(BufferView data);

  /// @brief 上层接收数据 (KCP → 应用层)
  /// @param buf 接收缓冲区
  /// @return 接收到的字节数，< 0 表示没有完整消息或错误
  int recv(MutableBufferView buf);

  /// @brief 检查下一个可接收消息的大小
  /// @return 消息大小，< 0 表示没有完整消息
  int peek_size() const;

  // ============================================================================
  // 底层接口
  // ============================================================================

  /// @brief 底层收到 UDP 数据包 (UDP → KCP)
  /// @param data 收到的原始 UDP 数据
  /// @return 0 成功，< 0 错误
  int input(BufferView data);

  /// @brief 刷新，发送待发送的段
  /// 应该在 update() 中被调用。也可以手动调用以立即刷新。
  void flush();

  /// @brief 定时更新，驱动整个 KCP 状态机
  /// @param current 当前时间戳 (毫秒)
  void update(Timestamp current);

  /// @brief 检查下一次 update 应该在什么时候调用
  /// @param current 当前时间戳
  /// @return 下一次 update 的时间戳
  Timestamp check(Timestamp current) const;

  // ============================================================================
  // 配置
  // ============================================================================

  /// @brief 设置 MTU
  /// @return 0 成功，< 0 错误
  int set_mtu(size_t mtu);

  /// @brief 设置工作模式
  /// @param nodelay   0:关闭 1:开启 nodelay
  /// @param interval  update 调用间隔 (毫秒)
  /// @param resend    快速重传阈值 (0:关闭)
  /// @param nc        0:正常拥塞控制 1:关闭拥塞控制
  void set_nodelay(int nodelay, int interval, int resend, int nc);

  /// @brief 设置预设模式
  void set_mode(Mode mode);

  /// @brief 设置发送/接收窗口大小
  void set_wndsize(uint16_t sndwnd, uint16_t rcvwnd);

  /// @brief 设置最大重传次数 (超过则视为死链路)
  void set_dead_link(uint32_t dead_link);

  /// @brief 获取会话 ID
  [[nodiscard]] ConvId conv() const { return conv_; }

  /// @brief 获取等待发送的数据量 (发送队列 + 发送缓冲区)
  [[nodiscard]] size_t wait_snd() const;

  /// @brief 是否检测到死链路
  [[nodiscard]] bool is_dead_link() const { return dead_link_detected_; }

  /// @brief 获取协议统计信息 (用于仿真/调试/指标收集)
  [[nodiscard]] KcpStats stats() const;

 private:
  // ---- 内部方法 ----

  /// 解析并处理收到的 ACK
  void parse_ack(SeqNum sn);

  /// 根据 UNA 移除已确认的段
  void shrink_buf();

  /// 将 ACK 记录到待发送列表
  void ack_push(SeqNum sn, Timestamp ts);

  /// 将段移入接收缓冲区并尝试组装完整消息
  void parse_data(Segment&& seg);

  /// 更新 RTO 估计
  void update_rto(int32_t rtt);

  /// 计算可用的发送窗口大小
  uint16_t wnd_unused() const;

  // ---- 状态 ----

  ConvId conv_;                  ///< 会话 ID
  OutputCallback output_;        ///< 输出回调

  size_t mtu_ = constants::kDefaultMTU;   ///< MTU
  size_t mss_ = constants::kDefaultMSS;   ///< MSS

  // 发送相关
  SeqNum snd_una_ = 0;          ///< 发送未确认序号 (最早未确认)
  SeqNum snd_nxt_ = 0;          ///< 下一个发送序号
  SeqNum rcv_nxt_ = 0;          ///< 期望接收的下一个序号

  uint16_t snd_wnd_ = constants::kDefaultSndWnd;   ///< 发送窗口
  uint16_t rcv_wnd_ = constants::kDefaultRcvWnd;   ///< 接收窗口
  uint16_t rmt_wnd_ = constants::kDefaultRcvWnd;   ///< 远端接收窗口

  // RTO
  uint32_t rx_rto_ = constants::kDefaultRTO;     ///< 当前 RTO
  uint32_t rx_srtt_ = 0;        ///< 平滑 RTT
  uint32_t rx_rttvar_ = 0;      ///< RTT 偏差
  uint32_t rx_minrto_ = constants::kMinRTO;  ///< 最小 RTO

  // 拥塞控制
  uint16_t cwnd_ = 0;           ///< 拥塞窗口
  uint16_t ssthresh_ = constants::kInitialSsthresh;  ///< 慢启动阈值
  bool nocwnd_ = false;         ///< 是否关闭拥塞控制
  bool nodelay_ = false;        ///< nodelay 模式

  // 更新控制
  Timestamp current_ = 0;       ///< 当前时间戳
  uint32_t interval_ = constants::kDefaultInterval;  ///< update 间隔
  Timestamp ts_flush_ = 0;      ///< 下次 flush 时间
  bool updated_ = false;        ///< 是否至少调用过一次 update

  // 快速重传
  uint32_t fastresend_ = 0;     ///< 快速重传阈值

  // 死链路检测
  uint32_t dead_link_ = constants::kDeadLink;
  bool dead_link_detected_ = false;

  // 窗口探测
  uint32_t probe_ = 0;          ///< 探测标志位
  Timestamp ts_probe_ = 0;      ///< 下次探测时间
  uint32_t probe_wait_ = 0;     ///< 探测等待时间

  // 统计计数器
  uint64_t stat_retransmissions_ = 0;
  uint64_t stat_fast_retransmissions_ = 0;
  uint64_t stat_timeout_retransmissions_ = 0;
  uint64_t stat_segments_sent_ = 0;
  uint64_t stat_segments_received_ = 0;
  uint64_t stat_acks_sent_ = 0;

  // 队列与缓冲区
  std::deque<Segment> snd_queue_;     ///< 发送队列 (待发送)
  std::list<Segment> snd_buf_;        ///< 发送缓冲区 (已发送/等待确认)
  std::list<Segment> rcv_buf_;        ///< 接收缓冲区 (乱序缓存)
  std::deque<Segment> rcv_queue_;     ///< 接收队列 (已排序，可交付上层)

  // ACK 列表 (sn, ts) 对
  std::vector<std::pair<SeqNum, Timestamp>> ack_list_;

  // flush 用的临时缓冲区
  Buffer flush_buf_;
};

}  // namespace koroutine_kcp
