# bench binaries — 全协议栈压测 (Engine/Session/KcpCore/AsyncUDPSocket)

add_executable(kcp_bench_server bench_server.cpp)
target_link_libraries(kcp_bench_server PRIVATE kcplibrary_static)

add_executable(kcp_bench_client bench_client.cpp)
target_link_libraries(kcp_bench_client PRIVATE kcplibrary_static)
