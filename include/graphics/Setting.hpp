#pragma once
#include <cstddef>

namespace graphics
{
    /// Stable order of the definitions furnished to the shared options page.
    enum Setting : std::size_t
    {
        MSAA,                    ///< Multisample rasterization.
        SMAA,                    ///< Luma-based edge smoothing.
        Foreground,              ///< Include interface elements in anti-aliasing.
        Distance,                ///< Scene and particle visibility range.
        Anisotropy,              ///< Mipmapped sampling.
        Blur,                    ///< Reload post-effect.
        Lightmaps,               ///< Baked light contrast.
        Lightshafts,             ///< Original additive light beams.
        TracedLightmaps,         ///< Baked lighting preference during ray tracing.
        TracedLightshafts,       ///< Original beams alongside traced shafts.
        UseHD,                   ///< Use player-generated textures.
        State,                   ///< Texture generation status.
        ETA,                     ///< Estimated time left to generate missing textures.
        Generate,                ///< Start or resume the current recipe.
        Stop,                    ///< Stop at the next image boundary.
        Clear,                   ///< Remove all cache variants.
        Defaults,                ///< Reset the upscaler settings.
        Network,                 ///< Model selection page.
        Scale,                   ///< Output ratio.
        Model,                   ///< Network weights.
        Augment,                 ///< Eight-pass inference.
        Fidelity,                ///< Correction page.
        Colour,                  ///< Colour residual strength.
        Passes,                  ///< Number of colour corrections.
        Mask,                    ///< Reflective mask residual strength.
        MaskPasses,              ///< Number of reflective mask corrections.
        Alpha,                   ///< Other alpha residual strength.
        Cache,                   ///< Cache page.
        Format,                  ///< DDS encoding.
        Effort,                  ///< BC7 quality.
        FullMips,                ///< Mip tail.
        Performance,             ///< Worker scheduling page.
        Device,                  ///< Compute device.
        Load,                    ///< Background or full throughput.
        Rest,                    ///< Proportion of work time to wait.
        Tile,                    ///< Network tile size.
        Threads,                 ///< Compressor worker count.
        RayTracing,              ///< End of texture options and start of the ray query controls.
        Quality,                 ///< Spatial and temporal sampling preset.
        Occlusion,               ///< Ambient visibility switch.
        DebugView,               ///< Diagnostic display.
        Strength,                ///< Occlusion contrast.
        Radius,                  ///< Search radius in metres.
        TracingMode,             ///< Geometry and reuse policy.
        ModelLODs,               ///< Select simpler models at a distance during ray tracing.
        OriginalLighting,        ///< Keep BLACK's vertex lighting on opaque models.
        BakedShading,            ///< Reduce painted light gradients shared by model colour and reflectivity.
        OriginalReflections,     ///< Retain the game's environment maps on reflective materials.
        OriginalWater,           ///< Keep the water's own surface and screen reflections under traced reflections.
        JitterCache,             ///< Allow stable receivers to survive temporal sample jitter.
        RayShadows,              ///< Direct light visibility.
        ShadowSoftness,          ///< Angular size of the sky emitter.
        ResampleLights,          ///< Use reservoir resampling for overlapping fixed lights.
        RayReflections,          ///< Reflect opaque environment-mapped surfaces.
        ReflectionStrength,      ///< Weight of the traced specular response.
        ReflectionRoughness,     ///< Scale the material reflection lobe.
        ReflectionDistance,      ///< Maximum specular path in metres.
        Indirect,                ///< Diffuse interreflection.
        Volumetric,              ///< Single scattering through the world.
        HemisphereRays,          ///< Occlusion queries per sample.
        ShareRays,               ///< Share matching diffuse queries with ambient visibility.
        BounceDistance,          ///< Reach of indirect illumination.
        SVGF,                    ///< Variance-guided reconstruction.
        FilterAO,                ///< Denoise ambient occlusion.
        AOPasses,                ///< Spatial filter iteration count.
        AOHistory,               ///< Maximum occlusion history.
        AOSparse,                ///< Alternate halves of the wide filter kernels.
        FilterGI,                ///< Denoise diffuse light.
        GIHistory,               ///< Maximum diffuse history.
        MovingHistory,           ///< Diffuse history during motion.
        Upscaler,                ///< Temporal provider.
        UpscaleQuality,          ///< Rendering ratio.
        Sharpness,               ///< RCAS intensity.
        Ambient,                 ///< Depth estimator.
        AmbientStrength,         ///< Visibility contrast.
        AmbientRadius,           ///< Depth search radius.
        FrameGeneration,         ///< Interpolation on the presentation queue.
        Shaders,                 ///< Raster enhancements with independently saved controls.
        Preset,                  ///< Combination of post-processing and ray queries.
        Saturation,              ///< Surface chroma.
        Shadows,                 ///< Directional visibility contrast.
        Reflections,             ///< Reflection intensity.
        Bounce,                  ///< Indirect colour strength.
        Lights,                  ///< Local light contribution.
        Fog,                     ///< Local light scattering.
        Shafts,                  ///< Directional scattering.
        Resolution,              ///< Texels along each cascade.
        Softness,                ///< Visibility filter radius.
        Range,                   ///< Half extent of the outer cascade.
        Coverage,                ///< Minimum opacity of a shadow caster.
        Smooth,                  ///< Bilateral shaft smoothing.
        Steps,                   ///< Integration strata per ray.
        Density,                 ///< Scattering coefficient.
        Extent,                  ///< Maximum distance for shafts.
        March,                   ///< Number of reflection depth tests.
        Reach,                   ///< Reflection ray length.
        Spread,                  ///< Bounce sampling radius.
        Samples,                 ///< Diffuse tap count.
        Waves,                   ///< Wave amplitude.
        WaveSpeed,               ///< Simulation time multiplier.
        WaveScale,               ///< Spatial period.
        WaterReflections,        ///< Reflected colour strength.
        Fade,                    ///< Intersection softness.
        Opacity,                 ///< Smoke visibility.
        SaturationEnabled,       ///< Original chroma when disabled.
        ShadowsEnabled,          ///< Apply surface shadows.
        ReflectionsEnabled,      ///< Trace reflective surfaces.
        BounceEnabled,           ///< Sample indirect colour.
        LightsEnabled,           ///< Add local illumination and scattering.
        FogEnabled,              ///< Scatter local lights.
        ShaftsEnabled,           ///< Integrate directional rays.
        WavesEnabled,            ///< Replace the water material.
        WaterReflectionsEnabled, ///< Trace water reflections.
        FadeEnabled,             ///< Replace smoke and fog intersections.
        AmbientStrengthEnabled,  ///< Apply raster occlusion.
        DensityEnabled,          ///< Enable volumetric integration.
        WaveSpeedEnabled,        ///< Animate the surface.
        OpacityEnabled,          ///< Override smoke opacity.
        GPUTiming,               ///< Log device time per traced pass.
        BounceReservoirs,        ///< Reuse diffuse bounce paths through spatiotemporal reservoirs.
    };

}
