cmake_minimum_required(VERSION 3.14)
project(mini_jsc CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

# 引擎核心库：src 下所有 .cpp
file(GLOB_RECURSE MJSC_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(mjsc STATIC ${MJSC_SOURCES})
target_include_directories(mjsc PUBLIC src)

file(GLOB MJSC_TESTS CONFIGURE_DEPENDS tests/*.cpp)
add_executable(mjsc_tests ${MJSC_TESTS})
target_link_libraries(mjsc_tests PRIVATE mjsc)
target_include_directories(mjsc_tests PRIVATE src tests)

if(EXISTS ${CMAKE_SOURCE_DIR}/shell/main.cpp)
  add_executable(mjsc_shell shell/main.cpp)
  target_link_libraries(mjsc_shell PRIVATE mjsc)
endif()

# JIT 代码之间的调用在 C++ 栈上递归（见 Interpreter::callFromJIT），需要比默认更大的线程栈
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_link_options(mjsc_tests PRIVATE -Wl,--stack,268435456)
  if(TARGET mjsc_shell)
    target_link_options(mjsc_shell PRIVATE -Wl,--stack,268435456)
  endif()
endif()
