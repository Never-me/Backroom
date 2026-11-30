cmake_minimum_required(VERSION 3.20)
project(Backroom LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)

# 第三方头文件与库
add_executable(Backroom
    src/main.cpp
    src/glad.c
)

target_include_directories(Backroom PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/glm
)

target_link_directories(Backroom PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/libs
)

target_link_libraries(Backroom PRIVATE
    glfw3
    opengl32
)

# F5 调试时工作目录设为项目根目录，否则找不到 shaders/ 下的着色器
set_target_properties(Backroom PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

# 让着色器文件显示在 VS 解决方案资源管理器里
target_sources(Backroom PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/basic.vert
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/basic.frag
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.vert
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.frag
)
