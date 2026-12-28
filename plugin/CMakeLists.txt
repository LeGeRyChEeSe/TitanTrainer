cmake_minimum_required(VERSION 3.20)
project(TitanTrainer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Locate BakkesMod SDK (override with -DBAKKESMOD_SDK_DIR=...)
if(NOT DEFINED BAKKESMOD_SDK_DIR)
    set(BAKKESMOD_SDK_DIR "$ENV{APPDATA}/bakkesmod/bakkesmod/bakkesmodsdk")
endif()

if(NOT EXISTS "${BAKKESMOD_SDK_DIR}/include/bakkesmod/plugin/bakkesmodplugin.h")
    message(FATAL_ERROR "BakkesMod SDK not found at ${BAKKESMOD_SDK_DIR}. Set -DBAKKESMOD_SDK_DIR=...")
endif()

# Extract BakkesMod's bundled imgui_bm.zip into build/imgui_bm if needed
set(IMGUI_DIR "${CMAKE_BINARY_DIR}/imgui_bm/imgui")
if(NOT EXISTS "${IMGUI_DIR}/imgui.cpp")
    set(IMGUI_ZIP "${BAKKESMOD_SDK_DIR}/imgui_bm.zip")
    if(NOT EXISTS "${IMGUI_ZIP}")
        message(FATAL_ERROR "imgui_bm.zip not found at ${IMGUI_ZIP}")
    endif()
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/imgui_bm")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar xf "${IMGUI_ZIP}"
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/imgui_bm"
        RESULT_VARIABLE UNZIP_RES
    )
    if(NOT UNZIP_RES EQUAL 0)
        message(FATAL_ERROR "Failed to extract ${IMGUI_ZIP}")
    endif()
endif()

set(IMGUI_SOURCES
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/imgui_additions.cpp"
    "${IMGUI_DIR}/imgui_impl_dx11.cpp"
    "${IMGUI_DIR}/imgui_impl_win32.cpp"
)

add_library(TitanTrainer SHARED
    TitanTrainer.cpp
    DrillRenderer.cpp
    TitanTrainerGUI.cpp
    ${IMGUI_SOURCES}
)

target_include_directories(TitanTrainer PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${BAKKESMOD_SDK_DIR}/include"
    "${IMGUI_DIR}"
)

target_compile_definitions(TitanTrainer PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(TitanTrainer PRIVATE /W3 /O2 /MD /EHsc)
endif()

target_link_libraries(TitanTrainer PRIVATE
    "${BAKKESMOD_SDK_DIR}/lib/pluginsdk.lib"
)

set_target_properties(TitanTrainer PROPERTIES
    OUTPUT_NAME "TitanTrainer"
    SUFFIX ".dll"
)
