#pragma once

#include <cstdint>
#include <graphics/Export.hpp>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/// BLACK disc resources and material bindings.
namespace graphics::assets
{
    /// Collects what the materials of every container do with the textures of the disc. Containers are added one at a
    /// time, with the textures found in each; a texture named by several materials takes all their roles.
    class GRAPHICS_API MaterialUsage
    {
    public:
        /// A texture referenced by name or by its position in a container.
        struct Texture
        {
            std::uint32_t Offset; ///< of its header in the container
            std::uint64_t Key;    ///< Image fingerprint.
            std::string Name;     ///< Name used by models.
        };

        /// Adds the material references of a single disc file.
        /// @param path Relative container path.
        /// @param bytes Contents borrowed for this call.
        /// @param textures All valid headers found in the file.
        void Add(std::string_view path, std::span<const std::uint8_t> bytes, std::span<const Texture> textures);
        /// @return Combined roles after resolving references across files.
        std::unordered_map<std::uint64_t, std::uint32_t> Resolve() const;

    private:
        /// Resolves relative references with bounds checks.
        class Container;

        std::unordered_map<std::uint64_t, std::uint32_t> roles;            ///< Directly resolved material uses.
        std::unordered_map<std::string, std::vector<std::uint64_t>> names; ///< lowercase, every texture on the disc
        std::unordered_map<std::string, std::uint32_t> elsewhere;          ///< named without a texture of its own
    };
}
