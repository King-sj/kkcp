#!/bin/bash
# ============================================================================
# KCP 容器入口脚本
#
# 支持的角色:
#   server  — 启动 bench server
#   client  — 启动 bench client (需指定 KCP_SERVER)
#   netem   — 配置 tc/netem 后再启动角色
#   shell   — 进入交互式 shell
# ============================================================================

set -euo pipefail

ROLE="${1:-server}"
shift || true

# ============================================================================
# tc/netem 网络条件配置
# ============================================================================
apply_netem() {
    local iface="${NETEM_IFACE:-eth0}"

    # 检查是否有 netem 参数
    if [[ -z "${NETEM_DELAY:-}" && -z "${NETEM_LOSS:-}" && -z "${NETEM_RATE:-}" && -z "${NETEM_DUPLICATE:-}" && -z "${NETEM_CORRUPT:-}" && -z "${NETEM_REORDER:-}" ]]; then
        echo "[netem] No network conditions configured, skipping"
        return
    fi

    echo "[netem] Configuring on interface: $iface"

    # 构造 tc netem 命令
    local netem_args=""

    # 延迟: NETEM_DELAY="50ms" NETEM_JITTER="10ms" NETEM_DELAY_CORR="25%"
    if [[ -n "${NETEM_DELAY:-}" ]]; then
        netem_args+=" delay ${NETEM_DELAY}"
        if [[ -n "${NETEM_JITTER:-}" ]]; then
            netem_args+=" ${NETEM_JITTER}"
            if [[ -n "${NETEM_DELAY_CORR:-}" ]]; then
                netem_args+=" ${NETEM_DELAY_CORR}"
            fi
        fi
        # 延迟分布: NETEM_DELAY_DIST="normal" (normal, pareto, paretonormal)
        if [[ -n "${NETEM_DELAY_DIST:-}" ]]; then
            netem_args+=" distribution ${NETEM_DELAY_DIST}"
        fi
    fi

    # 丢包: NETEM_LOSS="5%" NETEM_LOSS_CORR="25%"
    if [[ -n "${NETEM_LOSS:-}" ]]; then
        netem_args+=" loss ${NETEM_LOSS}"
        if [[ -n "${NETEM_LOSS_CORR:-}" ]]; then
            netem_args+=" ${NETEM_LOSS_CORR}"
        fi
    fi

    # 突发丢包: NETEM_LOSS_GE="5%" (Gilbert-Elliott model) 
    # 用法: NETEM_LOSS_STATE="p13=5% p31=90% p32=1% p23=1%" 或简单 NETEM_LOSS_GE
    if [[ -n "${NETEM_LOSS_GE:-}" ]]; then
        netem_args+=" loss gemodel ${NETEM_LOSS_GE}"
    fi

    # 包重复: NETEM_DUPLICATE="1%"
    if [[ -n "${NETEM_DUPLICATE:-}" ]]; then
        netem_args+=" duplicate ${NETEM_DUPLICATE}"
    fi

    # 包损坏: NETEM_CORRUPT="0.1%"
    if [[ -n "${NETEM_CORRUPT:-}" ]]; then
        netem_args+=" corrupt ${NETEM_CORRUPT}"
    fi

    # 包乱序: NETEM_REORDER="5%" NETEM_REORDER_CORR="50%"
    if [[ -n "${NETEM_REORDER:-}" ]]; then
        netem_args+=" reorder ${NETEM_REORDER}"
        if [[ -n "${NETEM_REORDER_CORR:-}" ]]; then
            netem_args+=" ${NETEM_REORDER_CORR}"
        fi
    fi

    echo "[netem] tc qdisc add dev $iface root netem$netem_args"
    tc qdisc add dev "$iface" root netem $netem_args || \
        tc qdisc change dev "$iface" root netem $netem_args

    # 带宽限制 (tbf): NETEM_RATE="1mbit" NETEM_BURST="32kbit" NETEM_LATENCY="400ms"
    if [[ -n "${NETEM_RATE:-}" ]]; then
        local burst="${NETEM_BURST:-32kbit}"
        local latency="${NETEM_LATENCY:-400ms}"
        echo "[netem] Adding rate limit: ${NETEM_RATE} burst=${burst} latency=${latency}"
        # 在 netem qdisc 之后加 tbf 限速
        tc qdisc add dev "$iface" parent 1:1 handle 10: tbf \
            rate "${NETEM_RATE}" burst "${burst}" latency "${latency}" 2>/dev/null || \
        echo "[netem] Note: tbf after netem may not be supported, rate limiting via netem rate instead"
    fi

    echo "[netem] Final qdisc:"
    tc qdisc show dev "$iface"
    echo ""
}

# ============================================================================
# 启动
# ============================================================================

case "$ROLE" in
    server)
        apply_netem
        echo "[entrypoint] Starting bench server..."
        exec kcp_bench_server "$@"
        ;;
    client)
        apply_netem
        echo "[entrypoint] Starting bench client..."
        exec kcp_bench_client "$@"
        ;;
    echo-server)
        apply_netem
        echo "[entrypoint] Starting echo server..."
        exec kcp_echo_server "$@"
        ;;
    echo-client)
        apply_netem
        echo "[entrypoint] Starting echo client..."
        exec kcp_echo_client "$@"
        ;;
    shell)
        apply_netem
        exec /bin/bash
        ;;
    *)
        echo "Unknown role: $ROLE"
        echo "Usage: entrypoint.sh {server|client|echo-server|echo-client|shell}"
        exit 1
        ;;
esac
