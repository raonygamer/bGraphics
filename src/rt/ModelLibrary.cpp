#include <graphics/rt/Acceleration.hpp>
#include <graphics/rt/ModelLibrary.hpp>

#include <cstring>

namespace graphics::rt
{
    namespace
    {
        /// @param offset Byte offset or device address.
        /// @param alignment Required power-of-two boundary.
        /// @return First aligned offset at or after the input.
        VkDeviceSize Align(VkDeviceSize offset, VkDeviceSize alignment)
        {
            return (offset + alignment - 1) & ~(alignment - 1);
        }
    }

    ModelLibrary::Page::Page(const RayDevice& device) :
        Owner(device)
    {
    }

    ModelLibrary::Page::~Page()
    {
        for (const auto handle : Handles)
            if (handle)
                Owner.Destroy(Owner.Handle, handle, nullptr);
    }

    ModelLibrary::ModelLibrary(const RayDevice& device) :
        owner(device)
    {
    }

    void ModelLibrary::Build(VkCommandBuffer commands, std::span<const Shape> shapes, std::deque<gpu::Buffer>& scratch)
    {
        // Disjoint, aligned ranges let the device build all the new BLAS in
        // parallel. The packed input and scratch retire with this submission.
        const auto count = static_cast<std::uint32_t>(shapes.size());
        std::vector<VkAccelerationStructureGeometryKHR> geometry(count);
        std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds(count);
        std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(count);
        std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> pointers(count);
        std::vector<VkAccelerationStructureCreateInfoKHR> views(count);
        VkDeviceSize bytes = 0, storage = 0, workspace = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            const auto& mesh = *shapes[i];
            auto& triangles = geometry[i];
            triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            triangles.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            triangles.flags = mesh.Mask == UINT32_MAX ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
            triangles.geometry.triangles = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                .vertexData = { .deviceAddress = bytes },
                .vertexStride = sizeof(scene::PropMesh::Point),
                .maxVertex = static_cast<std::uint32_t>(mesh.Positions.size() - 1),
                .indexType = VK_INDEX_TYPE_UINT32,
                .indexData = { .deviceAddress = bytes + std::span(mesh.Positions).size_bytes() },
            };
            bytes += std::span(mesh.Positions).size_bytes() + std::span(mesh.Indices).size_bytes();
            auto& build = builds[i];
            build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
            build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
            build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
            build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
            build.geometryCount = 1;
            build.pGeometries = &triangles;
            ranges[i].primitiveCount = static_cast<std::uint32_t>(mesh.Indices.size() / 3);
            pointers[i] = &ranges[i];
            VkAccelerationStructureBuildSizesInfoKHR sizes = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
            owner.Measure(owner.Handle, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &ranges[i].primitiveCount, &sizes);
            build.scratchData.deviceAddress = workspace;
            workspace += Align(sizes.buildScratchSize, owner.Alignment);
            views[i] = {
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                .offset = storage,
                .size = sizes.accelerationStructureSize,
                .type = build.type,
            };
            storage += Align(sizes.accelerationStructureSize, 256);
        }
        auto& input = scratch.emplace_back();
        input.Create(owner, bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true, owner.Locate);
        auto& temp = scratch.emplace_back();
        temp.Create(owner, workspace + owner.Alignment, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false, owner.Locate);
        auto& page = pages.emplace_back(owner);
        page.Storage.Create(owner, storage, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false, owner.Locate);
        page.Handles.resize(count);
        auto* mapping = static_cast<std::byte*>(input.Mapping);
        for (unsigned i = 0; i < count; ++i)
        {
            const auto& mesh = *shapes[i];
            auto& data = geometry[i].geometry.triangles;
            std::memcpy(mapping + data.vertexData.deviceAddress, mesh.Positions.data(), std::span(mesh.Positions).size_bytes());
            std::memcpy(mapping + data.indexData.deviceAddress, mesh.Indices.data(), std::span(mesh.Indices).size_bytes());
            data.vertexData.deviceAddress += input.Address;
            data.indexData.deviceAddress += input.Address;
            views[i].buffer = page.Storage.Handle;
            gpu::Check(owner.Create(owner.Handle, &views[i], nullptr, &page.Handles[i]), "vkCreateAccelerationStructureKHR");
            builds[i].dstAccelerationStructure = page.Handles[i];
            builds[i].scratchData.deviceAddress += Align(temp.Address, owner.Alignment);
            const VkAccelerationStructureDeviceAddressInfoKHR info = { .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, .accelerationStructure = page.Handles[i] };
            address.at(shapes[i]) = owner.Address(owner.Handle, &info);
        }
        owner.Build(commands, count, builds.data(), pointers.data());
    }

    void ModelLibrary::Append(VkCommandBuffer commands, std::span<const scene::RigidPart> parts, ModelOffsets offsets, std::deque<gpu::Buffer>& scratch, std::vector<VkAccelerationStructureInstanceKHR>& instances)
    {
        std::vector<Shape> pending;
        for (const auto& part : parts)
            if (address.try_emplace(part.Shape, 0).second)
                pending.push_back(part.Shape);
        if (!pending.empty())
            Build(commands, pending, scratch);
        for (const auto& part : parts)
        {
            auto& instance = instances.emplace_back();
            std::memcpy(instance.transform.matrix, part.Rows.data(), sizeof(instance.transform.matrix));
            instance.instanceCustomIndex = part.Tag(offsets.Bank, offsets.Coverage);
            // Inline ray queries expose this independent 24-bit field. Keep
            // the custom index intact for alpha testing on every candidate.
            instance.instanceShaderBindingTableRecordOffset = offsets.GetRecord(part.Shape->Surface);
            instance.mask = part.Shape->Mask == UINT32_MAX ? 1 : 1 | 4;
            instance.accelerationStructureReference = address.at(part.Shape);
        }
    }
}
