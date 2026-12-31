cmake_minimum_required(VERSION 3.21)
project(StablecoinUiPlugin LANGUAGES CXX)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.8)

include(CTest)

if(DEFINED ENV{LOGOS_MODULE_BUILDER_ROOT})
    include($ENV{LOGOS_MODULE_BUILDER_ROOT}/cmake/LogosModule.cmake)
else()
    message(FATAL_ERROR "LogosModule.cmake not found. Set LOGOS_MODULE_BUILDER_ROOT.")
endif()

# The wallet access library is shared by Basecamp UI modules. The generated
# Logos SDK directory is supplied by logos-module-builder at configure time.
set(LOGOS_WALLET_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../shared/wallet"
    CACHE PATH "Path to the shared Logos wallet module"
)
set(LOGOS_WALLET_GENERATED_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/generated_code"
    CACHE PATH "Path to generated Logos SDK sources"
)
add_subdirectory("${LOGOS_WALLET_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/shared-wallet")

# One user action as the transactions it needs, shared by apps over different core modules.
set(LOGOS_OPERATION_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/../shared/operation"
    CACHE PATH "Path to the shared operation flow"
)
set(LOGOS_OPERATION_QML_URI Stablecoin.Operation)
set(LOGOS_OPERATION_QML_TYPE StableProgress)
add_subdirectory("${LOGOS_OPERATION_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/shared-operation")

# UI module with a hand-written C++ adapter. Every number comes from
# stablecoin_module as text; the adapter owns the wallet session and the order of
# the transactions one user action needs.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/metadata.json" METADATA_JSON)
string(JSON MODULE_NAME GET ${METADATA_JSON} name)

logos_module(
    NAME ${MODULE_NAME}
    REP_FILE src/StablecoinUiBackend.rep
    SOURCES
        src/StablecoinUiBackend.h
        src/StablecoinUiBackend.cpp
        src/PrivatePath.h
        src/PrivatePath.cpp
    INCLUDE_DIRS
        src
    FIND_PACKAGES
        Qt6Gui
    LINK_LIBRARIES
        Qt6::Gui
    LINK_TARGETS
        logos_wallet_access
        logos_operation
)

if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS QuickTest)

    qt_add_executable(stablecoin_qml_test
        tests/qml/main.cpp
    )
    target_compile_definitions(stablecoin_qml_test PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/qml"
    )
    target_link_libraries(stablecoin_qml_test PRIVATE Qt6::QuickTest)
    add_test(NAME stablecoin_qml COMMAND stablecoin_qml_test)
    set_tests_properties(stablecoin_qml PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    )
endif()
