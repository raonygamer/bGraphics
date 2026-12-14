#pragma once

#include <graphics/scene/Camera.hpp>
#include <graphics/scene/Level.hpp>
#include <runner/Context.hpp>
#include <runner/render/PassObserver.hpp>

#include <atomic>
#include <filesystem>

namespace foundry
{
    struct ModContext;
}

/// Static scene ray queries and ambient occlusion.
namespace graphics::rt
{
    class Renderer;

    /// Destination of the full-screen composite.
    enum class Debug : std::uint32_t
    {
        Off,       ///< Darken the original picture.
        Geometry,  ///< Trace the static scene with one tint per unit.
        Alignment, ///< Compare raster depth against the closest ray hit.
        Occlusion  ///< Show the filtered visibility.
    };

    /// Parameters copied into each world marker on the title thread.
    struct Options
    {
        bool Enabled = false;      ///< Master switch.
        bool Occlusion = true;     ///< Trace the hemisphere above each surface.
        std::uint32_t Quality = 1; ///< Low through ultra.
        Debug View = Debug::Off;   ///< Diagnostic output.
        float Strength = 1.f;      ///< Darkness multiplier.
        float Radius = 1.5f;       ///< Query distance in world units.
    };

    /// Captures game state at the world boundary and dispatches on the playback thread.
    class Effect final : public runner::render::PassObserver
    {
    public:
        /// @param context Loader resources and lifetime-scoped hooks.
        explicit Effect(const foundry::ModContext& context);
        /// Drains queued markers and waits for the final submission before releasing device resources.
        ~Effect();
        /// @param options New title-thread preferences.
        void Configure(Options options);
        /// @return Whether this game revision and device support ray queries.
        bool Available() const noexcept;

    private:
        /// Records the world before first-person and interface geometry.
        void Capture();
        /// @param backend Playback backend after waiting on this frame's completion slot.
        /// @param frame Frame number in the title stream.
        void FrameBegin(runner::render::Backend& backend, const runner::render::FrameInfo& frame) override;
        /// @param backend Playback backend.
        /// @param pass Attachments at the marker.
        /// @param data Camera, settings and unit generation recorded on the title thread.
        void MarkedPass(runner::render::Backend& backend, const runner::render::PassInfo& pass, std::span<const std::byte> data) override;
        runner::Context& host;                ///< Owns the guest and recording threads.
        scene::Level level;                   ///< Checked snapshots of the two streaming slots.
        std::filesystem::path directory;      ///< Packaged shader modules.
        Options requested;                    ///< Settings on the title thread.
        std::uint32_t submitted = UINT32_MAX; ///< Last title tick submitted.
        std::uint64_t drawn = UINT64_MAX;     ///< Last frame accepted during playback.
        bool listening = false;               ///< Observer and game hook installed.
        std::atomic<bool> failed = { false }; ///< Permanent GPU initialization failure.
        std::unique_ptr<Renderer> renderer;   ///< Device state only used during playback.
    };
}
