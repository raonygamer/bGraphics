#pragma once

#include <graphics/Export.hpp>

#include <filesystem>
#include <graphics/gpu/Resources.hpp>
#include <runner/package/Path.hpp>
#include <vector>

namespace graphics::gpu
{
    /// @param path Packaged SPIR-V file.
    /// @return Complete module words or an exception for missing or malformed assets.
    GRAPHICS_API std::vector<std::uint32_t> ReadShader(const runner::package::Path& path);

    /// @param owner Device creating the program.
    /// @param path Packaged SPIR-V file.
    /// @return Shader module to be destroyed by its caller.
    GRAPHICS_API VkShaderModule LoadShader(VkDevice owner, const runner::package::Path& path);

    /// @param pass Destination attachment and raster samples.
    /// @param layout Descriptor interface.
    /// @param fullscreen Vertex program generating one triangle.
    /// @param pixel Fragment program for the effect.
    /// @param colour Output write mask and blend operation.
    /// @return Pipeline to be destroyed by the effect owner.
    GRAPHICS_API VkPipeline Fullscreen(const Pass& pass, VkPipelineLayout layout, VkShaderModule fullscreen, VkShaderModule pixel, const VkPipelineColorBlendAttachmentState& colour);
}
