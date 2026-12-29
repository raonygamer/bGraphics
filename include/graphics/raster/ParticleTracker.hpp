#pragma once

#include <graphics/Export.hpp>

#include <graphics/raster/LightSet.hpp>

namespace graphics::raster
{
    /// Combines overlapping sprites and follows their world positions between observations.
    class GRAPHICS_API ParticleTracker
    {
    public:
        using Vector = LightSet::Vector; ///< Four components.

        /// @param position Centre and radius in metres.
        /// @param tint Colour and intensity of this observation.
        void Observe(Vector position, Vector tint) noexcept;
        /// @param seconds World time since the last camera.
        /// @param lights Selected light volumes for this view.
        void Resolve(float seconds, LightSet& lights);
        /// Discard live and pending observations at a camera discontinuity.
        void Reset() noexcept;

    private:
        /// Position, appearance and total weight of one cluster.
        struct Emitter
        {
            Vector Position; ///< World XYZ and radius.
            Vector Tint;     ///< Normalized RGB and scalar energy.
            float Weight;    ///< Summed intensity of overlapping quads.

            /// @param other Candidate observation.
            /// @return Squared distance within the shared radius, infinity outside.
            float Distance(const Emitter& other) const noexcept;
            /// @param other Current observation.
            /// @param factor Fraction to incorporate.
            void Blend(const Emitter& other, float factor) noexcept;
            /// @param energy Intensity to rank the emitter by.
            /// @return Light it gives its surroundings, in arbitrary units: the radiance times the area it reaches.
            float Output(float energy) const noexcept;
        };

        /// History retained for a single moving emitter.
        struct Track
        {
            Emitter Light;              ///< Filtered position and intensity.
            float Missing;              ///< Unseen duration in seconds.
            unsigned Observations;      ///< Frames contributing to this history.
            bool Matched;               ///< Claimed by one observation this frame.
            float Peak = 0;             ///< Energy retained from a bright, expanding burst.
            float Rise = 0;             ///< Seconds since the onset of the burst.
            std::uint32_t Identity = 0; ///< Key of the light it follows, unique among recent tracks.

            /// @param seconds Time elapsed between observations.
            /// @param lights Lights selected for both direct and scattered contributions.
            /// @return False once the light has faded out.
            bool Advance(float seconds, LightSet& lights);
            /// @return Light the track still gives, comparable to a cluster's.
            float Output() const noexcept;
        };

        std::array<Emitter, 128> clusters; ///< Observations since the previous world pass.
        std::array<Track, 128> tracks;     ///< Bounded history including fading lights.
        unsigned count = 0;                ///< Number of pending observations.
        unsigned live = 0;                 ///< Length of the active track prefix.
        std::uint32_t next = 0;            ///< Identity of the next track, never reused by a reset.
    };
}
