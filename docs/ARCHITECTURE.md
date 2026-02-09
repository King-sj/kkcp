# KKCP — 基于 koroutine 的 KCP 协议实现

## 架构设计文档

### 1. 项目概述

KKCP 是基于 [koroutine](https://github.com/King-sj/koroutine_lib) 协程库从零实现的 KCP (快速可靠传输协议) 库。KCP 是一个在 UDP 之上提供可靠、有序传输的 ARQ 协议，以牺牲一定带宽为代价换取低延迟。

**核心特性：**
- 纯 C++23 协程驱动，异步非阻塞
- 分层架构：协议逻辑与 I/O 解耦
- 基于 koroutine 的 AsyncUDPSocket、Channel、AsyncMutex 等原语
- 支持客户端/服务器模式，服务端可管理多会话

---

### 2. 项目结构

```
kkcp/
├── CMakeLists.txt                  # 根构建文件
├── README.md
├── 3rd/
│   └── koroutine/                  # koroutine 协程库 (git submodule)
├── include/kcp/                    # 公共头文件
│   ├── types.h                     # 基础类型、常量、枚举
│   ├── segment.h                   # KCP 段 (最小传输单元)
│   ├── kcp_core.h                  # KCP 核心状态机 (纯逻辑)
│   ├── session.h                   # KCP 会话 (协程 + I/O 集成)
│   └── engine.h                    # KCP 引擎 (服务端多会话管理)
├── src/                            # 实现文件
│   ├── CMakeLists.txt
│   ├── types.cpp
│   ├── segment.cpp
│   ├── kcp_core.cpp
│   ├── session.cpp
│   └── engine.cpp
├── tests/                          # 单元测试
│   ├── CMakeLists.txt
│   ├── test_segment.cpp
│   ├── test_kcp_core.cpp
│   └── test_session.cpp
├── demos/                          # 示例程序
│   ├── CMakeLists.txt
│   ├── echo_server.cpp
│   └── echo_client.cpp
└── docs/
    └── ARCHITECTURE.md             # 本文档
```

---

### 3. 分层架构

```
┌─────────────────────────────────────────────────┐
│                  Application                     │
│           (echo_server / echo_client)            │
├─────────────────────────────────────────────────┤
│                    Engine                        │  ← 服务端: 多会话路由
│     dispatch_loop() / session 管理 / accept     │
├─────────────────────────────────────────────────┤
│                   Session                        │  ← 用户主要交互层
│   send() / recv() / recv_loop() / update_loop() │
│   Channel<Buffer>   AsyncMutex   spawn()        │
├─────────────────────────────────────────────────┤
│                   KcpCore                        │  ← 纯协议逻辑
│   send() / recv() / input() / flush() / update()│
│   ARQ / 拥塞控制 / 窗口管理 / 重传              │
├─────────────────────────────────────────────────┤
│                   Segment                        │  ← 编解码层
│             encode() / decode_header()           │
├─────────────────────────────────────────────────┤
│            koroutine AsyncUDPSocket              │  ← 异步 I/O 层
│        send_to() / recv_from() / bind()         │
├─────────────────────────────────────────────────┤
│                    UDP / IP                       │
└─────────────────────────────────────────────────┘
```

**各层职责：**

| 层 | 职责 | 线程安全 |
|---|---|---|
| **Segment** | 协议段的二进制编解码 (小端字节序) | 无状态，天然安全 |
| **KcpCore** | 纯协议状态机：分段、重组、ARQ、RTO 估计、拥塞控制、窗口探测 | **不安全**，需外部加锁 |
| **Session** | 将 KcpCore 与 UDP I/O 粘合；管理 recv_loop / update_loop 协程 | 通过 AsyncMutex 保护 |
| **Engine** | 服务端多路复用：单 UDP 端口上按 (addr, conv) 路由到不同 Session | 协程内顺序执行 |

---

### 4. KCP 协议详解

#### 4.1 协议头部格式

KCP 使用 **24 字节** 固定头部，采用**小端字节序**：

```
 0               1               2               3
 0 1 2 3 4 5 6 7 0 1 2 3 4 5 6 7 0 1 2 3 4 5 6 7 0 1 2 3 4 5 6 7
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         conv (4B)                             |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|   cmd (1B)    |   frg (1B)    |          wnd (2B)             |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                          ts (4B)                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                          sn (4B)                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         una (4B)                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         len (4B)                              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                        data (len B)                           |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| 字段 | 大小 | 说明 |
|------|------|------|
| `conv` | 4B | 会话 ID，标识一个逻辑连接 |
| `cmd` | 1B | 命令类型：PUSH(81), ACK(82), WASK(83), WINS(84) |
| `frg` | 1B | 分片编号，0 = 最后一片 (N-1 到 0 递减) |
| `wnd` | 2B | 发送方的接收窗口剩余大小 |
| `ts` | 4B | 发送时间戳 (毫秒) |
| `sn` | 4B | 序列号 |
| `una` | 4B | UNA - 该序号之前的所有段已被确认 |
| `len` | 4B | 数据负载长度 |

#### 4.2 命令类型

```
Command::Push    (81)  — 数据推送：携带应用层数据
Command::Ack     (82)  — 确认应答：确认收到某个 sn 的段
Command::WndAsk  (83)  — 窗口探测请求：询问对端接收窗口
Command::WndTell (84)  — 窗口探测响应：告知对端接收窗口大小
```

#### 4.3 消息分片

当应用层数据 > MSS (默认 1376 字节) 时，KCP 将数据拆分为多个段：

```
原始数据 (4000 字节)
    ↓
┌────────────┐ ┌────────────┐ ┌────────────┐
│ frg=2      │ │ frg=1      │ │ frg=0      │ ← 最后一片
│ 1376 bytes │ │ 1376 bytes │ │ 1248 bytes │
└────────────┘ └────────────┘ └────────────┘
  段0 (sn=N)    段1 (sn=N+1)   段2 (sn=N+2)
```

接收端根据 `frg` 字段判断消息完整性：
- `frg > 0`：后续还有分片
- `frg = 0`：这是最后一个分片，消息可以组装

---

### 5. 核心流程

#### 5.1 发送流程

```
Application
    │
    │ session->send(data)
    ▼
┌──────────────────────┐
│  KcpCore::send()     │  ① 将数据按 MSS 分片
│  分片 → snd_queue_   │     放入发送队列
└──────────┬───────────┘
           │
           │ flush() / update() 驱动
           ▼
┌──────────────────────┐
│  snd_queue_          │  ② 受发送窗口限制
│    → snd_buf_        │     从队列移入发送缓冲区
└──────────┬───────────┘     分配 sn, 设置 RTO
           │
           │ 编码 + output 回调
           ▼
┌──────────────────────┐
│  OutputCallback      │  ③ 通过 UDP socket
│    → UDP send_to()   │     发送到网络
└──────────────────────┘
```

#### 5.2 接收流程

```
UDP Network
    │
    │ socket->recv_from()
    ▼
┌──────────────────────┐
│  Session::recv_loop()│  ① 异步接收 UDP 数据报
│    → KcpCore::input()│
└──────────┬───────────┘
           │
           │ 解析各类型段
           ▼
┌──────────────────────────────────────┐
│  input() 内部处理:                    │
│                                      │
│  ACK 段:                             │
│    → update_rto()  更新 RTT/RTO 估计 │  ②
│    → parse_ack()   从 snd_buf_ 移除  │
│    → shrink_buf()  更新 snd_una_     │
│                                      │
│  PUSH 段:                            │
│    → ack_push()    记录待发 ACK      │  ③
│    → parse_data()  插入 rcv_buf_     │
│    → 尝试移入 rcv_queue_ (有序)      │
│                                      │
│  WASK/WINS 段:                       │
│    → 更新探测标志 / 远端窗口         │  ④
└──────────┬───────────────────────────┘
           │
           │ drain_recv_queue()
           ▼
┌──────────────────────┐
│  recv_chan_ (Channel) │  ⑤ 完整消息通过 Channel
│    → co_await recv() │     投递给应用层
└──────────────────────┘
```

#### 5.3 重传机制

KCP 同时支持**超时重传**和**快速重传**：

```
                        snd_buf_ 中的段
                    ┌─────────────────────────────┐
                    │  sn=5  sn=6  sn=7  sn=8     │
                    │  xmit=1 xmit=1 xmit=1 xmit=1│
                    └─────────────────────────────┘

情况 A: 超时重传 (sn=5 的 RTO 到期)
    → resendts <= current_time
    → 重新发送 sn=5，xmit++
    → RTO 指数退避 (nodelay=0) 或 1.5x (nodelay=1)
    → 触发慢启动: cwnd = 1, ssthresh = cwnd/2

情况 B: 快速重传 (sn=5 收到 3 个 fastack)
    → 收到 ACK(sn=6), ACK(sn=7), ACK(sn=8)
    → sn=5 的 fastack 达到阈值 (默认 3)
    → 立即重发 sn=5
    → 拥塞窗口轻微缩减: ssthresh = inflight/2, cwnd = ssthresh + 3
```

#### 5.4 拥塞控制

```
┌─────────────────────────────────────────┐
│              拥塞控制状态图               │
│                                         │
│  ┌──────────┐    cwnd >= ssthresh       │
│  │ 慢启动    │ ──────────────────────►   │
│  │ cwnd++   │                           │
│  │ per ACK  │   ┌──────────────┐        │
│  └──────────┘   │ 拥塞避免      │        │
│       ▲         │ cwnd += 1/cwnd│        │
│       │         │ per ACK      │        │
│       │         └──────┬───────┘        │
│  超时重传              │                 │
│  cwnd = 1         快速重传               │
│  ssthresh         ssthresh =             │
│   = cwnd/2        inflight/2             │
│                   cwnd = ssthresh + 3    │
└─────────────────────────────────────────┘

nocwnd = true 时，拥塞控制被禁用。
发送窗口 = min(snd_wnd, rmt_wnd)
```

#### 5.5 窗口探测

当远端接收窗口为 0 时，发送端无法发送数据。此时启动窗口探测：

```
rmt_wnd_ == 0
    │
    ├─ 等待 probe_wait (初始 7 秒)
    │
    ├─ 发送 WndAsk 段
    │
    ├─ 对端收到 → 回复 WndTell 段 (携带当前 wnd)
    │
    ├─ 如果仍为 0，probe_wait *= 1.5 (最大 120 秒)
    │
    └─ 如果 wnd > 0，恢复正常发送
```

#### 5.6 RTO 估计 (RTT 平滑算法)

采用类似 TCP 的 RTT 平滑算法：

```
首次测量:
    srtt = rtt
    rttvar = rtt / 2

后续测量:
    delta = |rtt - srtt|
    rttvar = (3 * rttvar + delta) / 4
    srtt = (7 * srtt + rtt) / 8

    RTO = srtt + max(interval, 4 * rttvar)
    RTO = clamp(RTO, min_rto, max_rto)
```

---

### 6. 协程架构

#### 6.1 Session 内部协程

每个 Session 启动两个后台协程：

```
Session 创建
    │
    ├─► Runtime::spawn(recv_loop())
    │       │
    │       └─ 循环: co_await socket->recv_from()
    │                → mutex.lock()
    │                → kcp->input(data)
    │                → drain_recv_queue()
    │                → mutex.unlock()
    │                → co_await recv_chan_.write(msg)
    │
    └─► Runtime::spawn(update_loop())
            │
            └─ 循环: co_await mutex.lock()
                     → kcp->update(current_ms())
                     → mutex.unlock()
                     → co_await sleep_for(interval)
```

#### 6.2 Engine 服务端协程

```
Engine::serve(handler)
    │
    └─► dispatch_loop()
            │
            └─ 循环: co_await socket->recv_from()
                     → extract_conv(data)
                     → 查找 sessions_[key]
                     → 如果不存在:
                     │     创建新 Session
                     │     Runtime::spawn(handler(session))
                     └─ 将数据路由到对应 Session
```

#### 6.3 数据流向

```
┌──────────────────────────────────────────────────────────────┐
│                     应用层 (Application)                      │
│   co_await session->send(data)    auto msg = co_await recv() │
└──────┬────────────────────────────────────────▲───────────────┘
       │                                        │
       ▼                                        │
┌──────────────┐                    ┌───────────┴──────────┐
│ KcpCore      │                    │  Channel<Buffer>     │
│ ::send()     │                    │  recv_chan_           │
│ snd_queue_   │                    └──────────▲───────────┘
│     │        │                               │
│     ▼        │                    ┌──────────┴───────────┐
│ snd_buf_ ────┼── flush() ──►     │  drain_recv_queue()  │
│              │   output()        │  rcv_queue_ 有序消息  │
└──────┬───────┘                    └──────────▲───────────┘
       │                                       │
       ▼                                       │
┌──────────────┐                    ┌──────────┴───────────┐
│ UDP send_to()│                    │  KcpCore::input()    │
│              │                    │  rcv_buf_ → rcv_queue│
└──────┬───────┘                    └──────────▲───────────┘
       │                                       │
       ▼                                       │
   ════╧═══════════════════════════════════════╧════
                      Network (UDP)
```

---

### 7. 模式配置

| 参数 | Normal 模式 | Fast 模式 | 说明 |
|------|-------------|-----------|------|
| nodelay | 0 | 1 | 关闭/开启 nodelay，影响最小 RTO |
| interval | 100ms | 10ms | update 调用间隔 |
| resend (fast) | 0 (关闭) | 2 | 快速重传阈值 |
| nocwnd | 0 (开启) | 1 (关闭) | 是否关闭拥塞控制 |
| min_rto | 100ms | ~33ms | 最小重传超时 |

**Fast 模式**适用于实时游戏、视频通话等低延迟场景。
**Normal 模式**适用于文件传输等对带宽利用率要求高的场景。

---

### 8. 使用示例

#### 客户端

```cpp
#include "kcp/session.h"
#include "koroutine/runtime.hpp"

using namespace koroutine_kcp;
using namespace koroutine;

Task<void> client() {
    SessionConfig config;
    config.conv = 1;
    config.mode = Mode::Fast;

    auto session = co_await Session::create(
        config, async_io::Endpoint("127.0.0.1", 9000));

    // 发送
    std::string msg = "Hello KCP!";
    co_await session->send({
        reinterpret_cast<const uint8_t*>(msg.data()), msg.size()});

    // 接收
    auto reply = co_await session->recv();

    co_await session->close();
}

int main() { Runtime::block_on(client()); }
```

#### 服务端

```cpp
#include "kcp/engine.h"
#include "koroutine/runtime.hpp"

using namespace koroutine_kcp;
using namespace koroutine;

Task<void> server() {
    auto engine = co_await Engine::create(
        async_io::Endpoint("0.0.0.0", 9000));

    co_await engine->serve([](Session::Ptr session) -> Task<void> {
        while (session->is_active()) {
            auto data = co_await session->recv();
            co_await session->send(data);  // echo
        }
    });
}

int main() { Runtime::block_on(server()); }
```

---

### 9. 构建与测试

```bash
# 初始化子模块
git submodule update --init --recursive

# 构建
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j$(nproc)

# 运行测试
cd build && ctest --output-on-failure

# 运行 demo
./build/bin/kcp_echo_server &
./build/bin/kcp_echo_client
```

---

### 10. 后续开发计划

- [ ] 实现 FEC (Forward Error Correction) 前向纠错
- [ ] 网络模拟器 (丢包、延迟、乱序) 用于测试
- [ ] 拥塞控制算法优化 (BBR-like)
- [ ] 加密支持 (DTLS 或自定义加密层)
- [ ] 连接握手 / 心跳 / 超时断开机制
- [ ] 性能基准测试
- [ ] CI/CD 流水线集成
