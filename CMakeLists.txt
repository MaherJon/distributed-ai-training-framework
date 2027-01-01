cmake_minimum_required(VERSION 3.16)
project(mahe VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(MAHE_NO_ASM "禁用汇编内核，使用标量回退" OFF)

set(MAHE_SOURCES
  core/src/transport.cpp
  core/src/discovery.cpp
  core/src/scheduler.cpp
  core/src/kernel.cpp
  core/src/node.cpp
  src/util.cpp
  src/json.cpp
  src/rng.cpp
  src/model.cpp
  src/data.cpp
  src/wire.cpp
  src/npz.cpp
  src/logger.cpp
  src/master.cpp
  src/worker.cpp
  src/lan_scan.cpp
  src/deployer.cpp
  src/auto_deploy.cpp
  src/http.cpp
  src/community.cpp
  src/agent.cpp
  src/cli.cpp
)

set(MAHE_ASM_SOURCES "")
set(MAHE_ASM_DEFINES "")
if(NOT MAHE_NO_ASM AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    enable_language(ASM)
    list(APPEND MAHE_ASM_SOURCES core/asm/reduce_avx2.S)
    list(APPEND MAHE_ASM_DEFINES MAHE_HAS_AVX2_ASM)
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64")
    enable_language(ASM)
    list(APPEND MAHE_ASM_SOURCES core/asm/reduce_neon.S)
  endif()
endif()

find_package(Threads REQUIRED)

add_library(mahe_lib STATIC ${MAHE_SOURCES} ${MAHE_ASM_SOURCES})
target_include_directories(mahe_lib PUBLIC core/include src)
target_compile_definitions(mahe_lib PUBLIC ${MAHE_ASM_DEFINES})
target_link_libraries(mahe_lib PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(mahe_lib PUBLIC ws2_32 iphlpapi)
endif()
if(MSVC)
  target_compile_options(mahe_lib PUBLIC /O1 /utf-8 /EHsc /W3)
  target_compile_definitions(mahe_lib PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(mahe_lib PUBLIC -Os -Wall -Wextra -Wno-unused-parameter
                         -ffunction-sections -fdata-sections)
endif()

add_executable(mahe src/main.cpp)
target_link_libraries(mahe PRIVATE mahe_lib)
if(MINGW)
  target_link_options(mahe PRIVATE -static $<$<CONFIG:Release>:-s>
                      -Wl,--gc-sections)
elseif(APPLE)
  # 现代 ld 已废弃 -s，改用 dead_strip 去掉未引用代码
  target_link_options(mahe PRIVATE $<$<CONFIG:Release>:-Wl,-dead_strip>)
elseif(UNIX AND NOT MSVC)
  target_link_options(mahe PRIVATE -static-libstdc++ -static-libgcc
                      $<$<CONFIG:Release>:-s> -Wl,--gc-sections)
endif()

enable_testing()

add_executable(mahe_core_tests core/tests/test_core.cpp)
target_link_libraries(mahe_core_tests PRIVATE mahe_lib)
add_test(NAME core COMMAND mahe_core_tests)

add_executable(mahe_tests tests/test_app.cpp)
target_link_libraries(mahe_tests PRIVATE mahe_lib)
add_test(NAME app COMMAND mahe_tests)
