set(raster "${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders/raster")
set(raster_bin "${package}/assets/shaders/raster")
file(MAKE_DIRECTORY "${raster_bin}")
file(GLOB raster_headers CONFIGURE_DEPENDS "${raster}/../Emitters.hlsli" "${raster}/*.hlsli" "${raster}/Surface.hlsl")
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
raster_program(Shadow vs Shadow Project)
raster_program(Canopy vs Canopy Project)
raster_program(Coverage ps Canopy Cutout)
raster_program(Volume cs Volume Integrate)
raster_program(VolumeShadow cs Volume Integrate -DCASCADES)
raster_program(Filter cs Volume Filter)
raster_program(Composite ps Volume Composite)
raster_program(CompositeMasked ps Volume Composite -DCLASSIFIED)
raster_program(Surface ps Surface Surface)
raster_program(SurfaceMasked ps Surface Surface -DCLASSIFIED)
raster_program(SurfaceShadow ps Surface Surface -DCASCADES)
raster_program(SurfaceMaskedShadow ps Surface Surface -DCLASSIFIED -DCASCADES)
foreach(effect Water Pane Tint Particle Model Scenery Cutout)
    string(TOUPPER "${effect}" variant)
    set(module "${raster_bin}/${effect}.spv")
    add_custom_command(OUTPUT "${module}"
        COMMAND "${BGRAPHICS_GLSLC}" -O --target-env=vulkan1.1 "-D${variant}"
            "${raster}/Material.frag" -o "${module}"
        DEPENDS "${raster}/Material.frag" VERBATIM)
    list(APPEND raster_modules "${module}")
endforeach()
add_custom_target(bGraphicsRaster DEPENDS ${raster_modules})
add_dependencies(bGraphics bGraphicsRaster)
set_property(TARGET bGraphics APPEND PROPERTY LINK_DEPENDS "${raster_modules}")
