#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/LightBuffer.hpp>

#include <graphics/rt/LiveScene.hpp>
#include <graphics/rt/Programs.hpp>

namespace graphics::rt
{
    struct Signals;
    struct JointSignals;
    struct LightField;
    struct ReflectionField;

    /// Pass resources indexed as in the original effect shaders. Missing entries are unused by that program.
    struct Inputs
    {
        const gpu::Image* Guides = nullptr;   ///< Surface direction and depth.
        const gpu::Image* Previous = nullptr; ///< Previous surface.
        const gpu::Image* Signal = nullptr;   ///< Incoming signal.
        const gpu::Image* History = nullptr;  ///< Integrated visibility or per-pixel refinement.
        const gpu::Image* Moments = nullptr;  ///< Running statistics.
        const gpu::Image* Output = nullptr;   ///< First UAV.
        VkImageView Mask = VK_NULL_HANDLE;    ///< Resolved stencil for late actor tracing.
        const gpu::Image* Second = nullptr;   ///< Second UAV.
        VkBuffer Reservoirs = VK_NULL_HANDLE; ///< Direct light sample banks.
        VkBuffer Probes = VK_NULL_HANDLE;     ///< Optional world-space irradiance table.
        const gpu::Image* Third = nullptr;    ///< Additional signal or diagnostic UAV.
    };

    /// Descriptor sets and constant allocations recycled with one of the renderer's completion slots.
    class GRAPHICS_API Submission
    {
    public:
        /// @param device Device owning the frame's resources.
        /// @param programs Descriptor layout owner.
        Submission(const RayDevice& device, Programs& programs);
        /// Releases all descriptors after the slot's last use.
        ~Submission();
        /// @param data Constant buffer content copied before submission.
        /// @param index Aligned block in the persistently mapped allocation.
        void Write(std::span<const std::byte> data, std::uint32_t index);
        /// @param pass Current pass and attachment views.
        /// @param stage Program owning this set of bindings.
        /// @param inputs Sampled and storage views.
        /// @param step Constant index of the wavelet iteration.
        /// @param replay Bind the last diagnostic resolve after translucent effects in its own set.
        /// @return Set for one dispatch or draw in this submission.
        VkDescriptorSet Bind(const gpu::Pass& pass, Stage stage, const Inputs& inputs, std::uint32_t step = 0, bool replay = false);
        /// Recovers transient storage after bRunner's completion fence.
        void Reset();
        std::unique_ptr<LiveScene> Models;                    ///< Per-slot acceleration storage, only in full or cached mode.
        VkAccelerationStructureKHR Combined = VK_NULL_HANDLE; ///< Set only after a combined build this frame.
        std::shared_ptr<gpu::Buffer> Visibility;              ///< World samples retained until this dispatch retires.
        std::unique_ptr<gpu::Buffer> Nearby;                  ///< Two-metre cells in reach of moving geometry.
        std::shared_ptr<World> Geometry;                      ///< Keeps both acceleration levels alive.
        static constexpr std::uint32_t WaveletSteps = 5;      ///< Most occlusion wavelet iterations, each with its own set and step block.
        static constexpr std::uint32_t SunSteps = 3;          ///< Wavelet iterations of the sun sampled over its disk.
        static constexpr std::uint32_t SunBlock = 7;          ///< Effect constants of that sun's filter, after the last wavelet step.
        static constexpr std::uint32_t LightingBlock = 8;     ///< Follows the sun's filter constants.
        static constexpr std::uint32_t LightingBytes = 384;   ///< Space for emitters and dynamic bounds.
        std::unique_ptr<gpu::LightBuffer> Lights;             ///< Static tree and dynamic source records in this slot.
        std::shared_ptr<gpu::Image> Radiance;                 ///< Unfiltered specular signal referenced by pending commands.
        std::shared_ptr<ReflectionField> Reflections;         ///< Reflection hit records referenced by pending commands.
        std::shared_ptr<LightField> Surface;                  ///< Illumination on opaque geometry.
        const gpu::Image* CellGuide = nullptr;                ///< This frame's lighting cell surfaces, owned by Surface.
        const gpu::Image* CellLight = nullptr;                ///< Exact direct light of those cells, owned by Surface.
        const gpu::Image* Receivers = nullptr;                ///< This frame's visible surface at every pixel, owned by Surface.
        std::shared_ptr<LightField> Air;                      ///< Visibility along camera rays.
        std::shared_ptr<Signals> Targets;                     ///< History and scratch images referenced by this submission.
        std::shared_ptr<JointSignals> Joint;                  ///< The same for occlusion and the sun filtered together.
        std::deque<gpu::Buffer> Scratch;                      ///< Temporary acceleration build storage.

    private:
        static constexpr std::uint32_t MaxSets = static_cast<std::uint32_t>(Stage::Fullscreen) + WaveletSteps + SunSteps - 1; ///< Each wavelet iteration after the first, and one diagnostic replay.
        const RayDevice& rayDevice;                                                                                           ///< Device samplers shared by all slots.
        VkDevice owner;                                                                                                       ///< Renderer device.
        VkDescriptorPool pool = VK_NULL_HANDLE;                                                                               ///< All sets allocated once.
        std::array<VkDescriptorSet, MaxSets> sets = {};                                                                       ///< One per operation.
        VkDeviceSize stride;                                                                                                  ///< Uniform offset alignment for this physical device.
        gpu::Buffer constants;                                                                                                ///< View, effect, wavelet steps and illumination.
    };
}
