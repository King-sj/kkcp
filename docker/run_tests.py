#!/usr/bin/env python3
"""
KCP 全协议栈测试编排脚本 — Docker + tc/netem

功能:
  1. 自动构建 Docker 镜像
  2. 运行预定义的网络场景 (丢包/延迟/抖动/带宽/突发丢包等)
  3. 收集 JSON 格式的指标
  4. 生成汇总报告 (CSV + 终端表格)
  5. 支持参数扫描 (如: 丢包率 0%→30%)
  6. 支持 Normal vs Fast 模式对比
  7. 生成可视化图表

测试的是完整 KCP 协议栈:
  Engine → Session → KcpCore → koroutine AsyncUDPSocket → 真实 UDP → tc/netem

使用:
  python3 docker/run_tests.py                      # 运行所有预设场景
  python3 docker/run_tests.py --scenarios lossy,delayed
  python3 docker/run_tests.py --sweep-loss 0,1,5,10,20,30
  python3 docker/run_tests.py --compare-modes
  python3 docker/run_tests.py --plot results/results.csv
"""

import argparse
import csv
import json
import os
import subprocess
import sys
import time
from dataclasses import dataclass, field, asdict
from pathlib import Path
from typing import Any, Dict, List, Optional

# ============================================================================
# 路径
# ============================================================================

SCRIPT_DIR = Path(__file__).parent.resolve()
PROJECT_ROOT = SCRIPT_DIR.parent.resolve()
RESULTS_DIR = PROJECT_ROOT / "results"

# ============================================================================
# 场景定义
# ============================================================================

@dataclass
class Scenario:
    """网络测试场景"""
    name: str
    description: str = ""

    # tc/netem 参数
    netem_delay: str = ""
    netem_jitter: str = ""
    netem_delay_corr: str = ""
    netem_delay_dist: str = ""
    netem_loss: str = ""
    netem_loss_corr: str = ""
    netem_loss_ge: str = ""       # Gilbert-Elliott 突发丢包
    netem_duplicate: str = ""
    netem_corrupt: str = ""
    netem_reorder: str = ""
    netem_reorder_corr: str = ""
    netem_rate: str = ""          # 带宽限制
    netem_burst: str = ""
    netem_latency: str = ""

    # KCP 配置
    kcp_mode: str = "fast"
    kcp_snd_wnd: int = 128
    kcp_rcv_wnd: int = 128
    kcp_interval: int = 10

    # 流量参数
    msg_size: int = 512
    msg_count: int = 1000
    send_interval: int = 5

    def to_env(self) -> Dict[str, str]:
        """转换为 docker-compose 环境变量"""
        env = {
            "KCP_MODE": self.kcp_mode,
            "KCP_SND_WND": str(self.kcp_snd_wnd),
            "KCP_RCV_WND": str(self.kcp_rcv_wnd),
            "KCP_INTERVAL": str(self.kcp_interval),
            "KCP_MSG_SIZE": str(self.msg_size),
            "KCP_MSG_COUNT": str(self.msg_count),
            "KCP_SEND_INTERVAL": str(self.send_interval),
            # netem
            "NETEM_DELAY": self.netem_delay,
            "NETEM_JITTER": self.netem_jitter,
            "NETEM_DELAY_CORR": self.netem_delay_corr,
            "NETEM_DELAY_DIST": self.netem_delay_dist,
            "NETEM_LOSS": self.netem_loss,
            "NETEM_LOSS_CORR": self.netem_loss_corr,
            "NETEM_LOSS_GE": self.netem_loss_ge,
            "NETEM_DUPLICATE": self.netem_duplicate,
            "NETEM_CORRUPT": self.netem_corrupt,
            "NETEM_REORDER": self.netem_reorder,
            "NETEM_REORDER_CORR": self.netem_reorder_corr,
            "NETEM_RATE": self.netem_rate,
            "NETEM_BURST": self.netem_burst,
            "NETEM_LATENCY": self.netem_latency,
        }
        return env


# ============================================================================
# 预设场景
# ============================================================================

SCENARIOS: Dict[str, Scenario] = {
    "baseline": Scenario(
        name="baseline",
        description="理想网络 (无额外延迟/丢包)",
    ),
    "lossy_5": Scenario(
        name="lossy_5",
        description="5% 随机丢包",
        netem_delay="10ms",
        netem_loss="5%",
    ),
    "lossy_10": Scenario(
        name="lossy_10",
        description="10% 随机丢包",
        netem_delay="10ms",
        netem_loss="10%",
    ),
    "lossy_20": Scenario(
        name="lossy_20",
        description="20% 随机丢包 (恶劣环境)",
        netem_delay="10ms",
        netem_loss="20%",
    ),
    "lossy_30": Scenario(
        name="lossy_30",
        description="30% 随机丢包 (极端)",
        netem_delay="10ms",
        netem_loss="30%",
    ),
    "delayed_50": Scenario(
        name="delayed_50",
        description="50ms 单向延迟 (100ms RTT)",
        netem_delay="50ms",
    ),
    "delayed_200": Scenario(
        name="delayed_200",
        description="200ms 单向延迟 (跨国链路)",
        netem_delay="200ms",
    ),
    "delayed_500": Scenario(
        name="delayed_500",
        description="500ms 单向延迟 (卫星链路)",
        netem_delay="500ms",
    ),
    "jitter": Scenario(
        name="jitter",
        description="50ms±30ms 延迟抖动 (WiFi/4G)",
        netem_delay="50ms",
        netem_jitter="30ms",
        netem_delay_corr="25%",
        netem_delay_dist="normal",
    ),
    "jitter_heavy": Scenario(
        name="jitter_heavy",
        description="80ms±50ms 延迟抖动 + 3% 丢包 (移动网络)",
        netem_delay="80ms",
        netem_jitter="50ms",
        netem_delay_corr="25%",
        netem_loss="3%",
    ),
    "burst_loss": Scenario(
        name="burst_loss",
        description="突发丢包 (Gilbert-Elliott 模型, 平均 5%)",
        netem_delay="20ms",
        netem_loss_ge="5% 70%",  # p_good→bad=5%, p_bad→good=70%
    ),
    "congested": Scenario(
        name="congested",
        description="带宽受限 (1Mbps)",
        netem_delay="20ms",
        netem_rate="1mbit",
        netem_burst="32kbit",
        netem_latency="400ms",
    ),
    "congested_heavy": Scenario(
        name="congested_heavy",
        description="严重拥塞 (256Kbps + 丢包)",
        netem_delay="50ms",
        netem_loss="2%",
        netem_rate="256kbit",
        netem_burst="16kbit",
        netem_latency="800ms",
    ),
    "reorder": Scenario(
        name="reorder",
        description="5% 包乱序",
        netem_delay="30ms",
        netem_reorder="5%",
        netem_reorder_corr="50%",
    ),
    "duplicate": Scenario(
        name="duplicate",
        description="2% 包重复",
        netem_delay="20ms",
        netem_duplicate="2%",
    ),
    "corrupt": Scenario(
        name="corrupt",
        description="1% 包损坏",
        netem_delay="20ms",
        netem_corrupt="1%",
    ),
    "mobile_4g": Scenario(
        name="mobile_4g",
        description="模拟 4G 网络 (30ms±15ms, 1% 丢包, 10Mbps)",
        netem_delay="30ms",
        netem_jitter="15ms",
        netem_delay_corr="25%",
        netem_loss="1%",
        netem_rate="10mbit",
        netem_burst="64kbit",
        netem_latency="400ms",
    ),
    "mobile_3g": Scenario(
        name="mobile_3g",
        description="模拟 3G 网络 (100ms±40ms, 3% 丢包, 2Mbps)",
        netem_delay="100ms",
        netem_jitter="40ms",
        netem_delay_corr="25%",
        netem_loss="3%",
        netem_rate="2mbit",
        netem_burst="32kbit",
        netem_latency="600ms",
    ),
    "satellite": Scenario(
        name="satellite",
        description="卫星链路 (300ms±10ms, 1% 丢包, 2Mbps)",
        netem_delay="300ms",
        netem_jitter="10ms",
        netem_loss="1%",
        netem_rate="2mbit",
        netem_burst="32kbit",
        netem_latency="800ms",
    ),
    "worst_case": Scenario(
        name="worst_case",
        description="极端: 200ms+50ms抖动, 15% 丢包, 512Kbps",
        netem_delay="200ms",
        netem_jitter="50ms",
        netem_loss="15%",
        netem_rate="512kbit",
        netem_burst="16kbit",
        netem_latency="1000ms",
    ),
}

# 默认运行的核心场景
DEFAULT_SCENARIOS = [
    "baseline",
    "lossy_5",
    "lossy_10",
    "lossy_20",
    "delayed_50",
    "delayed_200",
    "jitter",
    "burst_loss",
    "congested",
    "mobile_4g",
    "mobile_3g",
    "satellite",
]


# ============================================================================
# Docker 操作
# ============================================================================

def docker_build(force: bool = False) -> bool:
    """构建 Docker 镜像"""
    print("\n" + "=" * 60)
    print("  Building Docker image...")
    print("=" * 60)

    cmd = [
        "docker", "compose",
        "-f", str(SCRIPT_DIR / "docker-compose.yml"),
        "build",
    ]
    if not force:
        cmd.append("--pull")  # 仅在需要时拉取基础镜像

    result = subprocess.run(cmd, cwd=PROJECT_ROOT, timeout=600)
    if result.returncode != 0:
        print("  ERROR: Docker build failed!")
        return False
    print("  Build OK!")
    return True


def docker_run_scenario(scenario: Scenario, timeout: int = 120) -> Optional[Dict[str, Any]]:
    """运行单个场景，返回客户端 JSON 指标"""
    env = {**os.environ, **scenario.to_env()}

    print(f"\n  ▶ Running: {scenario.name}")
    print(f"    {scenario.description}")
    if scenario.netem_delay:
        print(f"    delay={scenario.netem_delay} jitter={scenario.netem_jitter or 'none'}")
    if scenario.netem_loss:
        print(f"    loss={scenario.netem_loss}")
    if scenario.netem_loss_ge:
        print(f"    burst_loss={scenario.netem_loss_ge}")
    if scenario.netem_rate:
        print(f"    rate_limit={scenario.netem_rate}")

    compose_file = str(SCRIPT_DIR / "docker-compose.yml")

    # 先清理旧容器
    subprocess.run(
        ["docker", "compose", "-f", compose_file, "down", "--remove-orphans"],
        cwd=PROJECT_ROOT, env=env, capture_output=True, timeout=30,
    )

    # 启动
    result = subprocess.run(
        ["docker", "compose", "-f", compose_file, "up",
         "--abort-on-container-exit", "--exit-code-from", "kcp-client"],
        cwd=PROJECT_ROOT, env=env,
        capture_output=True, text=True, timeout=timeout,
    )

    # 提取客户端 JSON 输出
    client_json = None
    for line in result.stdout.split("\n"):
        # docker compose 前缀格式: "kcp-client  | {...}"
        stripped = line.strip()
        # 尝试查找 JSON 开始
        if '{"role"' in stripped:
            # 提取 JSON 部分
            json_start = stripped.find('{')
            if json_start >= 0:
                try:
                    # 可能是多行 JSON，需要收集
                    pass
                except:
                    pass

    # 从 docker logs 获取完整输出
    logs = subprocess.run(
        ["docker", "compose", "-f", compose_file, "logs", "kcp-client"],
        cwd=PROJECT_ROOT, env=env,
        capture_output=True, text=True, timeout=10,
    )

    # 解析 JSON (客户端输出到 stdout)
    if logs.stdout:
        # 查找 JSON 块
        lines = logs.stdout.split("\n")
        json_lines = []
        in_json = False
        brace_count = 0
        for line in lines:
            # 去掉 docker compose 前缀
            content = line
            if "|" in content:
                content = content.split("|", 1)[1]
            content = content.strip()

            if content.startswith("{"):
                in_json = True
                json_lines = []

            if in_json:
                json_lines.append(content)
                brace_count += content.count("{") - content.count("}")
                if brace_count <= 0:
                    try:
                        client_json = json.loads("\n".join(json_lines))
                        if client_json.get("role") == "client":
                            break
                    except json.JSONDecodeError:
                        pass
                    in_json = False
                    json_lines = []

    # 清理
    subprocess.run(
        ["docker", "compose", "-f", compose_file, "down", "--remove-orphans"],
        cwd=PROJECT_ROOT, env=env, capture_output=True, timeout=30,
    )

    if client_json:
        client_json["scenario"] = scenario.name
        client_json["kcp_mode"] = scenario.kcp_mode
        client_json["netem_delay"] = scenario.netem_delay
        client_json["netem_loss"] = scenario.netem_loss
        client_json["netem_jitter"] = scenario.netem_jitter
        client_json["netem_rate"] = scenario.netem_rate
        print(f"    ✓ msgs={client_json.get('msgs_sent',0)}/{client_json.get('msgs_received',0)}"
              f"  delivery={client_json.get('delivery_rate_pct',0):.1f}%"
              f"  rtt_avg={client_json.get('rtt',{}).get('avg_ms',0):.1f}ms"
              f"  rtt_p99={client_json.get('rtt',{}).get('p99_ms',0):.1f}ms")
    else:
        print(f"    ✗ Failed to get results")
        if result.returncode != 0:
            # 打印最后几行 stderr
            stderr_lines = (result.stderr or "").strip().split("\n")
            for line in stderr_lines[-5:]:
                print(f"      {line}")

    return client_json


# ============================================================================
# 结果收集
# ============================================================================

def write_csv(results: List[Dict], csv_file: Path):
    """将结果写入 CSV"""
    if not results:
        return

    csv_file.parent.mkdir(parents=True, exist_ok=True)

    # 扁平化嵌套 rtt 字段
    flat_rows = []
    for r in results:
        row = {}
        for k, v in r.items():
            if isinstance(v, dict):
                for kk, vv in v.items():
                    row[f"{k}_{kk}"] = vv
            else:
                row[k] = v
        flat_rows.append(row)

    fieldnames = list(flat_rows[0].keys())
    with open(csv_file, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(flat_rows)

    print(f"\n  CSV saved: {csv_file}")


def print_summary_table(results: List[Dict]):
    """打印终端汇总表格"""
    if not results:
        return

    print(f"\n{'=' * 110}")
    print(f"  KCP Full-Stack Test Results ({len(results)} scenarios)")
    print(f"{'=' * 110}")

    header = (
        f"{'Scenario':<16} {'Mode':<6} {'Delay':<8} {'Loss':<6} "
        f"{'Sent':>5} {'Recv':>5} {'Deliv%':>7} "
        f"{'RTT_avg':>8} {'RTT_p95':>8} {'RTT_p99':>8} {'Jitter':>8} "
        f"{'Goodput':>9}"
    )
    print(header)
    print("-" * 110)

    for r in results:
        rtt = r.get("rtt", {})
        print(
            f"{r.get('scenario','?'):<16} "
            f"{r.get('kcp_mode','?'):<6} "
            f"{r.get('netem_delay',''):<8} "
            f"{r.get('netem_loss',''):<6} "
            f"{r.get('msgs_sent',0):>5} "
            f"{r.get('msgs_received',0):>5} "
            f"{r.get('delivery_rate_pct',0):>6.1f}% "
            f"{rtt.get('avg_ms',0):>7.1f}ms "
            f"{rtt.get('p95_ms',0):>7.1f}ms "
            f"{rtt.get('p99_ms',0):>7.1f}ms "
            f"{rtt.get('jitter_ms',0):>7.1f}ms "
            f"{r.get('goodput_kbps',0):>8.1f}kb"
        )

    print()


# ============================================================================
# 测试编排
# ============================================================================

def run_scenarios(names: List[str], csv_file: Path) -> List[Dict]:
    """运行一组场景"""
    results = []
    total = len(names)

    for i, name in enumerate(names, 1):
        if name not in SCENARIOS:
            print(f"  ⚠ Unknown scenario: {name}, skipping")
            continue

        print(f"\n[{i}/{total}] " + "─" * 50)
        scenario = SCENARIOS[name]
        result = docker_run_scenario(scenario)
        if result:
            results.append(result)

    print_summary_table(results)
    if results:
        write_csv(results, csv_file)
    return results


def run_sweep(param_name: str, values: List[str], base_scenario: str,
              csv_file: Path, kcp_mode: str = "fast") -> List[Dict]:
    """参数扫描"""
    results = []
    total = len(values)

    base = SCENARIOS.get(base_scenario, Scenario(name="custom"))

    for i, val in enumerate(values, 1):
        # 克隆场景
        import copy
        scenario = copy.deepcopy(base)
        scenario.name = f"{param_name}={val}"
        scenario.kcp_mode = kcp_mode

        if param_name == "loss":
            scenario.netem_loss = f"{val}%"
            scenario.netem_delay = scenario.netem_delay or "20ms"
        elif param_name == "delay":
            scenario.netem_delay = f"{val}ms"
        elif param_name == "jitter":
            scenario.netem_jitter = f"{val}ms"
            scenario.netem_delay = scenario.netem_delay or "50ms"
        elif param_name == "rate":
            scenario.netem_rate = f"{val}kbit"
            scenario.netem_delay = scenario.netem_delay or "20ms"
        elif param_name == "window":
            scenario.kcp_snd_wnd = int(val)
            scenario.kcp_rcv_wnd = int(val)
            scenario.netem_delay = scenario.netem_delay or "20ms"
            scenario.netem_loss = scenario.netem_loss or "5%"
        else:
            print(f"  ⚠ Unknown sweep param: {param_name}")
            continue

        scenario.description = f"{param_name}={val} (mode={kcp_mode})"

        print(f"\n[{i}/{total}] " + "─" * 50)
        result = docker_run_scenario(scenario)
        if result:
            result["sweep_param"] = param_name
            result["sweep_value"] = val
            results.append(result)

    print_summary_table(results)
    if results:
        write_csv(results, csv_file)
    return results


def run_mode_comparison(scenarios: List[str], csv_file: Path) -> List[Dict]:
    """Normal vs Fast 模式对比"""
    results = []
    total = len(scenarios) * 2

    import copy
    idx = 0
    for name in scenarios:
        if name not in SCENARIOS:
            continue
        for mode in ["normal", "fast"]:
            idx += 1
            scenario = copy.deepcopy(SCENARIOS[name])
            scenario.name = f"{name}_{mode}"
            scenario.kcp_mode = mode
            scenario.description += f" [mode={mode}]"

            if mode == "normal":
                scenario.kcp_interval = 100
            else:
                scenario.kcp_interval = 10

            print(f"\n[{idx}/{total}] " + "─" * 50)
            result = docker_run_scenario(scenario)
            if result:
                results.append(result)

    print_summary_table(results)
    if results:
        write_csv(results, csv_file)
    return results


# ============================================================================
# 绘图
# ============================================================================

def generate_plots(csv_file: Path, output_dir: Path):
    """生成可视化图表"""
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        import numpy as np
    except ImportError:
        print("  ⚠ matplotlib 未安装, 跳过绘图")
        print("    pip3 install matplotlib")
        return

    output_dir.mkdir(parents=True, exist_ok=True)

    with open(csv_file) as f:
        reader = csv.DictReader(f)
        rows = list(reader)

    if not rows:
        return

    # ---- 图1: RTT 对比 (avg + p95 + p99) ----
    scenarios = [r.get("scenario", "") for r in rows]
    avg_rtt = [float(r.get("rtt_avg_ms", 0)) for r in rows]
    p95_rtt = [float(r.get("rtt_p95_ms", 0)) for r in rows]
    p99_rtt = [float(r.get("rtt_p99_ms", 0)) for r in rows]

    x = np.arange(len(scenarios))
    width = 0.25

    fig, ax = plt.subplots(figsize=(max(12, len(scenarios) * 1.5), 6))
    ax.bar(x - width, avg_rtt, width, label="Avg RTT", color="#4C72B0")
    ax.bar(x, p95_rtt, width, label="P95 RTT", color="#DD8452")
    ax.bar(x + width, p99_rtt, width, label="P99 RTT", color="#C44E52")
    ax.set_ylabel("RTT (ms)")
    ax.set_title("KCP Full-Stack RTT by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, rotation=45, ha="right", fontsize=8)
    ax.legend()
    ax.grid(axis="y", alpha=0.3)
    plt.tight_layout()
    plt.savefig(output_dir / "rtt_comparison.png", dpi=150)
    plt.close()
    print(f"  📊 {output_dir / 'rtt_comparison.png'}")

    # ---- 图2: 送达率 ----
    delivery = [float(r.get("delivery_rate_pct", 0)) for r in rows]

    fig, ax = plt.subplots(figsize=(max(12, len(scenarios) * 1.5), 6))
    colors = ["#55A868" if d >= 99 else "#DD8452" if d >= 90 else "#C44E52" for d in delivery]
    ax.bar(x, delivery, 0.6, color=colors)
    ax.axhline(y=100, color="#333", linestyle="--", alpha=0.3)
    ax.set_ylabel("Delivery Rate (%)")
    ax.set_title("KCP Delivery Rate by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, rotation=45, ha="right", fontsize=8)
    ax.set_ylim(0, 105)
    ax.grid(axis="y", alpha=0.3)
    plt.tight_layout()
    plt.savefig(output_dir / "delivery_rate.png", dpi=150)
    plt.close()
    print(f"  📊 {output_dir / 'delivery_rate.png'}")

    # ---- 图3: 吞吐量 ----
    goodput = [float(r.get("goodput_kbps", 0)) for r in rows]

    fig, ax = plt.subplots(figsize=(max(12, len(scenarios) * 1.5), 6))
    ax.bar(x, goodput, 0.6, color="#4C72B0")
    ax.set_ylabel("Goodput (kbps)")
    ax.set_title("KCP Application Goodput by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, rotation=45, ha="right", fontsize=8)
    ax.grid(axis="y", alpha=0.3)
    plt.tight_layout()
    plt.savefig(output_dir / "goodput.png", dpi=150)
    plt.close()
    print(f"  📊 {output_dir / 'goodput.png'}")

    # ---- 图4: 抖动 ----
    jitter = [float(r.get("rtt_jitter_ms", 0)) for r in rows]

    fig, ax = plt.subplots(figsize=(max(12, len(scenarios) * 1.5), 6))
    ax.bar(x, jitter, 0.6, color="#C44E52")
    ax.set_ylabel("Jitter (ms)")
    ax.set_title("KCP RTT Jitter by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, rotation=45, ha="right", fontsize=8)
    ax.grid(axis="y", alpha=0.3)
    plt.tight_layout()
    plt.savefig(output_dir / "jitter.png", dpi=150)
    plt.close()
    print(f"  📊 {output_dir / 'jitter.png'}")


# ============================================================================
# CLI
# ============================================================================

def main():
    parser = argparse.ArgumentParser(
        description="KCP Full-Stack Test Runner (Docker + tc/netem)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # 构建并运行所有核心场景
  python3 docker/run_tests.py

  # 只运行指定场景
  python3 docker/run_tests.py --scenarios baseline,lossy_5,lossy_20

  # 丢包率扫描 (0%→30%)
  python3 docker/run_tests.py --sweep-loss 0,1,5,10,15,20,25,30

  # 延迟扫描
  python3 docker/run_tests.py --sweep-delay 5,10,20,50,100,200,500

  # 窗口大小扫描
  python3 docker/run_tests.py --sweep-window 8,16,32,64,128,256

  # Normal vs Fast 模式对比
  python3 docker/run_tests.py --compare-modes

  # 只构建不运行
  python3 docker/run_tests.py --build-only

  # 从 CSV 生成图表
  python3 docker/run_tests.py --plot results/results.csv

  # 列出所有可用场景
  python3 docker/run_tests.py --list
        """,
    )

    parser.add_argument("--build-only", action="store_true",
                        help="Only build Docker image")
    parser.add_argument("--no-build", action="store_true",
                        help="Skip Docker build")
    parser.add_argument("--scenarios", type=str,
                        help="Comma-separated scenario names")
    parser.add_argument("--all", action="store_true",
                        help="Run all available scenarios")
    parser.add_argument("--sweep-loss", type=str,
                        help="Sweep loss rates, e.g. 0,1,5,10,20,30")
    parser.add_argument("--sweep-delay", type=str,
                        help="Sweep delays (ms), e.g. 5,20,50,100,200")
    parser.add_argument("--sweep-jitter", type=str,
                        help="Sweep jitter (ms)")
    parser.add_argument("--sweep-window", type=str,
                        help="Sweep window sizes, e.g. 8,16,32,64,128,256")
    parser.add_argument("--sweep-rate", type=str,
                        help="Sweep bandwidth (kbit), e.g. 128,256,512,1024,5000")
    parser.add_argument("--compare-modes", action="store_true",
                        help="Compare Normal vs Fast modes")
    parser.add_argument("--output", type=str, default="results/results.csv",
                        help="Output CSV file")
    parser.add_argument("--plot", type=str,
                        help="Generate plots from CSV file")
    parser.add_argument("--list", action="store_true",
                        help="List available scenarios")

    args = parser.parse_args()

    # ---- 列出场景 ----
    if args.list:
        print(f"\n  Available scenarios ({len(SCENARIOS)}):\n")
        for name, s in SCENARIOS.items():
            marker = " *" if name in DEFAULT_SCENARIOS else "  "
            print(f"  {marker} {name:<18} {s.description}")
        print(f"\n  * = included in default run\n")
        return

    # ---- 仅绘图 ----
    if args.plot:
        csv_path = Path(args.plot)
        if not csv_path.exists():
            print(f"  ✗ File not found: {csv_path}")
            sys.exit(1)
        generate_plots(csv_path, csv_path.parent / "plots")
        return

    # ---- 构建 ----
    if not args.no_build:
        if not docker_build():
            sys.exit(1)

    if args.build_only:
        return

    csv_file = Path(args.output)

    # ---- 运行测试 ----
    ran_something = False

    if args.scenarios:
        names = [s.strip() for s in args.scenarios.split(",")]
        run_scenarios(names, csv_file)
        ran_something = True

    if args.all:
        run_scenarios(list(SCENARIOS.keys()), csv_file)
        ran_something = True

    if args.sweep_loss:
        values = [v.strip() for v in args.sweep_loss.split(",")]
        run_sweep("loss", values, "baseline", csv_file)
        ran_something = True

    if args.sweep_delay:
        values = [v.strip() for v in args.sweep_delay.split(",")]
        run_sweep("delay", values, "baseline", csv_file)
        ran_something = True

    if args.sweep_jitter:
        values = [v.strip() for v in args.sweep_jitter.split(",")]
        run_sweep("jitter", values, "baseline", csv_file)
        ran_something = True

    if args.sweep_window:
        values = [v.strip() for v in args.sweep_window.split(",")]
        run_sweep("window", values, "baseline", csv_file)
        ran_something = True

    if args.sweep_rate:
        values = [v.strip() for v in args.sweep_rate.split(",")]
        run_sweep("rate", values, "baseline", csv_file)
        ran_something = True

    if args.compare_modes:
        compare_scenarios = [s for s in DEFAULT_SCENARIOS if s in SCENARIOS]
        run_mode_comparison(compare_scenarios, csv_file)
        ran_something = True

    if not ran_something:
        # 默认: 运行核心场景
        run_scenarios(DEFAULT_SCENARIOS, csv_file)

    # 尝试绘图
    if csv_file.exists():
        generate_plots(csv_file, csv_file.parent / "plots")


if __name__ == "__main__":
    main()
