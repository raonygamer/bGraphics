#pragma once

#include <graphics/Export.hpp>

#include <graphics/scene/Cover.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace graphics::scene
{
    /// Light inferred from one connected glow or a beam's bright end.
    struct GRAPHICS_API Fixture
    {
        using Point = std::array<float, 3>;                 ///< Model or world coordinates.
        using Matrix = std::array<std::array<float, 4>, 4>; ///< Local axes and translation.

        /// @note Class 10 meshes carry position and packed gradient colour at offsets zero and sixteen.
        struct Vertex
        {
            Point Position;          ///< Untransformed position.
            float W;                 ///< Auxiliary component.
            std::uint32_t Colour;    ///< Packed gradient.
            std::array<float, 2> UV; ///< Material coordinates.
        };

        Point Position;                  ///< Position in metres.
        Point Colour;                    ///< Radiance from the additive material.
        Point Axis = {};                 ///< Beam axis or zero for omnidirectional fixtures.
        float Range = 7;                 ///< Influence radius in metres.
        float HalfLength = 0;            ///< Distance from the centre of a shaft to either end, zero for a lamp.
        std::array<float, 2> Radii = {}; ///< Transverse radii at the bright and dim ends.
        float BeamCosine = .83f;         ///< Half-angle cosine. Zero on a bare tube pair radiating to both sides.
        Point Tube = {};                 ///< Half span of a fluorescent tube, zero for compact sources.
        float Spacing = 0;               ///< Distance from the fitting centre to either tube.
        float Aperture = 0;              ///< Radius in metres of a bulb, tube or projector lens.

        Cover Housing = {}; ///< Opening in front of an enclosed pair, measured from the unit's static geometry.

        bool Skylight = false;    ///< Atmospheric strip with two dim ends and a bright middle.
        std::uint64_t Object = 0; ///< Unit placement key of a breakable fitting. Zero for static sources.
        std::uint64_t Parts = 0;  ///< Emissive parts in the model's intact state. Zero accepts any live representation.
        std::uint64_t Model = 0;  ///< Source model shared by placements, for photometric calibration.

        /// Anchor a twin fluorescent fitting to the emissive faces inside the housing.
        /// @param minimum Lower bound of the tube pair in model space.
        /// @param maximum Upper bound of the tube pair in model space.
        /// @param enclosed Whether the fixture has a directional reflector.
        /// @return Whether the two tubes form a valid pair.
        bool FitTubes(const Point& minimum, const Point& maximum, bool enclosed = true);

        /// Measure the luminous aperture and its outward axis from the oriented surface.
        /// @param faces Expanded triangle list in model space, excluding the housing.
        /// @param shell Allow a compact luminous shell confirmed by its material and surrounding volume.
        /// @return Whether the mesh has a finite emitting surface.
        bool FitLens(std::span<const Point> faces, bool shell = false);

        struct Panel;
        /// Physical stream and first vertex of a panel within a shared draw stream.
        using PanelKey = std::pair<std::uint32_t, Point>;

        /// Measure flat and curved luminous covers in otherwise textured streams.
        /// @param vertices Class 0 position/colour/UV stream.
        /// @param triangles Triangle list in draw order, with strip parity applied.
        /// @param stream Physical address of the batch.
        /// @param panels Candidate emitting panels. A matching halo is required.
        static void FindPanels(std::span<const std::byte> vertices, std::span<const std::uint32_t> triangles, std::uint32_t stream, std::vector<Panel>& panels);

        /// Match luminous wall panels to compact gradients in the zone. Neither is evidence of a source alone.
        /// @param lights Unit's inferred emitters.
        /// @param panels Candidate apertures fitted to the actual geometry.
        /// @param halos Compact volumes without an axis of their own.
        /// @param emitting Stream keys of confirmed lenses, for the material pass.
        static void AddPanels(std::vector<Fixture>& lights, std::span<const Panel> panels, std::span<const Fixture> halos, std::vector<PanelKey>& emitting);

        /// Match an aperture to the glow components belonging to the same fitting.
        /// @param lights Inferred sources in the coordinate system of this lens.
        /// @param allowNew Whether the material independently identifies an emitter.
        /// @return Whether this surface contributed to a source.
        bool Attach(std::vector<Fixture>& lights, bool allowNew) const;

        /// @param live Highest-detail parts remaining on the owner before camera culling.
        /// @return Whether the emitting component survives. An empty selection follows the whole object.
        bool Present(std::uint64_t live) const
        {
            return Parts ? (live & Parts) != 0 : live != 0;
        }

        /// Trim the hidden part of a beam inside a projector housing.
        /// @param minimum Lower bound of the lens in model space.
        /// @param maximum Upper bound of the lens in model space.
        /// @param frame Placement of the projector in the unit.
        void FitProjector(const Point& minimum, const Point& maximum, const Matrix& frame);

        /// @param frame Local to parent transform.
        void Transform(const Matrix& frame);

        /// Merge concentric shells from the same light.
        /// @param lights Destination in a common coordinate system.
        void Add(std::vector<Fixture>& lights) const;

        /// Recover one missing emitter per metal fitting with a fan of short shafts.
        /// @param lights Existing sources, including placed models.
        /// @param beams Atmospheric strips in the same unit.
        /// @param housings Vertices of the static lamp fittings.
        static void AddLamps(std::vector<Fixture>& lights, std::span<const Fixture> beams, std::span<const Point> housings);

        /// Match narrow beam origins to physical lamps once the unit's models are placed.
        /// @param lights Local sources in world space.
        /// @param beams Atmospheric strips in the same unit.
        static void Aim(std::span<Fixture> lights, std::span<const Fixture> beams);

        /// Size compact lamps for their mounting height above the static surfaces they face: range reaches them, and each model's power lights them like a room lamp.
        /// @param lights Local sources in world space.
        /// @param positions Static vertices in world space.
        /// @param indices Static triangle list.
        static void Reach(std::span<Fixture> lights, std::span<const Point> positions, std::span<const std::uint32_t> indices);

        /// Role of a complete additive draw, classified once as its unit loads.
        enum class Gradient
        {
            Other,       ///< Local glows and unclassified geometry.
            Shaft,       ///< Directed beam.
            Illumination ///< Broad static gradients on surfaces or across the sky.
        };

        /// @param vertices Class 10 vertex stream.
        /// @param triangles Nondegenerate topology in list order.
        /// @param colour Authored colour.
        /// @param model Whether this is a placed model rather than a static zone.
        /// @param output Emitters in the space of the input vertices.
        /// @param sheets Destination for atmospheric strips with no local light source.
        /// @param opacity Authored gradient strength of a strip.
        /// @param sheet Whether the material explicitly tags this as airborne.
        /// @param halos Optional compact gradients for matching to static emitting panels.
        /// @return Which lighting pass can replace this stream.
        static Gradient Extract(std::span<const Vertex> vertices, std::span<const std::uint32_t> triangles, const Point& colour, bool model, std::vector<Fixture>& output, std::vector<Fixture>* sheets = nullptr, float opacity = 1, bool sheet = false, std::vector<Fixture>* halos = nullptr);
    };

    /// Geometry of a candidate panel, retained only during extraction.
    struct Fixture::Panel
    {
        Fixture Lens; ///< Measured opening in the housing.
        PanelKey Key; ///< Distinguishes adjacent ranges in a shared stream.
        Point Centre; ///< Cover centre before shifting the aperture to its front plane.
    };

    static_assert(sizeof(Fixture::Vertex) == 28 && offsetof(Fixture::Vertex, Colour) == 16);
}
