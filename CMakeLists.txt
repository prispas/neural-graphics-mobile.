cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(NeuralGraphicsMobile VERSION 0.2.0)

add_library(${PROJECT_NAME} SHARED
    src/main.cpp
    src/postfx.cpp
)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "GEODE_SDK is not set. Install the Geode SDK first.")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

if (ANDROID)
    target_link_libraries(${PROJECT_NAME} GLESv2 EGL)
endif()

setup_geode_mod(${PROJECT_NAME})
