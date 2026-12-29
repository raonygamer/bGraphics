#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Dispatch.hpp>
#include <graphics/scene/LightProfile.hpp>

namespace graphics::raster
{
    /// Optical spread applied to the resolved scene after illumination and before the HUD.
    class GRAPHICS_API Bloom
    {
    public:
        /// @param pass Initial playback scope.
        /// @param folder Raster shader directory.
        Bloom(const gpu::Pass& pass, const runner::package::Path& folder);
        /// Drain any final submissions during shutdown.
        ~Bloom();
        /// @param slot Completed renderer slot.
        /// @param idle Whether the previous frame omitted bloom.
        /// @return True if the idle renderer may release all resources.
        bool Retire(std::uint64_t slot, bool idle);
        /// @param pass Scope including the illuminated scene snapshot.
        /// @param info Current pixel dimensions.
        /// @param options User's optical settings.
        void Record(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Lens& options);

    private:
        struct Targets;
        gpu::Device device;                           ///< Non-owning device information.
        gpu::Dispatch programs;                       ///< Descriptors and pipelines.
        std::vector<std::unique_ptr<Targets>> frames; ///< One pair per in-flight slot.
        std::uint32_t last = UINT32_MAX;              ///< Last submitted slot until its fence signals.
    };
}
