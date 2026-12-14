# Use the host's shader compiler even for cross builds.
find_program(BGRAPHICS_DXC dxc HINTS "$ENV{VULKAN_SDK}/Bin" NO_CMAKE_FIND_ROOT_PATH)
if(NOT BGRAPHICS_DXC)
    set(release https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611)
    if(CMAKE_HOST_WIN32)
        set(archive dxc_2026_11_26.zip)
        set(hash c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113)
        set(program bin/x64/dxc.exe)
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        set(archive linux_dxc_2026_11_25.x86_x64.tar.gz)
        set(hash 71ee050836a94a9086dd8dfae37c7aa82e7bec55743f4601c3c38d6fb648f005)
        set(program bin/dxc)
    else()
        message(FATAL_ERROR "Set BGRAPHICS_DXC to the DirectX Shader Compiler for this build host")
    endif()
    FetchContent_Declare(graphics_dxc URL "${release}/${archive}" URL_HASH "SHA256=${hash}" DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(graphics_dxc)
    set(BGRAPHICS_DXC "${graphics_dxc_SOURCE_DIR}/${program}")
endif()

set(rt "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/rt")
file(GLOB rt_headers CONFIGURE_DEPENDS "${rt}/*.hlsli")
file(MAKE_DIRECTORY "${package}/assets/shaders/rt")
function(graphics_program name stage entry source)
    set(output "${package}/assets/shaders/rt/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${BGRAPHICS_DXC}" -spirv -fspv-target-env=vulkan1.1spirv1.4 -fvk-use-dx-layout
                -fvk-t-shift 3 0 -fvk-u-shift 11 0 -fspv-entrypoint-name=main
                -T "${stage}_6_5" -E "${entry}" ${ARGN} -Fo "${output}" "${rt}/${source}.hlsl"
        DEPENDS "${rt}/${source}.hlsl" ${rt_headers} "${BGRAPHICS_DXC}" VERBATIM)
    set(rt_modules ${rt_modules} "${output}" PARENT_SCOPE)
endfunction()
set(triangle "${package}/assets/shaders/Fullscreen.spv")
add_custom_command(OUTPUT "${triangle}"
    COMMAND "${BGRAPHICS_DXC}" -spirv -fspv-target-env=vulkan1.1 -fvk-invert-y -fspv-entrypoint-name=main
            -T vs_6_0 -E vertex -Fo "${triangle}" "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/Fullscreen.hlsl"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/Fullscreen.hlsl" "${BGRAPHICS_DXC}" VERBATIM)
list(APPEND rt_modules "${triangle}")
foreach(shader Guides Occlusion Temporal Variance Wavelet Refine)
    graphics_program("${shader}" cs main "${shader}")
    graphics_program("${shader}MS" cs main "${shader}" -DMULTISAMPLED)
endforeach()
graphics_program(Composite ps pixel Composite)
graphics_program(CompositeMS ps pixel Composite -DMULTISAMPLED)
graphics_program(DebugView ps pixel DebugView)
graphics_program(DebugViewMS ps pixelMultisampled DebugView)
add_custom_target(bGraphicsEffects DEPENDS ${rt_modules})
add_dependencies(bGraphics bGraphicsEffects)
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${rt_modules}")
