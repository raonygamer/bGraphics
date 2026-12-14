#pragma once
#include <graphics/fsr/History.hpp>
#include <graphics/fsr/Options.hpp>
#include <graphics/fsr/SkinMotion.hpp>
#include <graphics/gpu/Dispatch.hpp>

namespace graphics::fsr
{
    class Provider;

    /// One device's reconstruction resources. Called only on the playback thread.
    class Upscaler
    {
    public:
        /// @param pass First valid view.
        /// @param directory Packaged compute programs.
        Upscaler(const gpu::Pass& pass, const std::filesystem::path& directory);
        /// Waits for outstanding work at shutdown only.
        ~Upscaler();
        /// @param slot Completed renderer frame.
        /// @param idle True after a gap between world draws.
        void Retire(std::uint64_t slot, bool idle);
        /// @param pass World depth before first-person drawing.
        /// @param info Marked attachments.
        /// @param view Current camera.
        /// @param options User selections.
        void Capture(const gpu::Pass& pass, const runner::render::PassInfo& info, const scene::Camera& view, Options options);
        /// @param backend Active playback backend.
        /// @param scene Colour and jitter at scene density.
        /// @param target Destination for interface drawing.
        /// @param poses Animated meshes recorded for this frame.
        /// @param provider Optional signed provider on supported platforms.
        /// @return Whether the output is ready.
        bool Resolve(runner::render::Backend& backend, const runner::render::SceneInfo& scene, const runner::render::PassInfo& target, Provider* provider, scene::Poses& poses);

        /// @return Most recent scene signals. Only valid on the render thread.
        const History* GetHistory() const noexcept
        {
            return history.get();
        }

    private:
        /// Saved world depth for comparison with the completed foreground.
        struct Snapshot
        {
            gpu::Image World;            ///< Depth before first-person geometry.
            runner::render::Extent Size; ///< Image extent.
        };

        /// Keeps referenced images until their queue slot is reused.
        struct Pending
        {
            std::shared_ptr<Snapshot> Depth;  ///< Captured world.
            std::shared_ptr<History> Signals; ///< Current signal set.
        };

        gpu::Device device;                     ///< Physical limits and device memory.
        gpu::Dispatch programs;                 ///< Descriptors and pipelines.
        SkinMotion motion;                      ///< Per-instance skinned motion.
        std::vector<Pending> frames;            ///< Outstanding submissions.
        std::shared_ptr<Snapshot> world;        ///< Last raster size.
        std::shared_ptr<History> history;       ///< Last temporal signal set.
        runner::render::PassInfo captured = {}; ///< Earlier depth attachment this frame.
        scene::Camera camera = {};              ///< Associated world transform.
        Options selected;                       ///< Quality at capture.
    };
}
