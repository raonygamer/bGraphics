#pragma once

#include <graphics/scene/Emitter.hpp>

namespace runner::d3d::layout
{
    struct Light;
}

namespace graphics::raster
{
    /// World-space lights gathered from live effects and the title's device state.
    class LightSet
    {
    public:
        using Vector = scene::Camera::Vector; ///< Four shader components.
        std::vector<scene::Emitter> Sources;  ///< Deduplicated sources in observation order.

        /// @param light Enabled XDK light record.
        void Add(const runner::d3d::layout::Light& light);
        /// @param point World position and range.
        /// @param tint Normalized RGB and strength.
        void Add(const Vector& point, const Vector& tint);
        /// @param origin Base of a live flame effect.
        /// @param small Whether the template represents a small fire.
        /// @param time Simulation time in seconds, frozen with the game.
        void AddFire(Vector origin, bool small, float time);

    private:
        /// @param source Candidate emitter in world space.
        void Insert(scene::Emitter source);
    };
}
