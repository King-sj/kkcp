#!/usr/bin/env python3
"""
KCP ns-3 仿真自动化脚本

功能:
  1. 自动安装/检测 ns-3
  2. 将 KCP 源码部署到 ns-3 scratch 目录
  3. 批量运行多种网络场景
  4. 收集指标并生成对比图表

使用:
  python3 run_simulations.py --ns3-path /path/to/ns-3-dev
  python3 run_simulations.py --ns3-path /path/to/ns-3-dev --scenarios lossy,delayed,jitter
  python3 run_simulations.py --ns3-path /path/to/ns-3-dev --sweep-loss 0,1,5,10,20
  python3 run_simulations.py --ns3-path /path/to/ns-3-dev --compare-modes
"""

import argparse
import csv
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional

# ============================================================================
# 配置
# ============================================================================

KKCP_ROOT = Path(__file__).parent.parent.resolve()
SIMULATION_DIR = Path(__file__).parent.resolve()

# KCP 源文件列表 (需要复制到 ns-3)
KCP_SOURCES = [
    "include/kcp/types.h",
    "include/kcp/segment.h",
    "include/kcp/kcp_core.h",
    "src/types.cpp",
    "src/segment.cpp",
    "src/kcp_core.cpp",
]

NS3_SCRATCH_FILES = [
    "simulation/ns3-kcp-app.h",
    "simulation/ns3-kcp-app.cc",
    "simulation/kcp-simulation.cc",
]

# 预设场景
ALL_SCENARIOS = [
    "baseline",
    "lossy",
    "lossy_heavy",
    "delayed",
    "jitter",
    "congested",
    "lossy_asym",
    "mobile",
    "satellite",
]

# ============================================================================
# 部署
# ============================================================================

def deploy_to_ns3(ns3_path: Path) -> Path:
    """将 KCP 源码和仿真文件部署到 ns-3 的 scratch 目录"""
    scratch_dir = ns3_path / "scratch" / "kkcp-sim"
    scratch_dir.mkdir(parents=True, exist_ok=True)

    # 复制 KCP 核心源码
    kcp_include_dir = scratch_dir / "kcp"
    kcp_include_dir.mkdir(parents=True, exist_ok=True)

    for src_file in KCP_SOURCES:
        src = KKCP_ROOT / src_file
        if "include/" in src_file:
            dst = scratch_dir / src_file.replace("include/", "")
        else:
            dst = scratch_dir / Path(src_file).name
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        print(f"  Copied {src_file} -> {dst.relative_to(scratch_dir)}")

    # 复制仿真文件
    for sim_file in NS3_SCRATCH_FILES:
        src = KKCP_ROOT / sim_file
        dst = scratch_dir / Path(sim_file).name
        shutil.copy2(src, dst)
        print(f"  Copied {sim_file} -> {dst.relative_to(scratch_dir)}")

    print(f"\n  Deployed to: {scratch_dir}")
    return scratch_dir


def build_ns3(ns3_path: Path):
    """构建 ns-3"""
    print("\n=== Building ns-3 ===")
    result = subprocess.run(
        ["./ns3", "build"],
        cwd=ns3_path,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        print("Build stdout:", result.stdout[-2000:] if len(result.stdout) > 2000 else result.stdout)
        print("Build stderr:", result.stderr[-2000:] if len(result.stderr) > 2000 else result.stderr)
        sys.exit(1)
    print("  Build successful!")


# ============================================================================
# 运行仿真
# ============================================================================

def run_scenario(ns3_path: Path, scenario: str, extra_args: Dict[str, str] = None,
                 output_csv: str = "results.csv") -> bool:
    """运行单个仿真场景"""
    args = ["./ns3", "run", "kkcp-sim", "--"]
    args += [f"--scenario={scenario}"]
    args += [f"--output={output_csv}"]

    if extra_args:
        for k, v in extra_args.items():
            args += [f"--{k}={v}"]

    print(f"\n  Running: {scenario}" +
          (f" ({extra_args})" if extra_args else ""))

    result = subprocess.run(
        args,
        cwd=ns3_path,
        capture_output=True,
        text=True,
        timeout=300,
    )

    # 打印仿真输出
    if result.stdout:
        for line in result.stdout.strip().split("\n"):
            if "╔" in line or "╚" in line or "║" in line or "──" in line or ":" in line:
                print(f"    {line}")

    if result.returncode != 0:
        print(f"  ERROR: {result.stderr[-500:]}")
        return False

    return True


def run_all_scenarios(ns3_path: Path, scenarios: List[str], output_csv: str):
    """运行所有预设场景"""
    print("\n" + "=" * 60)
    print("  Running all scenarios")
    print("=" * 60)

    success = 0
    for s in scenarios:
        if run_scenario(ns3_path, s, output_csv=output_csv):
            success += 1

    print(f"\n  Completed {success}/{len(scenarios)} scenarios")
    print(f"  Results saved to: {output_csv}")


def run_loss_sweep(ns3_path: Path, loss_rates: List[float], output_csv: str,
                   kcp_mode: str = "fast"):
    """丢包率扫描: 固定其他参数，遍历不同丢包率"""
    print("\n" + "=" * 60)
    print(f"  Loss Rate Sweep (mode={kcp_mode})")
    print("=" * 60)

    for loss in loss_rates:
        run_scenario(
            ns3_path, "custom",
            extra_args={
                "loss": str(loss),
                "delay": "30",
                "bandwidth": "10Mbps",
                "kcp_mode": kcp_mode,
                "msg_count": "500",
            },
            output_csv=output_csv,
        )


def run_delay_sweep(ns3_path: Path, delays: List[str], output_csv: str,
                    kcp_mode: str = "fast"):
    """延迟扫描"""
    print("\n" + "=" * 60)
    print(f"  Delay Sweep (mode={kcp_mode})")
    print("=" * 60)

    for delay in delays:
        run_scenario(
            ns3_path, "custom",
            extra_args={
                "loss": "1",
                "delay": delay,
                "bandwidth": "10Mbps",
                "kcp_mode": kcp_mode,
                "msg_count": "500",
            },
            output_csv=output_csv,
        )


def run_mode_comparison(ns3_path: Path, output_csv: str):
    """对比 Normal 和 Fast 模式在各场景下的表现"""
    print("\n" + "=" * 60)
    print("  KCP Mode Comparison (Normal vs Fast)")
    print("=" * 60)

    scenarios = ["baseline", "lossy", "delayed", "jitter", "congested", "mobile"]
    for s in scenarios:
        for mode in ["normal", "fast"]:
            run_scenario(
                ns3_path, s,
                extra_args={"kcp_mode": mode},
                output_csv=output_csv,
            )


def run_window_sweep(ns3_path: Path, windows: List[int], output_csv: str):
    """窗口大小扫描"""
    print("\n" + "=" * 60)
    print("  Window Size Sweep")
    print("=" * 60)

    for wnd in windows:
        run_scenario(
            ns3_path, "lossy",
            extra_args={
                "snd_wnd": str(wnd),
                "rcv_wnd": str(wnd),
                "kcp_mode": "fast",
                "msg_count": "500",
            },
            output_csv=output_csv,
        )


# ============================================================================
# 结果分析
# ============================================================================

def print_csv_summary(csv_file: str):
    """打印 CSV 结果摘要表格"""
    if not os.path.exists(csv_file):
        print(f"  No results file: {csv_file}")
        return

    with open(csv_file) as f:
        reader = csv.DictReader(f)
        rows = list(reader)

    if not rows:
        print("  No results found")
        return

    print(f"\n{'=' * 100}")
    print(f"  Summary: {csv_file} ({len(rows)} runs)")
    print(f"{'=' * 100}")
    header = (
        f"{'Scenario':<14} {'Mode':<8} {'Loss%':<7} {'Delay':<8} "
        f"{'Sent':>6} {'Recv':>6} {'Deliv%':>7} "
        f"{'AvgLat':>8} {'MaxLat':>8} {'Jitter':>8} "
        f"{'Goodput':>10}"
    )
    print(header)
    print("-" * 100)

    for r in rows:
        print(
            f"{r.get('scenario','?'):<14} "
            f"{r.get('kcp_mode','?'):<8} "
            f"{r.get('loss_rate','?'):<7} "
            f"{r.get('delay','?'):<8} "
            f"{r.get('msgs_sent','?'):>6} "
            f"{r.get('msgs_received','?'):>6} "
            f"{r.get('delivery_rate','?'):>6}% "
            f"{r.get('lat_avg_ms','?'):>7}ms "
            f"{r.get('lat_max_ms','?'):>7}ms "
            f"{r.get('avg_jitter_ms','?'):>7}ms "
            f"{r.get('goodput_kbps','?'):>9}kb"
        )

    print()


def generate_plots(csv_file: str, output_dir: str = "plots"):
    """生成可视化图表 (需要 matplotlib)"""
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        import numpy as np
    except ImportError:
        print("  matplotlib not installed, skipping plots")
        print("  Install with: pip3 install matplotlib")
        return

    os.makedirs(output_dir, exist_ok=True)

    with open(csv_file) as f:
        reader = csv.DictReader(f)
        rows = list(reader)

    if not rows:
        return

    # 按场景分组
    scenarios = []
    avg_latencies = []
    goodputs = []
    max_latencies = []
    jitters = []

    for r in rows:
        label = f"{r['scenario']}\n({r['kcp_mode']})"
        scenarios.append(label)
        avg_latencies.append(float(r.get("lat_avg_ms", 0)))
        goodputs.append(float(r.get("goodput_kbps", 0)))
        max_latencies.append(float(r.get("lat_max_ms", 0)))
        jitters.append(float(r.get("avg_jitter_ms", 0)))

    x = np.arange(len(scenarios))

    # 图1: 延迟对比
    fig, ax = plt.subplots(figsize=(max(10, len(scenarios) * 1.2), 6))
    bars1 = ax.bar(x - 0.2, avg_latencies, 0.4, label="Avg Latency", color="#4C72B0")
    bars2 = ax.bar(x + 0.2, max_latencies, 0.4, label="Max Latency", color="#DD8452", alpha=0.7)
    ax.set_ylabel("Latency (ms)")
    ax.set_title("KCP End-to-End Latency by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, fontsize=8)
    ax.legend()
    ax.grid(axis='y', alpha=0.3)
    plt.tight_layout()
    plt.savefig(f"{output_dir}/latency_comparison.png", dpi=150)
    plt.close()
    print(f"  Plot saved: {output_dir}/latency_comparison.png")

    # 图2: 吞吐量
    fig, ax = plt.subplots(figsize=(max(10, len(scenarios) * 1.2), 6))
    ax.bar(x, goodputs, 0.6, color="#55A868")
    ax.set_ylabel("Goodput (kbps)")
    ax.set_title("KCP Application Goodput by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, fontsize=8)
    ax.grid(axis='y', alpha=0.3)
    plt.tight_layout()
    plt.savefig(f"{output_dir}/goodput_comparison.png", dpi=150)
    plt.close()
    print(f"  Plot saved: {output_dir}/goodput_comparison.png")

    # 图3: 抖动
    fig, ax = plt.subplots(figsize=(max(10, len(scenarios) * 1.2), 6))
    ax.bar(x, jitters, 0.6, color="#C44E52")
    ax.set_ylabel("Avg Jitter (ms)")
    ax.set_title("KCP Jitter by Scenario")
    ax.set_xticks(x)
    ax.set_xticklabels(scenarios, fontsize=8)
    ax.grid(axis='y', alpha=0.3)
    plt.tight_layout()
    plt.savefig(f"{output_dir}/jitter_comparison.png", dpi=150)
    plt.close()
    print(f"  Plot saved: {output_dir}/jitter_comparison.png")


# ============================================================================
# CLI
# ============================================================================

def main():
    parser = argparse.ArgumentParser(
        description="KCP ns-3 Simulation Runner",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # 运行所有预设场景
  python3 run_simulations.py --ns3-path ~/ns-3-dev --all

  # 运行指定场景
  python3 run_simulations.py --ns3-path ~/ns-3-dev --scenarios lossy,delayed,jitter

  # 丢包率扫描
  python3 run_simulations.py --ns3-path ~/ns-3-dev --sweep-loss 0,1,5,10,20,30

  # 延迟扫描
  python3 run_simulations.py --ns3-path ~/ns-3-dev --sweep-delay 5,20,50,100,200,500

  # Normal vs Fast 对比
  python3 run_simulations.py --ns3-path ~/ns-3-dev --compare-modes

  # 窗口大小扫描
  python3 run_simulations.py --ns3-path ~/ns-3-dev --sweep-window 8,16,32,64,128,256

  # 仅部署 (不运行)
  python3 run_simulations.py --ns3-path ~/ns-3-dev --deploy-only

  # 生成图表
  python3 run_simulations.py --plot results.csv
        """,
    )

    parser.add_argument("--ns3-path", type=str, help="Path to ns-3 installation")
    parser.add_argument("--deploy-only", action="store_true", help="Only deploy files, don't run")
    parser.add_argument("--no-build", action="store_true", help="Skip ns-3 build step")
    parser.add_argument("--all", action="store_true", help="Run all preset scenarios")
    parser.add_argument("--scenarios", type=str, help="Comma-separated scenario names")
    parser.add_argument("--sweep-loss", type=str, help="Comma-separated loss rates to sweep")
    parser.add_argument("--sweep-delay", type=str, help="Comma-separated delays to sweep (ms)")
    parser.add_argument("--sweep-window", type=str, help="Comma-separated window sizes to sweep")
    parser.add_argument("--compare-modes", action="store_true", help="Compare Normal vs Fast modes")
    parser.add_argument("--output", type=str, default="results.csv", help="Output CSV file")
    parser.add_argument("--plot", type=str, help="Generate plots from CSV file")
    parser.add_argument("--summary", type=str, help="Print summary of CSV file")

    args = parser.parse_args()

    # 仅生成图表
    if args.plot:
        generate_plots(args.plot)
        return

    # 仅打印摘要
    if args.summary:
        print_csv_summary(args.summary)
        return

    if not args.ns3_path:
        parser.error("--ns3-path is required")

    ns3_path = Path(args.ns3_path).resolve()
    if not (ns3_path / "ns3").exists():
        print(f"Error: ns-3 not found at {ns3_path}")
        print("  Expected to find 'ns3' script in the directory.")
        print("  Install ns-3: https://www.nsnam.org/releases/")
        sys.exit(1)

    # 部署
    print("\n=== Deploying KCP to ns-3 ===")
    deploy_to_ns3(ns3_path)

    if args.deploy_only:
        print("\n  Deploy complete. You can now build and run manually.")
        return

    # 构建
    if not args.no_build:
        build_ns3(ns3_path)

    # 运行仿真
    output_csv = str(Path(args.output).resolve())

    if args.all:
        run_all_scenarios(ns3_path, ALL_SCENARIOS, output_csv)

    if args.scenarios:
        scenarios = [s.strip() for s in args.scenarios.split(",")]
        run_all_scenarios(ns3_path, scenarios, output_csv)

    if args.sweep_loss:
        rates = [float(x) for x in args.sweep_loss.split(",")]
        run_loss_sweep(ns3_path, rates, output_csv)

    if args.sweep_delay:
        delays = [x.strip() for x in args.sweep_delay.split(",")]
        run_delay_sweep(ns3_path, delays, output_csv)

    if args.sweep_window:
        windows = [int(x) for x in args.sweep_window.split(",")]
        run_window_sweep(ns3_path, windows, output_csv)

    if args.compare_modes:
        run_mode_comparison(ns3_path, output_csv)

    # 打印汇总
    print_csv_summary(output_csv)

    # 尝试生成图表
    generate_plots(output_csv, str(Path(output_csv).parent / "plots"))


if __name__ == "__main__":
    main()
