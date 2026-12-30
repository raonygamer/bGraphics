#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Capture.hpp>
#include <graphics/gpu/Timer.hpp>
#include <graphics/raster/LightSet.hpp>
#include <graphics/rt/LightFollower.hpp>
#include <graphics/rt/Options.hpp>
#include <graphics/rt/Submission.hpp>
#include <graphics/scene/Camera.hpp>

#include <thread>

namespace graphics::rt
{
    /// Playback-only world ray queries, temporal accumulation and edge-aware filtering.
    class GRAPHICS_API Renderer
    {
    public:
        /// @param pass First marked pass on the renderer.
        /// @param path Shader module directory.
        Renderer(const gpu::Pass& pass, const runner::package::Path& path);
        /// Waits only at unload, before the last device objects are destroyed.
        ~Renderer();
        /// @param options Initial lighting preferences copied for the compiler before any world pass.
        void Prepare(Options options);
        /// @param slot Completion slot recycled by the backend.
        /// @param idle Whether the world is no longer being submitted.
        /// @return True once every command from the last active frame has completed.
        bool Retire(std::uint64_t slot, bool idle);
        /// @param backend Renderer providing a surface snapshot for the volume integral.
        /// @param pass Vulkan command recording scope.
        /// @param info Dimensions and frame identifier.
        /// @param camera Current world and projection transforms.
        /// @param options Active user preferences.
        /// @param data World meshes captured for this frame.
        /// @param poses Animated draw data shared with reconstruction.
        /// @param lights Local sources at the current world boundary.
        /// @param lens Original projection before subpixel jitter.
        void Record(foundry::host::render::Backend& backend, gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Camera& camera, const Options& options, const scene::Geometry& data, scene::Poses& poses, const scene::Camera::Vector& lens, const raster::LightSet& lights);

        /// Selects where the next recording copies its signals.
        ///
        /// @param target Capture of this frame, or null to copy nothing.
        void SetCapture(gpu::Capture* target) noexcept
        {
            capture = target;
        }

        /// Resolves a lighting diagnostic again after the title's translucent effects.
        /// @param backend Playback backend for the original attachments.
        /// @param scene Colour source before the interface and reconstruction.
        void BeforeInterface(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene);

        /// @param pass Same submission after a deferred first-person draw.
        /// @param info Attachments containing the late model and its stencil.
        /// @param relight Replace the model's original illumination.
        /// @param reflect Include its reflective materials.
        void Foreground(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, bool relight, bool reflect);

    private:
        /// Lighting fields owned by the current submission, valid through the interface boundary.
        struct Diagnostic
        {
            foundry::host::render::PassInfo Source = {}; ///< Original depth and colour attachment identities.
            const gpu::Image* Guides = nullptr;          ///< Surface or volume guide at the selected frame index.
            const gpu::Image* Signal = nullptr;          ///< Filtered light before the game's later passes.
            const gpu::Image* Sun = nullptr;             ///< Sun visibility at every pixel, when traced there.
            const gpu::Image* BeamSpan = nullptr;        ///< Lit segment of each finite scattering ray.
            bool Air = false;                            ///< Whether to use the scattering resolve.
        };

        Diagnostic diagnostic; ///< Empty outside lighting inspection.
        /// @param pass Active device recording.
        /// @param frame Completed slot to prepare.
        /// @param options Selected tracing mode and search radius.
        void PrepareVisibility(const gpu::Pass& pass, Submission& frame, const Options& options);
        /// @param pass Active recording and attachments.
        /// @param info Identifier and viewport of the world pass.
        /// @param frame Resources retained until queue completion.
        /// @param camera Current jittered view.
        /// @param prior Sampled view for histories verified to be one frame old.
        /// @param fixedView Whether the temporal samples share a camera and unjittered lens.
        /// @param options Lighting and quality selections.
        /// @param data Resident meshes and light fixtures.
        /// @param lights Emitters captured from the game.
        /// @param mask Foreground and material stencil, if available.
        /// @return Current diffuse history for compatible hemisphere samples.
        const gpu::Image* Illuminate(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, Submission& frame, const scene::Camera& camera, const scene::Camera& prior, bool fixedView, const Options& options, const scene::Geometry& data, const raster::LightSet& lights, VkImageView mask);
        /// Traces occlusion and the sun at every pixel and filters them as one signal.
        ///
        /// @param pass Active recording and attachments.
        /// @param info Identifier of the world pass.
        /// @param frame Slot whose Joint storage receives both.
        /// @param camera Current jittered view.
        /// @param prior Previous view for a valid history.
        /// @param options Occlusion settings.
        /// @param data Generations of the meshes and lights.
        /// @param steady Whether the previous frame's sun is this one.
        /// @param mask Foreground and material stencil.
        /// @return The sun's filtered visibility.
        const gpu::Image* FilterJointly(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, Submission& frame, const scene::Camera& camera, const scene::Camera& prior, const Options& options, const scene::Geometry& data, bool steady, VkImageView mask);
        /// Adds in-scattered light after the last surface operation.
        /// @param backend Renderer that finished the surface lighting.
        /// @param info Destination world attachments.
        /// @param frame Slot retaining the integrated volume.
        /// @param mask Foreground stencil, if available.
        void DrawAir(foundry::host::render::Backend& backend, const foundry::host::render::PassInfo& info, Submission& frame, VkImageView mask);
        /// Copies a finished signal when this frame is being captured.
        ///
        /// @param pass Recording scope outside rendering.
        /// @param name Pass and role.
        /// @param image Signal in general layout.
        void Keep(const gpu::Pass& pass, std::string_view name, const gpu::Image& image);
        /// @param commands Recording continuing the current slot.
        /// @param label Work recorded since the preceding mark.
        void Mark(VkCommandBuffer commands, std::string_view label);
        std::array<std::array<scene::Camera::Vector, 2>, 8> wind = {}; ///< Wind bounds since each tile last refreshed.
        LightFollower lightFollower;                                   ///< Live lights at the last lighting dispatch.
        std::shared_ptr<ReflectionField> reflections;                  ///< Single-sample hit history, when caching is available.
        scene::Camera lastCamera = {};                                 ///< Sampled view shared by histories from the preceding frame.
        scene::Camera::Vector lastLens = {};                           ///< Last projection before temporal sampling.
        scene::Camera::Vector reflectionEye = {};                      ///< Last candidate eye, including frames that bypassed the cache.
        scene::Camera::Vector reflectionAxis = {};                     ///< View direction at the last candidate frame.
        std::shared_ptr<gpu::Image> radiance;                          ///< Per-sample specular radiance before roughness filtering.
        VkExtent2D radianceSize = {};                                  ///< Size of the stacked sample planes.
        bool radianceFailure = false;                                  ///< Avoid retrying a failed allocation at the same size.
        bool reflectionFailure = false;                                ///< Keep using direct rays after an allocation failure.
        std::shared_ptr<LightField> surface;                           ///< Direct and indirect lighting history.
        std::shared_ptr<LightField> air;                               ///< Scattering history.
        bool cacheFailed = false;                                      ///< Use full tracing after an allocation failure until the mode changes.
        std::vector<scene::Instance> instances;                        ///< Temporary snapshot taken before reconstruction consumes poses.
        scene::PaneVertices panes;                                     ///< Reusable frame handoff for transparent receivers.
        scene::Actors actors;                                          ///< Reused CPU geometry and receiver cells.
        std::shared_ptr<gpu::Buffer> visibility;                       ///< Static visibility for this exact world and radius.
        float reach = 0;                                               ///< Query distance used to populate the cache.
        std::uint64_t revision = 0;                                    ///< Stream generation of cached samples.
        std::uint32_t lastSlot = UINT32_MAX;                           ///< Most recent use. Empty after its completion fence.
        RayDevice device;                                              ///< Dispatch functions and immutable limits.
        std::unique_ptr<gpu::Timer> timer;                             ///< Created when timing is first requested, kept while queries may be in flight.
        bool timing = false;                                           ///< Whether the current slot records timestamps.
        gpu::Capture* capture = nullptr;                               ///< Borrowed while its frame is recorded.
        Programs programs;                                             ///< Lazily created pipelines.
        std::deque<Submission> frames;                                 ///< Transient references retained until the renderer reuses that slot.
        std::shared_ptr<World> world;                                  ///< Rebuilt only when a unit changes.
        std::shared_ptr<Signals> targets;                              ///< Reused frame history and working images.
        std::shared_ptr<JointSignals> joint;                           ///< The same where occlusion and the sun share a filter, otherwise null.
        std::jthread compiler;                                         ///< Owns the program cache until the first recording or shutdown.
    };
}
