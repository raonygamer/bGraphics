#include <cmath>
#include <foundry/black/Camera.hpp>
#include <graphics/scene/Camera.hpp>

namespace graphics::scene
{
    std::optional<Camera> Camera::Capture(const black::RenderCamera& source) noexcept
    {
        if (!(source.NearPlane > 0.f && source.FarPlane > source.NearPlane))
            return {};
        Camera result = {};
        const float scale = source.FarPlane / (source.FarPlane - source.NearPlane);
        result.Depth = { scale, -scale * source.NearPlane, 0.f, 1.f };
        for (std::size_t r = 0; r < 4; ++r)
        {
            const auto& p = source.Projection[r].Direction;
            result.WorldToView[r] = { 2.f * p[0] - p[2], p[2] - 2.f * p[1], p[2], r == 3 ? 1.f : 0.f };
        }
        auto& view = result.WorldToView;
        for (int c : { 2, 0, 1 })
        {
            if (c != 2)
            {
                float centre = 0;
                for (int r = 0; r < 3; ++r)
                    centre += view[r][c] * view[r][2];
                result.Projection[c + 2] = centre;
                for (int r = 0; r < 4; ++r)
                    view[r][c] -= centre * view[r][2];
            }
            const float length = std::hypot(view[0][c], view[1][c], view[2][c]);
            if (!(length > 0.0001f) || !std::isfinite(length) || !std::isfinite(view[3][c]))
                return {};
            if (c != 2)
                result.Projection[c] = length;
            for (int r = 0; r < 4; ++r)
                view[r][c] /= length;
            for (int r = 0; r < 3; ++r)
            {
                result.ViewToWorld[c][r] = view[r][c];
                result.ViewToWorld[3][r] -= view[3][c] * view[r][c];
            }
        }
        result.ViewToWorld[3][3] = 1;
        return result;
    }
}
