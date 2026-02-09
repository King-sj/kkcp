/// @file segment.cpp
/// @brief KCP 段编解码实现

#include "kcp/segment.h"
#include <cstring>

namespace koroutine_kcp {

namespace {

// ---- 小端编解码辅助函数 ----
// KCP 协议使用小端字节序

inline void encode_u8(Buffer& buf, uint8_t val) {
  buf.push_back(val);
}

inline void encode_u16(Buffer& buf, uint16_t val) {
  buf.push_back(static_cast<uint8_t>(val));
  buf.push_back(static_cast<uint8_t>(val >> 8));
}

inline void encode_u32(Buffer& buf, uint32_t val) {
  buf.push_back(static_cast<uint8_t>(val));
  buf.push_back(static_cast<uint8_t>(val >> 8));
  buf.push_back(static_cast<uint8_t>(val >> 16));
  buf.push_back(static_cast<uint8_t>(val >> 24));
}

inline uint8_t decode_u8(const uint8_t*& p) {
  return *p++;
}

inline uint16_t decode_u16(const uint8_t*& p) {
  uint16_t val = static_cast<uint16_t>(p[0]) |
                 (static_cast<uint16_t>(p[1]) << 8);
  p += 2;
  return val;
}

inline uint32_t decode_u32(const uint8_t*& p) {
  uint32_t val = static_cast<uint32_t>(p[0]) |
                 (static_cast<uint32_t>(p[1]) << 8) |
                 (static_cast<uint32_t>(p[2]) << 16) |
                 (static_cast<uint32_t>(p[3]) << 24);
  p += 4;
  return val;
}

}  // namespace

void Segment::encode(Buffer& buf) const {
  // conv (4 bytes)
  encode_u32(buf, conv);
  // cmd (1 byte)
  encode_u8(buf, static_cast<uint8_t>(cmd));
  // frg (1 byte)
  encode_u8(buf, frg);
  // wnd (2 bytes)
  encode_u16(buf, wnd);
  // ts (4 bytes)
  encode_u32(buf, ts);
  // sn (4 bytes)
  encode_u32(buf, sn);
  // una (4 bytes)
  encode_u32(buf, una);
  // len (4 bytes)
  encode_u32(buf, static_cast<uint32_t>(data.size()));
  // data
  if (!data.empty()) {
    buf.insert(buf.end(), data.begin(), data.end());
  }
}

size_t Segment::decode_header(BufferView buf, Segment& seg) {
  if (buf.size() < constants::kHeaderSize) {
    return 0;
  }

  const uint8_t* p = buf.data();

  seg.conv = decode_u32(p);
  seg.cmd = static_cast<Command>(decode_u8(p));
  seg.frg = decode_u8(p);
  seg.wnd = decode_u16(p);
  seg.ts = decode_u32(p);
  seg.sn = decode_u32(p);
  seg.una = decode_u32(p);
  uint32_t len = decode_u32(p);

  // 验证 len 不超过剩余数据
  if (buf.size() < constants::kHeaderSize + len) {
    return 0;
  }

  // 读取数据部分
  if (len > 0) {
    seg.data.assign(p, p + len);
  } else {
    seg.data.clear();
  }

  return constants::kHeaderSize + len;
}

}  // namespace koroutine_kcp
