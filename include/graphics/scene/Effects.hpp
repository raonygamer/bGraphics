#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <foundry/GPointer.hpp>
#include <foundry/debug/http/ModCommand.hpp>
#include <foundry/host/Context.hpp>
#include <foundry/host/nv2a/GPU.hpp>
#include <graphics/fsr/Options.hpp>
#include <graphics/gpu/Capture.hpp>
#include <graphics/raster/Options.hpp>
#include <graphics/rt/Options.hpp>
#include <graphics/scene/Camera.hpp>
#include <graphics/scene/GeometryQueue.hpp>
#include <graphics/scene/Level.hpp>
#include <graphics/scene/Poses.hpp>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>

namespace black
{
    struct ParticleSystem;
}

namespace foundry
{
    struct ModContext;
}

namespace graphics::assets
{
    class MaterialLibrary;
}

namespace graphics::raster
{
    class Bloom;
    class Renderer;
    class Surfaces;
}

/// Static scene ray queries and ambient occlusion.
namespace graphics::rt
{
    class Renderer;

}

namespace graphics::fsr
{
    class Upscaler;
    class Provider;
    class Generation;

    namespace windows
    {
        class Generation;
    }
}

namespace graphics::scene
{
    /// Captures game state at the world boundary and dispatches on the playback thread.
    class GRAPHICS_API Effects final : public foundry::host::nv2a::SceneObserver
    {
    public:
        /// @param context Loader resources and lifetime-scoped hooks.
        /// @param sets Unlit texture sets for relit models.
        Effects(const foundry::ModContext& context, const assets::MaterialLibrary& sets);
        /// Drains queued markers and waits for the final submission before releasing device resources.
        ~Effects();
        /// @param options New title-thread preferences.
        /// @param beams Whether to retain the original additive shafts.
        void Configure(rt::Options options, bool beams);

        /// @return Whether this release has a verified additive draw hook.
        bool CanHideBeams() const noexcept
        {
            return beamHook;
        }

        /// @param options Raster preferences for the next frame.
        void Configure(raster::Options options);

        /// @return Whether depth-based passes are supported.
        bool CanShade() const noexcept
        {
            return listening && !rasterFailed.load(std::memory_order_relaxed);
        }

        /// @param options Temporal reconstruction preferences.
        void Configure(fsr::Options options);
        /// @return Support for temporal reconstruction on the active device.
        bool CanReconstruct() const noexcept;

        /// @return Whether the active device offers the signed FSR 4 provider.
        bool HasFSR4() const noexcept
        {
            return fourth.load(std::memory_order_relaxed);
        }

        /// @return Whether the SDK and independent presentation queues are available.
        bool CanGenerate() const noexcept
        {
            return generationAvailable.load(std::memory_order_relaxed) && CanReconstruct();
        }

        /// @return Whether this game revision and device support ray queries.
        bool Available() const noexcept;

    private:
        /// @param backend Renderer supplying the device for provider discovery.
        /// @param pass Attachment available after the first pass ends.
        void PassEnd(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& pass) override;
#ifdef _WIN32
        std::unique_ptr<fsr::Provider> provider;             ///< Signed Windows libraries outlive all frame slots.
        std::unique_ptr<fsr::windows::Generation> alternate; ///< Signed provider for unsupported presentation surfaces.
#endif
        /// @param backend Renderer supplying the composed colour target.
        /// @param frame Final image before presentation.
        void Present(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& frame) override;
        std::unique_ptr<fsr::Generation> generation;       ///< Presentation functions retained until observer removal.
        std::atomic<bool> generationAvailable = { false }; ///< Availability of accelerated presentation.
        std::atomic<bool> generationRequested = { false }; ///< Presentation choice for the next frame.
        std::atomic<bool> fourth = { false };              ///< Device capability published to the title thread.
        /// Subscribes only when a feature needs world draw data.
        void UpdateCapture();
        /// @param registers Current cutout texture and vertex stream.
        /// @return Shared coverage of a non-resident draw, or null for an unsupported or already captured surface.
        std::shared_ptr<const Opacity> Coverage(const foundry::host::nv2a::Kelvin& registers) noexcept;
        /// @param registers Texture state on the recording thread.
        /// @return Small immutable mip for an opaque animated surface, or null if unavailable.
        std::shared_ptr<const DiffuseMip> BaseColour(const foundry::host::nv2a::Kelvin& registers) noexcept;
        std::vector<std::byte> colourBytes;                                       ///< Scratch for a newly encountered base mip.
        std::array<std::array<std::shared_ptr<const DiffuseMip>, 4>, 32> colours; ///< Bounded recording-thread mip cache.
        std::atomic<bool> colourRequested = { false };                            ///< Capture diffuse mips for indirect and specular hits.
        std::array<std::weak_ptr<const Opacity>, 32> opacity;                     ///< Recording-thread references to active texture planes.
        scene::Poses poses;                                                       ///< Pose data retained across the two renderer queues.
        std::atomic<bool> actorsRequested = { false };                            ///< Capture opaque models for ray queries.
        std::atomic<bool> motionRequested = { false };                            ///< Capture animated draws for temporal reconstruction.
        std::atomic<bool> viewmodelRequested = { false };                         ///< Capture the first-person model for reflection and visibility rays.
        std::atomic<bool> classify = { false };                                   ///< Collect stencil and fog for screen-space effects.
        struct Marker;
        /// Classifies depth-writing scene geometry on the GPU thread.
        /// @param registers Current method registers.
        /// @param fragment Translated material state.
        /// @param call Scene draw to mark.
        void SceneDraw(const foundry::host::nv2a::Kelvin& registers, const foundry::host::shader::nv2a::FragmentShaderKey& fragment, foundry::host::render::DrawCall& call) noexcept override;
        /// Adds captured state to the world packet before it crosses the playback queue.
        /// @param bytes Settings and camera for this draw list.
        /// @return Packet including the fog and surface coverage for this view.
        std::span<const std::byte> RecordMarker(std::span<const std::byte> bytes) noexcept override;
        std::unique_ptr<raster::Surfaces> surfaces;   ///< Materials owned for the recording lifetime.
        raster::Environment atmosphere;               ///< GPU-thread observations since the previous marker.
        std::vector<std::byte> packet;                ///< Storage for a completed marker until the renderer copies it.
        bool deferred = false;                        ///< The current viewmodel follows the world lighting marker.
        std::atomic<bool> deferredFailed = { false }; ///< Preserve the original late materials if their pipeline fails.
        bool foreground = false;                      ///< Recording the viewmodel list, independent of world list order.
        bool observing = false;                       ///< Owns the GPU scene observer slot.
        /// @param actorsReady Whether all world actors have contributed to the depth target.
        void Capture(bool actorsReady);
        /// @param backend Playback backend after waiting on this frame's completion slot.
        /// @param frame Frame number in the title stream.
        void FrameBegin(foundry::host::render::Backend& backend, const foundry::host::render::FrameInfo& frame) override;
        /// @param backend Playback backend.
        /// @param pass Attachments at the marker.
        /// @param data Camera, settings and unit generation recorded on the title thread.
        void MarkedPass(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& pass, std::span<const std::byte> data) override;
        /// @param backend Playback backend with the final scene available.
        /// @param scene World target immediately before reconstruction or interface drawing.
        void BeforeInterface(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene) override;
        /// @param backend Active playback backend.
        /// @param source Scene before interface composition.
        /// @param target Interface render target.
        /// @return True when the scene stretch was replaced.
        bool ResolveScene(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& source, const foundry::host::render::PassInfo& target) override;
        /// Stops issuing temporal samples after a device failure.
        /// @param error Failure reported by the effect.
        void DisableReconstruction(const std::exception& error);
        foundry::host::Context& host;                                                ///< Owns the guest and recording threads.
        const assets::MaterialLibrary& library;                                      ///< Unlit texture sets for relit models.
        foundry::GPointer<foundry::GPointer<const black::ParticleSystem>> particles; ///< Slot loaded by the effects update.
        bool collecting = false;                                                     ///< Inside the draw list that submits title lights.
        std::vector<std::byte> outgoing;                                             ///< Marker followed by active title emitters.
        raster::LightSet playback;                                                   ///< Render thread copy of the current dynamic lights.
        raster::LightSet resolvedLights;                                             ///< Same light snapshot for both boundaries of a recorded frame.
        std::uint64_t resolvedFrame = UINT64_MAX;                                    ///< Recording frame owning the resolved lights.
        raster::LightSet enabled;                                                    ///< Active lights before the first-person pass.
        raster::Options shading;                                                     ///< Current raster settings.
        std::unique_ptr<raster::Bloom> bloom;                                        ///< Optical filter allocated only on demand.
        std::uint64_t bloomed = UINT64_MAX;                                          ///< Last use of the optical filter.
        bool replayFailed = false;                                                   ///< Retain the original in-pass diagnostics when a late resolve fails.
        bool bloomFailed = false;                                                    ///< Do not retry a failed optional pipeline every frame.
        std::unique_ptr<raster::Renderer> rasterizer;                                ///< Device resources for screen effects.
        std::uint64_t shaded = UINT64_MAX;                                           ///< Last frame with raster enhancements.
        std::atomic<bool> rasterFailed = { false };                                  ///< Raster programs failed to initialize.
        scene::Level level;                                                          ///< Checked snapshots of the two streaming slots.
        runner::package::Path directory;                                             ///< Packaged shader modules.
        fsr::Options reconstruction;                                                 ///< Temporal settings captured with the next camera.
        std::unique_ptr<fsr::Upscaler> upscaler;                                     ///< Playback state for the active frame slots.
        std::atomic<bool> unavailable = { false };                                   ///< Reconstruction failure on this device.
        std::atomic<bool> tracing = { false };                                       ///< Retain programs during pauses only while queries are enabled.
        GeometryQueue geometryQueue;                                                 ///< Shared ownership through the recording and playback markers.
        std::uint64_t diagnosticFrame = UINT64_MAX;                                  ///< Scene colour belongs to a diagnostic channel until the interface begins.
        std::shared_ptr<const Geometry> recordedLevel;                               ///< Pinned for all material draws on the recording thread.
        /// @return The immutable scene for the current title frame, or null outside a level.
        std::shared_ptr<const Geometry> CaptureLevel();
        bool glassHook = false;                     ///< Verified the point after the title submits its intact panes.
        bool beamHook = false;                      ///< Material dispatch and return sites verified.
        bool hideBeams = false;                     ///< Suppress matched streams in the current settings.
        std::uint32_t levelFrame = UINT32_MAX;      ///< Last capture shared by the world and both pass boundaries.
        std::mutex settingsMutex;                   ///< Protects the initial playback snapshot against a settings change.
        rt::Options requested;                      ///< Settings on the title thread.
        std::optional<Camera> worldCamera;          ///< Projection that produced the world depth buffer.
        std::uint32_t worldFrame = UINT32_MAX;      ///< Title tick that owns the captured projection.
        std::uint32_t viewFrame = UINT32_MAX;       ///< Title tick containing the most recent viewmodel list.
        std::uint32_t submittedActors = UINT32_MAX; ///< Last title tick with a completed actor list.
        std::uint32_t submitted = UINT32_MAX;       ///< Last title tick submitted.
        std::uint64_t reconstructed = UINT64_MAX;   ///< Last frame with temporal reconstruction requested.
        std::uint64_t traced = UINT64_MAX;          ///< Last frame using the acceleration structures.
        std::uint64_t drawn = UINT64_MAX;           ///< Last frame accepted during playback.
        /// Answers the debugger's `bgraphics.capture`.
        ///
        /// @param command Optional `name` of a new capture, otherwise asks for the last one's outcome.
        /// @return Progress, or the written surfaces.
        foundry::debug::http::JSON AnswerCapture(const foundry::debug::http::Command& command);
        std::filesystem::path captures;                                 ///< Folder of named captures.
        gpu::Capture capture;                                           ///< Surface copies, released after the renderer has waited on the device.
        std::optional<foundry::debug::http::ModCommand> captureCommand; ///< Debugger access, present while the observer runs.
        bool listening = false;                                         ///< Observer and game hook installed.
        std::atomic<bool> failed = { false };                           ///< Permanent GPU initialization failure.
        std::unique_ptr<rt::Renderer> renderer;                         ///< Device state only used during playback.
    };
}
