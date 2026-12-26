#pragma once

#include <graphics/Export.hpp>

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
    class GRAPHICS_API Visibility
    {
    public:
        /// @param context bFoundry lifetime and translated image.
        explicit Visibility(const foundry::ModContext& context);
        /// @return Whether every required instruction matched the loaded release.
        bool IsSupported() const noexcept;
        /// @param multiplier Reach relative to the game default.
        /// @param fullDetail Keep the nearest mesh and character models regardless of range.
        void SetDistance(unsigned multiplier, bool fullDetail) noexcept;

        /// Draws characters the view culls when they are near enough to appear in reflections.
        ///
        /// @param metres Distance from the camera within which characters are drawn; 0 keeps the title's culling.
        void SetReflectionReach(float metres) noexcept;

    private:
        /// Registers the model selectors during mod startup.
        /// @param hooks Registrations owned by the mod loader.
        void InstallDetail(foundry::HookGroup& hooks);
        /// Registers the distance and draw list overrides during mod startup.
        /// @param hooks Registrations owned by the mod loader.
        void InstallDistance(foundry::HookGroup& hooks);
        /// Registers the reflection visibility overrides during mod startup.
        /// @param hooks Registrations owned by the mod loader.
        void InstallReveal(foundry::HookGroup& hooks);
        /// Expands the empty display queues just after their initializer assigns the embedded buffers.
        void ExtendLists();
        bool supported;                       ///< Whether all instruction signatures matched.
        std::atomic<float> reveal = 0.f;      ///< Reflection reach for culled characters, in metres.
        std::atomic<float> detail = 1.f;      ///< Scale of distance at model selection only.
        std::atomic<unsigned> reach = 1;      ///< Multiplier sampled by the guest.
        foundry::GPointer<std::byte> storage; ///< Guest lifetime, retained across display reinitialization.
    };
}
