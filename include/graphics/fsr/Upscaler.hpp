#pragma once

#include <graphics/Export.hpp>

#include <graphics/fsr/History.hpp>
#include <graphics/fsr/Options.hpp>
#include <graphics/fsr/SkinMotion.hpp>
#include <graphics/gpu/Dispatch.hpp>
#include <runner/package/Path.hpp>

namespace graphics::fsr
{
    class Provider;

    /// One device's reconstruction resources. Called only on the playback thread.
    class GRAPHICS_API Upscaler
    {
    public:
        /// @param pass First valid view.
        /// @param directory Packaged compute programs.
        /// @param clampDepth Whether the renderer clamps depth at the clip planes.
        Upscaler(const gpu::Pass& pass, const runner::package::Path& directory, bool clampDepth);
        /// Waits for outstanding work at shutdown only.
        ~Upscaler();
        /// @param slot Completed renderer frame.
        /// @param idle True after a gap between world draws.
        void Retire(std::uint64_t slot, bool idle);
        /// @param pass World depth before first-person drawing.
        /// @param info Marked attachments.
        /// @param view Current camera.
        /// @param options User selections.
        /// @param channel Signal being reconstructed. Changing channels discards the previous image.
        void Capture(const gpu::Pass& pass, const foundry::host::render::PassInfo& info, const scene::Camera& view, Options options, std::uint32_t channel);
        /// @param backend Active playback backend.
        /// @param scene Colour and jitter at scene density.
        /// @param target Destination for interface drawing.
        /// @param poses Animated meshes recorded for this frame.
        /// @param provider Optional signed provider on supported platforms.
        /// @return Whether the output is ready.
        bool Resolve(foundry::host::render::Backend& backend, const foundry::host::render::SceneInfo& scene, const foundry::host::render::PassInfo& target, Provider* provider, scene::Poses& poses);

        /// @return Most recent scene signals. Only valid on the render thread.
        History* GetHistory() noexcept
        {
            return history.get();
        }

    private:
        gpu::Device device;                            ///< Physical limits and device memory.
        gpu::Dispatch programs;                        ///< Descriptors and pipelines.
        SkinMotion motion;                             ///< Per-instance skinned motion.
        std::vector<std::shared_ptr<History>> frames;  ///< Outstanding submissions.
        std::shared_ptr<History> history;              ///< Last temporal signal set.
        foundry::host::render::PassInfo captured = {}; ///< Earlier depth attachment this frame.
        scene::Camera camera = {};                     ///< Associated world transform.
        std::uint32_t previousChannel = 0;             ///< Source signal associated with the last reconstruction.
        Options selected;                              ///< Quality at capture.
    };
}
