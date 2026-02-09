/// @file test_session.cpp
/// @brief KCP Session 集成测试 (需要 koroutine 运行时)

#include "kcp/session.h"
#include "kcp/engine.h"
#include "kcp/types.h"

#include "koroutine/koroutine.h"
#include "koroutine/runtime.hpp"

#include <gtest/gtest.h>

using namespace koroutine_kcp;
using namespace koroutine;
using namespace koroutine::async_io;

// Session 的集成测试需要网络环境，此处提供基本框架
// 后续可以扩展为完整的端到端测试

TEST(SessionTest, ConfigDefaults) {
  SessionConfig config;
  EXPECT_EQ(config.conv, 1u);
  EXPECT_EQ(config.mode, Mode::Fast);
  EXPECT_EQ(config.mtu, constants::kDefaultMTU);
  EXPECT_EQ(config.snd_wnd, constants::kDefaultSndWnd);
  EXPECT_EQ(config.rcv_wnd, constants::kDefaultRcvWnd);
}

TEST(EngineTest, ConfigDefaults) {
  EngineConfig config;
  EXPECT_EQ(config.recv_buffer_size, 65536u);
  EXPECT_EQ(config.max_sessions, 0u);
}

// TODO: 端到端测试
// TEST(SessionTest, ClientServerEcho) {
//   auto echo_test = []() -> Task<void> {
//     // 启动 engine
//     auto engine = co_await Engine::create(Endpoint("127.0.0.1", 19000));
//     Runtime::spawn(engine->serve([](Session::Ptr session) -> Task<void> {
//       auto data = co_await session->recv();
//       co_await session->send(data);
//     }));
//
//     // 创建客户端 session
//     SessionConfig config;
//     auto session = co_await Session::create(config, Endpoint("127.0.0.1", 19000));
//
//     // 发送并接收
//     std::string msg = "Hello KCP!";
//     co_await session->send(BufferView(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()));
//     auto reply = co_await session->recv();
//
//     // 关闭
//     co_await session->close();
//     co_await engine->stop();
//   };
//
//   Runtime::block_on(echo_test());
// }
