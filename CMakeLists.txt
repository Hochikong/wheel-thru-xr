cmake_minimum_required(VERSION 3.24)
project(psp_desk_portal VERSION 0.1.0 LANGUAGES CXX)

# ---------------------------------------------------------------------------------------------
# PSP Desk Portal - PC-side OpenXR implicit layer + D3D11 test app.
# All build artefacts stay inside the repository: build/portal/
# The OpenXR SDK (headers + loader) is expected to be built first by scripts/build_hello_xr.bat
# into build/openxr-sdk (see docs/dev-environment.md, Step 3).
# ---------------------------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Use the release CRT (/MD) for every configuration so we can link the Release-built OpenXR
# loader static library (openxr_loader.lib) from any configuration without CRT mismatches.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

set(PSP_OPENXR_SDK_BUILD "${CMAKE_SOURCE_DIR}/build/openxr-sdk" CACHE PATH
    "OpenXR-SDK-Source build directory produced by scripts/build_hello_xr.bat")
set(PSP_OPENXR_INCLUDE_DIR "${PSP_OPENXR_SDK_BUILD}/include")
set(PSP_OPENXR_LOADER_LIB "${PSP_OPENXR_SDK_BUILD}/src/loader/Release/openxr_loader.lib")

if(NOT EXISTS "${PSP_OPENXR_INCLUDE_DIR}/openxr/openxr.h")
  message(FATAL_ERROR "OpenXR generated headers not found at ${PSP_OPENXR_INCLUDE_DIR}. Run scripts/build_hello_xr.bat first.")
endif()
if(NOT EXISTS "${PSP_OPENXR_LOADER_LIB}")
  message(FATAL_ERROR "OpenXR loader library not found at ${PSP_OPENXR_LOADER_LIB}. Run scripts/build_hello_xr.bat first.")
endif()

set(PSP_OUTPUT_DIR "${CMAKE_BINARY_DIR}/portal")

# ---- common (logging helpers) ---------------------------------------------------------------

add_library(psp_common STATIC src/common/psp_log.cpp)
target_include_directories(psp_common PUBLIC src/common)
target_compile_definitions(psp_common PUBLIC UNICODE _UNICODE NOMINMAX)
if(MSVC)
  target_compile_options(psp_common PRIVATE /W4 /utf-8)
endif()

# ---- OpenXR layer DLL -----------------------------------------------------------------------

add_library(pspportal_layer SHARED src/layer/pspportal_layer.cpp)
target_include_directories(pspportal_layer PRIVATE "${PSP_OPENXR_INCLUDE_DIR}")
target_link_libraries(pspportal_layer PRIVATE psp_common d3d11 d3dcompiler)
target_compile_definitions(pspportal_layer PRIVATE UNICODE _UNICODE NOMINMAX)
if(MSVC)
  target_compile_options(pspportal_layer PRIVATE /W4 /utf-8)
endif()

set(PSP_LAYER_OUT_DIR "${PSP_OUTPUT_DIR}/layer")
foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
  set_target_properties(pspportal_layer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_${cfg} "${PSP_LAYER_OUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_${cfg} "${PSP_LAYER_OUT_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY_${cfg} "${CMAKE_BINARY_DIR}/portal/lib")
endforeach()
set_target_properties(pspportal_layer PROPERTIES PREFIX "" OUTPUT_NAME "pspportal_layer")

# Copy the layer manifest next to the DLL (manifest library_path is relative: .\pspportal_layer.dll).
add_custom_command(TARGET pspportal_layer POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${CMAKE_SOURCE_DIR}/manifest/pspportal_layer.json"
          "$<TARGET_FILE_DIR:pspportal_layer>/pspportal_layer.json"
  COMMENT "Copying layer manifest next to pspportal_layer.dll")

# ---- D3D11 test app -------------------------------------------------------------------------

add_executable(psp_testapp src/testapp/main.cpp)
target_include_directories(psp_testapp PRIVATE "${PSP_OPENXR_INCLUDE_DIR}")
target_link_libraries(psp_testapp PRIVATE psp_common "${PSP_OPENXR_LOADER_LIB}" d3d11 dxgi d3dcompiler)
target_compile_definitions(psp_testapp PRIVATE UNICODE _UNICODE NOMINMAX)
if(MSVC)
  target_compile_options(psp_testapp PRIVATE /W4 /utf-8)
endif()

set(PSP_TESTAPP_OUT_DIR "${PSP_OUTPUT_DIR}/testapp")
foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
  set_target_properties(psp_testapp PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_${cfg} "${PSP_TESTAPP_OUT_DIR}")
endforeach()
