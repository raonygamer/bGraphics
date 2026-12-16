#include <graphics/scene/PropSet.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace graphics::scene
{
    void PropMesh::Append(std::span<const std::uint16_t> indices, bool strip)
    {
        for (std::size_t i = 2; i < indices.size(); i += strip ? 1 : 3)
        {
            const auto a = indices[i - 2], b = indices[i - 1], c = indices[i];
            if (a == b || b == c || a == c)
                continue;
            const bool reverse = strip && (i & 1);
            Indices.push_back(reverse ? b : a);
            Indices.push_back(reverse ? a : b);
            Indices.push_back(c);
        }
    }

    bool PropMesh::Decode(std::span<const std::byte> vertices, unsigned stride)
    {
        if (Indices.empty() || stride < sizeof(Point))
            return false;
        const auto [first, last] = std::ranges::minmax(Indices);
        const auto count = std::size_t(last - first) + 1;
        if (count > vertices.size() / stride)
            return false;
        Positions.resize(count);
        for (std::size_t i = 0; i < count; ++i)
            std::memcpy(Positions[i].data(), vertices.data() + i * stride, sizeof(Point));
        auto low = Positions.front(), high = low;
        for (auto& index : Indices)
        {
            index -= first;
            const auto& point = Positions[index];
            for (unsigned i = 0; i < 3; ++i)
            {
                if (!std::isfinite(point[i]))
                    return false;
                low[i] = std::min(low[i], point[i]);
                high[i] = std::max(high[i], point[i]);
            }
        }
        for (unsigned i = 0; i < 3; ++i)
        {
            Centre[i] = (high[i] + low[i]) * .5f;
            Half[i] = (high[i] - low[i]) * .5f;
        }
        return true;
    }

    bool RigidPart::SetPose(const Camera::Matrix& transform) noexcept
    {
        for (unsigned axis = 0; axis < 3; ++axis)
            for (unsigned j = 0; j < 4; ++j)
            {
                if (!std::isfinite(transform[j][axis]))
                    return false;
                Rows[axis][j] = transform[j][axis];
            }
        const auto& a = Rows[0];
        const auto& b = Rows[1];
        const auto& c = Rows[2];
        const float determinant = a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
        return std::isfinite(determinant) && std::abs(determinant) > 1e-9f;
    }

    void RigidPart::Bounds(PropMesh::Point& low, PropMesh::Point& high) const noexcept
    {
        for (unsigned i = 0; i < 3; ++i)
        {
            float centre = Rows[i][3], half = 0;
            for (unsigned j = 0; j < 3; ++j)
            {
                centre += Rows[i][j] * Shape->Centre[j];
                half += std::abs(Rows[i][j]) * Shape->Half[j];
            }
            low[i] = centre - half;
            high[i] = centre + half;
        }
    }

    PropSet::PropSet(std::span<const RigidPart> parts) :
        Parts(parts.begin(), parts.end())
    {
        Streams.reserve(parts.size());
        for (const auto& part : parts)
            Streams.push_back(part.Shape->Stream);
        std::ranges::sort(Streams);
        Streams.erase(std::ranges::unique(Streams).begin(), Streams.end());
    }

    bool PropSet::Contains(std::uint32_t stream) const noexcept
    {
        return std::ranges::binary_search(Streams, stream);
    }
}
