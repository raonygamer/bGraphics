#include <algorithm>
#include <bjit/guest/Machine.hpp>
#include <cmath>
#include <cstring>
#include <graphics/scene/Mesh.hpp>
#include <span>

namespace graphics::scene
{
    namespace
    {
        using foundry::GPointer;

        /// Reuses temporary storage for every draw in a unit.
        class Reader
        {
        public:
            /// @param source Machine owning the unit.
            explicit Reader(const bjit::guest::Machine& source) :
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
                if (mesh.Indices.empty())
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
                if (batch.Stride < 12 || batch.Stride > 256 || !Read(batch.Material, material) ||
                    (material.Flags & (black::UnitMaterial::Blended | black::UnitMaterial::Cutout)) || !Array(batch.Draws, batch.Count, draws))
                    return;
                triangles.clear();
                std::uint32_t vertices = 0;
                for (const auto& draw : draws)
                {
                    vertices = std::max(vertices, Triangles(draw));
                    if (mesh.Indices.size() + triangles.size() > MaxIndices)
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
            }

            const bjit::guest::Machine& machine;   ///< Title memory owner.
            Mesh mesh;                             ///< Accumulated triangles.
            std::vector<black::UnitZone> zones;    ///< Zone headers.
            std::vector<black::UnitBatch> batches; ///< Current zone.
            std::vector<black::UnitDraw> draws;    ///< Current material.
            std::vector<std::uint16_t> indices;    ///< One indexed range.
            std::vector<std::uint32_t> triangles;  ///< Current material's expanded indices.
            std::vector<std::byte> bytes;          ///< Interleaved source stream.
        };
    }

    std::shared_ptr<const Mesh> Mesh::Read(const bjit::guest::Machine& machine, GPointer<black::UnitGeometry> root)
    {
        return Reader(machine).Extract(root);
    }
}
