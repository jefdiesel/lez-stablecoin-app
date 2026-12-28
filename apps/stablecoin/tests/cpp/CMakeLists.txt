cmake_minimum_required(VERSION 3.22)
project(stablecoin_ui_test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network RemoteObjects Test)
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

# The backend itself, with the shared wallet's controller, on doubles for the modules it
# calls. BACKEND_SOURCE_DIR lets the same tests run against another version of it.
set(BACKEND_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../src" CACHE PATH "Backend under test")
set(WALLET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../shared/wallet/src")
add_executable(stablecoin_ui_backend_test
    StablecoinUiBackendTest.cpp
    support/LogosWalletProvider.cpp
    ${BACKEND_SOURCE_DIR}/StablecoinUiBackend.h
    ${BACKEND_SOURCE_DIR}/StablecoinUiBackend.cpp
    ${BACKEND_SOURCE_DIR}/OperationFlow.h
    ${BACKEND_SOURCE_DIR}/OperationFlow.cpp
    ${BACKEND_SOURCE_DIR}/PositionMark.cpp
    ${WALLET_SOURCE_DIR}/LogosWalletProvider.h
    ${WALLET_SOURCE_DIR}/WalletProvider.cpp
    ${WALLET_SOURCE_DIR}/WalletAccountModel.h
    ${WALLET_SOURCE_DIR}/WalletAccountModel.cpp
    ${WALLET_SOURCE_DIR}/WalletController.h
    ${WALLET_SOURCE_DIR}/WalletController.cpp
)
qt_add_repc_sources(stablecoin_ui_backend_test ${BACKEND_SOURCE_DIR}/StablecoinUiBackend.rep)
target_include_directories(stablecoin_ui_backend_test PRIVATE
    support ${CMAKE_CURRENT_BINARY_DIR} ${BACKEND_SOURCE_DIR} ${WALLET_SOURCE_DIR})
target_link_libraries(stablecoin_ui_backend_test PRIVATE
    Qt6::Core Qt6::Network Qt6::RemoteObjects Qt6::Test)
add_test(NAME stablecoin_ui_backend COMMAND stablecoin_ui_backend_test)
