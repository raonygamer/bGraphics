#include <graphics/scene/Poses.hpp>
#include <runner/nv2a/Kelvin.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace graphics::scene
{
    namespace
    {
        /// @param call Draw from a programmable world pass.
        /// @return True for the game's indexed four-weight vertex layout.
        bool Skinned(const runner::render::DrawCall& call)
        {
            using namespace runner::render;
            const auto& p = call.Pipeline;
            if (p.BindingCount != 1 || p.Bindings[0].Stride != sizeof(Skin::Vertex) || p.PrimitiveTopology != Topology::TriangleStrip ||
                call.WideIndices || call.Count < 3 || call.Indices.size() != sizeof(std::uint16_t) * call.Count ||
                call.Vertices[0].empty() || call.Vertices[0].size() % sizeof(Skin::Vertex) != 0)
                return false;
            const auto attributes = std::span(p.Attributes).first(p.AttributeCount);
            const auto matches = [&](std::uint8_t location, VertexFormat format, std::size_t offset)
            {
                return std::ranges::any_of(attributes, [&](const auto& a)
                {
                    return a.Location == location && a.Format == format && a.Offset == offset;
                });
            };
            return matches(0, { VertexComponent::Float32, 3 }, offsetof(Skin::Vertex, Position)) &&
                   matches(1, { VertexComponent::UNorm8, 4 }, offsetof(Skin::Vertex, Weights)) &&
                   matches(4, { VertexComponent::SInt16, 4 }, offsetof(Skin::Vertex, Rows));
        }
    }

    std::shared_ptr<const Skin> Poses::Find(const runner::render::DrawCall& draw)
    {
        const auto vertices = draw.Vertices[0];
        const auto count = vertices.size() / sizeof(Skin::Vertex);
        for (auto& entry : meshes)
            if (auto mesh = entry.lock(); mesh && mesh->Indices.size() == draw.Count && mesh->Vertices.size() == count &&
                                          !std::memcmp(mesh->Indices.data(), draw.Indices.data(), draw.Indices.size()) &&
                                          !std::memcmp(mesh->Vertices.data(), vertices.data(), vertices.size()))
                return mesh;
        auto mesh = std::make_shared<Skin>();
        mesh->Indices.resize(draw.Count);
        std::memcpy(mesh->Indices.data(), draw.Indices.data(), draw.Indices.size());
        if (std::ranges::max(mesh->Indices) >= count)
            return {};
        mesh->Vertices.resize(count);
        std::memcpy(mesh->Vertices.data(), vertices.data(), vertices.size());
        for (const auto& vertex : mesh->Vertices)
            for (auto row : vertex.Rows)
                if (row < 0 || row > 126 || row % 3)
                    return {};
        std::erase_if(meshes, [](const auto& ptr)
        {
            return ptr.expired();
        });
        meshes.emplace_back(mesh);
        return mesh;
    }

    void Poses::Capture(std::uint64_t frame, const runner::nv2a::Kelvin& registers, const runner::render::DrawCall& draw) noexcept
    {
        if (!Skinned(draw))
            return;
        try
        {
            auto mesh = Find(draw);
            if (!mesh)
                return;
            constexpr std::size_t ClipStart = 10, PaletteStart = 60;
            const auto& constants = registers.GetConstants();
            std::scoped_lock lock(mutex);
            auto& batch = batches[frame % batches.size()];
            if (batch.Index != frame)
            {
                batch.Draws.clear();
                batch.Index = frame;
            }
            for (const auto& other : batch.Draws)
                if (other.Geometry == mesh && std::ranges::equal(other.Transform.Clip, std::span(constants).subspan(ClipStart, other.Transform.Clip.size())) && std::ranges::equal(other.Transform.Bones, std::span(constants).subspan(PaletteStart, other.Transform.Bones.size())))
                    return;
            auto& instance = batch.Draws.emplace_back();
            instance.Geometry = std::move(mesh);
            auto& pose = instance.Transform;
            std::copy_n(constants.begin() + ClipStart, pose.Clip.size(), pose.Clip.begin());
            std::copy_n(constants.begin() + PaletteStart, pose.Bones.size(), pose.Bones.begin());
        }
        catch (const std::bad_alloc&)
        {
            // The underlying draw still has camera motion.
        }
    }

    void Poses::Take(std::uint64_t frame, std::vector<Instance>& instances)
    {
        instances.clear();
        std::scoped_lock lock(mutex);
        auto& batch = batches[frame % batches.size()];
        if (batch.Index == frame)
            instances.swap(batch.Draws);
    }

    std::array<float, 3> Pose::Origin(const Camera& camera) const noexcept
    {
        const auto& lens = camera.Projection;
        const auto& world = camera.ViewToWorld;
        const float z = Clip[3][3];
        const float x = (Clip[0][3] - z * lens[2]) / lens[0];
        const float y = (Clip[1][3] - z * lens[3]) / lens[1];
        std::array<float, 3> result = {};
        for (int i = 0; i < 3; ++i)
            result[i] = x * world[0][i] + y * world[1][i] + z * world[2][i] + world[3][i];
        return result;
    }

    const Instance* Poses::Nearest(const Instance& current, std::span<const Instance> candidates) noexcept
    {
        const Instance* best = nullptr;
        float nearest = 4.f;
        for (const auto& candidate : candidates)
        {
            if (current.Geometry != candidate.Geometry)
                continue;
            float distance = 0;
            for (int i = 0; i < 3; ++i)
            {
                const float delta = current.Position[i] - candidate.Position[i];
                distance += delta * delta;
            }
            if (distance < nearest)
            {
                nearest = distance;
                best = &candidate;
            }
            else if (distance == nearest)
                best = nullptr;
        }
        return best;
    }
}
