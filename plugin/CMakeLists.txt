cmake_minimum_required(VERSION 3.24)

project(
    SkyrimArmorTear
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)

find_package(CommonLibSSE CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_path(SIMPLEINI_INCLUDE_DIRS "SimpleIni.h" REQUIRED)

add_commonlibsse_plugin(
    ${PROJECT_NAME}
    AUTHOR "AhnJewon"
    SOURCES
        src/main.cpp
        src/Config.cpp
        src/DamageState.cpp
        src/ExposureBridge.cpp
        src/VolumeMaskShader.cpp
        src/MaskRenderer.cpp
        src/HitTracker.cpp
        src/InputHandler.cpp
)

target_include_directories(
    ${PROJECT_NAME}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${SIMPLEINI_INCLUDE_DIRS}
)

target_precompile_headers(
    ${PROJECT_NAME}
    PRIVATE
        src/PCH.h
)

target_link_libraries(
    ${PROJECT_NAME}
    PRIVATE
        nlohmann_json::nlohmann_json
        spdlog::spdlog
        d3d11
        d3dcompiler
        shell32
        ole32
)
