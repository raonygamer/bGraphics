#pragma once

#include <graphics/rt/Options.hpp>
#include <graphics/rt/Submission.hpp>
#include <graphics/scene/Camera.hpp>

namespace graphics::rt
{
    /// Playback-only static world ray queries, temporal accumulation and edge-aware filtering.
    class Renderer
    {
    public:
        /// @param pass First marked pass on the renderer.
        /// @param path Shader module directory.
        Renderer(const gpu::Pass& pass, const std::filesystem::path& path);
        /// Waits only at unload, before the last device objects are destroyed.
        ~Renderer();
        /// @param slot Completion slot recycled by the backend.
        /// @param idle Whether the world is no longer being submitted.
        /// @return True once every command from the last active frame has completed.
        bool Retire(std::uint64_t slot, bool idle);
        /// @param pass Vulkan command recording scope.
        /// @param info Dimensions and frame identifier.
        /// @param camera Current world and projection transforms.
        /// @param options Active user preferences.
        /// @param data World meshes captured for this frame.
        void Record(const gpu::Pass& pass, const runner::render::PassInfo& info, const scene::Camera& camera, const Options& options, const scene::Geometry& data);

    private:
        std::uint32_t lastSlot = UINT32_MAX; ///< Most recent use. Empty after its completion fence.
        RayDevice device;                    ///< Dispatch functions and immutable limits.
        Programs programs;                   ///< Lazily created pipelines.
        std::deque<Submission> frames;       ///< Transient references retained until the renderer reuses that slot.
        std::shared_ptr<World> world;        ///< Rebuilt only when a unit changes.
        std::shared_ptr<Signals> targets;    ///< Reused frame history and working images.
    };
}
