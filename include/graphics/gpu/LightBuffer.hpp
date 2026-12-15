#pragma once

#include <graphics/gpu/Resources.hpp>
#include <graphics/scene/Level.hpp>

namespace graphics::gpu
{
    /// One completion slot's resident beam and light trees, followed by live emitters and changed spheres.
    class LightBuffer
    {
    public:
        /// @param device Allocator and storage range limit.
        /// @param level Immutable resident units or null during a transition.
        /// @param sources Live emitters for this pass.
        /// @param changes Old and new volumes whose illumination must be refreshed.
        /// @param beams Optional tree of atmospheric gradients for the scattering pass.
        /// @return Number of records before the change list.
        unsigned Update(const Device& device, const scene::Geometry* level, std::span<const scene::Emitter> sources, std::span<const scene::Camera::Vector> changes = {}, std::span<const scene::Emitter> beams = {});

        /// @return Current buffer or null when no lights have been allocated.
        VkBuffer Get() const noexcept
        {
            return storage.Handle;
        }

    private:
        Buffer storage;                      ///< Persistently mapped until the slot is retired.
        std::uint64_t revision = UINT64_MAX; ///< Streaming revision already uploaded.
        std::size_t prefix = 0;              ///< Bytes occupied by the beam tree in this slot.
    };
}
