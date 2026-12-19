# Test-only mod that records frame-exact camera paths. See docs/Regression.md. Never part of a bGraphics package.
find_package(Vulkan REQUIRED)
add_library(bGraphicsRecorder SHARED EXCLUDE_FROM_ALL
    src/Mod.cpp
    src/Recorder.cpp
    src/FrameWriter.cpp
    src/Track.cpp
    "${PROJECT_SOURCE_DIR}/src/gpu/Resources.cpp")
target_include_directories(bGraphicsRecorder PRIVATE include "${PROJECT_SOURCE_DIR}/include")
target_compile_features(bGraphicsRecorder PRIVATE cxx_std_23)
target_link_libraries(bGraphicsRecorder PRIVATE bFoundry::SDK Vulkan::Vulkan)
set_target_properties(bGraphicsRecorder PROPERTIES SKIP_BUILD_RPATH ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(NOT MSVC)
    target_compile_options(bGraphicsRecorder PRIVATE -Wall -Wextra -Wpedantic -Werror=shadow -Wno-missing-field-initializers)
    target_link_options(bGraphicsRecorder PRIVATE "LINKER:--no-undefined" "LINKER:--exclude-libs,ALL")
endif()
foundry_add_mod(bGraphicsRecorder ID bgraphics-recorder UUID 3f0a1c52-5d0e-4f0b-9a57-6b1d2c8e7f41
    NAME "bGraphics Recorder" AUTHOR rydev DESCRIPTION "Records camera paths for regression tests."
    VERSION 1.0.0 MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/mod.json.in" PACKAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/bgraphics-recorder")
