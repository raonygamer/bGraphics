#pragma once

#include <graphics/Export.hpp>

#include <array>
#include <cstdint>
#include <optional>

/// Retail display state.
namespace black
{
    struct RenderCamera;
}

namespace graphics::scene
{
    /// Row-vector matrices for the submitted view, independent of the lifetime of the guest camera.
    struct GRAPHICS_API Camera
    {
        using Vector = std::array<float, 4>;  ///< Homogeneous vector.
        using Matrix = std::array<Vector, 4>; ///< Row-major affine transform.
        Matrix WorldToView;                   ///< Maps a world point into eye space looking along positive Z.
        Matrix ViewToWorld;                   ///< Inverse transform for primary rays and reprojection.
        Vector Projection;                    ///< X and Y projection scales and principal point offset.
        Vector Depth;                         ///< Perspective depth scale, offset and stored range.

        /// @param previous Previous sampled camera.
        /// @param lens Current projection before temporal sampling.
        /// @param previousLens Previous projection before temporal sampling.
        /// @return World ray delta to the previous sample at unit view depth with W set to one, or zero when the camera changed.
        Vector SampleShift(const Camera& previous, const Vector& lens, const Vector& previousLens) const noexcept;

        /// @param source RenderWare camera drawing the current frame.
        /// @return Projection factored into view and perspective, empty for an invalid lens.
        /// @note The USA scene camera projects to fractions of the viewport with positive Y down.
        static std::optional<Camera> Capture(const black::RenderCamera& source) noexcept;
    };
}
