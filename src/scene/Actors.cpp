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

    void Actors::Assemble(std::span<const Instance> instances, const Camera& camera, float radius)
    {
        Positions.clear();
        Indices.clear();
        if (radius > 0)
            Nearby.fill(0);
        for (const auto& instance : instances)
        {
            const auto& mesh = *instance.Geometry;
            if (instance.Foreground || mesh.Kind == Animation::Grass)
                continue;
            const auto rows = WorldRows(instance.Transform, camera);
            const auto base = static_cast<std::uint32_t>(Positions.size());
            const bool rigid = mesh.Kind == Animation::Rigid;
            const std::size_t stride = rigid ? sizeof(Skin::Item) : sizeof(Skin::Vertex);
            Point low, high;
            low.fill(std::numeric_limits<float>::max());
            high.fill(std::numeric_limits<float>::lowest());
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
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                Minimum[axis] = base ? std::min(Minimum[axis], low[axis]) : low[axis];
                Maximum[axis] = base ? std::max(Maximum[axis], high[axis]) : high[axis];
            }
            if (radius > 0)
                Exclude(Nearby, low, high, radius);
        }
    }
}
