#pragma once

#include <graphics/Export.hpp>

#include <foundry/host/nv2a/TextureCache.hpp>
#include <graphics/assets/Catalog.hpp>
#include <runner/package/Path.hpp>

#include <atomic>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <unordered_map>

namespace graphics::assets
{
    /// Unlit texture sets: the colour of a disc texture with its painted lighting removed, and the material
    /// channels traced lighting takes from it. A set is named for the disc texture it replaces: `name.dds` is
    /// the colour, `name_s.dds` the specular mask, `name_r.dds` the roughness and `name_n.dds` the tangent-space
    /// normal. Only the colour is required. Each file is an uncompressed BGRA8 DDS of any power-of-two size.
    class GRAPHICS_API MaterialLibrary
    {
    public:
        /// Channels of one set, ready to upload.
        struct Material
        {
            /// Colour with the specular mask in alpha: from `_s` when present, else the colour file's own alpha.
            std::shared_ptr<const foundry::host::nv2a::TextureImage> Colour;
            /// Normal X and Y in red and green, roughness in blue, and in alpha whether the set has a roughness.
            /// Null for a set with neither `_n` nor `_r`.
            std::shared_ptr<const foundry::host::nv2a::TextureImage> Channels;
        };

        /// Reads every set in the directory tree whose name a catalog texture carries. Call once, on a worker.
        ///
        /// @param directory Root of the mod's texture sets.
        /// @param catalog Indexed disc textures.
        /// @param stop Cancellation between files.
        void Load(const runner::package::Path& directory, const Catalog& catalog, std::stop_token stop);
        /// @param hash Disc texture fingerprint.
        /// @return Its set, or null before loading completes and for textures without one. Any thread.
        const Material* Find(std::uint64_t hash) const noexcept;
        /// @return Whether loading has completed with at least one set.
        bool HasMaterials() const noexcept;

    private:
        std::unordered_map<std::uint64_t, Material> materials; ///< Written only before ready is set.
        std::atomic<bool> ready = false;                       ///< Publishes materials to other threads.
    };
}
