cmake_minimum_required(VERSION 3.22)
project(stablecoin_ui_test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network RemoteObjects Test)
enable_testing()

# The shared flow and its own tests.
set(LOGOS_OPERATION_BUILD_TESTS ON)
# The QML tests import this module, with the names the app gives it.
set(LOGOS_OPERATION_QML_URI Stablecoin.Operation)
set(LOGOS_OPERATION_QML_TYPE StableProgress)
add_subdirectory(../../../shared/operation operation)

# The backend itself, with the shared wallet's controller, on doubles for the modules it
# calls. BACKEND_SOURCE_DIR lets the same tests run against another version of it.
set(BACKEND_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../src" CACHE PATH "Backend under test")
set(WALLET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../shared/wallet/src")
add_executable(stablecoin_ui_backend_test
    StablecoinUiBackendTest.cpp
    support/LogosWalletProvider.cpp
    ${BACKEND_SOURCE_DIR}/StablecoinUiBackend.h
    ${BACKEND_SOURCE_DIR}/StablecoinUiBackend.cpp
    ${BACKEND_SOURCE_DIR}/PrivatePath.cpp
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
    logos_operation Qt6::Core Qt6::Network Qt6::RemoteObjects Qt6::Test)
add_test(NAME stablecoin_ui_backend COMMAND stablecoin_ui_backend_test)

# What is left to do for a private position, worked out from the chain.
add_executable(stablecoin_private_path_test PrivatePathTest.cpp ${BACKEND_SOURCE_DIR}/PrivatePath.cpp)
target_include_directories(stablecoin_private_path_test PRIVATE ${BACKEND_SOURCE_DIR})
target_link_libraries(stablecoin_private_path_test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME stablecoin_private_path COMMAND stablecoin_private_path_test)

# The same plans from the planner that moved into stablecoin_module, until this one goes.
set(MODULE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../modules/stablecoin/src")
find_path(NLOHMANN_JSON_INCLUDE_DIR nlohmann/json.hpp REQUIRED)
add_executable(stablecoin_private_path_same_test PrivatePathSameTest.cpp
    ${BACKEND_SOURCE_DIR}/PrivatePath.cpp ${MODULE_SOURCE_DIR}/private_path.cpp)
target_include_directories(stablecoin_private_path_same_test PRIVATE
    ${BACKEND_SOURCE_DIR} ${MODULE_SOURCE_DIR} ${NLOHMANN_JSON_INCLUDE_DIR})
target_link_libraries(stablecoin_private_path_same_test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME stablecoin_private_path_same COMMAND stablecoin_private_path_same_test)
