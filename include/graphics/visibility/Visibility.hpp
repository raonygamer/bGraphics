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
        void SetDistance(unsigned multiplier);

    private:
        /// Installs the per-object callbacks only after a player requests a longer draw distance.
        void Install();
        /// Expands the empty display queues just after their initializer assigns the embedded buffers.
        void ExtendLists();
        foundry::HookGroup& hooks;            ///< All callbacks removed by the mod loader.
        bool supported;                       ///< Whether all instruction signatures matched.
        bool installed = false;               ///< Callbacks already registered.
        std::atomic<unsigned> reach = 1;      ///< Multiplier sampled by the guest.
        foundry::GPointer<std::byte> storage; ///< Guest lifetime, retained across display reinitialization.
    };
}
