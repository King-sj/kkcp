#pragma once
/// @file segment.h
/// @brief KCP 协议段 (Segment) 定义 —— 协议的最小传输单元

#include "types.h"
#include <vector>
#include <cstring>

namespace koroutine_kcp {

/// @brief KCP 段结构
///
/// 对应 KCP 协议中的一个数据段，包含协议头部和可选的数据负载。
///
/// 头部格式 (24 字节，网络字节序 / 小端):
/// ```
/// |<-- 4B -->|<-1B->|<-1B->|<-- 2B -->|<-- 4B -->|<-- 4B -->|<-- 4B -->|<-- 4B -->|
/// |   conv   | cmd  | frg  |   wnd    |    ts    |    sn    |   una    |   len    |
/// ```
struct Segment {
  // ---- 头部字段 ----

  /// 会话 ID，标识一个 KCP 连接
  ConvId conv = 0;

  /// 命令类型
  Command cmd = Command::Push;

  /// 分片编号 (fragment)。0 表示最后一个分片或不分片。
  /// 对于一条消息被拆分成 N 个段，frg 从 N-1 递减到 0。
  uint8_t frg = 0;

  /// 接收窗口剩余大小 (告知对端自己还能接收多少段)
  uint16_t wnd = 0;

  /// 发送时间戳 (毫秒)
  Timestamp ts = 0;

  /// 序列号
  SeqNum sn = 0;

  /// UNA (Unacknowledged Number) - 期望收到的下一个序列号
  /// 表示该序列号之前的所有段已确认
  SeqNum una = 0;

  // ---- 数据负载 ----

  /// 数据负载
  Buffer data;

  // ---- 传输控制信息 (不参与编码) ----

  /// 重传超时 (毫秒)
  uint32_t rto = 0;

  /// 快速 ACK 计数 (fastack)
  uint32_t fastack = 0;

  /// 重传次数
  uint32_t xmit = 0;

  /// 重传时间戳 (下次需要重传的时刻)
  Timestamp resendts = 0;

  // ---- 编解码 ----

  /// 将段编码为字节流 (追加到 buf)
  void encode(Buffer& buf) const;

  /// 从字节流解码段头部。成功返回消耗的字节数，失败返回 0。
  /// @note 只解码头部，data 部分需要调用方根据 len 字段继续读取。
  static size_t decode_header(BufferView buf, Segment& seg);

  /// 段的总大小 (头部 + 数据)
  [[nodiscard]] size_t total_size() const {
    return constants::kHeaderSize + data.size();
  }
};

}  // namespace koroutine_kcp
