set(raster "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/raster")
set(raster_bin "${package}/assets/shaders/raster")
file(MAKE_DIRECTORY "${raster_bin}")
file(GLOB raster_headers CONFIGURE_DEPENDS "${raster}/*.hlsli")
function(raster_program name stage source entry)
    set(output "${raster_bin}/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${BGRAPHICS_DXC}" -spirv -fspv-target-env=vulkan1.1 -fvk-use-dx-layout
                -fvk-t-shift 8 0 -fvk-u-shift 36 0 -fvk-b-shift 64 0 -fvk-s-shift 1 0
                -fspv-entrypoint-name=main -T "${stage}_6_0" -E "${entry}" ${ARGN}
                -Fo "${output}" "${raster}/${source}.hlsl"
        DEPENDS "${raster}/${source}.hlsl" ${raster_headers} "${BGRAPHICS_DXC}" VERBATIM)
    set(raster_modules ${raster_modules} "${output}" PARENT_SCOPE)
endfunction()
raster_program(SSAO cs Occlusion Compute -DEstimate=occlusion)
raster_program(GTAO cs Occlusion Compute -DEstimate=gtao)
raster_program(SSAOMasked cs Occlusion Compute -DEstimate=occlusion -DCLASSIFIED)
raster_program(GTAOMasked cs Occlusion Compute -DEstimate=gtao -DCLASSIFIED)
raster_program(Blur cs Occlusion Compute -DHORIZONTAL)
raster_program(Apply ps Occlusion Apply -DHORIZONTAL)
add_custom_target(bGraphicsRaster DEPENDS ${raster_modules})
add_dependencies(bGraphics bGraphicsRaster)
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${raster_modules}")
