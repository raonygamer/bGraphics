#pragma once
#include <array>
#include <cstdint>

namespace graphics::rt
{
    /// Destination of the full-screen composite.
    enum class Debug : std::uint32_t
    {
        Off,         ///< Darken the original picture.
        Geometry,    ///< Trace the scene with one tint per geometry source.
        Alignment,   ///< Compare raster depth against the closest ray hit.
        Occlusion,   ///< Show the filtered visibility.
        Reflections, ///< Show reflected radiance on traced surfaces.
        Traversal,   ///< AO query starts and shader-visible traversal continuations.
        Candidates,  ///< Cutout tests in AO traversal.
        Reuse,       ///< Fraction of the visibility estimate supplied by the cache.
        Rejection,   ///< Decision made when reprojecting ambient visibility.
        Rays,        ///< AO queries issued per signal texel.
        RawShadows,  ///< Unfiltered directional visibility on the actual ray grid.
        Shadows,     ///< Reconstructed directional visibility on the receiver.
        Direct,      ///< Local light irradiance with occlusion.
        Indirect,    ///< Diffuse bounce radiance.
        Scattering,  ///< Radiance added by the participating medium.
        Sunlight     ///< Directional irradiance after sky visibility and incidence.
    };

    /// @param view Requested diagnostic channel.
    /// @return Whether the channel requires directional or local visibility.
    constexpr bool DirectView(Debug view) noexcept
    {
        return (view >= Debug::RawShadows && view <= Debug::Direct) || view == Debug::Sunlight;
    }

    /// Reuse policy for world lighting and ambient visibility.
    enum class Mode : std::uint32_t
    {
        Static, ///< Level-only ambient visibility with live lighting.
        Full,   ///< Repeat ray queries even after convergence.
        Cached  ///< Reuse valid lighting and ambient visibility with live geometry.
    };

    /// Parameters copied into each world marker on the title thread.
    struct Options
    {
        bool Enabled = false;      ///< Master switch.
        bool Occlusion = true;     ///< Trace the hemisphere above each surface.
        std::uint32_t Quality = 1; ///< Low through ultra.
        Debug View = Debug::Off;   ///< Diagnostic output.
        float Strength = 1.f;      ///< Darkness multiplier.
        float Radius = 1.5f;       ///< Query distance in world units.

        Mode Tracing = Mode::Static; ///< World and actor sampling policy.

        bool JitterCache = true;          ///< Reuse stable receivers across subpixel projection changes.
        bool Shadows = false;             ///< Trace visibility to directional and nearby lights.
        bool Resample = false;            ///< Resample local lights through reservoirs (ReSTIR DI): every emitter outside Cached, dense dim fixtures in Cached.
        bool Reflections = false;         ///< Trace opaque reflective materials.
        bool DeferredReflections = false; ///< The only possible receivers follow the world blur.
        float ReflectionStrength = 1.f;   ///< Specular gain.
        float ReflectionRoughness = .5f;  ///< Spread of reflected radiance.
        float ReflectionDistance = 60.f;  ///< Maximum specular path in metres.
        bool Indirect = false;            ///< Gather light bounced off nearby surfaces.
        bool BounceReservoirs = false;    ///< Reuse bounce paths through spatiotemporal reservoirs (ReSTIR GI).
        bool Volume = false;              ///< Integrate scattering through lit air.

        std::uint32_t Rays = 0;           ///< Hemisphere samples per receiver, zero for the preset.
        bool ShareRays = false;           ///< Reuse new diffuse intersections for colocated AO samples.
        float Reach = 8.f;                ///< Maximum distance to a diffuse bounce in metres.
        bool SVGF = true;                 ///< Allow variance-guided filtering.
        bool FilterAO = true;             ///< Apply the occlusion filter when permitted.
        bool FilterGI = true;             ///< Apply the diffuse filter when permitted.
        std::uint32_t Passes = 0;         ///< Occlusion wavelet passes, zero for the preset.
        std::uint32_t AOHistory = 32;     ///< Maximum effective age of an occlusion sample.
        bool SparseAO = true;             ///< Wide occlusion filter passes take alternate halves of their kernel.
        std::uint32_t GIHistory = 32;     ///< Maximum diffuse history length at rest.
        std::uint32_t MovingHistory = 12; ///< Additional diffuse history cap during motion.
        bool Timing = false;              ///< Log device time per traced pass.

        /// Wave phase, amplitude and period of the traced water at capture, and whether it is present.
        std::array<float, 4> Water = {};

        /// @return Whether to instrument the ambient visibility pass.
        bool Heatmap() const noexcept
        {
            return Enabled && Occlusion && View >= Debug::Traversal && View <= Debug::Rays && (View != Debug::Rejection || DenoiseAO());
        }

        /// @return Whether the scene snapshot and specular rays are needed.
        bool Reflects() const noexcept
        {
            return Enabled && Reflections && (View == Debug::Off || View == Debug::Reflections);
        }

        /// @return Whether visibility needs temporal and spatial passes.
        bool DenoiseAO() const noexcept
        {
            return Enabled && Occlusion && SVGF && FilterAO && (View == Debug::Off || View == Debug::Occlusion || (View >= Debug::Traversal && View <= Debug::Rays));
        }

        /// @return Whether to separate direct light from filtered diffuse illumination.
        bool DenoiseGI() const noexcept
        {
            return Enabled && Indirect && SVGF && FilterGI && (View == Debug::Off || View == Debug::Indirect || View == Debug::Reflections);
        }

        /// @return Whether a masked single-sample pass can filter occlusion and sun visibility together.
        bool JointFilter() const noexcept
        {
            return Lighting() && Shadows && DenoiseAO() && View == Debug::Off && Tracing == Mode::Full && Quality == 3 && !Passes && SparseAO;
        }

        /// @return Per-cell reservoir records requested before checking device limits.
        unsigned ReservoirRecords() const noexcept
        {
            const bool emitters = Resample && Shadows && Indirect && Tracing != Mode::Cached;
            return (BounceReservoirs && Indirect ? 2u : 0u) + (emitters ? 1u : 0u);
        }

        /// @return Whether any lighting program contributes to the image.
        bool Lighting() const noexcept
        {
            if (!Enabled)
                return false;
            switch (View)
            {
            case Debug::RawShadows:
            case Debug::Shadows:
            case Debug::Direct:
            case Debug::Sunlight:
                return Shadows;
            case Debug::Indirect:
                return Indirect;
            case Debug::Scattering:
                return Volume;
            default:
                return Reflects() || (View == Debug::Off && (Shadows || Indirect || Volume));
            }
        }

        /// @return Whether drawn models are needed for visibility queries.
        bool NeedsActors() const noexcept
        {
            if (!Enabled)
                return false;
            if (View == Debug::Alignment || View == Debug::Geometry)
                return Shadows || Indirect || Reflections || Volume || (Occlusion && Tracing != Mode::Static);
            return Lighting() || (View < Debug::RawShadows && Occlusion && Tracing != Mode::Static);
        }

        /// @return Whether any consumer needs the acceleration structure.
        bool Active() const noexcept
        {
            return Lighting() || (Enabled && View < Debug::RawShadows && (Occlusion || View == Debug::Geometry || View == Debug::Alignment));
        }
    };
}
