/// @file echo_client.cpp
/// @brief KCP Echo Client 示例
///
/// 连接到 Echo Server，发送数据并接收回显。

#include "kcp/session.h"
#include "kcp/types.h"

#include "koroutine/koroutine.h"
#include "koroutine/runtime.hpp"

#include <iostream>
#include <string>

using namespace koroutine_kcp;
using namespace koroutine;
using namespace koroutine::async_io;

Task<void> async_main() {
  constexpr uint16_t port = 9000;

  SessionConfig config;
  config.conv = 1;
  config.mode = Mode::Fast;
  config.interval = 10;

  std::cout << "[Client] Connecting to 127.0.0.1:" << port << std::endl;

  auto session = co_await Session::create(config, Endpoint("127.0.0.1", port));
  std::cout << "[Client] Connected!" << std::endl;

  // 发送几条消息
  for (int i = 0; i < 5; ++i) {
    std::string msg = "Hello KCP #" + std::to_string(i);
    auto data = BufferView(reinterpret_cast<const uint8_t*>(msg.data()), msg.size());
    co_await session->send(data);
    std::cout << "[Client] Sent: " << msg << std::endl;

    // 等待回显
    auto reply = co_await session->recv();
    std::string reply_str(reply.begin(), reply.end());
    std::cout << "[Client] Received: " << reply_str << std::endl;
  }

  co_await session->close();
  std::cout << "[Client] Done!" << std::endl;
}

int main() {
  Runtime::block_on(async_main());
  return 0;
}
