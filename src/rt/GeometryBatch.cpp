#include <graphics/rt/GeometryBatch.hpp>

#include <cstring>
#include <stdexcept>

namespace graphics::rt
{
    namespace
    {
        /// High bit of the material offset when a per-unit directory precedes the mip tables.
        constexpr std::uint32_t Directory = 1u << 31;

        /// @param entries Number of units sharing a descriptor.
        /// @return One header word followed by a pair of offsets per unit when batching.
        std::size_t DirectorySize(std::size_t entries)
        {
            return entries > 1 ? 1 + 2 * entries : 0;
        }
    }

    bool GeometryBatch::Append(const scene::Mesh& mesh, unsigned index, std::uint32_t limit)
    {
        if (mesh.Positions.empty() || mesh.Indices.empty() || mesh.Indices.size() % 3)
            return false;
        const auto points = vertices + mesh.Positions.size();
        const auto faces = triangles + mesh.Indices.size() / 3;
        const bool coloured = colours || !mesh.Reflectance.empty();
        const auto required = points * 12 + faces * (coloured ? 16 : 12);
        if (required > limit || (!mesh.Reflectance.empty() && mesh.Reflectance.size() != mesh.Indices.size() / 3))
            return false;
        const auto& leaves = mesh.Cutouts;
        if (leaves.Indices.size() % 3 || leaves.Draws.empty() != leaves.Indices.empty())
            return false;
        const auto bytes = masks + std::span(leaves.Vertices).size_bytes() + leaves.Indices.size() * 16 + leaves.Alpha.size();
        // A mask address uses its high bit to distinguish an atlas coordinate.
        if (bytes && (bytes + 8 > limit || bytes + 8 > 1u << 31))
            return false;
        const auto world = leaves.WorldTriangles();
        if (world > leaves.Indices.size() / 3)
            return false;
        const auto local = leaves.Indices.size() / 3 - world;
        const auto last = local ? placed + leaves.Draws.back().First / 3 - world : lastMask;
        // Instance tags reserve zero for opaque models and the low four
        // bits for the shape kind and descriptor. The entire world prefix
        // moves every model, even the ones in the first mesh.
        if ((placed || local) && cards + world + last >= 0xfffffu)
            return false;
        const auto words = materials + mesh.Diffuse.size();
        const auto optional = points * 8 + 4 * (words + DirectorySize(members.size() + 1));
        members.push_back({ &mesh, index, triangles, materials, placed });
        vertices = static_cast<std::uint32_t>(points);
        triangles = static_cast<std::uint32_t>(faces);
        cards += world;
        placed += static_cast<std::uint32_t>(local);
        masks = static_cast<std::uint32_t>(bytes);
        lastMask = last;
        materials = static_cast<std::uint32_t>(std::min<std::size_t>(words, UINT32_MAX));
        colours = coloured;
        textured = words && required + optional <= limit;
        return true;
    }

    ModelOffsets GeometryBatch::GetOffsets(const Member& member, unsigned bank) const noexcept
    {
        return { bank, cards - member.Source->Cutouts.WorldTriangles() + member.Placed, textured ? GetDirectorySize() + member.Materials : 0 };
    }

    std::uint32_t GeometryBatch::GetDirectorySize() const noexcept
    {
        return static_cast<std::uint32_t>(DirectorySize(members.size()));
    }

    std::size_t GeometryBatch::GetSize() const noexcept
    {
        const auto required = vertices * 12 + triangles * (colours ? 16 : 12);
        return textured ? required + vertices * 8 + (GetDirectorySize() + materials) * 4 : required;
    }

    std::uint32_t GeometryBatch::GetMaterialOffset() const noexcept
    {
        if (!textured)
            return 0;
        const auto first = triangles * (colours ? 4 : 3) + vertices * 2;
        return members.size() > 1 ? Directory | first : first;
    }

    void GeometryBatch::Write(std::span<std::uint32_t> data) const
    {
        if (data.size_bytes() < GetSize())
            throw std::length_error("Missing packed geometry storage");
        auto* positions = data.data();
        auto* indices = positions + vertices * 3;
        auto* coloursOut = indices + triangles * 3;
        auto* coordinates = coloursOut + (colours ? triangles : 0);
        auto* tables = coordinates + (textured ? vertices * 2 : 0);
        auto* directory = tables;
        if (textured && members.size() > 1)
            *directory++ = static_cast<std::uint32_t>(members.size());
        std::uint32_t base = 0;
        for (const auto& member : members)
        {
            const auto& mesh = *member.Source;
            const auto count = mesh.Positions.size();
            std::memcpy(positions + base * 3, mesh.Positions.data(), count * 12);
            auto* target = indices + member.First * 3;
            if (base)
                for (auto vertex : mesh.Indices)
                    *target++ = base + vertex;
            else
                std::memcpy(target, mesh.Indices.data(), std::span(mesh.Indices).size_bytes());
            if (colours)
            {
                auto* colour = coloursOut + member.First;
                if (mesh.Reflectance.empty())
                    std::fill_n(colour, mesh.Indices.size() / 3, 0x808080u);
                else if (textured)
                    std::ranges::copy(mesh.Reflectance, colour);
                else
                    for (auto value : mesh.Reflectance)
                        *colour++ = value & 0xffffffu;
            }
            if (textured)
            {
                auto* uv = coordinates + base * 2;
                if (mesh.Coordinates.size() == count)
                    std::memcpy(uv, mesh.Coordinates.data(), count * 8);
                else
                    std::fill_n(uv, count * 2, 0u);
                const auto offset = GetDirectorySize() + member.Materials;
                if (members.size() > 1)
                {
                    *directory++ = member.First;
                    *directory++ = offset;
                }
                std::ranges::copy(mesh.Diffuse, tables + offset);
            }
            base += static_cast<std::uint32_t>(count);
        }
    }

    const scene::Canopy& GeometryBatch::GetCutouts(scene::Canopy& storage) const
    {
        const scene::Canopy* single = nullptr;
        std::size_t points = 0, bytes = 0, ranges = 0;
        for (const auto& member : members)
        {
            const auto& leaves = member.Source->Cutouts;
            if (leaves.Indices.empty())
                continue;
            single = &leaves;
            points += leaves.Vertices.size();
            bytes += leaves.Alpha.size();
            ranges += leaves.Draws.size();
        }
        if (single && ranges == single->Draws.size())
            return *single;
        storage.Vertices.clear();
        storage.Alpha.clear();
        storage.Draws.clear();
        storage.Indices.clear();
        storage.Vertices.reserve(points);
        storage.Alpha.reserve(bytes);
        storage.Draws.reserve(ranges);
        storage.Indices.reserve((cards + placed) * 3);
        // The level BLAS takes one contiguous prefix. Model BLASes address
        // individual ranges in the suffix through their instance tags.
        for (bool models : { false, true })
        {
            if (models)
                storage.Placed = static_cast<std::uint32_t>(storage.Draws.size());
            std::uint32_t base = 0, offset = 0;
            for (const auto& member : members)
            {
                const auto& leaves = member.Source->Cutouts;
                if (leaves.Indices.empty())
                    continue;
                if (!models)
                {
                    storage.Vertices.insert(storage.Vertices.end(), leaves.Vertices.begin(), leaves.Vertices.end());
                    storage.Alpha.insert(storage.Alpha.end(), leaves.Alpha.begin(), leaves.Alpha.end());
                }
                const auto draws = models ? std::span(leaves.Draws).subspan(leaves.WorldDraws().size()) : leaves.WorldDraws();
                for (auto draw : draws)
                {
                    const auto faces = std::span(leaves.Indices).subspan(draw.First, draw.Count);
                    draw.First = static_cast<std::uint32_t>(storage.Indices.size());
                    draw.Offset += offset;
                    storage.Draws.push_back(draw);
                    for (auto vertex : faces)
                        storage.Indices.push_back(base + vertex);
                }
                base += static_cast<std::uint32_t>(leaves.Vertices.size());
                offset += static_cast<std::uint32_t>(leaves.Alpha.size());
            }
        }
        return storage;
    }

    GeometryPlan::GeometryPlan(std::span<const std::shared_ptr<const scene::Mesh>> meshes, std::array<unsigned, 2> priority, std::uint32_t range, std::uint64_t primitives)
    {
        auto remaining = primitives;
        const auto append = [&](unsigned index, unsigned first)
        {
            const auto& mesh = meshes[index];
            if (!mesh || mesh->Indices.empty())
                return true;
            const auto faces = mesh->Indices.size() / 3 + mesh->Cutouts.WorldTriangles();
            if (faces > remaining || (!Banks[first].Append(*mesh, index, range) && !Banks[first ^ 1].Append(*mesh, index, range)))
                return false;
            remaining -= faces;
            return true;
        };
        // Several missions alternate large areas with short corridors.
        // Keep the first two uploads and add each later unit to the
        // smaller stream to preserve compact reflection hit indices.
        const auto smaller = [&]
        {
            return unsigned(Banks[1].GetTriangleCount() < Banks[0].GetTriangleCount());
        };
        for (unsigned i = 0; i < meshes.size(); ++i)
        {
            if (append(i, i < Banks.size() ? i : smaller()))
                continue;
            // Only a device limit changes the order. Repack from the
            // current two banks, then keep as much recent scenery as fits.
            Banks = {};
            remaining = primitives;
            for (unsigned bank = 0; bank < priority.size(); ++bank)
                if (priority[bank] < meshes.size() && !append(priority[bank], bank))
                    Omitted.push_back(priority[bank]);
            for (auto next = meshes.size(); next; --next)
            {
                const auto index = static_cast<unsigned>(next - 1);
                if (!std::ranges::contains(priority, index) && !append(index, smaller()))
                    Omitted.push_back(index);
            }
            break;
        }
    }
}
