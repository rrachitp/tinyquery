cmake_minimum_required(VERSION 3.21)
project(tinyquery VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TINYQUERY_BUILD_APP "Build the Qt desktop app" ON)
option(TINYQUERY_BUILD_TESTS "Build unit tests" ON)

if(MSVC)
  # MSVC can't be run in the development sandbox, so Windows builds report warnings without failing (see README).
  set(TQ_WARNINGS /W4 /permissive- /utf-8 /wd4100)
  set(KIT_WARNINGS /W4 /permissive- /utf-8)
  set(KIT_UI_WARNINGS ${KIT_WARNINGS})
else()
  set(TQ_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
  set(KIT_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror)
  set(KIT_UI_WARNINGS ${KIT_WARNINGS})
endif()

add_library(tinyquery_core STATIC
  src/core/value.cpp src/core/record.cpp src/core/storage.cpp src/core/btree.cpp src/core/parser.cpp
  src/core/catalog.cpp src/core/exec.cpp src/core/planner.cpp src/core/database.cpp src/core/slt.cpp src/core/bench.cpp)
target_include_directories(tinyquery_core PUBLIC src)
target_compile_options(tinyquery_core PRIVATE ${TQ_WARNINGS})
target_compile_definitions(tinyquery_core PUBLIC TINYQUERY_VERSION="${PROJECT_VERSION}")

add_executable(tinyquery-cli src/cli/main.cpp)
target_link_libraries(tinyquery-cli PRIVATE tinyquery_core)
target_compile_options(tinyquery-cli PRIVATE ${TQ_WARNINGS})

if(TINYQUERY_BUILD_APP)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Svg)
  add_subdirectory(src/kit)
  add_subdirectory(src/app)
else()
  add_subdirectory(src/kit)  # theme library only (used by tests)
endif()

if(TINYQUERY_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
