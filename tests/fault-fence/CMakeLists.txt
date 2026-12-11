cmake_minimum_required(VERSION 3.28)
project(fault_fence_probe LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(Qt6 6.5.3 REQUIRED COMPONENTS Core)
add_executable(fault-fence-probe probe.cpp ../../src/fault-fence.cpp)
# The stub obs-module.h comes first, so the fence builds without libobs.
target_include_directories(fault-fence-probe BEFORE PRIVATE stub)
target_link_libraries(fault-fence-probe PRIVATE Qt6::Core)
