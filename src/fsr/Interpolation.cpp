#include <graphics/fsr/Interpolation.hpp>

#include <algorithm>
#include <bit>

namespace graphics::fsr
{
    namespace
    {
        constexpr VkImageSubresourceRange All = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1 }; ///< All storage levels.

        /// @param size Highest resolution input.
        /// @return Number of generated reduction levels.
        std::uint32_t Mips(VkExtent2D size)
        {
            return std::min(12u, std::uint32_t(std::bit_width(std::max(size.width, size.height))) - 1);
        }
    }

    Interpolation::Interpolation(const gpu::Device& device, const gpu::Pass& pass, const History& source) :
        input(source.Input),
        major(source.Major),
        display(source.Output)
    {
        std::array<VkImageMemoryBarrier, 52> barriers = {};
        std::uint32_t count = 0;
        const auto make = [&](gpu::Image& image, VkExtent2D size, VkFormat format, std::uint32_t levels = 1)
        {
            VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (&image == &Output)
                usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            image.Create(device, size, format, levels, usage);
            barriers.at(count++) = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image.Handle, .subresourceRange = All };
        };
        for (std::uint32_t level = 0; level < Levels; ++level)
        {
            for (auto& chain : luma)
                make(chain[level], { display.width >> level, display.height >> level }, VK_FORMAT_R32_UINT);
            const auto blocks = Groups(display, 8u << level);
            make(search[level], blocks, VK_FORMAT_R32G32_SINT);
            make(filtered[level], blocks, VK_FORMAT_R32G32_SINT);
        }
        make(histogram, { 2304, 1 }, VK_FORMAT_R32_UINT);
        make(prior, { 2304, 1 }, VK_FORMAT_R32_SFLOAT);
        make(divergence, { 3, 1 }, VK_FORMAT_R32_UINT);
        make(change, { 3, 1 }, VK_FORMAT_R32_UINT);
        make(previous, display, source.PictureFormat);
        make(distortion, { 1, 1 }, VK_FORMAT_R32G32_SFLOAT);
        make(previousDepth, input, source.Depth.Format);
        if (!source.Dilated.View)
            make(privateDepth, input, VK_FORMAT_R32_SFLOAT);
        make(velocity, input, VK_FORMAT_R32G32_SFLOAT);
        make(reprojected, input, VK_FORMAT_R32_UINT);
        make(intermediate, input, VK_FORMAT_R32_UINT);
        for (auto& field : game)
            make(field, input, VK_FORMAT_R32_UINT);
        for (auto& field : optical)
            make(field, Groups(display, 8), VK_FORMAT_R32_UINT);
        make(mask, input, VK_FORMAT_R32G32_SFLOAT);
        make(holes, display, VK_FORMAT_R32_SFLOAT);
        make(Output, display, VK_FORMAT_B10G11R11_UFLOAT_PACK32);
        counters.Create(device, 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
        const auto levels = Mips(display);
        make(pyramid, { display.width / 2, display.height / 2 }, VK_FORMAT_R32G32B32A32_SFLOAT, levels);
        for (std::uint32_t level = 0; level < levels; ++level)
        {
            const VkImageViewCreateInfo info = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = pyramid.Handle, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1 } };
            const auto result = vkCreateImageView(device.Handle, &info, nullptr, &views[level]);
            if (result != VK_SUCCESS)
            {
                for (auto view : views)
                    vkDestroyImageView(device.Handle, view, nullptr);
                gpu::Check(result, "interpolation storage level");
            }
        }
        vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
        constexpr VkClearColorValue Zero = {};
        vkCmdClearColorImage(pass.Commands, distortion.Handle, VK_IMAGE_LAYOUT_GENERAL, &Zero, 1, &All);
    }

    Interpolation::~Interpolation()
    {
        for (auto view : views)
            vkDestroyImageView(pyramid.Owner, view, nullptr);
    }

    bool Interpolation::Fits(const History& source) const noexcept
    {
        return major == source.Major && input.width == source.Input.width && input.height == source.Input.height && display.width == source.Output.width && display.height == source.Output.height;
    }

    void Interpolation::Inpaint(const gpu::Pass& pass, gpu::Dispatch& programs, VkDescriptorBufferInfo constants, bool motion)
    {
        const auto size = motion ? input : display;
        const auto groups = Groups(size, 64);
        const auto levels = Mips(size);
        const std::array data = { levels, groups.width * groups.height, 0u, 0u };
        const auto view = [&](std::uint32_t index)
        {
            return views[std::min(index, levels - 1)];
        };
        programs.Run(pass, motion ? "GamePyramid" : "ColourPyramid", groups, { { 8, motion ? game[0].View : Output.View }, { 9, motion ? game[1].View : holes.View }, { .Index = 36, .Storage = { counters.Handle, 0, VK_WHOLE_SIZE } }, { 37, view(0) }, { 38, view(1) }, { 39, view(2) }, { 40, view(3) }, { 41, view(4) }, { 42, view(5) }, { 43, view(6) }, { 44, view(7) }, { 45, view(8) }, { 46, view(9) }, { 47, view(10) }, { 48, view(11) } }, constants, programs.Write(std::as_bytes(std::span(data))));
    }

    bool Interpolation::Record(const gpu::Pass& pass, gpu::Dispatch& programs, History& source, gpu::Capture* capture)
    {
        const bool reset = source.Cut || last == UINT64_MAX || source.Last != last + 1;
        const auto clear = [&](const gpu::Image& image, VkClearColorValue value = {})
        {
            vkCmdClearColorImage(pass.Commands, image.Handle, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &All);
        };
        gpu::Synchronize(pass.Commands);
        if (reset)
        {
            age = 0;
            clear(prior);
            clear(histogram);
            clear(change);
            clear(divergence);
            for (const auto& image : luma[1])
                clear(image);
            vkCmdFillBuffer(pass.Commands, counters.Handle, 0, VK_WHOLE_SIZE, 0);
        }
        for (const auto& field : game)
            clear(field);
        for (const auto& field : optical)
            clear(field);
        constexpr VkClearColorValue Far = { .uint32 = { std::bit_cast<std::uint32_t>(1.f) } };
        clear(reprojected, Far);
        clear(intermediate, Far);
        gpu::Synchronize(pass.Commands);
        Estimate(pass, programs, source.Picture.View);
        const auto& camera = source.Previous;
        using Pair = std::array<float, 2>;
        const Pair reciprocal = { 1.f / float(display.width), 1.f / float(display.height) };

        const struct
        {
            VkExtent2D Render, Display;
            Pair Reciprocal;
            float Near, FarPlane;
            VkExtent2D Colour;
            int Mode, Reset;
            scene::Camera::Vector Lens;
            float Delta;
            int HUD;
            VkExtent2D Distortion;
            Pair Scale;
            int Block, Flags;
            VkExtent2D Maximum;
            int Half, Instances;
            VkOffset2D Origin;
            VkExtent2D Region;
            std::array<float, 3> Debug;
            int Transfer;
            Pair Luminance;
            float Tangent, Padding;
            Pair Jitter, Motion;
            VkOffset2D Base, Reserved;
        } constants = { input, display, reciprocal, -camera.Depth[1] / camera.Depth[0], camera.Depth[1] / (1 - camera.Depth[0]), display, 0, reset, { camera.Depth[0], camera.Depth[1], 1.f / camera.Projection[0], 1.f / camera.Projection[1] }, source.Delta * 1000, 1, { 1, 1 }, reciprocal, 8, 0, input, 0, 1, {}, display, {}, 0, { 0, 1 }, 1.f / camera.Projection[0], 0, source.Jitter, { 1, 1 }, {}, {} };

        static_assert(sizeof(constants) == 192);
        const auto uniform = programs.Write(std::as_bytes(std::span(&constants, 1)));
        const auto raster = Groups(input, 8);
        const auto screen = Groups(display, 8);
        const VkDescriptorBufferInfo storage = { counters.Handle, 0, VK_WHOLE_SIZE };
        programs.Run(pass, "Setup", raster, { { 8, change.View }, { 40, mask.View }, { .Index = 41, .Storage = storage } }, uniform);
        if (!reset)
        {
            // Reconstruction has finished reading this frame's expanded
            // depth. Both FSR 2 and 3 overwrite it on every input frame.
            const auto& depth = source.Dilated.View ? source.Dilated : privateDepth;
            programs.Run(pass, "Dilate", raster, { { 8, source.Velocity.View }, { 9, source.Depth.View }, { 36, reprojected.View }, { 37, velocity.View }, { 38, depth.View } }, uniform);
            programs.Run(pass, "Reproject", raster, { { 8, velocity.View }, { 9, depth.View }, { 11, distortion.View }, { 36, intermediate.View } }, uniform);
            programs.Run(pass, "Game", raster, { { 8, velocity.View }, { 9, depth.View }, { 10, previous.View }, { 11, source.Picture.View }, { 12, distortion.View }, { 36, game[0].View }, { 37, game[1].View } }, uniform);
            Inpaint(pass, programs, uniform, true);
            programs.Run(pass, "Flow", Groups(screen, 8), { { 8, filtered[0].View }, { 11, previous.View }, { 12, source.Picture.View }, { 36, optical[0].View }, { 37, optical[1].View } }, uniform);
            programs.Run(pass, "Mask", raster, { { 8, game[0].View }, { 9, game[1].View }, { 10, reprojected.View }, { 11, depth.View }, { 12, intermediate.View }, { 13, pyramid.View }, { 14, distortion.View }, { 36, mask.View } }, uniform);
            programs.Run(pass, "Interpolate", screen, { { 8, game[0].View }, { 9, game[1].View }, { 10, optical[0].View }, { 11, optical[1].View }, { 12, previous.View }, { 13, source.Picture.View }, { 14, mask.View }, { 15, pyramid.View }, { .Index = 16, .Storage = storage }, { 17, luma[1 - (age & 1)][6].View }, { 18, luma[age & 1][6].View }, { 19, previousDepth.View }, { 20, source.Depth.View }, { 36, Output.View }, { 37, holes.View } }, uniform);
            if (capture)
            {
                capture->Add(pass, "fg-previous", previous);
                capture->Add(pass, "fg-current", source.Picture);
                capture->Add(pass, "fg-previous-depth", previousDepth);
                capture->Add(pass, "fg-dilated-motion", velocity);
                capture->Add(pass, "fg-dilated-depth", depth);
                capture->Add(pass, "fg-game-x", game[0]);
                capture->Add(pass, "fg-game-y", game[1]);
                capture->Add(pass, "fg-flow", filtered[0]);
                capture->Add(pass, "fg-previous-luma", luma[1 - (age & 1)][6]);
                capture->Add(pass, "fg-current-luma", luma[age & 1][6]);
                capture->Add(pass, "fg-optical-x", optical[0]);
                capture->Add(pass, "fg-optical-y", optical[1]);
                capture->Add(pass, "fg-visibility", mask);
                capture->Add(pass, "fg-holes", holes);
                capture->Add(pass, "fg-raw", Output);
            }
            Inpaint(pass, programs, uniform, false);
            programs.Run(pass, "Fill", screen, { { 8, change.View }, { 9, pyramid.View }, { 10, pass.Colour.View, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { 11, source.Picture.View }, { 36, Output.View }, { 37, holes.View } }, uniform);
            if (capture)
                capture->Add(pass, "fg-output", Output);
        }
        previous.Swap(source.Picture);
        previousDepth.Swap(source.Depth);
        last = source.Last;
        ++age;
        return !reset;
    }
}
