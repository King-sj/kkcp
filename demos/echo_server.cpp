/// @file echo_server.cpp
/// @brief KCP Echo Server 示例
///
/// 在指定端口监听，对每个连接的客户端回显收到的数据。

#include "kcp/engine.h"
#include "kcp/session.h"
#include "kcp/types.h"

#include "koroutine/koroutine.h"
#include "koroutine/runtime.hpp"

#include <iostream>

using namespace koroutine_kcp;
using namespace koroutine;
using namespace koroutine::async_io;

Task<void> handle_session(Session::Ptr session) {
  std::cout << "[Server] New session from "
            << session->remote_endpoint().address().to_string()
            << ":" << session->remote_endpoint().port() << std::endl;

  while (session->is_active()) {
    try {
      auto data = co_await session->recv();
      std::cout << "[Server] Received " << data.size() << " bytes" << std::endl;

      // Echo back
      co_await session->send(BufferView(data));
      std::cout << "[Server] Echoed " << data.size() << " bytes" << std::endl;
    } catch (const std::exception& e) {
      std::cerr << "[Server] Error: " << e.what() << std::endl;
      break;
    }
  }

  std::cout << "[Server] Session ended" << std::endl;
}

Task<void> async_main() {
  constexpr uint16_t port = 9000;

  EngineConfig config;
  config.default_session_config.mode = Mode::Fast;
  config.default_session_config.interval = 10;

  auto engine = co_await Engine::create(Endpoint("0.0.0.0", port), config);
  std::cout << "[Server] Listening on port " << port << std::endl;

  co_await engine->serve(handle_session);
}

int main() {
  Runtime::block_on(async_main());
  return 0;
}
