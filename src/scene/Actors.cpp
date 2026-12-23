#include <graphics/scene/Actors.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace graphics::scene
{
    namespace
    {
        /// @param pose Clip rows supplied by the retail vertex program.
        /// @param camera Unjittered projection and camera transform.
        /// @return Model-to-world affine rows.
        Camera::Matrix WorldRows(const Pose& pose, const Camera& camera)
        {
            Camera::Matrix rows = {};
            const auto& lens = camera.Projection;
            const auto& world = camera.ViewToWorld;
            for (int j = 0; j < 4; ++j)
            {
                const float z = pose.Clip[3][j];
                const float x = (pose.Clip[0][j] - z * lens[2]) / lens[0];
                const float y = (pose.Clip[1][j] - z * lens[3]) / lens[1];
                for (int i = 0; i < 3; ++i)
                    rows[i][j] = x * world[0][i] + y * world[1][i] + z * world[2][i] + (j == 3 ? world[3][i] : 0.f);
            }
            return rows;
        }

        /// @param a Captured model-to-world transform.
        /// @param b Transform obtained independently of the current projection.
        /// @return Whether they agree within camera inversion roundoff.
        bool SamePose(const Camera::Matrix& a, const Camera::Matrix& b)
        {
            for (unsigned i = 0; i < 3; ++i)
                for (unsigned j = 0; j < 4; ++j)
                    if (!(std::abs(a[i][j] - b[i][j]) < .0001f))
                        return false;
            return true;
        }

        /// @param row Affine row from a bone or model transform.
        /// @param p Model-space position.
        /// @return One transformed component.
        float Project(const Camera::Vector& row, const Actors::Point& p)
        {
            return row[0] * p[0] + row[1] * p[1] + row[2] * p[2] + row[3];
        }

        /// @param pose Current affine palette.
        /// @param vertex Validated skinned stream element.
        /// @return Position after the same four normalized weights as the vertex shader.
        Actors::Point Blend(const Pose& pose, const Skin::Vertex& vertex)
        {
            Actors::Point point = {};
            for (int i = 0; i < 4; ++i)
            {
                if (!vertex.Weights[i])
                    continue;
                const float weight = vertex.Weights[i] / 255.f;
                for (int axis = 0; axis < 3; ++axis)
                    point[axis] += weight * Project(pose.Palette[vertex.Rows[i] + axis], vertex.Position);
            }
            return point;
        }

        /// @param mask Wrapped cells updated conservatively. Aliases only force extra live queries.
        /// @param low Minimum of the instance bounds.
        /// @param high Maximum of the instance bounds.
        /// @param radius Maximum ray length from the biased origin.
        void Exclude(Actors::Grid& mask, const Actors::Point& low, const Actors::Point& high, float radius)
        {
            int first[3], last[3];
            for (int axis = 0; axis < 3; ++axis)
            {
                first[axis] = int(std::floor((low[axis] - radius) * .5f));
                last[axis] = std::min(first[axis] + 31, int(std::floor((high[axis] + radius) * .5f)));
            }
            std::uint32_t bits = 0;
            for (int x = first[0]; x <= last[0]; ++x)
                bits |= 1u << (x & 31);
            for (int z = first[2]; z <= last[2]; ++z)
                for (int y = first[1]; y <= last[1]; ++y)
                    mask[(z & 31) * 32 + (y & 31)] |= bits;
        }
    }

    bool Actors::AppendPlants(const Instance& instance, const Camera::Matrix& rows, Point& low, Point& high)
    {
        const auto& mesh = *instance.Geometry;
        const auto& mask = *instance.Mask;
        const bool grass = mesh.Kind == Animation::Grass;
        const std::size_t stride = grass ? sizeof(Skin::Blade) : sizeof(Canopy::Vertex);
        const auto base = std::uint32_t(Plants.Vertices.size());
        const auto first = std::uint32_t(Plants.Indices.size());
        if (!instance.Count || instance.Count > mesh.Indices.size() || mask.Pixels.empty())
            return false;
        // Grass strips shorten with distance. The shared mesh can extend beyond the live palette.
        const auto count = 1u + *std::ranges::max_element(std::span(mesh.Indices).first(instance.Count));
        if (base + count > 1u << 20 || first + instance.Count * 3 > 3u << 20)
            return false;
        const auto plane = std::ranges::find_if(offsets, [&](const auto& item)
        {
            return item.first == &mask;
        });
        if (plane == offsets.end() && Plants.Alpha.size() + mask.Pixels.size() > 16u << 20)
            return false;
        for (unsigned i = 0; i < count; ++i)
        {
            auto& vertex = Plants.Vertices.emplace_back();
            const auto* source = mesh.Vertices.data() + i * stride;
            if (grass)
            {
                Skin::Blade blade = {};
                std::memcpy(&blade, source, offsetof(Skin::Blade, Padding));
                const auto& pose = instance.Transform;
                const auto& centre = pose.Palette[blade.Clump[0]];
                for (int axis = 0; axis < 3; ++axis)
                    blade.Position[axis] += centre[axis];
                const float displacement = Project(pose.Wind, blade.Position) * (pose.Bend[3] - float(blade.Colour >> 24) / 255.f);
                for (int axis = 0; axis < 3; ++axis)
                    vertex.Position[axis] = blade.Position[axis] + displacement * pose.Bend[axis];
                // The grass program outputs oD0.a from the palette index. The
                // packed vertex alpha above is the wind weight, not opacity.
                const float fade = (instance.Fade[0] - float(blade.Clump[0])) * instance.Fade[1];
                const float alpha = instance.Fade[1] > 0 ? std::clamp(fade, 0.f, 1.f) : 1.f;
                vertex.Colour = 0xffffffu | (std::uint32_t(alpha * 255.f + .5f) << 24);
                vertex.UV = blade.UV;
            }
            else
                std::memcpy(&vertex, source, sizeof(vertex));
            const auto local = vertex.Position;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                const float v = Project(rows[axis], local);
                if (!(std::abs(v) < 1.e6f))
                {
                    Plants.Vertices.resize(base);
                    return false;
                }
                vertex.Position[axis] = v;
                low[axis] = std::min(low[axis], v);
                high[axis] = std::max(high[axis], v);
            }
        }
        for (std::uint32_t j = 2; j < instance.Count; ++j)
        {
            const auto a = mesh.Indices[j - 2], b = mesh.Indices[j - 1], c = mesh.Indices[j];
            if (a == b || a == c || b == c)
                continue;
            Plants.Indices.push_back(base + a);
            Plants.Indices.push_back(base + b);
            Plants.Indices.push_back(base + c);
        }
        if (first == Plants.Indices.size())
        {
            Plants.Vertices.resize(base);
            return false;
        }
        // Only accepted strips participate in the plane offsets and the layout stamp.
        const auto offset = plane == offsets.end() ? std::uint32_t(Plants.Alpha.size()) : plane->second;
        if (plane == offsets.end())
        {
            Plants.Alpha.insert(Plants.Alpha.end(), mask.Pixels.begin(), mask.Pixels.end());
            offsets.emplace_back(&mask, offset);
        }
        const auto index = Plants.Draws.size();
        if (index == strips.size())
            strips.emplace_back();
        auto& strip = strips[index];
        if (strip.Shape != instance.Geometry || strip.Mask != instance.Mask || strip.Count != instance.Count || strip.Fade != instance.Fade || strip.Cutoff != instance.Cutoff)
        {
            strip = { instance.Geometry, instance.Mask, instance.Count, instance.Fade, instance.Cutoff };
            PlantLayout = PlantRevision;
        }
        Plants.Draws.push_back({ first, std::uint32_t(Plants.Indices.size()) - first, offset, mask.Width, mask.Height, instance.Cutoff });
        return true;
    }

    void Actors::MarkWind(const Canopy::Range& range, float radius)
    {
        // Degenerate connectors have already been removed. A strip may span
        // the entire hillside even when it consists of isolated grass cards.
        const auto& indices = Plants.Indices;
        const auto end = range.First + range.Count;
        for (auto i = range.First; i < end;)
        {
            auto low = Plants.Vertices[indices[i]].Position;
            auto high = low;
            const auto first = i;
            do
            {
                const auto& p = Plants.Vertices[indices[i]].Position;
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    low[axis] = std::min(low[axis], p[axis]);
                    high[axis] = std::max(high[axis], p[axis]);
                }
                ++i;
                if ((i - first) % 3 == 0)
                {
                    if (i == end || indices[i] != indices[i - 2] || indices[i + 1] != indices[i - 1])
                        break;
                    i += 2;
                }
            }
            while (i < end);
            Exclude(Sway, low, high, radius);
        }
    }

    void Actors::Include(const Point& low, const Point& high)
    {
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            Minimum[axis] = Changed ? std::min(Minimum[axis], low[axis]) : low[axis];
            Maximum[axis] = Changed ? std::max(Maximum[axis], high[axis]) : high[axis];
        }
        Changed = true;
    }

    bool Actors::AppendModel(const Instance& instance, const Camera::Matrix& rows, Point& low, Point& high)
    {
        const auto& mesh = *instance.Geometry;
        const auto base = static_cast<std::uint32_t>(Positions.size());
        const bool rigid = mesh.Kind == Animation::Rigid;
        const std::size_t stride = rigid ? sizeof(Skin::Item) : sizeof(Skin::Vertex);
        bool valid = true;
        const auto append = [&](std::size_t first, std::size_t end)
        {
            for (std::size_t offset = first * stride; offset < end * stride; offset += stride)
            {
                Point local;
                if (rigid)
                    std::memcpy(&local, mesh.Vertices.data() + offset, sizeof(local));
                else
                {
                    Skin::Vertex vertex;
                    std::memcpy(&vertex, mesh.Vertices.data() + offset, sizeof(vertex));
                    local = Blend(instance.Transform, vertex);
                }
                auto& p = Positions.emplace_back();
                for (int axis = 0; axis < 3; ++axis)
                {
                    p[axis] = Project(rows[axis], local);
                    valid &= std::abs(p[axis]) < 1e8f;
                    low[axis] = std::min(low[axis], p[axis]);
                    high[axis] = std::max(high[axis], p[axis]);
                }
            }
        };
        const auto count = mesh.Vertices.size() / stride;
        if (mesh.Runs.empty())
            append(0, count);
        else
        {
            // Retain strip offsets without skinning gaps or expanding the bounds.
            for (const auto& run : mesh.Runs)
            {
                Positions.resize(base + run.First);
                append(run.First, run.End);
            }
            Positions.resize(base + count);
        }
        if (!valid || Positions.size() == base)
        {
            Positions.resize(base);
            return false;
        }
        return true;
    }

    void Actors::UpdateLayout()
    {
        if (std::ranges::equal(opaque, current, [](const Solid& a, const Solid& b)
        {
            return a.Shape == b.Shape && a.Count == b.Count && a.Diffuse == b.Diffuse && a.Foreground == b.Foreground;
        }))
            return;

        ++Layout;
        Indices.clear();
        Attributes.clear();
        Maps.clear();
        Texels = 0;
        std::uint32_t base = 0;
        ForegroundStart = UINT32_MAX;
        for (const auto& instance : current)
        {
            if (instance.Foreground && ForegroundStart == UINT32_MAX)
                ForegroundStart = static_cast<std::uint32_t>(Indices.size() / 3);
            const auto& mesh = *instance.Shape;
            const bool rigid = mesh.Kind == Animation::Rigid;
            const auto stride = rigid ? sizeof(Skin::Item) : sizeof(Skin::Vertex);
            const auto count = static_cast<std::uint32_t>(mesh.Vertices.size() / stride);
            if (instance.Diffuse || !Attributes.empty())
            {
                // The texture remains in shared storage until the retired slot
                // needs it. An earlier untextured draw keeps a zero descriptor.
                Attributes.resize(base + count);
                if (const auto& image = instance.Diffuse)
                {
                    std::uint32_t offset = 0;
                    for (const auto& entry : Maps)
                    {
                        if (entry == image)
                            break;
                        offset += static_cast<std::uint32_t>(entry->Pixels.size());
                    }
                    if (offset == Texels && Texels + image->Pixels.size() <= (1u << 20))
                    {
                        Maps.push_back(image);
                        Texels += static_cast<std::uint32_t>(image->Pixels.size());
                    }
                    if (offset < Texels)
                    {
                        const auto first = rigid ? offsetof(Skin::Item, UV) : offsetof(Skin::Vertex, UV);
                        for (auto i = base; i < base + count; ++i)
                        {
                            auto& vertex = Attributes[i];
                            std::memcpy(vertex.UV.data(), mesh.Vertices.data() + (i - base) * stride + first, sizeof(vertex.UV));
                            if (std::isfinite(vertex.UV[0]) && std::isfinite(vertex.UV[1]))
                                vertex.Map = image->Dimensions | (offset + 1);
                        }
                    }
                }
            }
            for (std::uint32_t j = 2; j < instance.Count; ++j)
            {
                const auto a = mesh.Indices[j - 2], b = mesh.Indices[j - 1], c = mesh.Indices[j];
                if (a == b || a == c || b == c)
                    continue;
                Indices.push_back(base + a);
                Indices.push_back(base + b);
                Indices.push_back(base + c);
            }
            base += count;
        }
        if (ForegroundStart == UINT32_MAX)
            ForegroundStart = static_cast<std::uint32_t>(Indices.size() / 3);
    }

    bool Actors::Solid::Matches(const Instance& instance, const Camera::Matrix& rows) const noexcept
    {
        if (Shape != instance.Geometry || Shape->Kind != Animation::Rigid || Count != instance.Count || Mask != instance.Mask || Cutoff != instance.Cutoff || Diffuse != instance.Diffuse)
            return false;
        return SamePose(Rows, rows);
    }

    bool Actors::Solid::Rests(const Instance& instance, std::span<const Point> now, std::span<const Point> before) const noexcept
    {
        // Bones reach the vertex program through the camera, so a still pose
        // differs by roundoff alone, far below a millimetre.
        constexpr float Tolerance = .001f;
        if (Shape != instance.Geometry || Shape->Kind != Animation::Skin || Foreground || Count != instance.Count || Mask != instance.Mask || Cutoff != instance.Cutoff || Diffuse != instance.Diffuse)
            return false;
        if (First > before.size() || before.size() - First < now.size())
            return false;
        return std::ranges::equal(now, before.subspan(First, now.size()), [](const Point& a, const Point& b)
        {
            return std::abs(a[0] - b[0]) < Tolerance && std::abs(a[1] - b[1]) < Tolerance && std::abs(a[2] - b[2]) < Tolerance;
        });
    }

    void Actors::AssembleBatch(std::span<const Instance> instances, const Camera& camera, float radius, bool masked)
    {
        auto& previous = masked ? leaves : opaque;
        // Keep one stable order even if only a subset of the parts was drawn.
        const auto visit = [&](auto&& accept)
        {
            // The first-person model follows the world models, so its triangles form one
            // range that reflection rays alone can intersect.
            for (int layer = 0; layer < (masked ? 1 : 2); ++layer)
            {
                for (const auto& instance : instances)
                {
                    if (instance.Foreground != (layer == 1) || instance.Geometry->GroundDetail || masked != bool(instance.Mask) || (!masked && instance.Geometry->Kind == Animation::Grass))
                        continue;
                    if (Props && instance.Geometry->Kind == Animation::Rigid && Props->Contains(instance.Stream))
                        continue;
                    if (!accept(instance, WorldRows(instance.Transform, camera)))
                        return false;
                }
            }
            return true;
        };
        std::size_t index = 0;
        const bool reuse = (!masked || !Wind) && visit([&](const Instance& instance, const Camera::Matrix& rows)
        {
            return index < previous.size() && previous[index++].Matches(instance, rows);
        });
        if (reuse && index == previous.size())
        {
            if (radius > 0)
                for (const auto& object : previous)
                    if (!object.Foreground)
                        Exclude(Nearby, object.Low, object.High, radius);
            return;
        }

        const auto lastLow = WindLow, lastHigh = WindHigh;
        const bool hadWind = Wind;
        if (masked)
        {
            ++PlantRevision;
            Wind = false;
            Plants.Vertices.clear();
            Plants.Indices.clear();
            Plants.Draws.clear();
            Plants.Alpha.clear();
        }
        else
        {
            ++Revision;
            // A skinned model is compared with where its vertices were last drawn.
            rested.swap(Positions);
            Positions.clear();
        }
        const auto invalidate = [&](const Point& low, const Point& high)
        {
            Include(low, high);
            if (radius > 0)
                Exclude(Moving, low, high, radius);
        };
        visit([&](const Instance& instance, const Camera::Matrix& rows)
        {
            Point low, high;
            low.fill(std::numeric_limits<float>::max());
            high.fill(std::numeric_limits<float>::lowest());
            const auto first = static_cast<std::uint32_t>(Positions.size());
            if (!(masked ? AppendPlants(instance, rows, low, high) : AppendModel(instance, rows, low, high)))
                return true;
            if (instance.Geometry->Kind == Animation::Grass)
            {
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    WindLow[axis] = Wind ? std::min(WindLow[axis], low[axis]) : low[axis];
                    WindHigh[axis] = Wind ? std::max(WindHigh[axis], high[axis]) : high[axis];
                }
                Wind = true;
                if (radius > 0)
                    MarkWind(Plants.Draws.back(), radius);
                return true;
            }
            if (instance.Foreground)
            {
                // It moves with the camera and casts no ambient or diffuse
                // occlusion, so it never invalidates cached world samples.
                current.push_back({ instance.Geometry, rows, low, high, instance.Mask, instance.Count, instance.Cutoff, instance.Diffuse, first, true });
                return true;
            }
            if (radius > 0)
                Exclude(Nearby, low, high, radius);
            // A character keeps its shadow while its pose holds still, as a
            // corpse or a frozen enemy does, like a rigid model that stays put.
            const bool rigid = instance.Geometry->Kind == Animation::Rigid;
            const auto now = std::span<const Point>(Positions).subspan(first);
            const auto match = std::ranges::find_if(previous, [&](const Solid& old)
            {
                return !old.Retained && (rigid ? old.Matches(instance, rows) : !masked && old.Rests(instance, now, rested));
            });
            if (match == previous.end())
                invalidate(low, high);
            else
                match->Retained = true;
            current.push_back({ instance.Geometry, rows, low, high, instance.Mask, instance.Count, instance.Cutoff, instance.Diffuse, first });
            return true;
        });
        for (const auto& old : previous)
            if (!old.Retained)
                invalidate(old.Low, old.High);
        if (!masked)
            UpdateLayout();
        if (masked && strips.size() != Plants.Draws.size())
        {
            strips.resize(Plants.Draws.size());
            PlantLayout = PlantRevision;
        }
        if (masked && hadWind && !Wind)
            Include(lastLow, lastHigh);
        previous.swap(current);
        current.clear();
        offsets.clear();
    }

    void Actors::UpdateProps(const std::shared_ptr<const PropSet>& parts, float radius)
    {
        if (Props == parts)
            return;
        const auto previous = Props ? std::span(Props->Parts) : std::span<const RigidPart>();
        const auto currentParts = parts ? std::span(parts->Parts) : std::span<const RigidPart>();
        const auto invalidate = [&](const RigidPart& part)
        {
            Point low, high;
            part.Bounds(low, high);
            Include(low, high);
            if (radius > 0)
                Exclude(Moving, low, high, radius);
        };
        // Retained instances participate in the cached scene. Only invalidate
        // the old and new extents of a part that actually changed in the game.
        std::size_t before = 0, after = 0;
        while (before < previous.size() || after < currentParts.size())
        {
            if (after == currentParts.size() || (before < previous.size() && previous[before].ID < currentParts[after].ID))
                invalidate(previous[before++]);
            else if (before == previous.size() || previous[before].ID > currentParts[after].ID)
                invalidate(currentParts[after++]);
            else
            {
                if (previous[before] != currentParts[after])
                {
                    invalidate(previous[before]);
                    invalidate(currentParts[after]);
                }
                ++before;
                ++after;
            }
        }
        Props = parts;
    }

    void Actors::Assemble(std::span<const Instance> instances, const Camera& camera, float radius, const std::shared_ptr<const PropSet>& parts)
    {
        Changed = false;
        if (radius > 0)
        {
            Nearby.fill(0);
            Moving.fill(0);
        }
        UpdateProps(parts, radius);
        AssembleBatch(instances, camera, radius, false);
        if (radius > 0)
        {
            const auto last = Sway;
            Sway.fill(0);
            AssembleBatch(instances, camera, radius, true);
            for (std::size_t i = 0; i < Moving.size(); ++i)
            {
                Nearby[i] |= Sway[i];
                Moving[i] |= last[i] ^ Sway[i];
            }
        }
        else
            AssembleBatch(instances, camera, radius, true);
    }
}
