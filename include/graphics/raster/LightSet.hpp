#pragma once

#include <graphics/scene/Emitter.hpp>
#include <string_view>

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
        /// Lights one burst directly from its simulation age, including outside the camera.
        /// @param origin World position of the effect.
        /// @param name Fixed-width template name, without trailing padding.
        /// @param age Seconds since playback began.
        /// @note The level dictionaries also use EX_ for dust, glass and shrapnel.
        /// Only fireball templates produce this light.
        void AddExplosion(Vector origin, std::string_view name, float age);
        /// @param origin Base of a live flame effect.
        /// @param small Whether the template represents a small fire.
        /// @param time Simulation time in seconds, frozen with the game.
        void AddFire(Vector origin, bool small, float time);

    private:
        /// @param source Candidate emitter in world space.
        void Insert(scene::Emitter source);
    };
}
