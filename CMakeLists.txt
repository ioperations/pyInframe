cmake_minimum_required(VERSION 3.22)
project(pyinframe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Python COMPONENTS Interpreter Development.Module REQUIRED)

find_package(pybind11 CONFIG QUIET)
if(NOT pybind11_FOUND)
  FetchContent_Declare(
    pybind11
    GIT_REPOSITORY https://github.com/pybind/pybind11.git
    GIT_TAG v3.1.0
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(pybind11)
endif()

set(ABSL_PROPAGATE_CXX_STD ON CACHE BOOL "" FORCE)
set(ABSL_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ABSL_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

set(RE2_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(RE2_TEST OFF CACHE BOOL "" FORCE)
set(RE2_BENCHMARK OFF CACHE BOOL "" FORCE)
set(RE2_INSTALL OFF CACHE BOOL "" FORCE)
set(RE2_USE_ICU OFF CACHE BOOL "" FORCE)

set(PUGIXML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PUGIXML_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
  abseil
  GIT_REPOSITORY https://github.com/abseil/abseil-cpp.git
  GIT_TAG 20250814.2
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(abseil)

FetchContent_Declare(
  re2
  GIT_REPOSITORY https://github.com/google/re2.git
  GIT_TAG 2025-11-05
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(re2)

FetchContent_Declare(
  pugixml
  GIT_REPOSITORY https://github.com/zeux/pugixml.git
  GIT_TAG v1.16
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(pugixml)

FetchContent_Declare(
  digestpp
  GIT_REPOSITORY https://github.com/kerukuro/digestpp.git
  GIT_TAG 4beae7541f5c280389898ae6e6111028852f466a
  SOURCE_SUBDIR __no_cmake__
)
FetchContent_MakeAvailable(digestpp)

add_library(digestpp_header_only INTERFACE)
target_include_directories(digestpp_header_only INTERFACE ${digestpp_SOURCE_DIR})
target_compile_features(digestpp_header_only INTERFACE cxx_std_11)
add_library(digestpp::digestpp ALIAS digestpp_header_only)

find_package(Threads REQUIRED)

add_library(pyinframe_core STATIC
  src/core/value.cpp
  src/core/regex_matcher.cpp
  src/core/file_checker.cpp
  src/core/ipc.cpp
  src/core/config.cpp
  src/core/engine.cpp
)
target_include_directories(pyinframe_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(pyinframe_core
  PUBLIC
    pugixml::pugixml
    re2::re2
    digestpp::digestpp
    Threads::Threads
)

pybind11_add_module(_pyinframe src/bindings/module.cpp)
target_link_libraries(_pyinframe PRIVATE pyinframe_core)
install(TARGETS _pyinframe
  LIBRARY DESTINATION pyinframe
  RUNTIME DESTINATION pyinframe
)

option(PYINFRAME_BUILD_TESTS "Build native tests" OFF)
if(PYINFRAME_BUILD_TESTS)
  enable_testing()
  add_executable(pyinframe_native_tests
    tests/cpp/test_main.cpp
    tests/cpp/test_core.cpp
    tests/cpp/test_config.cpp
    tests/cpp/test_file_checker.cpp
    tests/cpp/test_ipc.cpp
    tests/cpp/test_engine.cpp
  )
  target_include_directories(pyinframe_native_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/cpp)
  target_link_libraries(pyinframe_native_tests PRIVATE pyinframe_core)
  add_test(NAME pyinframe_native_tests COMMAND pyinframe_native_tests)
endif()
