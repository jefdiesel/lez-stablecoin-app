cmake_minimum_required(VERSION 3.21)

# One user action as the transactions it needs, for any Basecamp app: it knows no core
# module. An app adds this folder, links logos_operation, and names the QML module it wants
# for the progress card with LOGOS_OPERATION_QML_URI and LOGOS_OPERATION_QML_TYPE.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(LogosOperation LANGUAGES CXX)
    enable_testing()
    set(LOGOS_OPERATION_BUILD_TESTS ON)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core)

add_library(logos_operation STATIC
    src/NonceOrder.h
    src/NonceOrder.cpp
    src/OperationFlow.h
    src/OperationFlow.cpp
    src/OperationRecords.h
    src/OperationRecords.cpp
)
set_target_properties(logos_operation PROPERTIES
    AUTOMOC ON
    POSITION_INDEPENDENT_CODE ON
)
target_compile_features(logos_operation PUBLIC cxx_std_17)
target_include_directories(logos_operation PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
target_link_libraries(logos_operation PUBLIC Qt6::Core)

# The progress card as a QML module of the app's own, in ${CMAKE_CURRENT_BINARY_DIR}/qml.
# Why it needs its own names: see qml/OperationProgress.qml.
if(LOGOS_OPERATION_QML_URI AND LOGOS_OPERATION_QML_TYPE)
    string(REPLACE "." "/" operation_qml_path "${LOGOS_OPERATION_QML_URI}")
    set(operation_qml_dir "${CMAKE_CURRENT_BINARY_DIR}/qml/${operation_qml_path}")
    configure_file(qml/OperationProgress.qml
        "${operation_qml_dir}/${LOGOS_OPERATION_QML_TYPE}.qml" COPYONLY)
    file(WRITE "${operation_qml_dir}/qmldir"
        "module ${LOGOS_OPERATION_QML_URI}\n${LOGOS_OPERATION_QML_TYPE} 1.0 ${LOGOS_OPERATION_QML_TYPE}.qml\n")
endif()

if(LOGOS_OPERATION_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(operation_flow_test tests/OperationFlowTest.cpp)
    set_target_properties(operation_flow_test PROPERTIES AUTOMOC ON)
    target_link_libraries(operation_flow_test PRIVATE logos_operation Qt6::Test)
    add_test(NAME operation_flow COMMAND operation_flow_test)
endif()
