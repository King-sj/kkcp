# KCP ns-3 仿真测试

## 概述

利用 [ns-3](https://www.nsnam.org/) 网络仿真器，在可控、可复现的网络条件下测试 KCP 协议的各项性能指标。

**核心思路**: `KcpCore` 是纯状态机（无 I/O 依赖），天然适合嵌入 ns-3 仿真。我们将 `KcpCore` 封装为 ns-3 Application，用 ns-3 的 UDP Socket 发送/接收，用 `Simulator::Schedule` 驱动 `KcpCore::update()`。

## 架构

```
┌─────────────────────────────────────────────────────────────────┐
│                        ns-3 Simulator                          │
│                                                                 │
│  Node 0 (Sender)              Point-to-Point Link    Node 1    │
│  ┌───────────────┐         ┌──────────────────┐  ┌───────────┐ │
│  │ KcpSenderApp  │         │  Channel Config  │  │KcpReceiver│ │
│  │ ┌───────────┐ │  UDP    │  - Bandwidth     │  │   App     │ │
│  │ │  KcpCore  │─┼────────>│  - Delay         │──┼> KcpCore  │ │
│  │ │ (sender)  │ │         │  - Loss Model    │  │ (receiver)│ │
│  │ └───────────┘ │  UDP    │  - Jitter        │  │           │ │
│  │               │<────────│  - Queue Size    │<─┤           │ │
│  └───────────────┘  (ACK)  └──────────────────┘  └───────────┘ │
│                                                                 │
│  Simulator::Schedule() 驱动 KcpCore::update()                   │
│  KcpMetrics 收集端到端延迟、吞吐量、抖动等指标                      │
└─────────────────────────────────────────────────────────────────┘
```

## 测量指标

| 指标 | 说明 | 计算方式 |
|------|------|----------|
| **端到端延迟** | 消息从应用层发送到接收端应用层的时间 | 消息头嵌入 ns-3 仿真时间戳 |
| **平均延迟** | 所有消息延迟的平均值 | `sum(latency) / count` |
| **最大延迟** | 最坏情况延迟 | `max(latency)` |
| **抖动 (Jitter)** | 相邻消息延迟差的平均值 | `avg(|lat[i] - lat[i-1]|)` |
| **应用层吞吐量 (Goodput)** | 接收端实际收到的有效数据速率 | `recv_bytes * 8 / duration` |
| **UDP 吞吐量** | 包含重传的总 UDP 发送速率 | `udp_bytes * 8 / duration` |
| **消息送达率** | 发送的消息中被成功接收的比例 | `recv_msgs / sent_msgs * 100%` |
| **传输开销比** | UDP 总发送量与应用层发送量之比 | `udp_bytes / app_bytes` |

## 网络场景

### 预设场景

| 场景 | 带宽 | 延迟 | 丢包率 | 抖动 | 队列 | 用途 |
|------|------|------|--------|------|------|------|
| `baseline` | 100Mbps | 1ms | 0% | 0 | 100 | 基准对照 |
| `lossy` | 10Mbps | 30ms | 5% | 0 | 100 | 丢包恢复能力 |
| `lossy_heavy` | 10Mbps | 30ms | 20% | 0 | 100 | 极端丢包 |
| `delayed` | 10Mbps | 200ms | 0% | 0 | 100 | 高延迟链路 |
| `jitter` | 10Mbps | 50ms | 1% | ±30ms | 100 | 延迟抖动 |
| `congested` | 1Mbps | 20ms | 0% | 0 | 10 | 带宽受限 + 队列溢出 |
| `lossy_asym` | 10Mbps | 30ms | 2%/10% | 0 | 100 | ACK 通道丢包严重 |
| `mobile` | 5Mbps | 80ms | 3% | ±40ms | 100 | 移动网络 |
| `satellite` | 2Mbps | 300ms | 1% | ±10ms | 100 | 卫星链路 |

### 参数扫描

- **丢包率扫描**: 固定延迟 30ms，遍历丢包率 0%, 1%, 5%, 10%, 20%, 30%
- **延迟扫描**: 固定丢包率 1%，遍历延迟 5ms, 20ms, 50ms, 100ms, 200ms, 500ms
- **窗口大小扫描**: 遍历窗口 8, 16, 32, 64, 128, 256
- **模式对比**: Normal vs Fast 在所有场景下的表现差异

## 环境准备

### 1. 安装 ns-3

```bash
# 方式一: 从源码安装 (推荐)
git clone https://gitlab.com/nsnam/ns-3-dev.git
cd ns-3-dev
./ns3 configure --enable-examples --enable-tests
./ns3 build

# 方式二: 通过包管理器 (部分发行版支持)
# sudo apt install ns3   # Ubuntu/Debian
```

### 2. 部署 KCP 仿真文件

```bash
# 自动部署 (推荐)
cd /path/to/kkcp
python3 simulation/run_simulations.py --ns3-path ~/ns-3-dev --deploy-only

# 手动部署
mkdir -p ~/ns-3-dev/scratch/kkcp-sim/kcp
cp include/kcp/types.h include/kcp/segment.h include/kcp/kcp_core.h \
   ~/ns-3-dev/scratch/kkcp-sim/kcp/
cp src/types.cpp src/segment.cpp src/kcp_core.cpp \
   ~/ns-3-dev/scratch/kkcp-sim/
cp simulation/ns3-kcp-app.h simulation/ns3-kcp-app.cc \
   simulation/kcp-simulation.cc \
   ~/ns-3-dev/scratch/kkcp-sim/
```

### 3. 构建

```bash
cd ~/ns-3-dev
./ns3 build
```

## 运行仿真

### 单场景运行

```bash
# 通过 ns-3 直接运行
cd ~/ns-3-dev
./ns3 run "kkcp-sim --scenario=lossy --verbose"

# 自定义所有参数
./ns3 run "kkcp-sim \
    --scenario=custom \
    --bandwidth=10Mbps \
    --delay=50 \
    --loss=5 \
    --jitter=20 \
    --kcp_mode=fast \
    --snd_wnd=128 \
    --rcv_wnd=128 \
    --msg_size=1024 \
    --msg_count=1000 \
    --send_interval=10 \
    --duration=30 \
    --output=results.csv \
    --verbose"
```

### 批量运行 (推荐)

```bash
cd /path/to/kkcp

# 运行所有预设场景
python3 simulation/run_simulations.py \
    --ns3-path ~/ns-3-dev \
    --all \
    --output results.csv

# 丢包率扫描
python3 simulation/run_simulations.py \
    --ns3-path ~/ns-3-dev \
    --sweep-loss 0,1,5,10,20,30

# 延迟扫描
python3 simulation/run_simulations.py \
    --ns3-path ~/ns-3-dev \
    --sweep-delay 5,20,50,100,200,500

# Normal vs Fast 对比
python3 simulation/run_simulations.py \
    --ns3-path ~/ns-3-dev \
    --compare-modes

# 窗口大小扫描
python3 simulation/run_simulations.py \
    --ns3-path ~/ns-3-dev \
    --sweep-window 8,16,32,64,128,256

# 从 CSV 生成图表
python3 simulation/run_simulations.py \
    --plot results.csv

# 打印结果摘要表格
python3 simulation/run_simulations.py \
    --summary results.csv
```

## 输出示例

### 终端输出

```
╔══════════════════════════════════════════════════════════╗
║            KCP Simulation Results                       ║
╚══════════════════════════════════════════════════════════╝

  Scenario      : lossy
  Bandwidth     : 10Mbps
  Base Delay    : 30ms
  Loss Rate     : 5.0%
  KCP Mode      : fast

  ── Throughput ──
    Messages Sent     : 1000
    Messages Received : 1000
    Delivery Rate     : 100.00%
    App Goodput       : 409.60 kbps
    UDP Throughput    : 503.74 kbps

  ── Latency (end-to-end) ──
    Min               : 60.12 ms
    Avg               : 68.45 ms
    Max               : 312.80 ms
    Avg Jitter        : 5.23 ms

  ── Retransmission ──
    UDP Bytes Sent    : 1886420
    App Bytes Sent    : 1536000
    Overhead Ratio    : 1.23x
```

### CSV 输出

每次运行追加一行到 CSV 文件，方便后续分析：

```csv
scenario,bandwidth,delay,loss_rate,kcp_mode,msgs_sent,msgs_received,delivery_rate,goodput_kbps,lat_avg_ms,lat_max_ms,...
baseline,100Mbps,1ms,0.0,fast,1000,1000,100.00,4096.00,2.15,3.40,...
lossy,10Mbps,30ms,5.0,fast,1000,1000,100.00,409.60,68.45,312.80,...
```

### 可视化图表

运行 `--plot results.csv` 后生成:

- `plots/latency_comparison.png` — 各场景延迟对比 (平均 vs 最大)
- `plots/goodput_comparison.png` — 各场景吞吐量对比
- `plots/jitter_comparison.png` — 各场景抖动对比

## 文件清单

```
simulation/
├── README.md              ← 本文件
├── ns3-kcp-app.h          ← ns-3 KCP Application 头文件
├── ns3-kcp-app.cc         ← ns-3 KCP Application 实现
├── kcp-simulation.cc      ← ns-3 仿真主程序 (场景配置 + 拓扑)
└── run_simulations.py     ← 自动化运行/分析脚本
```

## 设计要点

### 为什么 KcpCore 天然适合 ns-3？

```
KcpCore 的接口:
  send(data)      ← 应用层写入
  recv(buf)       ← 应用层读取
  input(udp_data) ← 喂入收到的 UDP 数据
  update(time_ms) ← 定时驱动
  output callback ← 需要发送 UDP 时回调

这些接口完全不依赖任何 I/O 框架。
在 ns-3 中，只需要:
  output callback → ns-3 Socket::Send()
  Socket Recv     → KcpCore::input()
  Simulator::Schedule → KcpCore::update()
```

### 延迟测量原理

每条应用层消息的前 8 字节嵌入 ns-3 仿真时间戳 (纳秒精度)。接收端收到后，取当前仿真时间减去消息时间戳，得到精确的端到端延迟。

### 抖动计算

使用 RFC 3550 定义的抖动计算方式：相邻消息延迟差的绝对值平均。
