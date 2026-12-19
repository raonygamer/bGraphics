#pragma once

#include <array>
#include <cstdint>
#include <vector>

/// Frame-exact camera playback and frame recording, for comparing builds of bGraphics.
namespace recorder
{
    /// Viewpoint in world space.
    struct Pose
    {
        std::array<float, 3> Position = {}; ///< Eye, in metres.
        float Heading = 0;                  ///< Radians from +Z towards +X.
        float Pitch = 0;                    ///< Radians above the horizon.
    };

    /// A camera path through a stage, divided into equal steps of world time, each shown for a fixed number of frames.
    ///
    /// Shown for one frame each, the steps make the picture a player sees in motion. Shown for many, with the last ones
    /// averaged, they make the settled picture of the same views at the same world times. Both start with the stage, whose
    /// world takes one tick a step from there on.
    struct Track
    {
        /// Role of one rendered frame.
        struct Frame
        {
            std::uint32_t Tick = 0; ///< World ticks since the stage began.
            std::uint32_t Step = 0; ///< Position along the path.
            bool Advance = false;   ///< Whether the world moves on to this tick in this frame.
            bool Aim = false;       ///< Whether the path holds the camera.
            bool Fire = false;      ///< Whether the trigger is held.
            bool Record = false;    ///< Whether the frame counts towards the step's picture.
            bool Last = false;      ///< Whether it completes that picture.
        };

        static constexpr std::uint32_t MaxAverage = 256; ///< Frames whose eight-bit sum fits sixteen bits.
        static constexpr std::uint32_t AimTicks = 60;    ///< Ticks before the path's start from which the camera is held at its first pose.

        std::vector<Pose> Keys;     ///< Poses spread evenly over the steps, at least one.
        std::uint32_t Lead = 900;   ///< Ticks from the stage's beginning to the path's.
        std::uint32_t Fire = 0;     ///< Last ticks of the lead the trigger is held for.
        std::uint32_t Settle = 120; ///< Frames at the first pose, with the world held still, before the path starts.
        std::uint32_t Steps = 1;    ///< Pictures to record.
        std::uint32_t Hold = 1;     ///< Frames shown at each step.
        std::uint32_t Average = 1;  ///< Last frames of each step averaged into its picture.

        /// @return Whether every count and pose can be played.
        bool IsValid() const noexcept;
        /// @return Rendered frames from the stage's beginning to the path's end.
        std::uint32_t GetFrameCount() const noexcept;
        /// @param index Frame since the stage's beginning, below GetFrameCount().
        /// @return What to do in it.
        Frame GetFrame(std::uint32_t index) const noexcept;
        /// @param step Position along the path, below Steps.
        /// @return Viewpoint interpolated linearly between the keys. Headings are taken as given, without wrapping.
        Pose GetPose(std::uint32_t step) const noexcept;
    };
}
