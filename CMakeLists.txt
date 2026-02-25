cmake_minimum_required(VERSION 3.29)
project(KCPLibrary VERSION 0.0.1 LANGUAGES CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# add_compile_definitions(KCPLIBRARY_DEBUG)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

include_directories(include)

if(NOT MSVC)
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fsanitize=address -fno-omit-frame-pointer -Wreturn-type")
    set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG} -fsanitize=address")
endif()

if(MSVC)
    add_compile_options(/W4 /permissive-)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -pthread)
endif()

# Add google testing framework
include(FetchContent)

FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://gitee.com/mirrors/googletest.git
    GIT_TAG        v1.14.0
    GIT_SHALLOW    TRUE
)

# Windows特定设置
if(WIN32)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
endif()

FetchContent_MakeAvailable(googletest)

# 添加 koroutine 子模块 (只编译 src，不编译其 tests/demos)
add_subdirectory(3rd/koroutine/src)

# koroutine 的 src/CMakeLists.txt 使用 CMAKE_SOURCE_DIR 作为 include 路径，
# 当作为子目录编译时 CMAKE_SOURCE_DIR 指向 kkcp 根目录，需要手动修正。
set(KOROUTINE_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/3rd/koroutine/include)
target_include_directories(koroutinelib_static PUBLIC ${KOROUTINE_INCLUDE_DIR})
target_include_directories(koroutinelib_shared PUBLIC ${KOROUTINE_INCLUDE_DIR})

include_directories(${KOROUTINE_INCLUDE_DIR})

add_subdirectory(src)
add_subdirectory(tests)
add_subdirectory(demos)
add_subdirectory(bench)

# 安装目标
install(DIRECTORY include/ DESTINATION include)
install(TARGETS kcplibrary_static kcplibrary_shared
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)
