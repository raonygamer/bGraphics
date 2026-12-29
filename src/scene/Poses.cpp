#include <foundry/host/nv2a/Kelvin.hpp>
#include <foundry/host/shader/nv2a/ShaderInterface.hpp>
#include <graphics/scene/Poses.hpp>

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstring>

namespace graphics::scene
{
    namespace
    {
        /// @param registers State of the vertex transform unit.
        /// @return Whether a rigid prop or environment-mapped item projects v0 against c10 through c13.
        bool RigidItem(const foundry::host::nv2a::Kelvin& registers)
        {
            using namespace foundry::host::nv2a;
            const auto& program = registers.GetProgram();
            const auto start = registers.Value(kelvin::SetTransformProgramStart);
            if (start >= program.size())
                return false;
            unsigned rows = 0;
            for (const auto& instruction : std::span(program).subspan(start))
            {
                const auto opcode = (instruction[1] >> 21) & 15;
                const auto constant = (instruction[1] >> 13) & 255;
                const auto input = (instruction[1] >> 9) & 15;
                if (opcode == 7 && !input && ((instruction[2] >> 26) & 3) == 2 && constant >= 10 && constant <= 13)
                    rows |= 1u << (constant - 10);
                if (rows == 15)
                    return true;
                if (instruction[3] & 1)
                    break;
            }
            return false;
        }

        /// @param registers Current transform program.
        /// @param call Draw from a programmable world pass.
        /// @param masked Whether the stream has an opacity texture.
        /// @return True for the game's animated vertex layouts.
        bool Animated(const foundry::host::nv2a::Kelvin& registers, const foundry::host::render::DrawCall& call, bool masked)
        {
            using namespace foundry::host::render;
            const auto& p = call.Pipeline;
            if (p.BindingCount != 1 || p.PrimitiveTopology != Topology::TriangleStrip ||
                call.WideIndices || call.Count < 3 || call.Indices.size() != sizeof(std::uint16_t) * call.Count ||
                call.Vertices[0].empty())
                return false;
            const auto stride = p.Bindings[0].Stride;
            if (stride == sizeof(Skin::Item) && ((p.Blend.Enable && !masked) || !RigidItem(registers)))
                return false;
            if (stride != sizeof(Skin::Item) && stride != sizeof(Skin::Vertex) && stride != sizeof(Skin::Blade))
                return false;
            const auto attributes = std::span(p.Attributes).first(p.AttributeCount);
            const auto matches = [&](std::uint8_t location, VertexFormat format, std::size_t offset)
            {
                return std::ranges::any_of(attributes, [&](const auto& a)
                {
                    return a.Location == location && a.Format == format && a.Offset == offset;
                });
            };
            if (!matches(0, { VertexComponent::Float32, 3 }, 0))
                return false;
            if (stride == sizeof(Skin::Item))
                return call.Vertices[0].size() % stride == 0 && (masked ? matches(3, { VertexComponent::UNorm8BGRA, 4 }, offsetof(Skin::Item, Normal)) : matches(2, { VertexComponent::UInt32, 1 }, offsetof(Skin::Item, Normal))) && matches(9, { VertexComponent::Float32, 2 }, offsetof(Skin::Item, UV));
            if (stride == sizeof(Skin::Blade))
                return call.Vertices[0].size() % stride == offsetof(Skin::Blade, Padding) &&
                       matches(4, { VertexComponent::SInt16, 2 }, offsetof(Skin::Blade, Clump)) &&
                       matches(3, { VertexComponent::UNorm8BGRA, 4 }, offsetof(Skin::Blade, Colour)) &&
                       matches(9, { VertexComponent::Float32, 2 }, offsetof(Skin::Blade, UV));
            return call.Vertices[0].size() % stride == 0 &&
                   matches(1, { VertexComponent::UNorm8, 4 }, offsetof(Skin::Vertex, Weights)) &&
                   matches(4, { VertexComponent::SInt16, 4 }, offsetof(Skin::Vertex, Rows));
        }
    }

    bool Skin::ValidateSkin(std::span<const std::byte> vertices)
    {
        // A combined arm and weapon stream can store the strip itself in
        // unused slots. Only indices determine which slots contain bones.
        Runs.clear();
        const auto count = vertices.size() / sizeof(Vertex);
        std::bitset<UINT16_MAX + 1> used;
        if (Indices.empty() || count > used.size() || vertices.size() % sizeof(Vertex))
            return false;
        for (auto index : Indices)
        {
            if (index >= count)
                return false;
            used.set(index);
        }
        const bool sparse = used.count() != count;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (sparse)
            {
                if (!used[i])
                    continue;
                if (Runs.empty() || Runs.back().End != i)
                    Runs.push_back({ i, i });
                Runs.back().End = i + 1;
            }
            Vertex vertex;
            std::memcpy(&vertex, vertices.data() + i * sizeof(Vertex), sizeof(Vertex));
            for (auto row : vertex.Rows)
                if (row < 0 || row % 3 || std::size_t(row) + 3 > std::tuple_size_v<decltype(Pose::Palette)>)
                    return false;
        }
        return true;
    }

    std::shared_ptr<const Skin> Poses::Find(const foundry::host::render::DrawCall& draw)
    {
        const auto vertices = draw.Vertices[0];
        const auto stride = draw.Pipeline.Bindings[0].Stride;
        const bool grass = stride == sizeof(Skin::Blade);
        const auto count = (vertices.size() + stride - 1) / stride;
        auto kind = Animation::Skin;
        if (grass)
            kind = Animation::Grass;
        if (stride == sizeof(Skin::Item))
            kind = Animation::Rigid;
        for (auto& entry : meshes)
        {
            auto existing = entry.lock();
            if (!existing || kind != existing->Kind || existing->Indices.size() < draw.Count || existing->Vertices.size() < vertices.size())
                continue;
            if (!grass && (existing->Indices.size() != draw.Count || existing->Vertices.size() != vertices.size()))
                continue;
            if (!std::memcmp(existing->Indices.data(), draw.Indices.data(), draw.Indices.size()) && !std::memcmp(existing->Vertices.data(), vertices.data(), vertices.size()))
                return existing;
        }
        auto mesh = std::make_shared<Skin>();
        mesh->Kind = kind;
        mesh->Indices.resize(draw.Count);
        std::memcpy(mesh->Indices.data(), draw.Indices.data(), draw.Indices.size());
        if (kind == Animation::Skin ? !mesh->ValidateSkin(vertices) : std::ranges::max(mesh->Indices) >= count)
            return {};
        bool anchored = grass;
        float height = 0, radius = 0;
        if (grass)
        {
            for (std::size_t i = 0; i < count; ++i)
            {
                Skin::Blade blade = {};
                std::memcpy(&blade, vertices.data() + i * stride, offsetof(Skin::Blade, Padding));
                anchored &= (blade.Colour >> 24) == 255;
                const auto& p = blade.Position;
                height = std::max(height, std::abs(p[1]));
                radius = std::max(radius, std::max(std::abs(p[0]), std::abs(p[2])));
                if (blade.Clump[0] < 0 || blade.Clump[0] >= 132)
                    return {};
            }
        }
        mesh->GroundDetail = anchored && height * 4 < radius;
        mesh->Vertices.assign(vertices.begin(), vertices.end());
        std::erase_if(meshes, [](const auto& ptr)
        {
            return ptr.expired();
        });
        meshes.emplace_back(mesh);
        return mesh;
    }

    bool Poses::Capture(std::uint64_t frame, const foundry::host::nv2a::Kelvin& registers, const foundry::host::render::DrawCall& draw, bool foreground, bool motion, std::shared_ptr<const Opacity> mask, bool modulated, std::shared_ptr<const DiffuseMip> diffuse) noexcept
    {
        if ((!motion && (foreground || (!mask && draw.Pipeline.Bindings[0].Stride == sizeof(Skin::Blade)))) || !Animated(registers, draw, bool(mask)))
            return false;
        try
        {
            auto mesh = Find(draw);
            if (!mesh)
                return false;
            constexpr std::size_t ClipStart = 10, PaletteStart = 60;
            // A scene modifier may have fitted the hand to the weapon in the
            // submitted palette. Reproject the bones that wrote this depth.
            using foundry::host::shader::nv2a::VertexConstants;
            const auto& constants = registers.GetConstants();
            auto rows = std::as_bytes(std::span(constants));
            if (draw.VertexUniforms.Bytes.size() == sizeof(VertexConstants))
                rows = draw.VertexUniforms.Bytes.subspan<offsetof(VertexConstants, Constants), sizeof(constants)>();
            const auto clip = rows.subspan<ClipStart * sizeof(Camera::Vector), sizeof(Pose::Clip)>();
            const auto palette = rows.subspan<PaletteStart * sizeof(Camera::Vector), sizeof(Pose::Palette)>();
            std::scoped_lock lock(mutex);
            auto& batch = Current(frame);
            for (const auto& other : batch.Draws)
                if (other.Foreground == foreground && other.Mask == mask && other.Geometry == mesh &&
                    std::memcmp(other.Transform.Clip.data(), clip.data(), clip.size()) == 0 &&
                    (mesh->Kind == Animation::Rigid || std::memcmp(other.Transform.Palette.data(), palette.data(), palette.size()) == 0))
                    return true;
            auto& instance = batch.Draws.emplace_back();
            instance.Geometry = std::move(mesh);
            instance.Diffuse = std::move(diffuse);
            instance.Stream = registers.Value(foundry::host::nv2a::kelvin::SetVertexDataArrayOffset) & 0x0fffffffu;
            instance.Mask = std::move(mask);
            if (instance.Mask)
            {
                using namespace foundry::host::nv2a::kelvin;
                constexpr unsigned Greater = 0x204;
                const auto threshold = (registers.Value(SetAlphaRef) & 255) + (registers.Value(SetAlphaFunc) == Greater);
                instance.Cutoff = std::uint8_t(std::min(255u, threshold));
            }
            instance.Count = draw.Count;
            instance.Foreground = foreground;
            auto& pose = instance.Transform;
            if (instance.Geometry->Kind == Animation::Grass)
            {
                pose.Wind = constants[3];
                pose.Wind[3] = constants[0][1];
                pose.Bend = constants[4];
                pose.Bend[3] = constants[0][0];
                if (modulated && std::isfinite(constants[2][0]) && constants[2][1] > 0 && std::isfinite(constants[2][1]))
                    instance.Fade = { constants[2][0], constants[2][1] };
            }
            std::memcpy(pose.Clip.data(), clip.data(), clip.size());
            if (instance.Geometry->Kind != Animation::Rigid)
                std::memcpy(pose.Palette.data(), palette.data(), palette.size());
            return true;
        }
        catch (const std::bad_alloc&)
        {
            // The underlying draw still has camera motion.
            return false;
        }
    }

    Poses::Batch& Poses::Current(std::uint64_t frame)
    {
        auto& batch = batches[frame % batches.size()];
        if (batch.Index != frame)
        {
            batch.Draws.clear();
            batch.Panes.clear();
            batch.Index = frame;
        }
        return batch;
    }

    bool Poses::CapturePanes(std::uint64_t frame, const foundry::host::render::DrawCall& draw) noexcept
    {
        constexpr std::size_t Limit = 3 * 65536;
        constexpr std::size_t Stride = 24;
        const auto vertices = draw.Vertices[0];
        if (draw.Pipeline.PrimitiveTopology != foundry::host::render::Topology::Triangles || draw.Pipeline.Bindings[0].Stride != Stride ||
            !draw.WideIndices || !draw.Count || draw.Count % 3 || draw.Count > Limit ||
            draw.Indices.size() != draw.Count * sizeof(std::uint32_t) || vertices.size() % Stride)
            return false;
        try
        {
            std::scoped_lock lock(mutex);
            auto& panes = Current(frame).Panes;
            const auto first = panes.size();
            if (first + draw.Count > Limit)
                return false;
            panes.resize(first + draw.Count);
            for (std::size_t i = 0; i < draw.Count; ++i)
            {
                std::uint32_t index;
                std::memcpy(&index, draw.Indices.data() + i * sizeof(index), sizeof(index));
                if (index >= vertices.size() / Stride)
                {
                    panes.resize(first);
                    return false;
                }
                auto& position = panes[first + i];
                std::memcpy(position.data(), vertices.data() + index * Stride, sizeof(position));
            }
            return true;
        }
        catch (const std::bad_alloc&)
        {
            return false;
        }
    }

    void Poses::Release()
    {
        std::scoped_lock lock(mutex);
        batches = {};
        meshes.clear();
    }

    void Poses::CopyActors(std::uint64_t frame, std::vector<Instance>& instances, PaneVertices& panes)
    {
        instances.clear();
        std::scoped_lock lock(mutex);
        auto& batch = batches[frame % batches.size()];
        panes.clear();
        if (batch.Index != frame)
            return;
        panes.swap(batch.Panes);
        for (const auto& draw : batch.Draws)
            if (draw.Foreground ? !draw.Mask : draw.Mask || draw.Geometry->Kind != Animation::Grass)
                instances.push_back(draw);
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
            if (current.Geometry != candidate.Geometry && (!current.Geometry || !candidate.Geometry || current.Geometry->Kind != Animation::Grass || candidate.Geometry->Kind != Animation::Grass))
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
