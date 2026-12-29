#pragma once

#include <graphics/Export.hpp>

#include <graphics/raster/LightSet.hpp>
#include <graphics/scene/LightChange.hpp>

#include <span>
#include <vector>

namespace graphics::rt
{
    /// Recognizes the live lights of one frame in the next, so that stored light can follow them.
    class GRAPHICS_API LightFollower
    {
    public:
        using Vector = raster::LightSet::Vector; ///< Four shader components.

        /// @param lights Live lights of this frame, compared with those of the last call.
        /// @param stored Whether light stored in the previous frame can be reused. Without it nothing is compared.
        void Follow(const raster::LightSet& lights, bool stored);
        /// Forgets the previous frame.
        void Reset() noexcept;

        /// @return Volumes lit differently than in the previous frame.
        std::span<const scene::LightChange> GetChanges() const noexcept
        {
            return changes;
        }

        /// @return For each light of the previous frame, its radiance now over its radiance then and its place
        ///         now, counted from one. All zero for a light that went out.
        std::span<const Vector> GetHeirs() const noexcept
        {
            return heirs;
        }

    private:
        std::vector<scene::Emitter> sources;     ///< Lights of the previous frame.
        std::vector<std::uint64_t> keys;         ///< Their identities.
        std::vector<scene::LightChange> changes; ///< Result of the last comparison.
        std::vector<Vector> heirs;               ///< Result of the last comparison, by place in the previous frame.
        std::vector<bool> known;                 ///< Lights of this frame that the previous one had.
    };
}
