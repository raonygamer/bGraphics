#pragma once

#include <cstdint>
#include <graphics/Export.hpp>
#include <vector>

/// Image operations shared by generation and mip construction.
namespace graphics::upscale
{
    /// A tightly packed four-channel surface.
    struct Pixels
    {
        std::uint32_t Width = 0;        ///< Columns.
        std::uint32_t Height = 0;       ///< Rows.
        std::vector<std::uint8_t> Data; ///< Pixel bytes in row order.

        /// Reserves storage for all four channels.
        /// @param width New column count.
        /// @param height New row count.
        void Resize(std::uint32_t width, std::uint32_t height)
        {
            Width = width;
            Height = height;
            Data.resize(std::size_t(width) * height * 4);
        }
    };

    /// Pads the image and packs channels in network order.
    /// @param image Original surface.
    /// @param margin Border width.
    /// @param repeats Whether to wrap instead of extending edge pixels.
    /// @return The padded surface.
    GRAPHICS_API Pixels Pad(const Pixels& image, std::uint32_t margin, bool repeats);

    /// @param image Model output.
    /// @param margin Scaled context border to discard from all sides.
    /// @return The central image.
    GRAPHICS_API Pixels Crop(const Pixels& image, std::uint32_t margin);

    /// @param image Source surface.
    /// @param width Target width up to the source width.
    /// @param height Target height up to the source height.
    /// @return Area-averaged surface.
    GRAPHICS_API Pixels Shrink(const Pixels& image, std::uint32_t width, std::uint32_t height);

    /// Corrects low-frequency differences after inference.
    struct Fidelity
    {
        float Strength; ///< Fraction of the difference restored per pass.
        int Passes;     ///< Number of corrections.
    };

    /// Restores low frequencies without removing generated fine detail.
    /// @param result Enlarged surface to adjust.
    /// @param original Native-resolution reference.
    /// @param repeats Whether to interpolate across opposite edges.
    /// @param colour RGB correction.
    /// @param alpha Coverage or reflection correction.
    GRAPHICS_API void Restore(Pixels& result, const Pixels& original, bool repeats, Fidelity colour, Fidelity alpha);
}
