#pragma once
/// @file types.h
/// @brief KCP 协议基础类型定义

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace koroutine_kcp {

// ============================================================================
// 基础类型别名
// ============================================================================

/// 会话 ID 类型 (conv)
using ConvId = uint32_t;

/// 时间戳类型 (毫秒)
using Timestamp = uint32_t;

/// 序列号类型
using SeqNum = uint32_t;

/// 字节缓冲区
using Buffer = std::vector<uint8_t>;

/// 只读字节视图
using BufferView = std::span<const uint8_t>;

/// 可写字节视图
using MutableBufferView = std::span<uint8_t>;

// ============================================================================
// KCP 协议常量
// ============================================================================

namespace constants {

/// KCP 协议头部长度: conv(4) + cmd(1) + frg(1) + wnd(2)
///                    + ts(4) + sn(4) + una(4) + len(4) = 24 字节
constexpr size_t kHeaderSize = 24;

/// 默认 MTU (Maximum Transmission Unit)
constexpr size_t kDefaultMTU = 1400;

/// 默认 MSS (Maximum Segment Size) = MTU - Header
constexpr size_t kDefaultMSS = kDefaultMTU - kHeaderSize;

/// 默认发送窗口大小
constexpr uint16_t kDefaultSndWnd = 32;

/// 默认接收窗口大小
constexpr uint16_t kDefaultRcvWnd = 128;

/// 默认 RTO (Retransmission Timeout) 毫秒
constexpr uint32_t kDefaultRTO = 200;

/// 最小 RTO
constexpr uint32_t kMinRTO = 100;

/// 最大 RTO
constexpr uint32_t kMaxRTO = 60000;

/// 默认 interval (update 调用间隔) 毫秒
constexpr uint32_t kDefaultInterval = 100;

/// 快速重传触发阈值 (收到多少个跳过该段的 ACK 后触发快速重传)
constexpr uint32_t kFastResendThreshold = 3;

/// 拥塞窗口初始值
constexpr uint16_t kInitialCwnd = 1;

/// 慢启动阈值初始值
constexpr uint16_t kInitialSsthresh = 2;

/// 死链路检测：最大重传次数
constexpr uint32_t kDeadLink = 20;

/// 探测窗口间隔 (毫秒)
constexpr uint32_t kProbeWait = 7000;

/// 最大探测窗口间隔 (毫秒)
constexpr uint32_t kProbeWaitMax = 120000;

/// ACK 延迟刷新 (nodelay 模式下为 0)
constexpr uint32_t kAckDelayFlush = 10;

/// 窗口大小上限 (用于流控)
constexpr uint16_t kMaxWnd = 65535;

}  // namespace constants

// ============================================================================
// KCP 命令类型
// ============================================================================

/// KCP 段命令类型
enum class Command : uint8_t {
  /// 数据推送
  Push = 81,  // IKCP_CMD_PUSH
  /// ACK 确认
  Ack = 82,   // IKCP_CMD_ACK
  /// 窗口探测请求 (询问对端接收窗口大小)
  WndAsk = 83,  // IKCP_CMD_WASK
  /// 窗口探测响应 (告知对端接收窗口大小)
  WndTell = 84,  // IKCP_CMD_WINS
};

// ============================================================================
// KCP 工作模式
// ============================================================================

/// KCP 配置模式
enum class Mode {
  /// 默认模式：标准 TCP-like 拥塞控制
  Normal,
  /// 快速模式：关闭拥塞控制，降低延迟
  Fast,
  /// 自定义模式
  Custom,
};

// ============================================================================
// 辅助工具
// ============================================================================

/// 时间差值 (处理回绕)
inline int32_t time_diff(Timestamp later, Timestamp earlier) {
  return static_cast<int32_t>(later - earlier);
}

/// 获取当前毫秒时间戳
Timestamp current_ms();

}  // namespace koroutine_kcp
