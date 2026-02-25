# ============================================================================
# KCP Full-Stack Test — 多阶段构建
#
# 构建完整的 KCP 协议栈 (Engine → Session → KcpCore → AsyncUDPSocket)
# 然后在带 tc/netem 工具的容器中运行，模拟各种网络环境
# ============================================================================

# ---- Stage 1: 编译 ----
FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    g++-14 \
    git \
    liburing-dev \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# 使用 g++-14 以支持 C++23
ENV CC=gcc-14
ENV CXX=g++-14

WORKDIR /build

# 先拷贝 CMake 和依赖 (利用缓存)
COPY CMakeLists.txt .
COPY 3rd/ 3rd/

# 再拷贝源码
COPY include/ include/
COPY src/ src/
COPY tests/ tests/
COPY demos/ demos/
COPY bench/ bench/

# 编译 Release 版本
RUN cmake -B build \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_STANDARD=23 \
    && cmake --build build -j$(nproc)

# 运行单元测试 (确保构建正确)
RUN cd build && ctest --output-on-failure

# ---- Stage 2: 运行时 ----
FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    iproute2 \
    iptables \
    iputils-ping \
    liburing2 \
    net-tools \
    tcpdump \
    curl \
    jq \
    python3 \
    python3-pip \
    && rm -rf /var/lib/apt/lists/*

# 从构建阶段拷贝二进制
COPY --from=builder /build/build/bin/kcp_bench_server /usr/local/bin/
COPY --from=builder /build/build/bin/kcp_bench_client /usr/local/bin/
COPY --from=builder /build/build/bin/kcp_echo_server  /usr/local/bin/
COPY --from=builder /build/build/bin/kcp_echo_client  /usr/local/bin/

# 拷贝测试脚本
COPY docker/entrypoint.sh /usr/local/bin/entrypoint.sh
RUN chmod +x /usr/local/bin/entrypoint.sh

WORKDIR /workspace

ENTRYPOINT ["entrypoint.sh"]
CMD ["server"]
