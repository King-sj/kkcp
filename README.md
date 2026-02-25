# KKCP — KCP Protocol over Koroutine

基于 [koroutine](https://github.com/King-sj/koroutine_lib) 协程库从零实现的 KCP 可靠传输协议。

## 特性

- **协程驱动**: 全异步非阻塞，基于 C++23 协程
- **分层设计**: 协议逻辑 (KcpCore) 与 I/O (Session) 解耦
- **多会话**: Engine 支持在单个 UDP 端口上管理多个 KCP 会话
- **可配置**: Normal / Fast / Custom 三种预设模式

## 快速开始

```bash
# 克隆并初始化子模块
git clone --recursive <repo-url>
cd kkcp

# 构建
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j$(nproc)

# 运行测试
cd build && ctest --output-on-failure
```

## 项目结构

```
include/kcp/
  types.h       — 基础类型、常量
  segment.h     — KCP 段编解码
  kcp_core.h    — KCP 核心状态机 (纯逻辑)
  session.h     — KCP 会话 (协程 + I/O)
  engine.h      — 服务端多会话管理
```

## 文档

详细架构设计请参考 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

## ns-3 网络仿真

支持通过 ns-3 模拟复杂网络场景（丢包、延迟、抖动、拥塞等）测试 KCP 性能指标。

```bash
# 部署并运行所有预设场景
python3 simulation/run_simulations.py --ns3-path ~/ns-3-dev --all

# Normal vs Fast 模式对比
python3 simulation/run_simulations.py --ns3-path ~/ns-3-dev --compare-modes
```

详见 [simulation/README.md](simulation/README.md)。

## 依赖

- C++23 编译器 (GCC 13+ / Clang 17+)
- CMake 3.29+
- liburing (Linux)
- [koroutine](https://github.com/King-sj/koroutine_lib) (git submodule)

## License

MPL-2.0
