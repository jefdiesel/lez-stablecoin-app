cmake_minimum_required(VERSION 3.22)
project(stablecoin_ui_test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Test)
enable_testing()

add_executable(operation_flow_test
    OperationFlowTest.cpp
    ../../src/OperationFlow.h
    ../../src/OperationFlow.cpp
    ../../src/PositionMark.h
    ../../src/PositionMark.cpp
)
target_include_directories(operation_flow_test PRIVATE ../../src)
target_link_libraries(operation_flow_test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME operation_flow COMMAND operation_flow_test)
