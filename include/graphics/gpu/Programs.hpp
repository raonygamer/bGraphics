#pragma once
#include <filesystem>
#include <graphics/gpu/Resources.hpp>
#include <vector>

namespace graphics::gpu
{
    /// @param path Packaged SPIR-V file.
    /// @return Complete module words or an exception for missing or malformed assets.
    std::vector<std::uint32_t> ReadShader(const std::filesystem::path& path);

    /// @param owner Device creating the program.
    /// @param path Packaged SPIR-V file.
    /// @return Shader module to be destroyed by its caller.
    VkShaderModule LoadShader(VkDevice owner, const std::filesystem::path& path);

    /// @param pass Destination attachment and raster samples.
    /// @param layout Descriptor interface.
    /// @param fullscreen Vertex program generating one triangle.
    /// @param pixel Fragment program for the effect.
    /// @param colour Output write mask and blend operation.
    /// @return Pipeline to be destroyed by the effect owner.
    VkPipeline Fullscreen(const Pass& pass, VkPipelineLayout layout, VkShaderModule fullscreen, VkShaderModule pixel, const VkPipelineColorBlendAttachmentState& colour);
}
