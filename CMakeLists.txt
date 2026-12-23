cmake_minimum_required(VERSION 3.21)
project(SecretShopRunner VERSION 1.0.0 LANGUAGES CXX RC)

add_library(secret-shop-core STATIC src/shop_session.cpp src/recognition.cpp src/shop.cpp
    src/shop_layout.cpp src/windows_backend.cpp src/automatic_shop.cpp src/diagnostic_timing.cpp
    src/diagnostic_log.cpp src/diagnostic_settings.cpp)
target_include_directories(secret-shop-core PUBLIC assets)
target_compile_features(secret-shop-core PUBLIC cxx_std_20)
target_compile_definitions(secret-shop-core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(secret-shop-core PUBLIC d3d11 dwmapi dxgi windowsapp windowscodecs ole32 user32 gdi32)

# Each standalone source archive includes just its own entry point.
set(shop_targets secret-shop-core)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
    add_executable(secret-shop src/main.cpp src/diagnostics_ui.cpp src/diagnostic_audit.cpp src/overseer.cpp
        src/window_shop.cpp assets/references.rc assets/checkup.rc)
    target_link_libraries(secret-shop PRIVATE secret-shop-core)
    list(APPEND shop_targets secret-shop)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/runner_ui.cpp")
    add_executable(secret-shop-runner WIN32 src/runner_ui.cpp assets/references.rc assets/runner.rc)
    target_link_libraries(secret-shop-runner PRIVATE secret-shop-core)
    list(APPEND shop_targets secret-shop-runner)
endif()
if(NOT TARGET secret-shop AND NOT TARGET secret-shop-runner)
    message(FATAL_ERROR "Missing application sources")
endif()

foreach(target IN LISTS shop_targets)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/utf-8;/EHsc>)
endforeach()

option(BUILD_TESTING "Build the shop workflow tests" ON)
if(BUILD_TESTING)
    enable_testing()
    add_executable(shop-flow-test tests/shop_flow_test.cpp src/shop.cpp)
    target_include_directories(shop-flow-test PRIVATE src)
    target_compile_features(shop-flow-test PRIVATE cxx_std_20)
    target_compile_options(shop-flow-test PRIVATE /W4 /permissive- /utf-8 /EHsc)
    add_test(NAME shop-flow COMMAND shop-flow-test)
    set_target_properties(shop-flow-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
endif()

if(BUILD_TESTING AND TARGET secret-shop)
    add_executable(window-backend-test tests/window_backend_test.cpp src/windows_backend.cpp src/recognition.cpp
        src/shop_layout.cpp src/overseer.cpp src/automatic_shop.cpp src/diagnostic_timing.cpp src/diagnostic_log.cpp
        src/diagnostic_settings.cpp
        assets/references.rc)
    target_include_directories(window-backend-test PRIVATE src assets)
    target_compile_features(window-backend-test PRIVATE cxx_std_20)
    target_compile_definitions(window-backend-test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(window-backend-test PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/utf-8;/EHsc>)
    target_link_libraries(window-backend-test PRIVATE d3d11 dwmapi dxgi windowsapp windowscodecs ole32 user32 gdi32)
    add_test(NAME window-messages COMMAND window-backend-test)
    set_target_properties(window-backend-test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
endif()
