#pragma once

#include <chrono>
#include <graphics/raster/ParticleTracker.hpp>
#include <runner/nv2a/TextureCache.hpp>

namespace graphics::raster
{
    /// Sprite illumination owned by the NV2A recording thread while local lights are enabled.
    class ParticleLighting
    {
    public:
        /// @param source Title containing the original sprite images.
        /// @param textures Cache used by the current draw.
        ParticleLighting(const bjit::guest::Machine& source, const runner::nv2a::TextureCache& textures);
        /// @param frame Recorded frame.
        /// @param seconds Simulation clock of the active level.
        void Begin(std::uint64_t frame, float seconds) noexcept;
        /// @param camera Unjittered scene transform.
        /// @param registers Kelvin vertex constants and texture stage.
        /// @param draw Additive particle triangles.
        void Capture(const scene::Camera& camera, const runner::nv2a::Kelvin& registers, const runner::render::DrawCall& draw) noexcept;
        /// @param camera Camera receiving the illumination.
        /// @param lights Native lights to combine with the sprite clusters.
        void Resolve(const scene::Camera& camera, LightSet& lights) noexcept;

    private:
        using Vector = LightSet::Vector;         ///< Four components.
        using Clock = std::chrono::steady_clock; ///< Real-time response for transient lights.

        /// One original texture revision, independent of HD replacements.
        struct Image
        {
            std::uint64_t Hash;   ///< Original image fingerprint.
            std::uint32_t Format; ///< Original format and dimensions.
            Vector Radiance;      ///< Relative colour and average energy.
        };

        /// @param stage Bound compressed image.
        /// @return Opacity-weighted colour and intensity or zero for unsupported textures.
        Vector Sample(const runner::nv2a::TextureStageState& stage) noexcept;

        const bjit::guest::Machine& machine;     ///< Owner of guest memory.
        const runner::nv2a::TextureCache& cache; ///< Source fingerprints for recorded images.
        std::array<Image, 256> images;           ///< Bounded per-revision radiance table.
        std::size_t used = 0;                    ///< Valid entries.
        std::size_t cursor = 0;                  ///< Next image to replace.
        std::vector<std::byte> compressed;       ///< Reused top-level blocks.
        std::vector<std::uint32_t> decoded;      ///< Reused BGRA texels.
        ParticleTracker tracker;                 ///< Time-dependent lights.
        Clock::time_point last = {};             ///< Last filter update.
        std::uint64_t previous = UINT64_MAX;     ///< Last submitted frame.
        float time = 0;                          ///< Last observed level time.
    };
}
