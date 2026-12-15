#include <graphics/gpu/LightBuffer.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>

namespace graphics::gpu
{
    unsigned LightBuffer::Update(const Device& device, const scene::Geometry* level, std::span<const scene::Emitter> sources, std::span<const scene::Camera::Vector> changes, std::span<const scene::Emitter> beams)
    {
        const auto tree = level ? std::span<const scene::Emitter>(level->Lights) : std::span<const scene::Emitter>();
        const auto bytes = beams.size_bytes() + tree.size_bytes() + sources.size_bytes() + changes.size_bytes();
        const auto limit = device.Properties.limits.maxStorageBufferRange;
        if (bytes > limit)
            throw std::length_error("Scene lighting exceeds storage buffer range");
        if (storage.Size < bytes)
        {
            Buffer next;
            next.Create(device, std::min<std::size_t>(limit, std::bit_ceil(bytes)), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
            storage.Swap(next);
            revision = UINT64_MAX;
        }
        auto* target = static_cast<std::byte*>(storage.Mapping);
        if (level && (revision != level->Revision || prefix != beams.size_bytes()))
        {
            if (!beams.empty())
                std::memcpy(target, beams.data(), beams.size_bytes());
            if (!tree.empty())
                std::memcpy(target + beams.size_bytes(), tree.data(), tree.size_bytes());
        }
        prefix = beams.size_bytes();
        revision = level ? level->Revision : UINT64_MAX;
        if (!sources.empty())
            std::memcpy(target + prefix + tree.size_bytes(), sources.data(), sources.size_bytes());
        if (!changes.empty())
            std::memcpy(target + prefix + tree.size_bytes() + sources.size_bytes(), changes.data(), changes.size_bytes());
        return static_cast<unsigned>(beams.size() + tree.size() + sources.size());
    }
}
