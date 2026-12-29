#pragma once

#include <recorder/FrameWriter.hpp>
#include <recorder/Track.hpp>

#include <foundry/Mod.hpp>
#include <foundry/debug/http/ModCommand.hpp>
#include <foundry/host/render/PassObserver.hpp>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace black
{
    struct GameCamera;
    struct GameTimer;
    struct WeaponInstance;
}

namespace recorder
{
    /// Plays a camera track through a stage and records the frames it shows.
    ///
    /// From the first frame of the stage started next, the title thread gives the world equal ticks, each with random
    /// numbers of its own, and holds the trigger and the camera when the track says so. What burns, flickers and flies at a
    /// tick is then the same in every recording, however fast a build draws. Playback copies the marked frames as they are
    /// presented, after every mod loaded before this one has drawn.
    class Recorder final : foundry::host::render::PassObserver
    {
    public:
        /// @param context Runner, hooks and data folder of this mod.
        explicit Recorder(const foundry::ModContext& context);
        /// Waits for playback to leave the observer.
        ~Recorder();
        Recorder(const Recorder&) = delete;
        Recorder& operator=(const Recorder&) = delete;

    private:
        /// Track in progress, on the title thread.
        struct Playback
        {
            Track Path; ///< Camera path and frame counts.
            /// World time at the last update before the stage, infinite without a world.
            ///
            /// The clock of a new stage starts over, which tells it from the one it replaces.
            std::optional<float> Elapsed = std::numeric_limits<float>::infinity(); ///< Cleared on the clock reset, before the unit is ready.
            std::uint32_t TitleFrame = 0;                                          ///< Game frame of the last update.
            std::optional<std::uint32_t> Index;                                    ///< Frame since the stage's beginning, none before it.
            std::optional<std::uint32_t> Marked;                                   ///< Last frame sent to playback.

            /// @return Role of the current frame, empty before the stage begins.
            Track::Frame GetFrame() const noexcept
            {
                return Index ? Path.GetFrame(*Index) : Track::Frame();
            }
        };

        /// Role of a frame, sent to playback within its commands.
        struct Mark
        {
            std::uint64_t Recording = 0; ///< Serial of the request the frame belongs to.
            std::uint32_t Last = 0;      ///< Nonzero when it completes a picture.
        };

        /// Copy waiting for the device.
        struct Copy
        {
            std::uint64_t Recording = 0;                   ///< Request it belongs to.
            std::uint64_t Frame = 0;                       ///< Backend frame that records it.
            std::uint32_t Slots = 0;                       ///< Frames in flight at most.
            bool Last = false;                             ///< Whether it completes a picture.
            std::unique_ptr<graphics::gpu::Buffer> Texels; ///< Destination.
        };

        /// Moves the track on with the world's clock.
        ///
        /// @param timer Clock whose update has just returned. Ignored unless it is the world's.
        void Tick(const black::GameTimer& timer);
        /// Gives the game its measured time back.
        void Stop();
        /// @param weapon Weapon about to update.
        /// @param trigger Whether the player holds its trigger.
        /// @return Whether the track does, for the player's weapon, and the trigger as given for any other.
        std::uint32_t PullTrigger(const black::WeaponInstance& weapon, std::uint32_t trigger) const;
        /// @param camera Camera the game has just updated.
        void PinCamera(black::GameCamera& camera);
        /// Marks the frame before its first world list.
        void MarkFrame();
        /// @param command Request with the track, which starts with the next stage.
        /// @return Acknowledgement.
        foundry::debug::http::JSON Play(const foundry::debug::http::Command& command);
        /// @return Progress of the latest request.
        foundry::debug::http::JSON Describe() const;
        /// @param reason First failure of the current request.
        void Fail(std::string reason);

        void MarkedPass(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& pass, std::span<const std::byte> data) override;
        void Present(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& frame) override;
        void FrameBegin(foundry::host::render::Backend& backend, const foundry::host::render::FrameInfo& frame) override;

        foundry::host::Context& host;                           ///< Renderer and title.
        std::filesystem::path directory;                        ///< Folder of the recordings.
        std::optional<Playback> playback;                       ///< Title thread only.
        std::optional<std::pair<std::uint64_t, Mark>> pending;  ///< Frame and role of the latest mark, playback thread only.
        std::deque<Copy> copies;                                ///< In recording order, playback thread only.
        mutable std::mutex lock;                                ///< Guards the request below.
        std::filesystem::path path;                             ///< File of the request.
        std::shared_ptr<FrameWriter> writer;                    ///< Opened by the first recorded frame.
        std::uint64_t recording = 0;                            ///< Serial of the latest request.
        std::uint32_t expected = 0;                             ///< Pictures it makes.
        std::string error;                                      ///< First failure, empty while all is well.
        std::optional<foundry::debug::http::ModCommand> play;   ///< Starts a request.
        std::optional<foundry::debug::http::ModCommand> status; ///< Reports on it.
    };
}
