#include <cmath>
#include <foundry/black/Camera.hpp>
#include <graphics/scene/Camera.hpp>

/// @return Whether the captured view preserves the guest camera, including its principal point and depth.
int main()
{
    using graphics::scene::Camera;
    black::RenderCamera source = {};
    if (Camera::Capture(source))
        return 1;
    source.NearPlane = 0.125f;
    source.FarPlane = 1024.f;
    if (Camera::Capture(source))
        return 2;

    // The camera at (3, 2, 4) looks down world X. Project onto a shifted window with Y down.
    source.Projection[0].Direction = { 0.625f, 0.25f, 1.f };
    source.Projection[1].Direction = { 0.f, -1.5f, 0.f };
    source.Projection[2].Direction = { 1.f, 0.f, 0.f };
    source.Projection[3].Direction = { -5.875f, 2.25f, -3.f };
    const auto camera = Camera::Capture(source);
    constexpr Camera::Vector Position = { 3.f, 2.f, 4.f, 1.f };
    constexpr Camera::Vector Lens = { 2.f, 3.f, 0.25f, 0.5f };
    if (!camera || camera->ViewToWorld[3] != Position || camera->Projection != Lens)
        return 3;
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j)
        {
            float value = 0;
            for (unsigned k = 0; k < 4; ++k)
                value += camera->WorldToView[i][k] * camera->ViewToWorld[k][j];
            if (std::abs(value - float(i == j)) > 0.00001f)
                return 4;
        }
    const auto& depth = camera->Depth;
    if (std::abs(depth[0] + depth[1] / source.NearPlane) > 0.00001f || std::abs(depth[0] + depth[1] / source.FarPlane - 1.f) > 0.00001f)
        return 5;
    return 0;
}
