#include <algorithm>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <cmath>
#include <cstring>
#include <graphics/scene/Mesh.hpp>
#include <runner/nv2a/TextureFormat.hpp>
#include <span>
#include <string_view>
#include <unordered_map>

namespace graphics::scene
{
    namespace
    {
        using foundry::GPointer;

        /// Reuses temporary storage for every draw in a unit.
        class Reader
        {
        public:
            /// @param indirect Read surface colours for diffuse lighting.
            /// @param opaque Copy indexed positions used for visibility.
            /// @param shadows Include alpha-tested receivers and casters.
            /// @param source Machine owning the unit.
            Reader(const bjit::guest::Machine& source, bool opaque, bool shadows, bool indirect) :
                surfaces(opaque),
                coverage(shadows),
                colours(indirect),
                machine(source)
            {
            }

            /// @param root Currently resident unit.
            /// @return Static geometry copied before the unit may be released.
            std::shared_ptr<const Mesh> Extract(GPointer<black::UnitGeometry> root)
            {
                black::UnitGeometry header = {};
                if (!Read(root, header) || !Array(header.Zones, header.Count, zones))
                    return {};
                for (const auto& zone : zones)
                {
                    if (!Array(zone.Batches, zone.Count, batches))
                        continue;
                    for (std::size_t i = 0; i < batches.size(); ++i)
                        Append(batches[i], zone.Batches + i);
                }
                if (mesh.Indices.empty() && !mesh.Celestial && mesh.Bulbs.empty())
                    return {};
                return std::make_shared<Mesh>(std::move(mesh));
            }

        private:
            /// @tparam T Layout of one relocated record.
            /// @param address Pointer to the first element.
            /// @param out Record to populate.
            /// @return Whether the entire record is readable.
            template <typename T>
            bool Read(GPointer<T> address, T& out) const
            {
                return address && machine.ReadMemory(address.GetAddress(), std::as_writable_bytes(std::span(&out, 1)));
            }

            /// @tparam T Record type.
            /// @param address Start of the array.
            /// @param count Number of entries in the game.
            /// @param out Scratch storage for this level of the hierarchy.
            /// @param maximum Maximum acceptable record count.
            /// @return Whether all entries were read.
            template <typename T>
            bool Array(GPointer<T> address, std::size_t count, std::vector<T>& out, std::size_t maximum = 4096) const
            {
                if (!address || !count || count > maximum)
                    return false;
                out.resize(count);
                return machine.ReadMemory(address.GetAddress(), std::as_writable_bytes(std::span(out)));
            }

            /// @param draw Source topology and index range.
            /// @return Number of vertices required to include all referenced positions.
            std::uint32_t Triangles(const black::UnitDraw& draw)
            {
                const bool strip = draw.Primitive == black::UnitDraw::Strip;
                if ((!strip && draw.Primitive != black::UnitDraw::List) || !Array(draw.Indices, draw.Count & 0xFFFF, indices, 65535))
                    return 0;
                std::uint32_t vertices = 0;
                for (std::size_t i = 0; i + 2 < indices.size(); i += strip ? 1 : 3)
                {
                    auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
                    if (a == b || b == c || a == c)
                        continue;
                    if (strip && (i & 1))
                        std::swap(a, b);
                    triangles.push_back(a);
                    triangles.push_back(b);
                    triangles.push_back(c);
                    vertices = std::max(vertices, std::max({ a, b, c }) + 1u);
                }
                return vertices;
            }

            /// @param batch Range group sharing one vertex stream.
            /// @param location Address supplying the physical mapping window.
            void Append(const black::UnitBatch& batch, GPointer<black::UnitBatch> location)
            {
                constexpr std::size_t MaxVertices = 4u << 20;
                constexpr std::size_t MaxIndices = 12u << 20;
                black::UnitMaterial material = {};
                if (batch.Stride < 12 || batch.Stride > 256 || !Read(batch.Material, material) || !Array(batch.Draws, batch.Count, draws))
                    return;
                const bool cutout = (material.Flags & black::UnitMaterial::Cutout) != 0;
                if (cutout && (!coverage || batch.Stride != sizeof(Canopy::Vertex)))
                    return;
                black::UnitTexture texture = {};
                if ((material.Class == 0 || cutout) && Read(material.Texture, texture))
                {
                    const std::string_view name(texture.Name.data(), std::ranges::find(texture.Name, '\0') - texture.Name.begin());
                    const bool moon = name == "Moon" || name == "moon" || name == "MOON";
                    const bool sky = moon || name == "Sun" || name == "sun" || name == "SUN";
                    if (sky || name == "Bulb")
                    {
                        for (const auto& draw : draws)
                        {
                            std::array<float, 3> centre = {};
                            bool valid = true;
                            for (int i = 0; i < 3; ++i)
                            {
                                centre[i] = (draw.Minimum[i] + draw.Maximum[i]) * .5f;
                                valid &= std::isfinite(centre[i]) && (sky || std::abs(draw.Minimum[i] - draw.Maximum[i]) <= 2);
                            }
                            if (!valid)
                                continue;
                            if (sky)
                            {
                                mesh.Celestial = centre;
                                mesh.Moon = moon;
                            }
                            else if (mesh.Bulbs.size() < 128)
                                mesh.Bulbs.push_back(centre);
                        }
                        if (sky)
                            return;
                    }
                }
                if (!surfaces || (!cutout && (material.Flags & black::UnitMaterial::Blended)))
                    return;
                triangles.clear();
                std::uint32_t vertices = 0;
                for (const auto& draw : draws)
                {
                    vertices = std::max(vertices, Triangles(draw));
                    if (mesh.Indices.size() + triangles.size() > MaxIndices)
                        return;
                }
                if (cutout)
                {
                    if (vertices && mesh.Cutouts.Vertices.size() + vertices <= MaxVertices && mesh.Cutouts.Indices.size() + triangles.size() <= MaxIndices)
                        Cutout(texture, batch.Vertices(location), vertices, material.Texture.GetAddress());
                    return;
                }
                const auto base = static_cast<std::uint32_t>(mesh.Positions.size());
                if (!vertices || base + vertices > MaxVertices || !Array(batch.Vertices(location), (vertices - 1) * batch.Stride + 12, bytes, 65536 * 256))
                    return;
                mesh.Positions.resize(base + vertices);
                for (std::uint32_t i = 0; i < vertices; ++i)
                {
                    auto& position = mesh.Positions[base + i];
                    std::memcpy(position.data(), bytes.data() + i * batch.Stride, sizeof(position));
                    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
                        position = {};
                }
                for (auto index : triangles)
                    mesh.Indices.push_back(base + index);
                if (colours)
                {
                    const auto diffuse = material.Class == 1 || material.Class == 8 ? material.Diffuse : material.Texture;
                    const auto [it, inserted] = samples.try_emplace(diffuse.GetAddress(), 0);
                    if (inserted)
                        it->second = Reflectance(diffuse);
                    mesh.Reflectance.insert(mesh.Reflectance.end(), triangles.size() / 3, it->second);
                }
            }

            /// @param address The unlit diffuse texture, independent of the baked lighting atlas.
            /// @return Packed RGB averaged over a small mip, or neutral grey for unknown materials.
            std::uint32_t Reflectance(GPointer<black::UnitTexture> address)
            {
                using namespace runner::nv2a;
                constexpr std::uint32_t Neutral = 0x808080;
                black::UnitTexture texture = {};
                if (!Read(address, texture) || !texture.Data)
                    return Neutral;
                auto width = texture.Width, height = texture.Height;
                const auto format = GetTextureFormatInfo((texture.Format >> 8) & 255);
                if (!format || !std::has_single_bit(width) || !std::has_single_bit(height) || width > 2048 || height > 2048 || format->Layout == TextureLayout::Linear || format->Encoding == TexelEncoding::I8)
                    return Neutral;
                const auto levels = (texture.Format >> 16) & 15;
                auto data = GPointer<std::byte>((texture.Data & 0x0FFFFFFFu) | (address.GetAddress() & 0xF0000000u));
                for (unsigned mip = 1; mip < levels && width * height > 64; ++mip)
                {
                    data = data + LevelBytes(*format, width, height, 1);
                    width = std::max(1u, width >> 1);
                    height = std::max(1u, height >> 1);
                }
                if (width * height > 4096 || !Array(data, LevelBytes(*format, width, height, 1), bytes, 16384))
                    return Neutral;
                std::vector<std::uint32_t> pixels;
                DecodeLevel(*format, bytes, width, height, 1, 0, {}, pixels);
                if (pixels.empty())
                    return Neutral;
                std::uint32_t rgb = 0;
                for (unsigned shift = 0; shift < 24; shift += 8)
                {
                    std::uint32_t total = 0;
                    for (const auto pixel : pixels)
                        total += (pixel >> shift) & 255;
                    rgb |= (total / std::uint32_t(pixels.size())) << shift;
                }
                return rgb;
            }

            /// @param texture Relocated texture header.
            /// @param stream Interleaved title vertices.
            /// @param count Referenced prefix of the vertex stream.
            /// @param address Physical mapping window of the texture.
            void Cutout(const black::UnitTexture& texture, GPointer<std::byte> stream, std::uint32_t count, std::uint32_t address)
            {
                using namespace runner::nv2a;
                auto& leaves = mesh.Cutouts;
                const auto width = texture.Width, height = texture.Height;
                const auto format = GetTextureFormatInfo((texture.Format >> 8) & 255);
                if (!format || !texture.Data || !width || !height || width > 2048 || height > 2048 || leaves.Alpha.size() + width * height > 16u * 1024 * 1024)
                    return;
                const auto length = LevelBytes(*format, width, height, 1);
                const auto data = GPointer<std::byte>((texture.Data & 0x0FFFFFFFu) | (address & 0xF0000000u));
                if (!Array(data, length, bytes, 16u * 1024 * 1024))
                    return;
                std::vector<std::uint32_t> pixels;
                DecodeLevel(*format, bytes, width, height, 1, 0, {}, pixels);
                if (pixels.size() != width * height || !Array(stream, count * sizeof(Canopy::Vertex), bytes, 65536 * sizeof(Canopy::Vertex)))
                    return;
                const auto base = std::uint32_t(leaves.Vertices.size());
                leaves.Vertices.resize(base + count);
                std::memcpy(leaves.Vertices.data() + base, bytes.data(), bytes.size());
                leaves.Draws.push_back({ std::uint32_t(leaves.Indices.size()), std::uint32_t(triangles.size()), std::uint32_t(leaves.Alpha.size()), width, height });
                for (auto index : triangles)
                    leaves.Indices.push_back(base + index);
                for (auto pixel : pixels)
                    leaves.Alpha.push_back(std::byte(pixel >> 24));
                leaves.Alpha.resize((leaves.Alpha.size() + 3) & ~std::size_t(3));
            }

            bool surfaces;                                            ///< Read opaque geometry for rays or shadow maps.
            bool coverage;                                            ///< Read optional opacity data.
            bool colours;                                             ///< Read one diffuse sample per material.
            std::unordered_map<std::uint32_t, std::uint32_t> samples; ///< Colours by dictionary entry for this unit.
            const bjit::guest::Machine& machine;                      ///< Title memory owner.
            Mesh mesh;                                                ///< Accumulated triangles.
            std::vector<black::UnitZone> zones;                       ///< Zone headers.
            std::vector<black::UnitBatch> batches;                    ///< Current zone.
            std::vector<black::UnitDraw> draws;                       ///< Current material.
            std::vector<std::uint16_t> indices;                       ///< One indexed range.
            std::vector<std::uint32_t> triangles;                     ///< Current material's expanded indices.
            std::vector<std::byte> bytes;                             ///< Interleaved source stream.
        };
    }

    std::shared_ptr<const Mesh> Mesh::Read(const bjit::guest::Machine& machine, GPointer<black::UnitGeometry> root, bool triangles, bool shadows, bool indirect)
    {
        return Reader(machine, triangles, shadows, indirect).Extract(root);
    }
}
