# Tests
add_executable(test_segment test_segment.cpp)
target_link_libraries(test_segment PRIVATE kcplibrary_static GTest::gtest_main)
add_test(NAME test_segment COMMAND test_segment)

add_executable(test_kcp_core test_kcp_core.cpp)
target_link_libraries(test_kcp_core PRIVATE kcplibrary_static GTest::gtest_main)
add_test(NAME test_kcp_core COMMAND test_kcp_core)

add_executable(test_session test_session.cpp)
target_link_libraries(test_session PRIVATE kcplibrary_static GTest::gtest_main)
add_test(NAME test_session COMMAND test_session)
