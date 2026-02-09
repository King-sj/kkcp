# Demos
add_executable(kcp_echo_server echo_server.cpp)
target_link_libraries(kcp_echo_server PRIVATE kcplibrary_static)

add_executable(kcp_echo_client echo_client.cpp)
target_link_libraries(kcp_echo_client PRIVATE kcplibrary_static)
