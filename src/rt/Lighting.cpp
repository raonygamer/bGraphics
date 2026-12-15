#include <graphics/raster/Lighting.hpp>
#include <graphics/rt/Renderer.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::rt
{
    namespace
    {
        using Vector = scene::Camera::Vector;       ///< Four packed shader components.
        using UInt4 = std::array<std::uint32_t, 4>; ///< Four packed unsigned integers.

        /// One emitter in world space, independent of camera motion.
        struct Emitter
        {
            Vector Position; ///< Centre and radius.
            Vector Colour;   ///< RGB intensity and spot exponent.
            Vector Cone;     ///< World direction and outer cosine.
            Vector Shape;    ///< Attenuation and inner cosine.

            /// @param other Previously visible source.
            /// @return Whether receiver lighting can be reused within transform precision.
            bool Matches(const Emitter& other) const
            {
                if (Colour != other.Colour || Shape != other.Shape)
                    return false;
                for (unsigned i = 0; i < 4; ++i)
                    if (std::abs(Position[i] - other.Position[i]) > .001f || std::abs(Cone[i] - other.Cone[i]) > .0001f)
                        return false;
                return true;
            }
        };

        /// Direct inputs that can change without a streaming transition.
        struct Sources
        {
            Vector Direction;              ///< Direction towards the sky emitter.
            Vector Tint;                   ///< Sky emitter colour and intensity.
            std::array<Emitter, 8> Lights; ///< Nearby point and spot lights.
            Vector Minimum;                ///< Lower extent of animated geometry and presence flag.
            Vector Maximum;                ///< Upper extent of animated geometry.
        };

        /// Register b2 for both compute programs and their composites.
        struct Parameters
        {
            Sources Current;                    ///< World sources for this frame.
            Vector OldMinimum;                  ///< Previous moving geometry bounds.
            Vector OldMaximum;                  ///< Previous moving geometry bounds.
            scene::Camera::Matrix PreviousView; ///< History view transform.
            Vector PreviousLens;                ///< History lens including subpixel offsets.
            UInt4 Ground;                       ///< Width, height, stride and history availability.
            UInt4 Volume;                       ///< Dimensions and history for the scattering integral.
            UInt4 Trace;                        ///< Direct, indirect, quality and temporal sequence.
            UInt4 Air;                          ///< Local volume and directional shaft switches.
            UInt4 Counts;                       ///< Active lights, changed regions and two material offsets.
            std::array<Vector, 16> Changes;     ///< Old and new influence spheres for changed lights.
        };

        static_assert(sizeof(Parameters) <= Submission::LightingBytes);

        /// @param view Camera carrying the original light.
        /// @param vector View position or direction.
        /// @param translate Include the camera origin for points.
        /// @return World-space vector with its fourth component preserved.
        Vector Transform(const scene::Camera& view, const Vector& vector, bool translate)
        {
            Vector result = vector;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                result[axis] = translate ? view.ViewToWorld[3][axis] : 0.f;
                for (unsigned i = 0; i < 3; ++i)
                    result[axis] += vector[i] * view.ViewToWorld[i][axis];
            }
            return result;
        }

        /// @param commands Queue recording containing adjacent lighting passes.
        void Order(VkCommandBuffer commands)
        {
            constexpr auto Stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            const VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
            vkCmdPipelineBarrier(commands, Stages, Stages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
    }

    /// Two generations of incident radiance with the receiving surface and view for reprojection.
    struct LightField
    {
        VkExtent2D Full;                    ///< Actual world viewport.
        UInt4 Grid;                         ///< Sampling lattice in pixels.
        std::array<gpu::Image, 2> Light;    ///< RGB and effective sample count.
        std::array<gpu::Image, 2> Guide;    ///< Packed normal and visibility or sky integral, plus view depth.
        gpu::Image Combined;                ///< Shaded output when only the bounce belongs in temporal history.
        Sources Emitters = {};              ///< Sources at last integration.
        scene::Camera Camera = {};          ///< View at last integration.
        std::uint64_t Last = UINT64_MAX;    ///< Last submitted frame.
        std::uint64_t Revision = 0;         ///< Streamed geometry generation.
        VkSampleCountFlagBits Samples = {}; ///< Underlying raster coverage.
        unsigned Index = 0;                 ///< Next output.
        unsigned Mode = 0;                  ///< Enabled effects and quality.

        /// @param device Storage owner.
        /// @param commands Queue initializing the resources.
        /// @param full Destination size.
        /// @param stride Width of a sampling cell.
        /// @param mixed Integrate indirect light separately from direct shadows.
        LightField(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D full, unsigned stride, bool mixed) :
            Full(full),
            Grid{ (full.width + stride - 1) / stride, (full.height + stride - 1) / stride, stride, 0 }
        {
            std::array<VkImageMemoryBarrier, 5> barriers = {};
            unsigned count = 0;
            const std::array images = { &Light[0], &Light[1], &Guide[0], &Guide[1], &Combined };
            for (auto* image : std::span(images).first(mixed ? 5 : 4))
            {
                image->Create(device, { Grid[0], Grid[1] }, VK_FORMAT_R16G16B16A16_SFLOAT);
                barriers[count++] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image->Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            }
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
        }
    };

    void Renderer::Illuminate(const gpu::Pass& pass, const runner::render::PassInfo& info, Submission& frame, const scene::Camera& camera, const Options& options, const scene::Geometry& data, raster::LightSet lights, VkImageView mask)
    {
        const auto sun = raster::Lighting::Resolve(camera, &data, &lights);
        Parameters parameters = {};
        auto& current = parameters.Current;
        current.Direction = sun.Direction;
        current.Tint = sun.Tint;
        if (actors.Changed)
        {
            std::copy_n(actors.Minimum.begin(), 3, current.Minimum.begin());
            std::copy_n(actors.Maximum.begin(), 3, current.Maximum.begin());
            current.Minimum[3] = 1;
        }
        for (unsigned i = 0; i < lights.Count; ++i)
        {
            const auto& source = lights.Sources[i];
            current.Lights[i] = { Transform(camera, source.Position, true), source.Colour, Transform(camera, source.Cone, false), source.Shape };
        }
        parameters.Trace = { options.Shadows, options.Indirect, options.Quality, static_cast<unsigned>(info.Frame) };
        parameters.Air = { options.Volume, options.Shafts, actors.Wind, 0 };
        parameters.Counts[0] = lights.Count;
        for (unsigned i = 0; i < 2; ++i)
            if (const auto& mesh = data.Units[i]; mesh && !mesh->Reflectance.empty())
                parameters.Counts[2 + i] = static_cast<unsigned>(mesh->Indices.size());

        const VkExtent2D full = { info.Size.Width, info.Size.Height };
        const LightField* previous = nullptr;
        const auto prepare = [&](std::shared_ptr<LightField>& field, unsigned stride, unsigned mode, UInt4& grid, bool mixed = false)
        {
            if (!mode)
            {
                field.reset();
                return;
            }
            if (!field || bool(field->Combined.Handle) != mixed || field->Full.width != full.width || field->Full.height != full.height || field->Grid[2] != stride)
                field = std::make_shared<LightField>(device, pass.Commands, full, stride, mixed);
            auto& t = *field;
            mode |= options.Quality << 4;
            grid = t.Grid;
            if (t.Last != UINT64_MAX && t.Last + 1 == info.Frame && t.Revision == data.Revision && t.Mode == mode && t.Samples == pass.Samples && t.Camera.Depth == camera.Depth && t.Emitters.Tint == current.Tint && t.Emitters.Direction == current.Direction)
            {
                previous = &t;
                grid[3] = 1;
            }
            t.Mode = mode;
        };
        constexpr unsigned SurfaceSteps[] = { 4, 3, 2, 2 };
        constexpr unsigned AirSteps[] = { 8, 6, 5, 4 };
        prepare(surface, SurfaceSteps[options.Quality], unsigned(options.Shadows) | (unsigned(options.Indirect) << 1), parameters.Ground, options.Shadows && options.Indirect);
        prepare(air, AirSteps[options.Quality], unsigned(options.Volume) | (unsigned(options.Shafts) << 1), parameters.Volume);
        frame.Surface = surface;
        frame.Air = air;
        if (previous)
        {
            parameters.PreviousView = previous->Camera.WorldToView;
            parameters.PreviousLens = previous->Camera.Projection;
            parameters.OldMinimum = previous->Emitters.Minimum;
            parameters.OldMaximum = previous->Emitters.Maximum;
            const auto changes = [&](const Sources& from, const Sources& to)
            {
                for (const auto& source : from.Lights)
                    if (source.Position[3] > 0 && std::ranges::none_of(to.Lights, [&](const Emitter& other)
                    {
                        return source.Matches(other);
                    }))
                        parameters.Changes[parameters.Counts[1]++] = source.Position;
            };
            changes(previous->Emitters, current);
            changes(current, previous->Emitters);
        }
        frame.Write(std::as_bytes(std::span(&parameters, 1)), Submission::LightingBlock);
        Order(pass.Commands);
        const auto integrate = [&](LightField& t, Stage trace, Stage apply)
        {
            const auto i = t.Index;
            const auto* combined = t.Combined.Handle ? &t.Combined : nullptr;
            const auto set = frame.Bind(pass, trace, { .Previous = &t.Guide[i ^ 1], .History = &t.Light[i ^ 1], .Output = &t.Light[i], .Second = &t.Guide[i], .Combined = combined });
            vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(trace, pass));
            vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(pass.Commands, (t.Grid[0] + 7) / 8, (t.Grid[1] + 7) / 8, 1);
            Order(pass.Commands);
            pass.Draw(programs.Get(apply, pass), programs.Layout, frame.Bind(pass, apply, { .Guides = &t.Guide[i], .Signal = combined ? combined : &t.Light[i], .Mask = mask }));
            t.Index ^= 1;
            t.Camera = camera;
            t.Last = info.Frame;
            t.Revision = data.Revision;
            t.Samples = pass.Samples;
            t.Emitters = current;
        };
        if (surface)
            integrate(*surface, surface->Combined.Handle ? Stage::Mixed : Stage::Irradiance, mask ? Stage::RelightMasked : Stage::Relight);
        if (air)
            integrate(*air, Stage::Scattering, mask ? Stage::HazeMasked : Stage::Haze);
    }
}
