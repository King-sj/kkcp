# kcplibrary source
file(GLOB_RECURSE KCP_SOURCE_FILES "*.cpp")

# 静态库
add_library(kcplibrary_static STATIC ${KCP_SOURCE_FILES})
target_include_directories(kcplibrary_static PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/3rd/koroutine/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(kcplibrary_static PUBLIC koroutinelib_static)

set_target_properties(kcplibrary_static PROPERTIES
    OUTPUT_NAME "kcplibrary"
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
)

# 动态库
add_library(kcplibrary_shared SHARED ${KCP_SOURCE_FILES})
target_include_directories(kcplibrary_shared PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/3rd/koroutine/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(kcplibrary_shared PUBLIC koroutinelib_shared)

set_target_properties(kcplibrary_shared PROPERTIES
    OUTPUT_NAME "kcplibrary"
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
)
