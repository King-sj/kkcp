/// @file test_kcp_core.cpp
/// @brief KCP 核心状态机单元测试

#include "kcp/kcp_core.h"
#include "kcp/types.h"

#include <gtest/gtest.h>
#include <vector>

using namespace koroutine_kcp;

/// 测试用 loopback: 两个 KcpCore 互相连接
class KcpCoreLoopbackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // 创建两个 KCP 实例，互相输出
    kcp1_ = std::make_unique<KcpCore>(1, [this](const uint8_t* data, size_t size) -> int {
      buf_1to2_.insert(buf_1to2_.end(), data, data + size);
      return static_cast<int>(size);
    });

    kcp2_ = std::make_unique<KcpCore>(1, [this](const uint8_t* data, size_t size) -> int {
      buf_2to1_.insert(buf_2to1_.end(), data, data + size);
      return static_cast<int>(size);
    });

    // 设置为快速模式
    kcp1_->set_mode(Mode::Fast);
    kcp2_->set_mode(Mode::Fast);

    kcp1_->set_wndsize(128, 128);
    kcp2_->set_wndsize(128, 128);
  }

  /// 模拟一次时钟 tick，驱动两侧 KCP
  void tick(Timestamp ts) {
    kcp1_->update(ts);
    kcp2_->update(ts);

    // 传输 kcp1 → kcp2
    if (!buf_1to2_.empty()) {
      kcp2_->input(BufferView(buf_1to2_));
      buf_1to2_.clear();
    }

    // 传输 kcp2 → kcp1
    if (!buf_2to1_.empty()) {
      kcp1_->input(BufferView(buf_2to1_));
      buf_2to1_.clear();
    }
  }

  std::unique_ptr<KcpCore> kcp1_;
  std::unique_ptr<KcpCore> kcp2_;
  Buffer buf_1to2_;
  Buffer buf_2to1_;
};

TEST_F(KcpCoreLoopbackTest, SendRecvSmall) {
  std::string msg = "Hello, KCP!";
  auto data = BufferView(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());

  ASSERT_EQ(kcp1_->send(data), 0);

  // 驱动足够多的 tick 让数据传输完成
  for (Timestamp ts = 0; ts < 2000; ts += 10) {
    tick(ts);
  }

  // 检查 kcp2 是否收到
  int size = kcp2_->peek_size();
  ASSERT_GT(size, 0);

  Buffer recv_buf(static_cast<size_t>(size));
  int n = kcp2_->recv(MutableBufferView(recv_buf));
  ASSERT_EQ(n, static_cast<int>(msg.size()));

  std::string received(recv_buf.begin(), recv_buf.end());
  EXPECT_EQ(received, msg);
}

TEST_F(KcpCoreLoopbackTest, SendRecvLarge) {
  // 发送大于 MSS 的数据，测试分片
  Buffer large_data(5000);
  for (size_t i = 0; i < large_data.size(); ++i) {
    large_data[i] = static_cast<uint8_t>(i & 0xFF);
  }

  ASSERT_EQ(kcp1_->send(BufferView(large_data)), 0);

  for (Timestamp ts = 0; ts < 5000; ts += 10) {
    tick(ts);
  }

  int size = kcp2_->peek_size();
  ASSERT_EQ(size, static_cast<int>(large_data.size()));

  Buffer recv_buf(static_cast<size_t>(size));
  int n = kcp2_->recv(MutableBufferView(recv_buf));
  ASSERT_EQ(n, static_cast<int>(large_data.size()));
  EXPECT_EQ(recv_buf, large_data);
}

TEST_F(KcpCoreLoopbackTest, Bidirectional) {
  std::string msg1 = "From KCP1";
  std::string msg2 = "From KCP2";

  kcp1_->send(BufferView(reinterpret_cast<const uint8_t*>(msg1.data()), msg1.size()));
  kcp2_->send(BufferView(reinterpret_cast<const uint8_t*>(msg2.data()), msg2.size()));

  for (Timestamp ts = 0; ts < 2000; ts += 10) {
    tick(ts);
  }

  // kcp2 收到 msg1
  {
    int size = kcp2_->peek_size();
    ASSERT_GT(size, 0);
    Buffer buf(static_cast<size_t>(size));
    kcp2_->recv(MutableBufferView(buf));
    EXPECT_EQ(std::string(buf.begin(), buf.end()), msg1);
  }

  // kcp1 收到 msg2
  {
    int size = kcp1_->peek_size();
    ASSERT_GT(size, 0);
    Buffer buf(static_cast<size_t>(size));
    kcp1_->recv(MutableBufferView(buf));
    EXPECT_EQ(std::string(buf.begin(), buf.end()), msg2);
  }
}

TEST_F(KcpCoreLoopbackTest, MultipleMessages) {
  const int count = 10;
  for (int i = 0; i < count; ++i) {
    std::string msg = "msg-" + std::to_string(i);
    kcp1_->send(BufferView(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
  }

  for (Timestamp ts = 0; ts < 5000; ts += 10) {
    tick(ts);
  }

  for (int i = 0; i < count; ++i) {
    int size = kcp2_->peek_size();
    ASSERT_GT(size, 0) << "Message " << i << " not available";
    Buffer buf(static_cast<size_t>(size));
    kcp2_->recv(MutableBufferView(buf));
    std::string expected = "msg-" + std::to_string(i);
    EXPECT_EQ(std::string(buf.begin(), buf.end()), expected);
  }
}

TEST_F(KcpCoreLoopbackTest, EmptySendFails) {
  Buffer empty;
  EXPECT_LT(kcp1_->send(BufferView(empty)), 0);
}

TEST_F(KcpCoreLoopbackTest, RecvWithNoData) {
  Buffer buf(1024);
  EXPECT_LT(kcp2_->recv(MutableBufferView(buf)), 0);
  EXPECT_LT(kcp2_->peek_size(), 0);
}

TEST_F(KcpCoreLoopbackTest, WaitSnd) {
  std::string msg = "test";
  kcp1_->send(BufferView(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
  EXPECT_GT(kcp1_->wait_snd(), 0u);

  for (Timestamp ts = 0; ts < 3000; ts += 10) {
    tick(ts);
  }

  EXPECT_EQ(kcp1_->wait_snd(), 0u);
}

// 基础配置测试
TEST(KcpCoreConfigTest, SetMTU) {
  KcpCore kcp(1, [](const uint8_t*, size_t) { return 0; });
  EXPECT_EQ(kcp.set_mtu(1200), 0);
  EXPECT_LT(kcp.set_mtu(10), 0);    // 太小
  EXPECT_LT(kcp.set_mtu(70000), 0); // 太大
}

TEST(KcpCoreConfigTest, SetMode) {
  KcpCore kcp(1, [](const uint8_t*, size_t) { return 0; });
  // 不应该崩溃
  kcp.set_mode(Mode::Normal);
  kcp.set_mode(Mode::Fast);
  kcp.set_mode(Mode::Custom);
}
