#pragma once

#include <graphics/Export.hpp>

#include <cstdint>
#include <graphics/scene/Emitter.hpp>
#include <string_view>

namespace foundry::host::d3d::layout
{
    struct Light;
}

namespace graphics::raster
{
    /// World-space lights gathered from live effects and the title's device state.
    class GRAPHICS_API LightSet
    {
    public:
        using Vector = scene::Camera::Vector; ///< Four shader components.
        std::vector<scene::Emitter> Sources;  ///< Deduplicated sources in observation order.
        std::vector<std::uint64_t> Keys;      ///< Identity of each source, kept while the light moves or fades.
        std::vector<Vector> Plumes;           ///< Pivot and template size of each fireball whose sprites still burn.

        /// Empties the sources, their keys and the plumes.
        void Clear() noexcept;
        /// @param light Enabled XDK light record.
        /// @note RenderWare refills the device's light slots for each object, so a record is
        /// identified by its position: one that moves counts as a new light.
        void Add(const foundry::host::d3d::layout::Light& light);
        /// @param point World position and range.
        /// @param tint Normalized RGB and strength.
        /// @param track Identity of the particle track that follows the light.
        void Add(const Vector& point, const Vector& tint, std::uint32_t track);
        /// @param origin World-space tip of the player's weapon.
        /// @param size Current billboard half extent in weapon units.
        /// @param alpha Native stage opacity, from 0 to 255.
        void AddMuzzle(Vector origin, float size, unsigned alpha);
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
        /// Kind of source, which keeps the identities of different kinds apart.
        enum class Origin : std::uint8_t
        {
            Device = 1, ///< The title's enabled light record, at its position.
            Particle,   ///< A tracked cluster of additive sprites.
            Blast,      ///< A fireball's effect.
            Fire,       ///< A flame's effect.
            Muzzle      ///< The first-person billboard.
        };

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

        /// @param origin Kind of source.
        /// @param value Identity within its kind.
        /// @return Identity among all sources.
        static std::uint64_t Key(Origin origin, std::uint64_t value) noexcept;
        /// @param origin Kind of effect.
        /// @param pivot World pivot, which identifies an effect without a pool slot.
        /// @param slot Stable pool slot, or zero.
        /// @param start Scheduled playback time, which tells reuses of a slot apart.
        /// @return Identity of the effect's light while it plays.
        static std::uint64_t EffectKey(Origin origin, const Vector& pivot, std::uint32_t slot, float start) noexcept;
        /// @param origin Base of a live flame effect.
        /// @param name Particle template controlling the plume's extent.
        /// @param time Simulation time in seconds, frozen with the game.
        /// @param key Identity of the flame.
        void AddFire(Vector origin, std::string_view name, float time, std::uint64_t key);
        /// @param origin World pivot.
        /// @param scale Template size.
        /// @param age Elapsed simulation seconds.
        /// @param key Identity of the fireball.
        void AddBlast(Vector origin, float scale, float age, std::uint64_t key);
        /// @param point World position and range of a sprite's light.
        /// @return Whether the sprite is a puff of a fireball that already lights the scene, or has finished to.
        bool IsPuff(const Vector& point) const noexcept;
        /// @param source Candidate emitter in world space.
        /// @param key Identity of the light it describes.
        void Insert(scene::Emitter source, std::uint64_t key);
    };
}
