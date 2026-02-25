/// @file kcp_core.cpp
/// @brief KCP 协议核心状态机实现
///
/// 实现 ARQ、拥塞控制、窗口管理等核心逻辑。
/// 参考: https://github.com/skywind3000/kcp/blob/master/ikcp.c

#include "kcp/kcp_core.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>

namespace koroutine_kcp {

// 窗口探测标志
constexpr uint32_t kProbeAsk  = 1;  // 需要发送窗口探测请求
constexpr uint32_t kProbeTell = 2;  // 需要发送窗口探测响应

// ============================================================================
// 构造 / 析构
// ============================================================================

KcpCore::KcpCore(ConvId conv, OutputCallback output)
    : conv_(conv), output_(std::move(output)) {
  flush_buf_.reserve(constants::kDefaultMTU * 3);
}

KcpCore::~KcpCore() = default;

// ============================================================================
// 上层接口
// ============================================================================

int KcpCore::send(BufferView data) {
  if (data.empty()) {
    return -1;
  }

  // 计算需要多少个分片
  size_t count = 0;
  if (data.size() <= mss_) {
    count = 1;
  } else {
    count = (data.size() + mss_ - 1) / mss_;
  }

  if (count > 255) {
    // 分片数不能超过 255 (frg 只有 1 字节)
    return -2;
  }

  if (count == 0) {
    count = 1;
  }

  // 分段
  size_t offset = 0;
  for (size_t i = 0; i < count; ++i) {
    size_t seg_size = std::min(mss_, data.size() - offset);

    Segment seg;
    seg.conv = conv_;
    seg.cmd = Command::Push;
    seg.frg = static_cast<uint8_t>(count - i - 1);
    seg.data.assign(data.data() + offset, data.data() + offset + seg_size);

    snd_queue_.push_back(std::move(seg));
    offset += seg_size;
  }

  return 0;
}

int KcpCore::recv(MutableBufferView buf) {
  if (rcv_queue_.empty()) {
    return -1;
  }

  int peek = peek_size();
  if (peek < 0) {
    return -2;
  }

  if (static_cast<size_t>(peek) > buf.size()) {
    return -3;  // 缓冲区不够大
  }

  // 检查接收队列是否已满 (用于恢复后的窗口通知)
  bool recover = rcv_queue_.size() >= rcv_wnd_;

  // 从接收队列中读取并组装消息
  size_t offset = 0;
  while (!rcv_queue_.empty()) {
    auto& seg = rcv_queue_.front();
    std::memcpy(buf.data() + offset, seg.data.data(), seg.data.size());
    offset += seg.data.size();

    bool is_last = (seg.frg == 0);
    rcv_queue_.pop_front();

    if (is_last) {
      break;
    }
  }

  assert(static_cast<int>(offset) == peek);

  // 将接收缓冲区中已排序的段移到接收队列
  while (!rcv_buf_.empty()) {
    auto& seg = rcv_buf_.front();
    if (seg.sn == rcv_nxt_ && rcv_queue_.size() < rcv_wnd_) {
      rcv_queue_.push_back(std::move(seg));
      rcv_buf_.pop_front();
      rcv_nxt_++;
    } else {
      break;
    }
  }

  // 如果之前队列满，现在恢复了，发起窗口通知
  if (recover && rcv_queue_.size() < rcv_wnd_) {
    probe_ |= kProbeTell;
  }

  return static_cast<int>(offset);
}

int KcpCore::peek_size() const {
  if (rcv_queue_.empty()) {
    return -1;
  }

  const auto& front = rcv_queue_.front();
  if (front.frg == 0) {
    return static_cast<int>(front.data.size());
  }

  // 检查是否收到完整消息
  if (rcv_queue_.size() < static_cast<size_t>(front.frg) + 1) {
    return -1;  // 消息不完整
  }

  int total = 0;
  for (const auto& seg : rcv_queue_) {
    total += static_cast<int>(seg.data.size());
    if (seg.frg == 0) {
      break;
    }
  }
  return total;
}

// ============================================================================
// 底层接口
// ============================================================================

int KcpCore::input(BufferView data) {
  if (data.size() < constants::kHeaderSize) {
    return -1;
  }

  SeqNum prev_una = snd_una_;
  uint32_t max_ack = 0;
  bool has_ack = false;

  size_t offset = 0;
  while (offset < data.size()) {
    if (data.size() - offset < constants::kHeaderSize) {
      return -2;
    }

    Segment seg;
    size_t consumed = Segment::decode_header(
        BufferView(data.data() + offset, data.size() - offset), seg);
    if (consumed == 0) {
      return -3;
    }

    if (seg.conv != conv_) {
      return -4;
    }

    offset += consumed;

    // 更新远端窗口
    rmt_wnd_ = seg.wnd;
    stat_segments_received_++;

    // 处理 UNA
    // UNA 表示对端已确认 una 之前的所有段
    while (!snd_buf_.empty() && snd_buf_.front().sn < seg.una) {
      snd_buf_.pop_front();
    }

    shrink_buf();

    switch (seg.cmd) {
      case Command::Ack: {
        // 更新 RTO
        if (time_diff(current_, seg.ts) >= 0) {
          update_rto(time_diff(current_, seg.ts));
        }
        parse_ack(seg.sn);
        shrink_buf();
        if (!has_ack || seg.sn > max_ack) {
          max_ack = seg.sn;
          has_ack = true;
        }
        break;
      }

      case Command::Push: {
        if (seg.sn < rcv_nxt_ + rcv_wnd_) {
          // 记录 ACK
          ack_push(seg.sn, seg.ts);

          if (seg.sn >= rcv_nxt_) {
            parse_data(std::move(seg));
          }
          // else: 重复段，已确认，忽略
        }
        break;
      }

      case Command::WndAsk: {
        // 对端在探测我们的窗口
        probe_ |= kProbeTell;
        break;
      }

      case Command::WndTell: {
        // 收到对端的窗口大小，rmt_wnd_ 已在上面更新
        break;
      }

      default:
        return -5;
    }
  }

  // 快速 ACK 计数
  if (has_ack) {
    for (auto& seg : snd_buf_) {
      if (seg.sn < max_ack) {
        seg.fastack++;
      }
    }
  }

  // 拥塞控制：如果有新确认的段
  if (snd_una_ > prev_una) {
    if (cwnd_ < rmt_wnd_) {
      if (cwnd_ < ssthresh_) {
        // 慢启动
        cwnd_++;
      } else {
        // 拥塞避免
        // incr 用于计算线性增长
        // 简化实现：每个 RTT 增加约 1 个 MSS
        cwnd_++;
      }
      if (cwnd_ > rmt_wnd_) {
        cwnd_ = rmt_wnd_;
      }
    }
  }

  return 0;
}

void KcpCore::update(Timestamp current) {
  current_ = current;

  if (!updated_) {
    updated_ = true;
    ts_flush_ = current_;
  }

  int32_t slap = time_diff(current_, ts_flush_);

  if (slap >= 10000 || slap < -10000) {
    ts_flush_ = current_;
    slap = 0;
  }

  if (slap >= 0) {
    ts_flush_ += interval_;
    if (time_diff(current_, ts_flush_) >= 0) {
      ts_flush_ = current_ + interval_;
    }
    flush();
  }
}

Timestamp KcpCore::check(Timestamp current) const {
  if (!updated_) {
    return current;
  }

  Timestamp ts_flush = ts_flush_;

  if (time_diff(current, ts_flush) >= 10000 ||
      time_diff(current, ts_flush) < -10000) {
    ts_flush = current;
  }

  if (time_diff(current, ts_flush) >= 0) {
    return current;
  }

  int32_t tm_flush = time_diff(ts_flush, current);
  int32_t tm_packet = std::numeric_limits<int32_t>::max();

  for (const auto& seg : snd_buf_) {
    int32_t diff = time_diff(seg.resendts, current);
    if (diff <= 0) {
      return current;
    }
    if (diff < tm_packet) {
      tm_packet = diff;
    }
  }

  uint32_t minimal = static_cast<uint32_t>(std::min(tm_flush, tm_packet));
  if (minimal >= interval_) {
    minimal = interval_;
  }

  return current + minimal;
}

void KcpCore::flush() {
  if (!updated_) {
    return;
  }

  Segment seg_template;
  seg_template.conv = conv_;
  seg_template.cmd = Command::Ack;
  seg_template.wnd = wnd_unused();
  seg_template.una = rcv_nxt_;

  flush_buf_.clear();

  // ---- 1. 发送 ACK ----
  for (auto& [sn, ts] : ack_list_) {
    Segment ack = seg_template;
    ack.sn = sn;
    ack.ts = ts;
    ack.encode(flush_buf_);
    stat_acks_sent_++;

    if (flush_buf_.size() + constants::kHeaderSize > mtu_) {
      output_(flush_buf_.data(), flush_buf_.size());
      flush_buf_.clear();
    }
  }
  ack_list_.clear();

  // ---- 2. 窗口探测 ----
  if (rmt_wnd_ == 0) {
    if (probe_wait_ == 0) {
      probe_wait_ = constants::kProbeWait;
      ts_probe_ = current_ + probe_wait_;
    } else if (time_diff(current_, ts_probe_) >= 0) {
      if (probe_wait_ < constants::kProbeWait) {
        probe_wait_ = constants::kProbeWait;
      }
      probe_wait_ += probe_wait_ / 2;
      if (probe_wait_ > constants::kProbeWaitMax) {
        probe_wait_ = constants::kProbeWaitMax;
      }
      ts_probe_ = current_ + probe_wait_;
      probe_ |= kProbeAsk;
    }
  } else {
    ts_probe_ = 0;
    probe_wait_ = 0;
  }

  // 发送窗口探测请求
  if (probe_ & kProbeAsk) {
    Segment ask = seg_template;
    ask.cmd = Command::WndAsk;
    ask.encode(flush_buf_);
    if (flush_buf_.size() + constants::kHeaderSize > mtu_) {
      output_(flush_buf_.data(), flush_buf_.size());
      flush_buf_.clear();
    }
  }

  // 发送窗口探测响应
  if (probe_ & kProbeTell) {
    Segment tell = seg_template;
    tell.cmd = Command::WndTell;
    tell.encode(flush_buf_);
    if (flush_buf_.size() + constants::kHeaderSize > mtu_) {
      output_(flush_buf_.data(), flush_buf_.size());
      flush_buf_.clear();
    }
  }

  probe_ = 0;

  // ---- 3. 计算发送窗口 ----
  uint16_t cwnd_limit = std::min(snd_wnd_, rmt_wnd_);
  if (!nocwnd_) {
    cwnd_limit = std::min(cwnd_limit, cwnd_);
  }

  // ---- 4. 将发送队列中的段移入发送缓冲区 ----
  while (!snd_queue_.empty()) {
    if (snd_nxt_ >= snd_una_ + cwnd_limit) {
      break;
    }

    auto& seg_ref = snd_queue_.front();
    seg_ref.conv = conv_;
    seg_ref.cmd = Command::Push;
    seg_ref.sn = snd_nxt_++;
    seg_ref.wnd = seg_template.wnd;
    seg_ref.ts = current_;
    seg_ref.una = rcv_nxt_;
    seg_ref.rto = rx_rto_;
    seg_ref.resendts = current_ + rx_rto_;
    seg_ref.fastack = 0;
    seg_ref.xmit = 0;

    snd_buf_.push_back(std::move(seg_ref));
    snd_queue_.pop_front();
  }

  // ---- 5. 发送/重传发送缓冲区中的段 ----
  uint32_t resent = (fastresend_ > 0) ? fastresend_ : 0xFFFFFFFF;
  bool lost = false;      // 是否有超时重传 (触发慢启动)
  bool change = false;    // 是否有快速重传 (需要调整拥塞窗口)

  for (auto& seg_ref : snd_buf_) {
    bool need_send = false;

    if (seg_ref.xmit == 0) {
      // 首次发送
      need_send = true;
      seg_ref.xmit++;
      seg_ref.rto = rx_rto_;
      seg_ref.resendts = current_ + seg_ref.rto;
    } else if (time_diff(current_, seg_ref.resendts) >= 0) {
      // 超时重传
      need_send = true;
      seg_ref.xmit++;
      stat_retransmissions_++;
      stat_timeout_retransmissions_++;

      if (!nodelay_) {
        seg_ref.rto += std::max(seg_ref.rto, rx_rto_);  // 指数退避
      } else {
        seg_ref.rto += rx_rto_ / 2;  // 1.5x 退避
      }
      seg_ref.resendts = current_ + seg_ref.rto;
      lost = true;
    } else if (seg_ref.fastack >= resent) {
      // 快速重传
      need_send = true;
      seg_ref.xmit++;
      stat_retransmissions_++;
      stat_fast_retransmissions_++;
      seg_ref.fastack = 0;
      seg_ref.resendts = current_ + seg_ref.rto;
      change = true;
    }

    if (need_send) {
      seg_ref.ts = current_;
      seg_ref.wnd = seg_template.wnd;
      seg_ref.una = rcv_nxt_;
      stat_segments_sent_++;

      seg_ref.encode(flush_buf_);

      if (flush_buf_.size() + constants::kHeaderSize > mtu_) {
        output_(flush_buf_.data(), flush_buf_.size());
        flush_buf_.clear();
      }

      // 死链路检测
      if (seg_ref.xmit >= dead_link_) {
        dead_link_detected_ = true;
      }
    }
  }

  // 刷新剩余数据
  if (!flush_buf_.empty()) {
    output_(flush_buf_.data(), flush_buf_.size());
    flush_buf_.clear();
  }

  // ---- 6. 拥塞控制调整 ----
  if (change) {
    uint16_t inflight = static_cast<uint16_t>(snd_nxt_ - snd_una_);
    ssthresh_ = std::max<uint16_t>(inflight / 2, 2);
    cwnd_ = ssthresh_ + constants::kFastResendThreshold;
  }

  if (lost) {
    ssthresh_ = std::max<uint16_t>(cwnd_limit / 2, 2);
    cwnd_ = 1;
  }

  if (cwnd_ < 1) {
    cwnd_ = 1;
  }
}

// ============================================================================
// 配置
// ============================================================================

int KcpCore::set_mtu(size_t mtu) {
  if (mtu < 50 || mtu > 65535) {
    return -1;
  }
  mtu_ = mtu;
  mss_ = mtu_ - constants::kHeaderSize;
  flush_buf_.reserve(mtu_ * 3);
  return 0;
}

void KcpCore::set_nodelay(int nodelay, int interval, int resend, int nc) {
  if (nodelay >= 0) {
    nodelay_ = (nodelay != 0);
    if (nodelay_) {
      rx_minrto_ = constants::kMinRTO / 3;  // 更激进的最小 RTO
    } else {
      rx_minrto_ = constants::kMinRTO;
    }
  }

  if (interval >= 0) {
    interval_ = std::clamp(static_cast<uint32_t>(interval), 10u, 5000u);
  }

  if (resend >= 0) {
    fastresend_ = static_cast<uint32_t>(resend);
  }

  if (nc >= 0) {
    nocwnd_ = (nc != 0);
  }
}

void KcpCore::set_mode(Mode mode) {
  switch (mode) {
    case Mode::Normal:
      // nodelay=0, interval=100, resend=0, nc=0
      set_nodelay(0, 100, 0, 0);
      break;
    case Mode::Fast:
      // nodelay=1, interval=10, resend=2, nc=1
      set_nodelay(1, 10, 2, 1);
      break;
    case Mode::Custom:
      // 不做任何改变，让用户自行配置
      break;
  }
}

void KcpCore::set_wndsize(uint16_t sndwnd, uint16_t rcvwnd) {
  if (sndwnd > 0) snd_wnd_ = sndwnd;
  if (rcvwnd > 0) rcv_wnd_ = std::max<uint16_t>(rcvwnd, constants::kDefaultRcvWnd);
}

void KcpCore::set_dead_link(uint32_t dead_link) {
  dead_link_ = dead_link;
}

size_t KcpCore::wait_snd() const {
  return snd_queue_.size() + snd_buf_.size();
}

// ============================================================================
// 内部方法
// ============================================================================

void KcpCore::parse_ack(SeqNum sn) {
  if (sn < snd_una_ || sn >= snd_nxt_) {
    return;
  }

  for (auto it = snd_buf_.begin(); it != snd_buf_.end(); ++it) {
    if (it->sn == sn) {
      snd_buf_.erase(it);
      break;
    }
  }
}

void KcpCore::shrink_buf() {
  if (!snd_buf_.empty()) {
    snd_una_ = snd_buf_.front().sn;
  } else {
    snd_una_ = snd_nxt_;
  }
}

void KcpCore::ack_push(SeqNum sn, Timestamp ts) {
  ack_list_.emplace_back(sn, ts);
}

void KcpCore::parse_data(Segment&& seg) {
  SeqNum sn = seg.sn;

  // 检查是否超出接收窗口
  if (sn >= rcv_nxt_ + rcv_wnd_ || sn < rcv_nxt_) {
    return;
  }

  // 插入到接收缓冲区 (有序)
  bool repeat = false;
  auto it = rcv_buf_.end();
  while (it != rcv_buf_.begin()) {
    auto prev = std::prev(it);
    if (prev->sn == sn) {
      repeat = true;
      break;
    }
    if (prev->sn < sn) {
      break;
    }
    it = prev;
  }

  if (!repeat) {
    rcv_buf_.insert(it, std::move(seg));
  }

  // 尝试将连续的段从接收缓冲区移到接收队列
  while (!rcv_buf_.empty()) {
    auto& front = rcv_buf_.front();
    if (front.sn == rcv_nxt_ && rcv_queue_.size() < rcv_wnd_) {
      rcv_queue_.push_back(std::move(front));
      rcv_buf_.pop_front();
      rcv_nxt_++;
    } else {
      break;
    }
  }
}

void KcpCore::update_rto(int32_t rtt) {
  if (rx_srtt_ == 0) {
    rx_srtt_ = static_cast<uint32_t>(rtt);
    rx_rttvar_ = static_cast<uint32_t>(rtt) / 2;
  } else {
    int32_t delta = rtt - static_cast<int32_t>(rx_srtt_);
    if (delta < 0) delta = -delta;
    rx_rttvar_ = (3 * rx_rttvar_ + static_cast<uint32_t>(delta)) / 4;
    rx_srtt_ = (7 * rx_srtt_ + static_cast<uint32_t>(rtt)) / 8;
    if (rx_srtt_ < 1) rx_srtt_ = 1;
  }

  uint32_t rto = rx_srtt_ + std::max(interval_, 4 * rx_rttvar_);
  rx_rto_ = std::clamp(rto, rx_minrto_, constants::kMaxRTO);
}

uint16_t KcpCore::wnd_unused() const {
  if (rcv_queue_.size() < rcv_wnd_) {
    return static_cast<uint16_t>(rcv_wnd_ - rcv_queue_.size());
  }
  return 0;
}

KcpStats KcpCore::stats() const {
  KcpStats s;
  s.total_retransmissions = stat_retransmissions_;
  s.fast_retransmissions = stat_fast_retransmissions_;
  s.timeout_retransmissions = stat_timeout_retransmissions_;
  s.total_segments_sent = stat_segments_sent_;
  s.total_segments_received = stat_segments_received_;
  s.total_acks_sent = stat_acks_sent_;

  s.srtt = rx_srtt_;
  s.rttvar = rx_rttvar_;
  s.rto = rx_rto_;
  s.cwnd = cwnd_;
  s.ssthresh = ssthresh_;
  s.rmt_wnd = rmt_wnd_;
  s.snd_una = snd_una_;
  s.snd_nxt = snd_nxt_;
  s.rcv_nxt = rcv_nxt_;

  s.snd_queue_size = snd_queue_.size();
  s.snd_buf_size = snd_buf_.size();
  s.rcv_queue_size = rcv_queue_.size();
  s.rcv_buf_size = rcv_buf_.size();
  return s;
}

}  // namespace koroutine_kcp
