# Build the MIT-licensed FidelityFX GPU passes without fetching the SDK's samples and binaries.
set(ffx_revision 7539ae8b6568ad29ed78a753404351daf3b5cca7)
set(ffx "${CMAKE_CURRENT_BINARY_DIR}/_deps/fidelityfx-${ffx_revision}")
function(graphics_fetch_ffx list)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${list}")
    file(STRINGS "${list}" files)
    foreach(entry IN LISTS files)
        string(SUBSTRING "${entry}" 0 64 digest)
        string(SUBSTRING "${entry}" 66 -1 path)
        set(file "${ffx}/${path}")
        if(EXISTS "${file}")
            file(SHA256 "${file}" actual)
            if(actual STREQUAL digest)
                continue()
            endif()
        endif()
        get_filename_component(folder "${file}" DIRECTORY)
        file(MAKE_DIRECTORY "${folder}")
        file(DOWNLOAD "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${ffx_revision}/Kits/FidelityFX/${path}"
             "${file}" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON TIMEOUT 120)
    endforeach()
endfunction()
graphics_fetch_ffx("${CMAKE_CURRENT_LIST_DIR}/FidelityFX.sha256")
configure_file("${ffx}/docs/license.md" "${package}/assets/licenses/FidelityFX.md" COPYONLY)
set(fsr "${ffx}/upscalers/fsr3")
set(fsr_output "${package}/assets/shaders/fsr")
file(MAKE_DIRECTORY "${fsr_output}")
file(GLOB_RECURSE fsr_headers CONFIGURE_DEPENDS "${ffx}/api/internal/gpu/*.h" "${fsr}/include/gpu/*.h")
function(temporal_shader name source profile entry)
    set(out "${fsr_output}/${name}.spv")
    add_custom_command(OUTPUT "${out}"
        COMMAND "${BGRAPHICS_DXC}" -spirv -fspv-target-env=vulkan1.1 -fvk-use-dx-layout
            -fvk-s-shift 0 0 -fvk-t-shift 8 0 -fvk-u-shift 36 0 -fvk-b-shift 64 0
            -DFFX_GPU=1 -DFFX_HLSL=1 -DFFX_HALF=0 -DFFX_SPD_NO_WAVE_OPERATIONS=1
            -DFFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1 -DFFX_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1
            -I "${ffx}/api/internal/gpu" -I "${fsr}/include/gpu" -I "${fsr}/include"
            -T "${profile}_6_2" -E "${entry}" -fspv-entrypoint-name=main ${ARGN} -Fo "${out}" "${source}"
        DEPENDS "${source}" ${fsr_headers} "${BGRAPHICS_DXC}" VERBATIM)
    set(fsr_modules ${fsr_modules} "${out}" PARENT_SCOPE)
endfunction()
foreach(program fsr2_compute_luminance_pyramid fsr2_reconstruct_previous_depth fsr2_depth_clip fsr2_lock
        fsr3upscaler_prepare_inputs fsr3upscaler_luma_pyramid fsr3upscaler_shading_change_pyramid
        fsr3upscaler_shading_change fsr3upscaler_prepare_reactivity fsr3upscaler_luma_instability
        fsr2_accumulate fsr3upscaler_accumulate fsr2_rcas fsr3upscaler_rcas)
    set(source "${fsr}/internal/shaders/ffx_${program}_pass.hlsl")
    temporal_shader("${program}" "${source}" cs CS -DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=1 -DFFX_FSR2_OPTION_APPLY_SHARPENING=1)
    if(program MATCHES "accumulate$")
        temporal_shader("${program}_direct" "${source}" cs CS -DFFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=0 -DFFX_FSR2_OPTION_APPLY_SHARPENING=0)
    endif()
endforeach()
temporal_shader(Skin "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Skinned.hlsl" vs Animate)
temporal_shader(Grass "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Skinned.hlsl" vs Grass)
temporal_shader(Rigid "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Skinned.hlsl" vs Rigid)
temporal_shader(SkinMotion "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Skinned.hlsl" ps Motion)
temporal_shader(Keep "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Motion.hlsl" cs keep)
temporal_shader(Motion "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Motion.hlsl" cs main)
temporal_shader(Picture "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/fsr/Picture.hlsl" ps main)
add_custom_target(bGraphicsFidelityFX DEPENDS ${fsr_modules})
add_dependencies(bGraphics bGraphicsFidelityFX)
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${fsr_modules}" "${package}/assets/licenses/FidelityFX.md")

if(WIN32)
    graphics_fetch_ffx("${CMAKE_CURRENT_LIST_DIR}/FidelityFXWindows.sha256")
    target_sources(bGraphics PRIVATE src/fsr/windows/Provider.cpp src/fsr/windows/SuperResolution.cpp
        src/fsr/windows/Presentation.cpp src/fsr/windows/Generation.cpp)
    target_include_directories(bGraphics SYSTEM PRIVATE "${ffx}")
    target_compile_definitions(bGraphics PRIVATE PLATFORM_WINDOWS NOMINMAX)
    foreach(effect loader upscaler framegeneration)
        set(dll "amd_fidelityfx_${effect}_vk.dll")
        configure_file("${ffx}/signedbin/${dll}" "${package}/assets/fidelityfx/${dll}" COPYONLY)
        set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${package}/assets/fidelityfx/${dll}")
    endforeach()
endif()
