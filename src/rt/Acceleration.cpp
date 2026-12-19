#include <graphics/rt/Acceleration.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace graphics::rt
{
    namespace
    {
        /// @tparam T Device function pointer.
        /// @param pass Dispatch source.
        /// @param name Vulkan command to load.
        /// @return Callable device function, throwing before setup if it is absent.
        template <typename T>
        T Load(const gpu::Pass& pass, const char* name)
        {
            const auto entry = pass.GetDeviceProcAddr(pass.Device, name);
            if (!entry)
                throw std::runtime_error(name);
            return reinterpret_cast<T>(entry);
        }

        /// @param mesh Resident alpha-tested geometry.
        /// @param range Texture used by this part of the mesh.
        /// @param first First index of a triangle.
        /// @return Logarithmic texels per metre in the spare byte of the dimension word, or zero for a degenerate mapping.
        std::uint32_t Density(const scene::Canopy& mesh, const scene::Canopy::Range& range, unsigned first)
        {
            const auto& a = mesh.Vertices[mesh.Indices[first]];
            const auto& b = mesh.Vertices[mesh.Indices[first + 1]];
            const auto& c = mesh.Vertices[mesh.Indices[first + 2]];
            const float uv = std::abs((b.UV[0] - a.UV[0]) * (c.UV[1] - a.UV[1]) - (b.UV[1] - a.UV[1]) * (c.UV[0] - a.UV[0]));
            float area = 0;
            for (unsigned i = 0; i < 3; ++i)
            {
                const auto j = (i + 1) % 3;
                const float component = (b.Position[i] - a.Position[i]) * (c.Position[j] - a.Position[j]) - (b.Position[j] - a.Position[j]) * (c.Position[i] - a.Position[i]);
                area += component * component;
            }
            const float texels = uv * range.Width * range.Height;
            if (!(area > 0 && texels > 0))
                return 0;
            const float ratio = texels / std::sqrt(area);
            if (!std::isfinite(ratio) || ratio <= 0)
                return 0;
            return std::uint32_t(std::clamp(32.5f + 8 * std::log2(ratio), 1.f, 255.f)) << 24;
        }

        /// Makes preceding builds visible to the next build or to a query shader.
        /// @param commands Playback commands.
        /// @param stages Consumer stages.
        void Publish(VkCommandBuffer commands, VkPipelineStageFlags stages)
        {
            const VkMemoryBarrier barrier = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
            };
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, stages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }

        /// @param device Current device.
        /// @param output Storage shared by tracing and geometry visualization.
        /// @param bytes Data uploaded once at unit entry.
        /// @param indices Optional triangle list following the vertices.
        /// @param materials Optional diffuse colours, UVs and mip data after the indices.
        /// @return Material table offset in words after the start of the indices, or zero.
        std::uint32_t Upload(const RayDevice& device, gpu::Buffer& output, std::span<const std::byte> bytes, std::span<const std::byte> indices = {}, const scene::Mesh* materials = nullptr)
        {
            auto size = bytes.size() + indices.size();
            std::span<const std::uint32_t> colours;
            std::span<const std::byte> uv, textures;
            if (materials)
            {
                colours = materials->Reflectance;
                size += colours.size_bytes();
                if (!materials->Diffuse.empty())
                {
                    const auto coords = std::as_bytes(std::span(materials->Coordinates));
                    const auto maps = std::as_bytes(std::span(materials->Diffuse));
                    if (size + coords.size() + maps.size() <= device.Properties.limits.maxStorageBufferRange)
                    {
                        uv = coords;
                        textures = maps;
                        size += uv.size() + textures.size();
                    }
                }
            }
            if (size > device.Properties.limits.maxStorageBufferRange)
                throw std::runtime_error("Geometry stream exceeds storage buffer range");
            output.Create(device, size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, device.Locate);
            auto* next = static_cast<std::byte*>(output.Mapping);
            if (textures.empty() && materials && !materials->Diffuse.empty())
            {
                // A very large unit can fit its visibility mesh but not the optional maps.
                auto* outputColours = reinterpret_cast<std::uint32_t*>(next + bytes.size() + indices.size());
                for (auto colour : colours)
                    *outputColours++ = colour & 0xffffffu;
                colours = {};
            }
            for (auto stream : { bytes, indices, std::as_bytes(colours), uv, textures })
                if (!stream.empty())
                {
                    std::memcpy(next, stream.data(), stream.size());
                    next += stream.size();
                }
            return textures.empty() ? 0 : static_cast<std::uint32_t>((size - textures.size() - bytes.size()) / 4);
        }
    }

    RayDevice::RayDevice(const gpu::Pass& pass) :
        Device(pass),
        Create(Load<PFN_vkCreateAccelerationStructureKHR>(pass, "vkCreateAccelerationStructureKHR")),
        Destroy(Load<PFN_vkDestroyAccelerationStructureKHR>(pass, "vkDestroyAccelerationStructureKHR")),
        Measure(Load<PFN_vkGetAccelerationStructureBuildSizesKHR>(pass, "vkGetAccelerationStructureBuildSizesKHR")),
        Build(Load<PFN_vkCmdBuildAccelerationStructuresKHR>(pass, "vkCmdBuildAccelerationStructuresKHR")),
        Address(Load<PFN_vkGetAccelerationStructureDeviceAddressKHR>(pass, "vkGetAccelerationStructureDeviceAddressKHR")),
        Locate(Load<PFN_vkGetBufferDeviceAddressKHR>(pass, "vkGetBufferDeviceAddressKHR")),
        Families(pass.GetQueueFamilies())
    {
        VkPhysicalDeviceAccelerationStructurePropertiesKHR info = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
        VkPhysicalDeviceProperties2 properties = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &info };
        vkGetPhysicalDeviceProperties2(pass.PhysicalDevice, &properties);
        Alignment = info.minAccelerationStructureScratchOffsetAlignment;
        for (const auto format : { VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT })
        {
            VkFormatProperties supported = {};
            vkGetPhysicalDeviceFormatProperties(pass.PhysicalDevice, format, &supported);
            constexpr auto Needed = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ((supported.optimalTilingFeatures & Needed) != Needed)
                throw std::runtime_error("Missing half-float signal storage");
        }
        VkSamplerCreateInfo sampler = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        gpu::Check(vkCreateSampler(Handle, &sampler, nullptr, &Nearest), "vkCreateSampler");
        VkFormatProperties opacity = {};
        vkGetPhysicalDeviceFormatProperties(pass.PhysicalDevice, VK_FORMAT_R8_UNORM, &opacity);
        constexpr auto Features = VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((opacity.optimalTilingFeatures & Features) == Features)
        {
            sampler.minFilter = sampler.magFilter = VK_FILTER_LINEAR;
            sampler.addressModeU = sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sampler.unnormalizedCoordinates = VK_TRUE;
            if (vkCreateSampler(Handle, &sampler, nullptr, &Linear) != VK_SUCCESS)
                Linear = VK_NULL_HANDLE;
        }
    }

    std::span<const std::uint32_t> RayDevice::BuildFamilies() const noexcept
    {
        if (Families[0] == Families[1])
            return {};
        return Families;
    }

    RayDevice::~RayDevice()
    {
        vkDestroySampler(Handle, Linear, nullptr);
        vkDestroySampler(Handle, Nearest, nullptr);
    }

    Acceleration::~Acceleration()
    {
        if (Handle)
            owner.Destroy(owner.Handle, Handle, nullptr);
    }

    void Acceleration::Build(VkCommandBuffer commands, std::span<const VkAccelerationStructureGeometryKHR> geometries, std::span<const std::uint32_t> counts, gpu::Buffer& temporary, bool changing)
    {
        const bool top = geometries.front().geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR;
        VkAccelerationStructureBuildGeometryInfoKHR info = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
            .type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
            .flags = static_cast<VkBuildAccelerationStructureFlagsKHR>(changing ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR),
            .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
            .geometryCount = static_cast<std::uint32_t>(geometries.size()),
            .pGeometries = geometries.data(),
        };
        VkAccelerationStructureBuildSizesInfoKHR sizes = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
        owner.Measure(owner.Handle, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, counts.data(), &sizes);
        const auto families = changing && !top ? owner.BuildFamilies() : std::span<const std::uint32_t>{};
        if (storage.Size < sizes.accelerationStructureSize)
        {
            gpu::Buffer fresh;
            fresh.Create(owner, sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, owner.Locate, families);
            if (Handle)
                owner.Destroy(owner.Handle, Handle, nullptr);
            Handle = VK_NULL_HANDLE;
            Address = 0;
            storage.Swap(fresh);
            const VkAccelerationStructureCreateInfoKHR create = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                .buffer = storage.Handle,
                .size = storage.Size,
                .type = info.type,
            };
            gpu::Check(owner.Create(owner.Handle, &create, nullptr, &Handle), "vkCreateAccelerationStructureKHR");
        }
        if (temporary.Size < sizes.buildScratchSize + owner.Alignment)
        {
            gpu::Buffer fresh;
            fresh.Create(owner, sizes.buildScratchSize + owner.Alignment, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, owner.Locate, families);
            temporary.Swap(fresh);
        }
        info.dstAccelerationStructure = Handle;
        info.scratchData.deviceAddress = (temporary.Address + owner.Alignment - 1) & ~(owner.Alignment - 1);
        std::array<VkAccelerationStructureBuildRangeInfoKHR, Geometries> ranges = {};
        for (std::size_t i = 0; i < geometries.size(); ++i)
            ranges[i].primitiveCount = counts[i];
        const auto* list = ranges.data();
        owner.Build(commands, 1, &info, &list);
        if (!top && !Address)
        {
            const VkAccelerationStructureDeviceAddressInfoKHR address = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, .accelerationStructure = Handle };
            Address = owner.Address(owner.Handle, &address);
        }
    }

    VkAccelerationStructureGeometryKHR TriangleStream::Describe() const noexcept
    {
        // Fractional transmission must count each cutout only once per ray.
        constexpr VkGeometryFlagsKHR Cutout = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
        VkAccelerationStructureGeometryKHR geometry = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
            .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
            .flags = Masked ? Cutout : VkGeometryFlagsKHR(VK_GEOMETRY_OPAQUE_BIT_KHR),
        };
        geometry.geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData = { .deviceAddress = Positions },
            .vertexStride = Masked ? sizeof(scene::Canopy::Vertex) : 3 * sizeof(float),
            .maxVertex = Vertices - 1,
            .indexType = Indices ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_NONE_KHR,
            .indexData = { .deviceAddress = Indices },
        };
        return geometry;
    }

    void Acceleration::BuildTriangles(VkCommandBuffer commands, std::span<const TriangleStream> streams, gpu::Buffer& temporary, bool changing)
    {
        std::array<VkAccelerationStructureGeometryKHR, Geometries> geometries = {};
        std::array<std::uint32_t, Geometries> counts = {};
        for (std::size_t i = 0; i < streams.size(); ++i)
        {
            geometries[i] = streams[i].Describe();
            counts[i] = streams[i].Count;
        }
        Build(commands, std::span(geometries).first(streams.size()), std::span(counts).first(streams.size()), temporary, changing);
    }

    void Acceleration::BuildScene(VkCommandBuffer commands, VkDeviceAddress list, std::uint32_t count, gpu::Buffer& temporary, bool changing)
    {
        Publish(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR);
        VkAccelerationStructureGeometryKHR geometry = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR };
        geometry.geometry.instances = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, .data = { .deviceAddress = list } };
        Build(commands, { &geometry, 1 }, { &count, 1 }, temporary, changing);
        Publish(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }

    TriangleStream Foliage::Upload(const RayDevice& device, VkCommandBuffer commands, const scene::Canopy& leaves, std::uint64_t layout)
    {
        using Vertex = scene::Canopy::Vertex;
        static_assert(sizeof(Vertex) == 24 && offsetof(Vertex, Colour) == 12 && offsetof(Vertex, UV) == 16);
        // Keep the three UV pairs and vertex opacities together. A candidate
        // reads one contiguous record instead of chasing three vertex offsets.
        const auto count = std::uint32_t(leaves.Indices.size() / 3);
        // Two offsets let the receiver query reuse the BLAS input vertices
        // to recover the plane of a fence at an isolated depth sample.
        const auto vertexOffset = 8u + count * 36u;
        const auto indexOffset = vertexOffset + std::uint32_t(leaves.Vertices.size() * sizeof(Vertex));
        const auto alphaOffset = indexOffset + std::uint32_t(leaves.Indices.size() * sizeof(std::uint32_t));
        const auto bytes = alphaOffset + leaves.Alpha.size();
        if (bytes > device.Properties.limits.maxStorageBufferRange)
            throw std::runtime_error("Cutout stream exceeds storage buffer range");
        if (Data.Size < bytes)
        {
            gpu::Buffer next;
            next.Create(device, layout ? std::min<std::size_t>(std::bit_ceil(bytes), device.Properties.limits.maxStorageBufferRange) : bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, device.Locate, layout ? device.BuildFamilies() : std::span<const std::uint32_t>{});
            Data.Swap(next);
            uploaded = 0;
        }
        auto* buffer = static_cast<std::byte*>(Data.Mapping);
        std::memcpy(buffer + vertexOffset, leaves.Vertices.data(), indexOffset - vertexOffset);
        if (!layout || layout != uploaded)
        {
            auto* header = static_cast<std::uint32_t*>(Data.Mapping);
            header[0] = vertexOffset;
            header[1] = indexOffset;
            auto* faces = header + 2;
            const auto atlas = device.Linear ? Atlas.Upload(device, commands, Data.Handle, alphaOffset, leaves) : std::span<const std::uint32_t>();
            for (std::size_t index = 0; index < leaves.Draws.size(); ++index)
            {
                const auto& patch = leaves.Draws[index];
                for (unsigned i = patch.First; i < patch.First + patch.Count; i += 3)
                {
                    auto* face = faces + (i / 3) * 9;
                    std::uint32_t opacity = std::uint32_t(patch.Cutoff) << 24;
                    for (unsigned j = 0; j < 3; ++j)
                    {
                        const auto& vertex = leaves.Vertices[leaves.Indices[i + j]];
                        std::memcpy(face + 2 * j, vertex.UV.data(), sizeof(vertex.UV));
                        opacity |= (vertex.Colour >> 24) << (8 * j);
                    }
                    face[6] = opacity;
                    face[7] = atlas.empty() ? alphaOffset + patch.Offset : atlas[index];
                    face[8] = patch.Width | (patch.Height << 12);
                    face[8] |= Density(leaves, patch, i);
                }
            }
            std::memcpy(buffer + indexOffset, leaves.Indices.data(), alphaOffset - indexOffset);
            std::memcpy(buffer + alphaOffset, leaves.Alpha.data(), leaves.Alpha.size());
            uploaded = layout;
        }
        return { Data.Address + vertexOffset, std::uint32_t(leaves.Vertices.size()), Data.Address + indexOffset, leaves.WorldTriangles(), true };
    }

    void Foliage::Build(const RayDevice& device, VkCommandBuffer commands, const scene::Canopy& leaves, gpu::Buffer& temporary, std::uint64_t layout, VkCommandBuffer builds)
    {
        const auto stream = Upload(device, commands, leaves, layout);
        if (stream.Count)
            Triangles.BuildTriangles(builds, { &stream, 1 }, temporary, true);
    }

    void World::Place(VkCommandBuffer commands, const std::shared_ptr<const scene::PropSet>& parts, std::deque<gpu::Buffer>& scratch)
    {
        if (parts == Parts)
            return;
        Placements.clear();
        if (parts)
        {
            Placements.reserve(parts->Parts.size());
            auto remaining = std::span(parts->Parts);
            for (unsigned i = 0; i < Units.size(); ++i)
            {
                const auto end = std::ranges::upper_bound(remaining, i, {}, &scene::RigidPart::Slot);
                if (Units[i] && end != remaining.begin())
                    Units[i]->Models.Append(commands, { remaining.begin(), end }, scratch, Placements);
                remaining = remaining.subspan(end - remaining.begin());
            }
        }
        Parts = parts;
        ++Pose;
    }

    std::uint32_t World::Instances(Entries& instances, VkDeviceAddress actors, VkDeviceAddress grass, VkDeviceAddress glass, VkDeviceAddress held) const
    {
        std::uint32_t count = 0;
        const auto append = [&](unsigned id, VkDeviceAddress address, unsigned mask)
        {
            if (!address)
                return;
            auto& instance = instances[count++];
            instance = {};
            for (unsigned axis = 0; axis < 3; ++axis)
                instance.transform.matrix[axis][axis] = 1.f;
            instance.instanceCustomIndex = id;
            instance.mask = mask;
            instance.accelerationStructureReference = address;
        };
        append(0, Level.Address, 1);
        append(2, actors, 1);
        append(5, grass, 1);
        // Only camera rays on surviving glass pixels may intersect this instance.
        append(6, glass, 2);
        // Reflection rays, and the visibility rays of first-person
        // receivers, intersect the first-person model.
        append(7, held, 8);
        return count;
    }

    void World::Build(const RayDevice& device, VkCommandBuffer commands, const scene::Geometry& data, const World* previous, std::deque<gpu::Buffer>& scratch)
    {
        Revision = data.Revision;
        for (std::size_t i = 0; i < Units.size(); ++i)
        {
            const auto& mesh = data.Units[i];
            if (!mesh || mesh->Indices.empty())
                continue;
            if (previous && previous->Units[i] && previous->Units[i]->Source.lock() == mesh)
                Units[i] = previous->Units[i];
            else
            {
                Units[i] = std::make_shared<Unit>(device);
                auto& unit = *Units[i];
                unit.Source = mesh;
                const auto positions = std::as_bytes(std::span(mesh->Positions));
                unit.MaterialOffset = Upload(device, unit.Data, positions, std::as_bytes(std::span(mesh->Indices)), mesh.get());
                unit.IndexOffset = static_cast<std::uint32_t>(positions.size());
                unit.Streams[0] = { unit.Data.Address, std::uint32_t(mesh->Positions.size()), unit.Data.Address + unit.IndexOffset, std::uint32_t(mesh->Indices.size() / 3) };
                if (!mesh->Cutouts.Indices.empty())
                    unit.Streams[1] = unit.Leaves.Upload(device, commands, mesh->Cutouts);
            }
        }
        const auto resident = std::ranges::find_if(Units, [](const auto& unit)
        {
            return unit != nullptr;
        });
        if (resident == Units.end())
            return;
        // Painted backdrops give a unit and its cutouts boxes that hold the
        // whole level. In structures of their own every ray would enter each
        // of them, however short. Empty streams keep the numbering of the rest.
        std::array<TriangleStream, Acceleration::Geometries> streams = {};
        for (std::size_t i = 0; i < streams.size(); ++i)
        {
            const auto& unit = Units[i / 2];
            if (unit && unit->Streams[i % 2].Count)
                streams[i] = unit->Streams[i % 2];
            else
                streams[i] = { (*resident)->Streams[0].Positions, 1, (*resident)->Streams[0].Indices, 0, i % 2 == 1 };
        }
        Level.BuildTriangles(commands, streams, scratch.emplace_back(), false);
        Entries instances;
        const auto count = Instances(instances, 0);
        auto& list = scratch.emplace_back();
        Upload(device, list, std::as_bytes(std::span(instances).first(count)));
        Scene.BuildScene(commands, list.Address, count, scratch.emplace_back(), false);
    }
}
