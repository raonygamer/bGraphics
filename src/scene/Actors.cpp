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
        std::uint32_t offset;
        if (plane != offsets.end())
            offset = plane->second;
        else
        {
            if (Plants.Alpha.size() + mask.Pixels.size() > 16u << 20)
                return false;
            offset = std::uint32_t(Plants.Alpha.size());
            Plants.Alpha.append_range(mask.Pixels);
            offsets.emplace_back(&mask, offset);
        }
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
                vertex.Colour = 0xffffffff;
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
        Plants.Draws.push_back({ first, std::uint32_t(Plants.Indices.size()) - first, offset, mask.Width, mask.Height, instance.Cutoff });
        return true;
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

    void Actors::Assemble(std::span<const Instance> instances, const Camera& camera, float radius)
    {
        Wind = false;
        Changed = false;
        current.clear();
        const auto same = [](const Solid& old, const Instance& instance, const Camera::Matrix& rows)
        {
            if (old.Shape != instance.Geometry || old.Shape->Kind != Animation::Rigid)
                return false;
            // Inverting the camera projection introduces roundoff even for an immobile object.
            for (unsigned i = 0; i < 3; ++i)
                for (unsigned j = 0; j < 4; ++j)
                    if (!(std::abs(rows[i][j] - old.Rows[i][j]) < .0001f))
                        return false;
            return true;
        };
        std::size_t solid = 0;
        bool reuse = true;
        for (const auto& instance : instances)
        {
            if (instance.Foreground || instance.Mask || instance.Geometry->Kind == Animation::Grass)
                continue;
            if (solid >= previous.size() || !same(previous[solid], instance, WorldRows(instance.Transform, camera)))
            {
                reuse = false;
                break;
            }
            ++solid;
        }
        reuse &= solid == previous.size();
        if (!reuse)
        {
            ++Revision;
            Positions.clear();
            Indices.clear();
        }
        Plants.Vertices.clear();
        Plants.Indices.clear();
        Plants.Draws.clear();
        Plants.Alpha.clear();
        offsets.clear();
        if (radius > 0)
        {
            Nearby.fill(0);
            Moving.fill(0);
            if (reuse)
                for (const auto& object : previous)
                    Exclude(Nearby, object.Low, object.High, radius);
        }
        for (const auto& instance : instances)
        {
            const auto& mesh = *instance.Geometry;
            if (instance.Foreground || (!instance.Mask && (reuse || mesh.Kind == Animation::Grass)))
                continue;
            const auto rows = WorldRows(instance.Transform, camera);
            const auto base = static_cast<std::uint32_t>(Positions.size());
            const bool rigid = mesh.Kind == Animation::Rigid;
            const std::size_t stride = rigid ? sizeof(Skin::Item) : sizeof(Skin::Vertex);
            Point low, high;
            low.fill(std::numeric_limits<float>::max());
            high.fill(std::numeric_limits<float>::lowest());
            if (instance.Mask)
            {
                if (AppendPlants(instance, rows, low, high))
                {
                    Wind |= mesh.Kind == Animation::Grass;
                    if (radius > 0)
                    {
                        Exclude(Nearby, low, high, radius);
                        Exclude(Moving, low, high, radius);
                    }
                }
                continue;
            }
            bool valid = true;
            for (std::size_t offset = 0; offset + stride <= mesh.Vertices.size(); offset += stride)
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
            if (!valid || Positions.size() == base)
            {
                Positions.resize(base);
                continue;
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
            const auto match = rigid ? std::ranges::find_if(previous, [&](const Solid& old)
            {
                return same(old, instance, rows);
            })
                                     : previous.end();
            if (match == previous.end())
                Include(low, high);
            else
                match->Shape.reset();
            current.push_back({ instance.Geometry, rows, low, high });
            if (radius > 0)
                Exclude(Nearby, low, high, radius);
        }
        if (!reuse)
        {
            for (const auto& old : previous)
                if (old.Shape)
                    Include(old.Low, old.High);
            previous.swap(current);
            current.clear();
        }
        if (radius > 0 && Changed)
            Exclude(Moving, Minimum, Maximum, radius);
        offsets.clear();
    }
}
