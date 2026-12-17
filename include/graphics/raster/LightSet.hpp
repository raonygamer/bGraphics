#pragma once

#include <cstdint>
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
        /// Start one recording pass, keeping the tails of recently observed blasts.
        /// @param level Active mission, independent of streamed units.
        /// @param time Simulation time in seconds.
        void BeginEffects(unsigned level, float time);
        /// Emit the remaining tails after observing all three live lists.
        void EndEffects();
        /// Collects the same emitters from transient, attached and placed effects.
        /// @param origin World pivot of the effect.
        /// @param name Fixed-width template name, possibly padded after a null.
        /// @param start Scheduled playback time in seconds.
        /// @param time Current simulation time in seconds.
        /// @param slot Stable pool slot for the active pass, or zero for an instantaneous observation.
        /// @return Whether the effect is lighting its surroundings.
        bool AddEffect(Vector origin, std::string_view name, float start, float time, std::uint32_t slot = 0);

    private:
        /// Copy of a fireball independent of its sprite allocation.
        struct Blast
        {
            Vector Origin;      ///< Last observed world pivot.
            std::uint32_t Slot; ///< Opaque identifier, never dereferenced.
            float Start;        ///< Distinguishes reuse of a particle slot.
            float Scale;        ///< Template size.
            bool Visible;       ///< Already emitted in this pass.
        };

        std::vector<Blast> blasts; ///< Short-lived records on the recording thread only.
        unsigned mission = 0;      ///< Level owning the effect clock.
        float clock = 0;           ///< Simulation time at the start of collection.

        /// @param origin Base of a live flame effect.
        /// @param name Particle template controlling the plume's extent.
        /// @param time Simulation time in seconds, frozen with the game.
        void AddFire(Vector origin, std::string_view name, float time);
        /// @param origin World pivot.
        /// @param scale Template size.
        /// @param age Elapsed simulation seconds.
        void AddBlast(Vector origin, float scale, float age);
        /// @param source Candidate emitter in world space.
        void Insert(scene::Emitter source);
    };
}
