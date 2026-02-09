/// @file test_segment.cpp
/// @brief 段编解码单元测试

#include "kcp/segment.h"
#include <gtest/gtest.h>

using namespace koroutine_kcp;

TEST(SegmentTest, EncodeDecodeEmpty) {
  Segment orig;
  orig.conv = 12345;
  orig.cmd = Command::Push;
  orig.frg = 3;
  orig.wnd = 128;
  orig.ts = 1000;
  orig.sn = 42;
  orig.una = 40;
  // data 为空

  Buffer buf;
  orig.encode(buf);

  EXPECT_EQ(buf.size(), constants::kHeaderSize);

  Segment decoded;
  size_t consumed = Segment::decode_header(buf, decoded);
  EXPECT_EQ(consumed, constants::kHeaderSize);
  EXPECT_EQ(decoded.conv, orig.conv);
  EXPECT_EQ(decoded.cmd, orig.cmd);
  EXPECT_EQ(decoded.frg, orig.frg);
  EXPECT_EQ(decoded.wnd, orig.wnd);
  EXPECT_EQ(decoded.ts, orig.ts);
  EXPECT_EQ(decoded.sn, orig.sn);
  EXPECT_EQ(decoded.una, orig.una);
  EXPECT_TRUE(decoded.data.empty());
}

TEST(SegmentTest, EncodeDecodeWithData) {
  Segment orig;
  orig.conv = 0xDEADBEEF;
  orig.cmd = Command::Push;
  orig.frg = 0;
  orig.wnd = 64;
  orig.ts = 99999;
  orig.sn = 100;
  orig.una = 95;
  orig.data = {0x01, 0x02, 0x03, 0x04, 0x05};

  Buffer buf;
  orig.encode(buf);

  EXPECT_EQ(buf.size(), constants::kHeaderSize + 5);

  Segment decoded;
  size_t consumed = Segment::decode_header(buf, decoded);
  EXPECT_EQ(consumed, constants::kHeaderSize + 5);
  EXPECT_EQ(decoded.conv, orig.conv);
  EXPECT_EQ(decoded.data, orig.data);
}

TEST(SegmentTest, DecodeInsufficientHeader) {
  Buffer buf = {0x01, 0x02, 0x03};  // 不足 24 字节
  Segment seg;
  EXPECT_EQ(Segment::decode_header(buf, seg), 0u);
}

TEST(SegmentTest, DecodeInsufficientData) {
  // 先编码一个有数据的段
  Segment orig;
  orig.conv = 1;
  orig.cmd = Command::Push;
  orig.data = {0x01, 0x02, 0x03, 0x04, 0x05};

  Buffer buf;
  orig.encode(buf);

  // 截断数据部分
  buf.resize(constants::kHeaderSize + 2);

  Segment seg;
  EXPECT_EQ(Segment::decode_header(buf, seg), 0u);
}

TEST(SegmentTest, MultipleSegmentsInOneBuffer) {
  Segment seg1;
  seg1.conv = 1;
  seg1.cmd = Command::Push;
  seg1.sn = 0;
  seg1.data = {0xAA, 0xBB};

  Segment seg2;
  seg2.conv = 1;
  seg2.cmd = Command::Ack;
  seg2.sn = 1;

  Buffer buf;
  seg1.encode(buf);
  seg2.encode(buf);

  // 解码第一个
  Segment d1;
  size_t c1 = Segment::decode_header(buf, d1);
  EXPECT_GT(c1, 0u);
  EXPECT_EQ(d1.sn, 0u);
  EXPECT_EQ(d1.data.size(), 2u);

  // 解码第二个
  Segment d2;
  BufferView remaining(buf.data() + c1, buf.size() - c1);
  size_t c2 = Segment::decode_header(remaining, d2);
  EXPECT_GT(c2, 0u);
  EXPECT_EQ(d2.sn, 1u);
  EXPECT_EQ(d2.cmd, Command::Ack);
}

TEST(SegmentTest, TotalSize) {
  Segment seg;
  seg.data = {1, 2, 3};
  EXPECT_EQ(seg.total_size(), constants::kHeaderSize + 3);
}

TEST(SegmentTest, AllCommandTypes) {
  for (auto cmd : {Command::Push, Command::Ack, Command::WndAsk, Command::WndTell}) {
    Segment orig;
    orig.conv = 42;
    orig.cmd = cmd;

    Buffer buf;
    orig.encode(buf);

    Segment decoded;
    Segment::decode_header(buf, decoded);
    EXPECT_EQ(decoded.cmd, cmd);
  }
}
