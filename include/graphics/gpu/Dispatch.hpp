#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Resources.hpp>

#include <array>
#include <filesystem>
#include <map>
#include <tuple>
#include <vector>

namespace graphics::gpu
{
    /// Descriptor indices follow the register shifts used to compile the effect.
    struct Binding
    {
        std::uint32_t Index;                            ///< Vulkan binding number.
        VkImageView View;                               ///< Single level for storage, full chain for sampling.
        VkImageLayout Layout = VK_IMAGE_LAYOUT_GENERAL; ///< Layout when the shader executes.
        VkDescriptorBufferInfo Storage = {};            ///< Optional structured storage in place of an image.
    };

    /// Output operation of the selected shader.
    enum class Output
    {
        Compute, ///< Image stores.
        Replace, ///< Replace the target with a fullscreen picture.
        Modulate ///< Multiply destination colour by the source alpha and add its RGB, retaining destination alpha.
    };

    /// Compiled compute programs and per-slot descriptor storage for one effect.
    class GRAPHICS_API Dispatch
    {
    public:
        /// @param device Device for all pipelines.
        /// @param folder Directory containing the shader modules.
        /// @param slots Number of renderer completion slots.
        /// @param linear Binding of the shared linear sampler.
        Dispatch(const Device& device, runner::package::Path folder, std::uint32_t slots, std::uint32_t linear = 1);
        /// Destroys pipelines after the last submission has drained.
        ~Dispatch();
        /// No shared ownership of handles.
        Dispatch(const Dispatch&) = delete;
        /// No assignment of device handles.
        Dispatch& operator=(const Dispatch&) = delete;

        /// Selects a completed slot and recycles its descriptor arena.
        /// @param pass Scope of the new frame.
        void Begin(const Pass& pass);
        /// Stages a constant block in the current completion slot.
        /// @param data Constant bytes in the shader's packing.
        /// @return Aligned uniform buffer slice.
        VkDescriptorBufferInfo Write(std::span<const std::byte> data);
        /// @param pass Borrowed command recording scope.
        /// @param shader Program name relative to the shader directory.
        /// @param groups Workgroup counts.
        /// @param images Sampled and writable bindings.
        /// @param first Frame constants at b0.
        /// @param second Optional program constants at b1.
        /// @param layers Z workgroups.
        void Run(const Pass& pass, std::string_view shader, VkExtent2D groups, std::initializer_list<Binding> images, VkDescriptorBufferInfo first, VkDescriptorBufferInfo second = {}, std::uint32_t layers = 1);
        /// @param pass Destination render target.
        /// @param shader Fragment program using texture register zero.
        /// @param source Sampled colour in general layout.
        void Present(const Pass& pass, std::string_view shader, VkImageView source);
        /// @param pass Render target and command scope.
        /// @param shader Fragment program name.
        /// @param images Input bindings.
        /// @param constants Frame constants at b0.
        /// @param output How to combine the result with existing pixels.
        void Draw(const Pass& pass, std::string_view shader, std::initializer_list<Binding> images, VkDescriptorBufferInfo constants, Output output);

    private:
        /// Reusable descriptors and constants awaiting the same completion signal.
        struct Arena
        {
            VkDescriptorPool Pool = {}; ///< Recycled only after completion.
            Buffer Constants;           ///< Mapped uniform buffer.
            VkDeviceSize Used = 0;      ///< Byte offset for the next constant.
        };

        /// Each program binds only the resources its shader uses.
        struct Program
        {
            VkDescriptorSetLayout Set = {}; ///< Immutable sampler and resources.
            VkPipelineLayout Layout = {};   ///< Shader interface.
            VkPipeline Pipeline = {};       ///< Specialization for this stage and attachment.
        };

        /// @param pass Recording and target formats.
        /// @param name Module stem.
        /// @param output Dispatch or fullscreen blending operation.
        /// @param bindings Set layout passed to the shader.
        /// @return Previously compiled program or a new one.
        Program& Compile(const Pass& pass, std::string_view name, Output output, std::span<const VkDescriptorSetLayoutBinding> bindings);
        /// @param pass Recording scope.
        /// @param shader Program name.
        /// @param images Explicit texture bindings.
        /// @param uniforms Constant buffer slices.
        /// @param output Dispatch or fullscreen blending operation.
        /// @return Program and populated set.
        std::pair<const Program&, VkDescriptorSet> Bind(const Pass& pass, std::string_view shader, std::initializer_list<Binding> images, std::span<const VkDescriptorBufferInfo> uniforms, Output output);
        static constexpr VkDeviceSize Capacity = 8192;                                                     ///< Uniform budget for one frame.
        VkDevice owner;                                                                                    ///< Borrowed from the renderer.
        runner::package::Path directory;                                                                   ///< Packaged programs.
        std::vector<Arena> frames;                                                                         ///< One per submission slot.
        Arena* current = nullptr;                                                                          ///< Recycled arena on the playback thread.
        VkDeviceSize alignment;                                                                            ///< Required alignment for descriptor offsets.
        std::uint32_t samplerIndex;                                                                        ///< Register used by these programs.
        VkSampler sampler = {};                                                                            ///< Linear edge-clamped sampling.
        std::map<std::tuple<std::string_view, Output, VkFormat, VkSampleCountFlagBits>, Program> programs; ///< Program names have static lifetime.
    };

    /// Orders shader and clear accesses to shared intermediate images.
    /// @param commands Borrowed command buffer.
    GRAPHICS_API void Synchronize(VkCommandBuffer commands);
}
