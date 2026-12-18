#pragma once

#include <foundry/Padding.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace black
{
    /// Bounding sphere of a node in a tree the title walks against the view.
    /// @note USA 0xD0510 reads the centre and radius at EAX before testing them against the planes in ESI; it
    ///       returns 0 outside, 2 inside, and 1 where the sphere crosses a plane.
    struct SphereNode
    {
        std::array<float, 3> Centre; ///< World position.
        float Radius;                ///< Extent around the centre.
    };

    /// Tree of objects the title draws when their spheres meet the view.
    /// @note USA 0xD1500 stores the frustum at EDI + 0x54, then the callback and its argument at + 0x60 and
    ///       + 0x64, which it calls for every leaf that is not outside.
    struct SphereTree
    {
        foundry::Padding<0x60> Unknown0; ///< Nodes and the frustum of the current walk.
        std::uint32_t Visit;             ///< Guest callback the current walk calls for each leaf.
    };

    static_assert(offsetof(SphereNode, Radius) == 0xC && offsetof(SphereTree, Visit) == 0x60);
}
