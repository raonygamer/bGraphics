#include <graphics/gpu/Capture.hpp>

#include <foundry/Logger.hpp>

#include <algorithm>
#include <format>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace graphics::gpu
{
    namespace
    {
        /// NumPy element type of one image format.
        struct Layout
        {
            VkFormat Format;        ///< Image format.
            std::string_view Name;  ///< Text reported with the file.
            std::string_view Type;  ///< NumPy type string.
            std::uint32_t Channels; ///< Elements per texel, 1 for packed formats.
            std::uint32_t Bytes;    ///< Texel size.
        };

        /// Formats of the mod's signals and the renderer's colour targets.
        constexpr Layout Layouts[] = {
            { VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT", "<f2", 4, 8 },
            { VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16_UNORM", "<u2", 4, 8 },
            { VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT", "<f2", 2, 4 },
            { VK_FORMAT_R16_SFLOAT, "R16_SFLOAT", "<f2", 1, 2 },
            { VK_FORMAT_R32_SFLOAT, "R32_SFLOAT", "<f4", 1, 4 },
            { VK_FORMAT_R32G32_SFLOAT, "R32G32_SFLOAT", "<f4", 2, 8 },
            { VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT", "<f4", 4, 16 },
            { VK_FORMAT_R32G32_SINT, "R32G32_SINT", "<i4", 2, 8 },
            { VK_FORMAT_R32_UINT, "R32_UINT", "<u4", 1, 4 },
            { VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10_UNORM_PACK32", "<u4", 1, 4 },
            { VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11_UFLOAT_PACK32", "<u4", 1, 4 },
            { VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", "|u1", 4, 4 },
            { VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", "|u1", 4, 4 },
        };

        /// @param format Image format.
        /// @return Its element type, or null when it has none.
        const Layout* Find(VkFormat format) noexcept
        {
            const auto* const found = std::ranges::find(Layouts, format, &Layout::Format);
            return found != std::end(Layouts) ? found : nullptr;
        }

        /// Writes a version 1.0 .npy file.
        ///
        /// @param path Destination, replaced.
        /// @param layout Element type.
        /// @param size Rows and columns.
        /// @param texels Tightly packed rows.
        void WriteArray(const std::filesystem::path& path, const Layout& layout, VkExtent2D size, const void* texels)
        {
            // The header ends in a newline at a multiple of 64 bytes, so that the data can be mapped.
            constexpr std::size_t Alignment = 64;
            constexpr std::size_t Prefix = 10;
            auto header = std::format("{{'descr': '{}', 'fortran_order': False, 'shape': ({}, {}, {}), }}", layout.Type, size.height, size.width, layout.Channels);
            header.append(Alignment - (Prefix + header.size() + 1) % Alignment, ' ');
            header += '\n';
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << "\x93NUMPY" << '\x01' << '\0' << static_cast<char>(header.size() & 0xFF) << static_cast<char>(header.size() >> 8) << header;
            file.write(static_cast<const char*>(texels), std::streamsize(size.width) * size.height * layout.Bytes);
            file.close();
            if (!file)
                throw std::runtime_error(std::format("cannot write {}", path.filename().string()));
        }
    }

    bool Capture::Request(std::filesystem::path directory, bool motion)
    {
        const std::scoped_lock guard(lock);
        const auto current = stage.load(std::memory_order_relaxed);
        if (current == Stage::Recording || current == Stage::Writing)
            return false;
        report = { .Progress = Stage::Armed, .Directory = std::move(directory) };
        motionRequested = motion;
        stage.store(Stage::Armed, std::memory_order_release);
        return true;
    }

    Capture::Report Capture::GetReport() const
    {
        const std::scoped_lock guard(lock);
        auto result = report;
        result.Progress = stage.load(std::memory_order_relaxed);
        return result;
    }

    bool Capture::Begin(const Pass& pass, std::uint64_t current)
    {
        if (IsRecording(current))
            return true;
        if (!IsArmed())
            return false;
        const std::scoped_lock guard(lock);
        surfaces.clear();
        slots = pass.SlotCount;
        frame.store(current, std::memory_order_relaxed);
        report.Frame = current;
        stage.store(Stage::Recording, std::memory_order_release);
        return true;
    }

    bool Capture::IsRecording(std::uint64_t current) const noexcept
    {
        return stage.load(std::memory_order_acquire) == Stage::Recording && frame.load(std::memory_order_relaxed) == current;
    }

    void Capture::Add(const Pass& pass, std::string_view name, const Image& image)
    {
        Copy(pass, name, image.Handle, VK_IMAGE_LAYOUT_GENERAL, image.Size, image.Format);
    }

    void Capture::Add(const Pass& pass, std::string_view name, const foundry::host::render::vulkan::Input& input, VkExtent2D size)
    {
        Copy(pass, name, input.Image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, size, input.Format);
    }

    void Capture::Copy(const Pass& pass, std::string_view name, VkImage image, VkImageLayout layout, VkExtent2D size, VkFormat format)
    {
        const auto* const type = Find(format);
        if (!image || !type)
        {
            foundry::Logger::Warn("capture: {} skipped, format {}", name, static_cast<int>(format));
            return;
        }
        auto surface = std::make_unique<Surface>(Entry{ std::string(name), size, std::string(type->Name) }, format);
        try
        {
            surface->Texels.Create(Device(pass), VkDeviceSize(size.width) * size.height * type->Bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, nullptr, {}, VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        }
        catch (const std::exception& error)
        {
            foundry::Logger::Warn("capture: {} skipped, {}", name, error.what());
            return;
        }
        constexpr VkAccessFlags Everything = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        const VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = layout, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = range };
        vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        const VkBufferImageCopy region = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { size.width, size.height, 1 } };
        vkCmdCopyImageToBuffer(pass.Commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, surface->Texels.Handle, 1, &region);
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = Everything;
        std::swap(barrier.oldLayout, barrier.newLayout);
        const VkBufferMemoryBarrier host = { .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = surface->Texels.Handle, .size = VK_WHOLE_SIZE };
        vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 1, &barrier);
        surfaces.push_back(std::move(surface));
    }

    void Capture::Retire(std::uint64_t current)
    {
        const auto recorded = frame.load(std::memory_order_relaxed);
        // A slot repeats every few frames and returns before it is recorded again.
        if (stage.load(std::memory_order_acquire) != Stage::Recording || current < recorded + slots)
            return;
        {
            const std::scoped_lock guard(lock);
            stage.store(Stage::Writing, std::memory_order_release);
        }
        worker = std::jthread([this]
        {
            Write();
        });
    }

    void Capture::Write()
    {
        try
        {
            const auto directory = GetReport().Directory;
            std::filesystem::create_directories(directory);
            std::vector<Entry> entries;
            for (const auto& surface : surfaces)
            {
                const auto& entry = surface->Description;
                WriteArray(directory / (entry.Name + ".npy"), *Find(surface->Format), entry.Size, surface->Texels.Mapping);
                entries.push_back(entry);
            }
            surfaces.clear();
            const std::scoped_lock guard(lock);
            report.Entries = std::move(entries);
            stage.store(Stage::Done, std::memory_order_release);
        }
        catch (const std::exception& error)
        {
            surfaces.clear();
            Fail(error.what());
        }
    }

    void Capture::Fail(std::string reason)
    {
        foundry::Logger::Warn("capture: {}", reason);
        const std::scoped_lock guard(lock);
        report.Error = std::move(reason);
        stage.store(Stage::Failed, std::memory_order_release);
    }
}
