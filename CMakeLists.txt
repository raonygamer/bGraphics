cmake_minimum_required(VERSION 3.25)
project(bGraphics VERSION 0.27.11 LANGUAGES C CXX)

if(NOT TARGET bFoundry::SDK)
    set(BRUNNER_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../bRunner" CACHE PATH "bRunner checkout with bFoundry")
    set(RUNNER_MODS_DIR "${CMAKE_BINARY_DIR}/mods" CACHE PATH "Build packages here")
    add_subdirectory("${BRUNNER_SOURCE_DIR}" bRunner EXCLUDE_FROM_ALL)
    include("${BRUNNER_SOURCE_DIR}/packages/bFoundry/cmake/FoundryMod.cmake")
endif()
foundry_mods_dir(mods)
set(package "${mods}/bgraphics")
include(cmake/Inference.cmake)

add_library(graphics STATIC
    src/fsr/Sampling.cpp
    src/raster/Lighting.cpp
    src/raster/LightSet.cpp
    src/rt/LightFollower.cpp
    src/raster/ParticleTracker.cpp
    src/scene/Camera.cpp
    src/scene/GeometryQueue.cpp
    src/scene/Cover.cpp
    src/scene/Fixture.cpp
    src/scene/LightProfile.cpp
    src/scene/Emitter.cpp
    src/scene/Poses.cpp
    src/scene/Actors.cpp
    src/scene/DiffuseMip.cpp
    src/scene/PropSet.cpp
    src/scene/PropTable.cpp
    src/scene/Silhouette.cpp
    src/scene/SilhouetteLibrary.cpp
    src/assets/Catalog.cpp src/assets/MaterialClasses.cpp src/assets/MaterialLibrary.cpp src/assets/MaterialUsage.cpp
    src/upscale/Engine.cpp src/upscale/Cache.cpp src/upscale/Compression.cpp src/upscale/ImageOps.cpp)
target_link_libraries(graphics PUBLIC bFoundry::SDK PRIVATE inference compression)
target_compile_features(graphics PUBLIC cxx_std_23)
# The upstream pre- and postprocessors use BGRA on Windows and RGBA elsewhere.
target_compile_definitions(graphics PRIVATE BGRAPHICS_NETWORK_BGRA=$<BOOL:${WIN32}>)
target_include_directories(graphics PUBLIC include)
set_target_properties(graphics PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(NOT MSVC)
    target_compile_options(graphics PRIVATE -Wall -Wextra -Wpedantic -Werror=shadow)
endif()

add_library(bGraphics SHARED
    src/Mod.cpp
    src/scene/Effects.cpp
    src/scene/Materials.cpp
    src/fsr/Upscaler.cpp
    src/fsr/SkinMotion.cpp
    src/fsr/SkinPipeline.cpp
    src/rt/Renderer.cpp
    src/rt/Lighting.cpp
    src/rt/Submission.cpp
    src/rt/Signals.cpp
    src/rt/Programs.cpp
    src/rt/Acceleration.cpp
    src/rt/OpacityAtlas.cpp
    src/rt/LiveScene.cpp
    src/gpu/Capture.cpp
    src/gpu/Resources.cpp
    src/gpu/LightBuffer.cpp
    src/gpu/Programs.cpp
    src/gpu/Dispatch.cpp
    src/gpu/Timer.cpp
    src/raster/Surfaces.cpp
    src/raster/ParticleLighting.cpp
    src/raster/Bloom.cpp
    src/raster/Renderer.cpp
    src/raster/Shadows.cpp
    src/raster/ShadowPipeline.cpp
    src/raster/Settings.cpp
    src/fsr/Reconstruction.cpp
    src/fsr/History.cpp
    src/scene/Mesh.cpp
    src/scene/Level.cpp
    src/rt/ModelLibrary.cpp
    src/scene/LightEditor.cpp
    src/Settings.cpp
    src/antialiasing/SMAA.cpp
    src/visibility/Visibility.cpp
    src/TextureSource.cpp
    src/Streaming.cpp
    src/upscale/Generation.cpp)
include(cmake/Shaders.cmake)
include(cmake/Effects.cmake)
include(cmake/Raster.cmake)
include(cmake/FidelityFX.cmake)
configure_file(assets/translations/menu.json "${package}/assets/translations/menu.json" COPYONLY)
file(GLOB profiles CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/lighting/*.json")
foreach(profile IN LISTS profiles)
    get_filename_component(filename "${profile}" NAME)
    configure_file("${profile}" "${package}/assets/lighting/${filename}" COPYONLY)
endforeach()
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS ${profiles})
file(GLOB meshes CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/meshes/*.bin")
foreach(mesh IN LISTS meshes)
    get_filename_component(filename "${mesh}" NAME)
    configure_file("${mesh}" "${package}/assets/meshes/${filename}" COPYONLY)
endforeach()
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS ${meshes})
# Unlit texture sets, derived from the disc's textures.
file(GLOB_RECURSE sets CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures" "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/*.dds")
foreach(set IN LISTS sets)
    configure_file("assets/textures/${set}" "${package}/assets/textures/${set}" COPYONLY)
endforeach()
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${package}/mod.json" "${package}/assets/translations/menu.json")
target_link_libraries(bGraphics PRIVATE graphics)
set_target_properties(bGraphics PROPERTIES SKIP_BUILD_RPATH ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(NOT MSVC)
    target_compile_options(bGraphics PRIVATE -Wall -Wextra -Wpedantic -Werror=shadow -Wno-missing-field-initializers)
    target_link_options(bGraphics PRIVATE "LINKER:--no-undefined" "LINKER:--exclude-libs,ALL")
endif()
foundry_add_mod(bGraphics ID bgraphics LIBRARY bGraphics UUID 6a1afe38-933e-4aa2-9efd-1cf263771839
    NAME bGraphics AUTHOR rydev DESCRIPTION "FidelityFX Super Resolution, ray-traced lighting and shadows, ambient occlusion, MSAA, SMAA, draw distance, lightmaps, filtering, reload blur and Real-ESRGAN textures."
    MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/mod.json.in" PACKAGE_DIR "${package}")
add_custom_command(TARGET bGraphics POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${CMAKE_BINARY_DIR}/bgraphics@${PROJECT_VERSION}.bmod"
        --format=zip mod.json "$<TARGET_FILE_NAME:bGraphics>" LICENSE assets
    WORKING_DIRECTORY "${package}" VERBATIM)

option(BGRAPHICS_BUILD_TESTS "Build bGraphics tests" ${PROJECT_IS_TOP_LEVEL})
if(BGRAPHICS_BUILD_TESTS)
    enable_testing()
    # The regression test drives the game in a headless gamescope, so only on Linux.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_subdirectory(tools/regression/recorder)
    endif()
    # Android test executables are deployed alongside a copy of the assets.
    if(ANDROID)
        add_link_options("LINKER:-rpath,$ORIGIN")
        set(test_assets "assets")
    else()
        set(test_assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
    endif()
    add_executable(bGraphicsTests tests/CacheTest.cpp)
    target_link_libraries(bGraphicsTests PRIVATE graphics)
    add_test(NAME graphics-cache COMMAND bGraphicsTests)
    add_executable(bGraphicsCameraTests tests/CameraTest.cpp)
    target_compile_definitions(bGraphicsCameraTests PRIVATE LIGHTING_DIRECTORY="${test_assets}/lighting")
    target_link_libraries(bGraphicsCameraTests PRIVATE graphics)
    add_test(NAME graphics-camera COMMAND bGraphicsCameraTests)
    add_executable(bGraphicsLightProfileTests tests/LightProfileTest.cpp)
    target_compile_definitions(bGraphicsLightProfileTests PRIVATE LIGHTING_DIRECTORY="${test_assets}/lighting")
    target_link_libraries(bGraphicsLightProfileTests PRIVATE graphics)
    add_test(NAME graphics-light-profiles COMMAND bGraphicsLightProfileTests)
    add_executable(bGraphicsSamplingTests tests/SamplingTest.cpp)
    target_link_libraries(bGraphicsSamplingTests PRIVATE graphics)
    add_test(NAME graphics-sampling COMMAND bGraphicsSamplingTests)
    add_executable(bGraphicsActorTests tests/ActorTest.cpp)
    target_link_libraries(bGraphicsActorTests PRIVATE graphics)
    add_test(NAME graphics-actors COMMAND bGraphicsActorTests)
    add_executable(bGraphicsLocalLightTests tests/LocalLightTest.cpp)
    target_link_libraries(bGraphicsLocalLightTests PRIVATE graphics)
    add_test(NAME graphics-local-lights COMMAND bGraphicsLocalLightTests)
    add_executable(bGraphicsLightFollowerTests tests/LightFollowerTest.cpp)
    target_link_libraries(bGraphicsLightFollowerTests PRIVATE graphics)
    add_test(NAME graphics-light-follower COMMAND bGraphicsLightFollowerTests)
    add_executable(bGraphicsCoverTests tests/CoverTest.cpp)
    target_link_libraries(bGraphicsCoverTests PRIVATE graphics)
    add_test(NAME graphics-covers COMMAND bGraphicsCoverTests)
    add_executable(bGraphicsLampTests tests/LampTest.cpp)
    target_link_libraries(bGraphicsLampTests PRIVATE graphics)
    add_test(NAME graphics-lamp-states COMMAND bGraphicsLampTests)
    add_executable(bGraphicsGeometryQueueTests tests/GeometryQueueTest.cpp)
    target_link_libraries(bGraphicsGeometryQueueTests PRIVATE graphics)
    add_test(NAME graphics-geometry-queue COMMAND bGraphicsGeometryQueueTests)
    add_executable(bGraphicsSilhouetteTests tests/SilhouetteTest.cpp)
    target_compile_definitions(bGraphicsSilhouetteTests PRIVATE MESH_DIRECTORY="${test_assets}/meshes")
    target_link_libraries(bGraphicsSilhouetteTests PRIVATE graphics)
    add_test(NAME graphics-silhouettes COMMAND bGraphicsSilhouetteTests)
    add_dependencies(bGraphicsTests bGraphicsSilhouetteTests bGraphicsCoverTests bGraphicsLampTests bGraphicsLightProfileTests bGraphicsGeometryQueueTests bGraphicsLocalLightTests bGraphicsLightFollowerTests bGraphicsCameraTests bGraphicsSamplingTests bGraphicsActorTests)
endif()
