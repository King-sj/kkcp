/// @file types.cpp
/// @brief 基础类型实现

#include "kcp/types.h"
#include <chrono>

namespace koroutine_kcp {

Timestamp current_ms() {
  auto now = std::chrono::steady_clock::now();
  auto duration = now.time_since_epoch();
  return static_cast<Timestamp>(
      std::chrono::duration_cast<std::chrono::milliseconds>(duration).count());
}

}  // namespace koroutine_kcp
