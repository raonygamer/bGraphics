#pragma once

#include <foundry/GPointer.hpp>
#include <foundry/HookGroup.hpp>

#include <atomic>

namespace foundry
{
    struct ModContext;
}

/// Control of the title's own visibility passes.
namespace graphics::visibility
{
    /// Scales visibility queries without changing projection or camera position.
    class Visibility
    {
    public:
        /// @param context bFoundry lifetime and translated image.
        explicit Visibility(const foundry::ModContext& context);
        /// @return Whether every required instruction matched the loaded release.
        bool IsSupported() const noexcept;
        /// @param multiplier Reach relative to the game default.
        /// @param fullDetail Keep the nearest mesh and character models regardless of range.
        void SetDistance(unsigned multiplier, bool fullDetail);

        /// Draws characters the view culls when they are near enough to appear in reflections.
        ///
        /// @param metres Distance from the camera within which characters are drawn; 0 keeps the title's culling.
        void SetReflectionReach(float metres);

    private:
        /// Installs the two model selectors independently of draw distance and culling.
        void InstallDetail();
        /// Installs the per-object callbacks only after a player requests a longer draw distance.
        void Install();
        /// Installs the character walk's override of the frustum test.
        void InstallReveal();
        /// Expands the empty display queues just after their initializer assigns the embedded buffers.
        void ExtendLists();
        foundry::HookGroup& hooks;            ///< All callbacks removed by the mod loader.
        bool supported;                       ///< Whether all instruction signatures matched.
        bool installed = false;               ///< Callbacks already registered.
        bool revealable = false;              ///< Whether the character walk matched the loaded release.
        bool revealInstalled = false;         ///< Character walk callbacks already registered.
        std::atomic<float> reveal = 0.f;      ///< Reflection reach for culled characters, in metres.
        bool detailInstalled = false;         ///< Model selectors already registered.
        std::atomic<float> detail = 1.f;      ///< Scale of distance at model selection only.
        std::atomic<unsigned> reach = 1;      ///< Multiplier sampled by the guest.
        foundry::GPointer<std::byte> storage; ///< Guest lifetime, retained across display reinitialization.
    };
}
