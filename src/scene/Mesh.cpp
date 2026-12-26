#include <algorithm>
#include <bit>
#include <bjit/guest/Machine.hpp>
#include <cmath>
#include <cstring>
#include <foundry/host/nv2a/TextureFormat.hpp>
#include <graphics/scene/DiffuseMip.hpp>
#include <graphics/scene/Mesh.hpp>
#include <graphics/scene/PropTable.hpp>
#include <graphics/scene/SilhouetteLibrary.hpp>
#include <optional>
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
            /// @param reflections Include textures at reflection resolution.
            /// @param models Include placed cutout meshes in the ray scene.
            /// @param indirect Read surface colours for diffuse lighting.
            /// @param lights Extract local emitters and shafts.
            /// @param opaque Copy indexed positions used for visibility.
            /// @param shadows Include alpha-tested receivers and casters.
            /// @param source Machine owning the unit.
            /// @param meshes Packaged meshes standing in for cutouts in the ray scene.
            Reader(const bjit::guest::Machine& source, bool opaque, bool shadows, bool indirect, bool lights, bool reflections, bool models, SilhouetteLibrary& meshes) :
                surfaces(opaque),
                coverage(shadows),
                lighting(lights),
                placed(models),
                colours(indirect || reflections),
                textured(reflections),
                library(meshes),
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
                if (placed)
                    mesh.Cutouts.Placed = static_cast<std::uint32_t>(mesh.Cutouts.Draws.size());
                if (lighting || placed)
                    Placements(header);
                if (lighting)
                {
                    Fixture::AddPanels(mesh.Fixtures, panels, halos, mesh.Panels);
                    std::ranges::sort(mesh.Panels);
                    Fixture::AddLamps(mesh.Fixtures, beams, housings);
                    Fixture::Aim(mesh.Fixtures, beams);
                    Cover::Fit(mesh.Fixtures, mesh.Positions, mesh.Indices);
                    Fixture::Reach(mesh.Fixtures, mesh.Positions, mesh.Indices);
                    std::ranges::sort(mesh.Shafts);
                    std::ranges::sort(mesh.Illumination);
                    std::ranges::sort(mesh.Emissive);
                }
                AddOutlines();
                if (mesh.Indices.empty() && !mesh.Celestial && mesh.Fixtures.empty() && mesh.Shafts.empty() && mesh.Illumination.empty())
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

            /// @param stream Interleaved gradient mesh in the physical mapping window.
            /// @param parameters Material constants bound by the game.
            /// @param model Whether positions are local to a placed model.
            /// @param target Lights in the same space as the vertex stream.
            /// @param sheet Whether the gradient describes light in the air.
            /// @param glow Optional tint of the emitting material, even for a flat halo.
            void Additive(GPointer<std::byte> stream, GPointer<black::AdditiveParameters> parameters, bool model, std::vector<Fixture>& target, bool sheet = false, Fixture::Point* glow = nullptr)
            {
                black::AdditiveParameters constants = {};
                if (!Read(parameters, constants) || !(constants.Distance > 0))
                    return;
                Fixture::Point colour = {};
                for (unsigned i = 0; i < 3; ++i)
                    colour[i] = std::clamp(constants.Colour[i], 0.f, 1.f);
                triangles.clear();
                unsigned count = 0;
                for (const auto& draw : draws)
                    count = std::max(count, Triangles(draw));
                if (!Array(stream.As<Fixture::Vertex>(), count, glows, 65536))
                    return;
                const auto gradient = Fixture::Extract(glows, triangles, colour, model, target, model ? nullptr : &beams, constants.Colour[3], sheet, model ? nullptr : &halos);
                if (glow && !triangles.empty() && constants.Colour[3] > 0)
                    *glow = colour;
                const auto physical = stream.GetAddress() & 0x0fffffff;
                if (gradient == Fixture::Gradient::Shaft)
                    mesh.Shafts.push_back(physical);
                else if (gradient == Fixture::Gradient::Illumination)
                    mesh.Illumination.push_back(physical);
            }

            /// Local emitters and projector lens shared by matching placements.
            struct Fitting
            {
                std::vector<Fixture> Lights; ///< Glow meshes in model space.
                Fixture::Point Glow = {};    ///< Material tint before fitting a direction to the gradient.
                Fixture::Point Low = {};     ///< Minimum of the projector lens.
                Fixture::Point High = {};    ///< Maximum, equal to Low without a lens.
            };

            /// @param model Model with local joint frames.
            /// @param joint Joint of the batch, or 255 for model space.
            /// @param sources Emission measured in the same space as the vertices.
            /// @return Whether the bind transform chain reaches a root.
            bool Bind(const black::UnitModel& model, std::uint8_t joint, std::span<Fixture> sources) const
            {
                int frame = joint == 255 ? -1 : joint;
                for (unsigned n = 0; frame != -1 && n < model.FrameCount && n < 256; ++n)
                {
                    Fixture::Matrix pose = {};
                    if (frame < 0 || unsigned(frame) >= model.FrameCount || !model.Frames || !model.Parents || !Read(model.Frames + frame, pose) || !Read(model.Parents + frame, frame))
                        return false;
                    for (auto& source : sources)
                        source.Transform(pose);
                }
                return frame == -1;
            }

            /// @param address Relocated model.
            /// @param model Its relocated material and vertex tables.
            /// @param fitting Emitting faces before placement.
            void FindFaces(GPointer<black::UnitModel> address, const black::UnitModel& model, Fitting& fitting)
            {
                for (unsigned i = 0; i < model.Count && i < 64; ++i)
                {
                    const auto& part = parts[i];
                    const auto& stream = streams[i];
                    if (part.Material < 0 || unsigned(part.Material) + sizeof(black::ModelMaterial) > model.MaterialBytes || stream.Stride != 24)
                        continue;
                    black::ModelMaterial material = {};
                    if (!Read((model.Materials + part.Material).As<black::ModelMaterial>(), material) || (material.Class != 0 && material.Class != 2))
                        continue;
                    black::UnitTexture texture = {};
                    if (material.Texture && !Read(material.Texture, texture))
                        continue;
                    const std::string_view name(texture.Name.data(), std::ranges::find(texture.Name, '\0') - texture.Name.begin());
                    const bool tubes = name == "WhiteLight" || (name == "LobbyStripLight" && fitting.Glow != Fixture::Point{});
                    const bool projector = name == "JL_Bnk_Light" && part.Frame == 255;
                    // Some projector heads share their texture with the pole.
                    // Only a fitted face matching a cone can replace its origin.
                    // Naszran Town places each bulb as a breakable model of its
                    // own. Glass1 occurs only in that mission, and only as these
                    // closed shells 0.24 to 0.3 m across. Unit profiles switch
                    // off the bulbs that the game's baked lighting leaves dark.
                    const bool globe = name == "Glass1" && model.Count == 1;
                    const bool lens = globe || (material.Class == 0 && !tubes && !projector && (name == "Bulb" || fitting.Glow != Fixture::Point{}));
                    if ((!tubes && !projector && !lens) || !Array(stream.Draws, stream.Count, draws))
                        continue;
                    const auto base = GPointer<std::byte>((stream.Physical & 0x0fffffff) | (address.GetAddress() & 0xf0000000));
                    triangles.clear();
                    unsigned count = 0;
                    for (const auto& draw : draws)
                        count = std::max(count, Triangles(draw));
                    if (triangles.empty() || !Array(base, count * stream.Stride, bytes, 65536 * 24))
                        continue;
                    Fixture::Point low, high;
                    faces.clear();
                    for (std::size_t j = 0; j < triangles.size(); ++j)
                    {
                        Fixture::Point position;
                        std::memcpy(position.data(), bytes.data() + triangles[j] * stream.Stride, sizeof(position));
                        if (lens)
                        {
                            faces.push_back(position);
                            continue;
                        }
                        if (!j)
                            low = high = position;
                        for (unsigned k = 0; k < 3; ++k)
                        {
                            low[k] = std::min(low[k], position[k]);
                            high[k] = std::max(high[k], position[k]);
                        }
                    }
                    if (projector)
                    {
                        fitting.Low = low;
                        fitting.High = high;
                        continue;
                    }
                    Fixture source = { {}, fitting.Glow == Fixture::Point{} ? Fixture::Point{ 1, 1, 1 } : fitting.Glow };
                    source.Parts = std::uint64_t{ 1 } << i;
                    if (lens)
                    {
                        if (!source.FitLens(faces, globe) || !Bind(model, part.Frame, std::span(&source, 1)) || !source.Attach(fitting.Lights, name == "Bulb" || globe))
                            continue;
                    }
                    else
                    {
                        if (fitting.Lights.size() > 1 || !source.FitTubes(low, high, fitting.Glow != Fixture::Point{}) || !Bind(model, part.Frame, std::span(&source, 1)))
                            continue;
                        if (!fitting.Lights.empty())
                            source.Colour = fitting.Lights.front().Colour;
                        fitting.Lights.assign(1, source);
                    }
                    mesh.Emissive.push_back(stream.Physical & 0x0fffffffu);
                }
            }

            /// @param address Relocated model definition.
            /// @param output Emitters in model space, shared by all placements.
            void Model(GPointer<black::UnitModel> address, Fitting& output)
            {
                black::UnitModel model = {};
                if (!Read(address, model) || !model.Materials || !Array(model.Parts, model.Count, parts) || !Array(model.Batches, model.Count, streams))
                    return;
                for (unsigned i = 0; i < model.Count; ++i)
                {
                    const auto& part = parts[i];
                    const auto& stream = streams[i];
                    if (placed && part.Material >= 0 && unsigned(part.Material) + sizeof(black::ModelMaterial) <= model.MaterialBytes)
                    {
                        black::ModelMaterial material = {};
                        if (Read((model.Materials + part.Material).As<black::ModelMaterial>(), material))
                        {
                            const auto batch = model.Batches + i;
                            if (stream.Stride == sizeof(Canopy::Vertex) && (material.Class == 0 || material.Class == 2) && (material.Flags & black::UnitMaterial::Cutout))
                                PlacedCutout(batch, stream, material);
                            else if (colours && material.Class <= 2 && !(material.Flags & (black::UnitMaterial::Blended | black::UnitMaterial::Cutout)))
                            {
                                const auto colour = Sample(material.Texture);
                                if (auto shape = PropTable::Read(machine, batch, material, bytes))
                                {
                                    shape->Describe(mesh.Diffuse, colour, bytes, stream.Stride);
                                    mesh.Parts.emplace(batch.GetAddress(), std::move(shape));
                                }
                            }
                        }
                    }
                    if (!lighting || !model.Parameters || stream.Stride != sizeof(Fixture::Vertex) || part.Material < 0 || part.Parameters < 0 || unsigned(part.Material) >= model.MaterialBytes || unsigned(part.Parameters) + sizeof(black::AdditiveParameters) > model.ParameterBytes)
                        continue;
                    std::uint8_t kind = 0;
                    if (!Read((model.Materials + part.Material).As<std::uint8_t>(), kind) || kind != 10 || !Array(stream.Draws, stream.Count, draws))
                        continue;
                    const auto base = GPointer<std::byte>((stream.Physical & 0x0fffffff) | (address.GetAddress() & 0xf0000000));
                    std::vector<Fixture> local;
                    Additive(base, (model.Parameters + part.Parameters).As<black::AdditiveParameters>(), true, local, false, &output.Glow);
                    for (auto& light : local)
                        light.Parts = i < 64 ? std::uint64_t{ 1 } << i : 0;
                    if (!local.empty() && Bind(model, part.Frame, local))
                        for (const auto& source : local)
                            source.Add(output.Lights);
                }
                if (lighting)
                    FindFaces(address, model, output);
            }

            /// @param header Loaded unit containing both the dictionary and object placements.
            void Placements(const black::UnitGeometry& header)
            {
                black::UnitModels bundle = {};
                std::vector<black::UnitModels::Entry> entries;
                std::vector<black::PropPlacement> props;
                if (!Read(header.Models, bundle) || !Array(bundle.Entries, bundle.Count, entries) || !Array(header.Props, header.PropCount, props, 65535))
                    return;
                std::ranges::sort(entries, {}, &black::UnitModels::Entry::Key);
                std::unordered_map<std::uint32_t, Fitting> cache;
                for (const auto& placement : props)
                {
                    const std::array key = { placement.Keys[0], placement.Keys[1] };
                    const auto it = std::ranges::lower_bound(entries, key, {}, &black::UnitModels::Entry::Key);
                    if (it == entries.end() || it->Key != key)
                        continue;
                    const auto [model, inserted] = cache.try_emplace(it->Model.GetAddress());
                    if (inserted)
                        Model(it->Model, model->second);
                    if (!lighting)
                        continue;
                    const auto& fitting = model->second;
                    if (fitting.Low != fitting.High)
                        for (auto& beam : beams)
                            beam.FitProjector(fitting.Low, fitting.High, placement.Matrix);
                    for (auto light : fitting.Lights)
                    {
                        light.Transform(placement.Matrix);
                        light.Model = key[0] | (std::uint64_t{ key[1] } << 32);
                        light.Object = placement.Keys[2] | (std::uint64_t{ placement.Keys[3] } << 32);
                        light.Add(mesh.Fixtures);
                    }
                }
            }

            /// @note Veblensk's class 0 Debrisedge stream covers the perimeter of
            /// solid class 1 rubble with flat, alpha-tested detail. Treating
            /// that overlay as another occluder shadows the gaps under it.
            /// @param batch Range group sharing one vertex stream.
            /// @param location Address supplying the physical mapping window.
            void Append(const black::UnitBatch& batch, GPointer<black::UnitBatch> location)
            {
                constexpr std::size_t MaxVertices = 4u << 20;
                constexpr std::size_t MaxIndices = 12u << 20;
                black::UnitMaterial material = {};
                if (batch.Stride < 12 || batch.Stride > 256 || !Read(batch.Material, material) || !Array(batch.Draws, batch.Count, draws))
                    return;
                if (material.Class == 10)
                {
                    if (lighting && batch.Stride == sizeof(Fixture::Vertex))
                        Additive(batch.Vertices(location), batch.Parameters, false, mesh.Fixtures, material.Flags & black::UnitMaterial::LightSheet);
                    return;
                }
                const bool cutout = (material.Flags & black::UnitMaterial::Cutout) != 0;
                if (cutout && (!coverage || batch.Stride != sizeof(Canopy::Vertex)))
                    return;
                black::UnitTexture texture = {};
                bool housing = false;
                if ((material.Class == 0 || cutout) && Read(material.Texture, texture))
                {
                    const std::string_view name(texture.Name.data(), std::ranges::find(texture.Name, '\0') - texture.Name.begin());
                    if (cutout && material.Class == 0 && name == "Debrisedge")
                    {
                        mesh.MaskedStreams.push_back(batch.Vertices(location).GetAddress() & 0x0fffffffu);
                        return;
                    }
                    housing = lighting && !cutout && material.Class == 0 && batch.Stride == 24 && name == "Lights_Metal";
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
                            else if (lighting)
                                Fixture{ centre, { 1, .82f, .58f }, {}, 12 }.Add(mesh.Fixtures);
                        }
                        if (sky)
                            return;
                    }
                }
                if (!material.Occludes())
                    return;
                if (material.Layered())
                    mesh.LayeredStreams.push_back(batch.Physical & 0x0fffffffu);
                const bool panelsPossible = lighting && material.Class == 0 && !cutout && batch.Stride == 24;
                if (!surfaces && !housing && !panelsPossible)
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
                    if (vertices && placed && surfaces)
                        Outline(texture, batch.Vertices(location), vertices, material.Texture.GetAddress(), material.Class == 0);
                    if (vertices && !triangles.empty() && mesh.Cutouts.Vertices.size() + vertices <= MaxVertices && mesh.Cutouts.Indices.size() + triangles.size() <= MaxIndices)
                        Cutout(texture, batch.Vertices(location), vertices, material.Texture.GetAddress(), material.Class == 0);
                    return;
                }
                const auto base = static_cast<std::uint32_t>(mesh.Positions.size());
                // The first UV pair precedes the atlas coordinates. Class 8
                // also packs a normal and the environment weight after XYZ.
                unsigned uv = 0;
                if (textured)
                {
                    if (material.Class == 1 && batch.Stride == 28)
                        uv = 12;
                    else if (material.Class == 8 && batch.Stride == 36)
                        uv = 20;
                    else if ((material.Class == 0 || material.Class == 2) && batch.Stride == 24)
                        uv = 16;
                }
                if (!vertices || base + vertices > MaxVertices || !Array(batch.Vertices(location), (vertices - 1) * batch.Stride + (panelsPossible ? 24 : (uv ? uv + 8 : 12)), bytes, 65536 * 256))
                    return;
                if (panelsPossible)
                    Fixture::FindPanels(bytes, triangles, batch.Physical & 0x0fffffffu, panels);
                if (housing && housings.size() + vertices <= MaxVertices)
                {
                    // Other materials may use the same stream. Only keep vertices referenced by the fittings.
                    std::vector<bool> used(vertices);
                    for (auto i : triangles)
                    {
                        if (used[i])
                            continue;
                        used[i] = true;
                        Fixture::Point point;
                        std::memcpy(point.data(), bytes.data() + i * batch.Stride, sizeof(point));
                        housings.push_back(point);
                    }
                }
                if (!surfaces)
                    return;
                mesh.Positions.resize(base + vertices);
                if (textured)
                    mesh.Coordinates.resize(base + vertices);
                for (std::uint32_t i = 0; i < vertices; ++i)
                {
                    auto& position = mesh.Positions[base + i];
                    std::memcpy(position.data(), bytes.data() + i * batch.Stride, sizeof(position));
                    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
                        position = {};
                    if (uv)
                    {
                        auto& st = mesh.Coordinates[base + i];
                        std::memcpy(st.data(), bytes.data() + i * batch.Stride + uv, sizeof(st));
                        if (!std::isfinite(st[0]) || !std::isfinite(st[1]))
                            st = {};
                    }
                }
                for (auto index : triangles)
                    mesh.Indices.push_back(base + index);
                if (colours)
                {
                    const auto diffuse = material.Class == 1 || material.Class == 8 ? material.Diffuse : material.Texture;
                    const auto colour = Sample(diffuse);
                    mesh.Reflectance.insert(mesh.Reflectance.end(), triangles.size() / 3, uv ? colour : colour & 0xffffffu);
                }
            }

            /// @param address Relocated material texture.
            /// @return Shared diffuse colour and optional mip index for a world or model surface.
            std::uint32_t Sample(GPointer<black::UnitTexture> address)
            {
                const auto [it, inserted] = samples.try_emplace(address.GetAddress(), 0);
                if (inserted)
                    it->second = Reflectance(address);
                return it->second;
            }

            /// @param address The unlit diffuse texture, independent of the baked lighting atlas.
            /// @return Average RGB for GI and an optional texture index for reflections.
            std::uint32_t Reflectance(GPointer<black::UnitTexture> address)
            {
                constexpr std::uint32_t Neutral = 0x808080;
                black::UnitTexture texture = {};
                if (!Read(address, texture) || !texture.Data)
                    return Neutral;
                const auto data = (texture.Data & 0x0FFFFFFFu) | (address.GetAddress() & 0xF0000000u);
                const unsigned limit = textured && maps < 255 ? 4096 : 64;
                DiffuseMip mip = {};
                mip.Format = texture.Format;
                if (!mip.Read(machine, data, texture.Width, texture.Height, limit, Palette(texture, address.GetAddress()), bytes))
                    return Neutral;
                const auto& pixels = mip.Pixels;
                std::uint32_t rgb = 0;
                for (unsigned shift = 0; shift < 24; shift += 8)
                {
                    std::uint32_t total = 0;
                    for (const auto pixel : pixels)
                        total += (pixel >> shift) & 255;
                    rgb |= (total / std::uint32_t(pixels.size())) << shift;
                }
                if (textured && maps < 255)
                {
                    // One word per entry. A 24-bit texel offset and two log2
                    // dimensions cover every power-of-two mip accepted above.
                    if (mesh.Diffuse.empty())
                        mesh.Diffuse.resize(256);
                    mesh.Diffuse[++maps] = std::uint32_t(mesh.Diffuse.size()) | mip.Dimensions;
                    mesh.Diffuse.insert(mesh.Diffuse.end(), pixels.begin(), pixels.end());
                    rgb |= maps << 24;
                }
                return rgb;
            }

            /// @param address Batch identity shared by all placements.
            /// @param batch Local-space vertex stream and independent index ranges.
            /// @param material Relocated shader and coverage map.
            void PlacedCutout(GPointer<black::ModelBatch> address, const black::ModelBatch& batch, const black::ModelMaterial& material)
            {
                black::UnitTexture texture = {};
                if (!batch.Physical || !Read(material.Texture, texture) || !Array(batch.Draws, batch.Count, draws, 256))
                    return;
                triangles.clear();
                std::uint32_t vertices = 0;
                for (const auto& draw : draws)
                    vertices = std::max(vertices, Triangles(draw));
                // Four low instance bits identify the part type and streaming
                // slot. Zero in the remaining 20 bits means an opaque part.
                if (!vertices || mesh.Cutouts.Indices.size() / 3 >= 0xfffff || mesh.Cutouts.Vertices.size() + vertices > 4u << 20 || mesh.Cutouts.Indices.size() + triangles.size() > 12u << 20)
                    return;
                const auto stream = GPointer<std::byte>((batch.Physical & 0x0fffffff) | (address.GetAddress() & 0xf0000000));
                // Model class 2 carries a packed normal where a zone stores
                // vertex alpha. Both model layouts take opacity from the map.
                Cutout(texture, stream, vertices, material.Texture.GetAddress(), true, address.GetAddress());
            }

            /// @param texture Relocated texture header.
            /// @param address Physical mapping window of the texture.
            /// @return Colours of an indexed picture until the next call, empty for other formats or unreadable memory.
            std::span<const std::uint32_t> Palette(const black::UnitTexture& texture, std::uint32_t address)
            {
                const auto format = foundry::host::nv2a::GetTextureFormatInfo((texture.Format >> 8) & 255);
                black::TexturePalette header = {};
                if (!format || format->Encoding != foundry::host::nv2a::TexelEncoding::I8 || !Read(texture.Palette, header) || !Array(GPointer<std::uint32_t>((header.Data & 0x0FFFFFFFu) | (address & 0xF0000000u)), header.GetCount(), palette))
                    palette.clear();
                return palette;
            }

            /// @param texture Relocated texture header.
            /// @param address Physical mapping window of the texture.
            /// @return Byte offset of its opacity in the cutouts, or none if it cannot be read.
            std::optional<std::uint32_t> Opacity(const black::UnitTexture& texture, std::uint32_t address)
            {
                using namespace foundry::host::nv2a;
                auto& alpha = mesh.Cutouts.Alpha;
                const auto width = texture.Width, height = texture.Height;
                if (!width || !height || width > 2048 || height > 2048)
                    return std::nullopt;
                if (const auto plane = planes.find(address); plane != planes.end())
                    return plane->second;
                const auto format = GetTextureFormatInfo((texture.Format >> 8) & 255);
                if (!format || !texture.Data || alpha.size() + width * height > 16u * 1024 * 1024)
                    return std::nullopt;
                const auto length = LevelBytes(*format, width, height, 1);
                const auto data = GPointer<std::byte>((texture.Data & 0x0FFFFFFFu) | (address & 0xF0000000u));
                if (!Array(data, length, bytes, 16u * 1024 * 1024))
                    return std::nullopt;
                std::vector<std::uint32_t> pixels;
                DecodeLevel(*format, bytes, width, height, 1, 0, Palette(texture, address), pixels);
                if (pixels.size() != width * height || (format->Encoding == TexelEncoding::I8 && palette.empty()))
                    return std::nullopt;
                const auto offset = std::uint32_t(alpha.size());
                planes.emplace(address, offset);
                for (auto pixel : pixels)
                    alpha.push_back(std::byte(pixel >> 24));
                alpha.resize((alpha.size() + 3) & ~std::size_t(3));
                return offset;
            }

            /// Replaces the cards of a picture with a packaged mesh by its triangles, which rays hit without reading the mask.
            /// Cards that cannot be cut stay in the triangle list.
            /// @param texture Relocated texture header.
            /// @param stream Interleaved title vertices.
            /// @param count Referenced prefix of the vertex stream.
            /// @param address Physical mapping window of the texture.
            /// @param textureOnly Use the sampled opacity without vertex modulation.
            void Outline(const black::UnitTexture& texture, GPointer<std::byte> stream, std::uint32_t count, std::uint32_t address, bool textureOnly)
            {
                constexpr std::size_t MaxIndices = 12u << 20;
                constexpr float Cutoff = Canopy::Range().Cutoff;
                const auto plane = Opacity(texture, address);
                auto* picture = plane ? library.Find(std::span(mesh.Cutouts.Alpha).subspan(*plane, texture.Width * texture.Height), texture.Width, texture.Height) : nullptr;
                std::vector<Canopy::Vertex> cards;
                if (!picture || !Array(stream.As<Canopy::Vertex>(), count, cards, 65536))
                    return;
                std::size_t kept = 0;
                for (std::size_t i = 0; i + 2 < triangles.size(); i += 3)
                {
                    const std::array corners = { &cards[triangles[i]], &cards[triangles[i + 1]], &cards[triangles[i + 2]] };
                    const auto* patch = picture->Cut({ corners[0]->UV, corners[1]->UV, corners[2]->UV });
                    if (!patch || mesh.Indices.size() + outlines.size() + patch->Indices.size() > MaxIndices)
                    {
                        std::copy_n(triangles.begin() + std::ptrdiff_t(i), 3, triangles.begin() + std::ptrdiff_t(kept));
                        kept += 3;
                        continue;
                    }
                    // Cards fade out towards some corners, where the alpha test removes the leaves.
                    std::array<float, 3> opacity = { 255, 255, 255 };
                    if (!textureOnly)
                        for (unsigned j = 0; j < 3; ++j)
                            opacity[j] = float(corners[j]->Colour >> 24);
                    if (std::ranges::max(opacity) < Cutoff)
                        continue;
                    const auto first = std::uint32_t(outlinePoints.size());
                    const auto blend = [](const Silhouette::Point& weights, float a, float b, float c)
                    {
                        return a + weights[0] * (b - a) + weights[1] * (c - a);
                    };
                    for (const auto& weights : patch->Weights)
                    {
                        auto& point = outlinePoints.emplace_back();
                        for (unsigned j = 0; j < 3; ++j)
                            point[j] = blend(weights, corners[0]->Position[j], corners[1]->Position[j], corners[2]->Position[j]);
                    }
                    const bool solid = std::ranges::min(opacity) >= Cutoff;
                    for (std::size_t j = 0; j < patch->Indices.size(); j += 3)
                    {
                        float sum = 0;
                        for (unsigned k = 0; k < 3 && !solid; ++k)
                            sum += blend(patch->Weights[patch->Indices[j + k]], opacity[0], opacity[1], opacity[2]);
                        if (!solid && sum < 3 * Cutoff)
                            continue;
                        for (unsigned k = 0; k < 3; ++k)
                            outlines.push_back(first + patch->Indices[j + k]);
                    }
                }
                triangles.resize(kept);
                // Cards that remain add the stream themselves.
                if (triangles.empty())
                    mesh.MaskedStreams.push_back(stream.GetAddress() & 0x0fffffffu);
            }

            /// Adds the cut meshes after all other surfaces, which fixtures and their housings are matched to.
            void AddOutlines()
            {
                constexpr std::uint32_t Grey = 0x616161; // The reflectance rays give any cutout.
                const auto base = std::uint32_t(mesh.Positions.size());
                mesh.Positions.insert(mesh.Positions.end(), outlinePoints.begin(), outlinePoints.end());
                if (textured)
                    mesh.Coordinates.resize(mesh.Positions.size());
                mesh.Indices.reserve(mesh.Indices.size() + outlines.size());
                for (const auto index : outlines)
                    mesh.Indices.push_back(base + index);
                if (colours)
                    mesh.Reflectance.resize(mesh.Reflectance.size() + outlines.size() / 3, Grey);
            }

            /// @param texture Relocated texture header.
            /// @param stream Interleaved title vertices.
            /// @param count Referenced prefix of the vertex stream.
            /// @param address Physical mapping window of the texture.
            /// @param textureOnly Use the sampled opacity without vertex modulation.
            /// @param batch Local model batch, or zero for static world geometry.
            /// @note Class 0 cutouts use alpha combiner 0xD8301010, selecting just the texture.
            void Cutout(const black::UnitTexture& texture, GPointer<std::byte> stream, std::uint32_t count, std::uint32_t address, bool textureOnly, std::uint32_t batch = 0)
            {
                using namespace foundry::host::nv2a;
                auto& leaves = mesh.Cutouts;
                const auto width = texture.Width, height = texture.Height;
                const auto plane = Opacity(texture, address);
                if (!plane)
                    return;
                const auto colour = batch && colours ? Sample(GPointer<black::UnitTexture>(address)) : 0;
                if (!Array(stream, count * sizeof(Canopy::Vertex), bytes, 65536 * sizeof(Canopy::Vertex)))
                    return;
                const auto source = stream.GetAddress() & 0x0fffffffu;
                if (batch)
                {
                    auto shape = std::make_shared<PropMesh>();
                    shape->Stream = source;
                    shape->Mask = static_cast<std::uint32_t>(leaves.Indices.size() / 3);
                    shape->Indices = triangles;
                    const auto first = std::ranges::min(shape->Indices);
                    if (!shape->Decode(std::span(bytes).subspan(first * sizeof(Canopy::Vertex)), sizeof(Canopy::Vertex)))
                        return;
                    if (colours)
                        shape->Describe(mesh.Diffuse, colour, std::span(bytes).subspan(first * sizeof(Canopy::Vertex)), sizeof(Canopy::Vertex));
                    mesh.Parts.emplace(batch, std::move(shape));
                }
                else
                    mesh.MaskedStreams.push_back(source);
                const auto base = std::uint32_t(leaves.Vertices.size());
                leaves.Vertices.resize(base + count);
                std::memcpy(leaves.Vertices.data() + base, bytes.data(), bytes.size());
                if (textureOnly)
                    for (std::uint32_t i = 0; i < count; ++i)
                        leaves.Vertices[base + i].Colour |= 0xff000000u;
                leaves.Draws.push_back({ std::uint32_t(leaves.Indices.size()), std::uint32_t(triangles.size()), *plane, width, height });
                for (auto index : triangles)
                    leaves.Indices.push_back(base + index);
            }

            bool surfaces;                                            ///< Read opaque geometry for rays or shadow maps.
            bool coverage;                                            ///< Read optional opacity data.
            bool lighting;                                            ///< Extract per-unit fixture metadata.
            bool placed;                                              ///< Extract alpha-tested model parts for instancing.
            std::unordered_map<std::uint32_t, std::uint32_t> planes;  ///< Opacity plane offsets by relocated texture.
            std::vector<Fixture::Panel> panels;                       ///< Unlit panels with measured geometry.
            std::vector<Fixture> halos;                               ///< Compact gradients in the zone.
            std::vector<Fixture> beams;                               ///< Temporary evidence used to recover emitter axes.
            std::vector<Fixture::Point> housings;                     ///< Static lamp vertices used only during extraction.
            std::vector<Fixture::Vertex> glows;                       ///< Gradient stream scratch space.
            std::vector<black::ModelPart> parts;                      ///< Part table of the current model.
            std::vector<black::ModelBatch> streams;                   ///< Vertex buffers of the current model.
            bool colours;                                             ///< Read one diffuse sample per material.
            bool textured;                                            ///< Store diffuse mips for world-space shading.
            std::uint32_t maps = 0;                                   ///< Reserved zero means no valid texture.
            std::unordered_map<std::uint32_t, std::uint32_t> samples; ///< Colours by dictionary entry for this unit.
            std::vector<Fixture::Point> outlinePoints;                ///< Corners of the meshes replacing cards.
            std::vector<std::uint32_t> outlines;                      ///< Their triangle list.
            SilhouetteLibrary& library;                               ///< Packaged meshes of cutout pictures.
            const bjit::guest::Machine& machine;                      ///< Title memory owner.
            Mesh mesh;                                                ///< Accumulated triangles.
            std::vector<black::UnitZone> zones;                       ///< Zone headers.
            std::vector<black::UnitBatch> batches;                    ///< Current zone.
            std::vector<black::UnitDraw> draws;                       ///< Current material.
            std::vector<std::uint16_t> indices;                       ///< One indexed range.
            std::vector<std::uint32_t> triangles;                     ///< Current material's expanded indices.
            std::vector<Fixture::Point> faces;                        ///< Triangle positions of a candidate luminous lens.
            std::vector<std::byte> bytes;                             ///< Interleaved source stream.
            std::vector<std::uint32_t> palette;                       ///< Colours of the current indexed picture.
        };
    }

    std::shared_ptr<const Mesh> Mesh::Read(const bjit::guest::Machine& machine, GPointer<black::UnitGeometry> root, bool triangles, bool shadows, bool indirect, bool lights, bool reflections, bool models, SilhouetteLibrary& silhouettes)
    {
        return Reader(machine, triangles, shadows, indirect, lights, reflections, models, silhouettes).Extract(root);
    }
}
