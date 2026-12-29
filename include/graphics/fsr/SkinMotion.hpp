#pragma once

#include <graphics/Export.hpp>

#include <graphics/fsr/Reconstruction.hpp>
#include <graphics/scene/Poses.hpp>
#include <runner/package/Path.hpp>

namespace graphics::fsr
{
    /// Reprojects the same animated triangle from two consecutive title frames.
    class GRAPHICS_API SkinMotion
    {
    public:
        /// @param owner Renderer device.
        /// @param slots Number of submissions in flight.
        /// @param directory Compiled skinning shaders.
        /// @param clampDepth Match the renderer's visibility of geometry crossing the near plane.
        SkinMotion(const gpu::Device& owner, std::uint32_t slots, const runner::package::Path& directory, bool clampDepth);
        /// Releases the pipeline after the upscaler has drained.
        ~SkinMotion();
        /// Resources belong to one device.
        SkinMotion(const SkinMotion&) = delete;
        /// GPU handles cannot be copied.
        SkinMotion& operator=(const SkinMotion&) = delete;
        /// @param slot Completed frame.
        /// @param idle Discard history when reconstruction has stopped.
        void Retire(std::uint64_t slot, bool idle);
        /// @param frame Current reconstruction inputs.
        /// @param scene Recording frame number.
        /// @param depth Resolved visibility depth.
        /// @param poses Session capture.
        /// @param reset First frame or discontinuity.
        void Record(const Reconstruction& frame, std::uint64_t scene, VkImageView depth, scene::Poses& poses, bool reset);

    private:
        struct Streams;
        struct Strip;
        struct Slot;
        /// @param pass Active renderer device.
        void Initialize(const gpu::Pass& pass);
        /// @param kind Vertex transformation and binding layout.
        /// @return Compiled velocity writer.
        VkPipeline CreatePipeline(scene::Animation kind) const;
        /// @param mesh Immutable indexed stream.
        /// @return Reusable GPU upload.
        std::shared_ptr<Streams> Upload(const std::shared_ptr<const scene::Skin>& mesh);
        const gpu::Device& device;                  ///< Device owned by the upscaler.
        runner::package::Path path;                 ///< Compiled modules.
        const bool depthClamp;                      ///< Same rasterization rule as the original colour pass.
        VkDescriptorSetLayout set = {};             ///< Depth and two palettes.
        VkPipelineLayout layout = {};               ///< Draw layout.
        std::array<VkPipeline, 3> pipelines = {};   ///< One velocity pipeline per animation layout.
        PFN_vkCmdBeginRenderingKHR begin = nullptr; ///< Dynamic rendering on the active device.
        PFN_vkCmdEndRenderingKHR end = nullptr;     ///< Returns command recording to reconstruction.
        std::vector<Slot> frames;                   ///< Bounds descriptor and stream lifetimes.
        std::vector<std::weak_ptr<Streams>> cache;  ///< Uploads referenced by in-flight draws.
        std::vector<scene::Instance> current;       ///< New poses.
        std::vector<scene::Instance> previous;      ///< Last accepted poses.
        bool failed = false;                        ///< Keep ordinary camera motion if initialization fails.
    };
}
