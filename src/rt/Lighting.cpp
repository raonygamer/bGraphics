#include <foundry/Logger.hpp>
#include <graphics/raster/Lighting.hpp>
#include <graphics/rt/Renderer.hpp>
#include <graphics/rt/Signals.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::rt
{
    namespace
    {
        using Vector = scene::Camera::Vector;       ///< Four packed shader components.
        using UInt4 = std::array<std::uint32_t, 4>; ///< Four packed unsigned integers.

        /// Direct inputs that can change without a streaming transition.
        struct Sources
        {
            Vector Direction; ///< Sky direction and angular radius in radians.
            Vector Tint;      ///< Sky emitter colour and intensity.
            Vector Minimum;   ///< Lower extent of animated geometry and presence flag.
            Vector Maximum;   ///< Upper extent of animated geometry.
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
            Vector Air;                         ///< Scattering, extinction, wind flag and phase anisotropy.
            Vector Filter;                      ///< Diffuse age limits, bounce reach and reuse switch.
            Vector Specular;                    ///< Strength, maximum path, roughness and valid hit history.
            Vector WindMinimum;                 ///< Earliest displaced vertex over one refresh cycle.
            Vector WindMaximum;                 ///< Opposite corner of the swept wind region.
            UInt4 Counts;                       ///< Active lights, changed regions and two material offsets.
            Vector Ambient;                     ///< Diffuse irradiance from the environment.
            UInt4 Tables;                       ///< Two unit material tables and live model data.
            UInt4 Cells;                        ///< Reflection hits may read this frame's direct light cells (x), first first-person triangle (y), the sun is traced at every pixel (z).
            Vector Water;                       ///< Wave phase, amplitude, period and presence of the traced water.
        };

        static_assert(sizeof(Parameters) <= Submission::LightingBytes);

        /// Most frames in the history of the sun sampled over its disk.
        constexpr std::uint32_t SunHistory = 32;

        /// @param commands Queue recording containing adjacent lighting passes.
        /// @param source Stages accessing the shared fields before this dependency.
        /// @param destination Stages consuming their results.
        void Order(VkCommandBuffer commands, VkPipelineStageFlags source, VkPipelineStageFlags destination)
        {
            const VkMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
            vkCmdPipelineBarrier(commands, source, destination, 0, 1, &barrier, 0, nullptr, 0, nullptr);
        }
    }

    /// Primary intersections only. The colour snapshot and local light set are always current.
    struct ReflectionField
    {
        std::array<gpu::Image, 2> Hits;  ///< Receiver and hit records, one reader and one writer.
        VkExtent2D Size;                 ///< Native scene resolution.
        std::uint64_t Last = UINT64_MAX; ///< Frame that filled the read bank.
        std::uint64_t Revision = 0;      ///< Streamed unit generation.
        std::uint64_t Plants = 0;        ///< Alpha-tested geometry generation.
        float Distance = 0;              ///< Ray limit used for misses.
        unsigned Index = 0;              ///< Next write bank.

        /// @param device Storage owner.
        /// @param commands First use of the two images.
        /// @param size Native scene resolution.
        ReflectionField(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D size) :
            Size(size)
        {
            std::array<VkImageMemoryBarrier, 2> barriers = {};
            for (unsigned i = 0; i < Hits.size(); ++i)
            {
                Hits[i].Create(device, { size.width, size.height * 3 }, VK_FORMAT_R32_UINT);
                barriers[i] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = Hits[i].Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            }
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, barriers.size(), barriers.data());
        }
    };

    /// Two generations of incident radiance with the receiving surface and view for reprojection.
    struct LightField
    {
        /// How the sun is traced at every pixel, as the lighting constants' Cells.z gives it.
        enum class SunTrace : std::uint32_t
        {
            Lattice, ///< Only on the lighting lattice.
            Point,   ///< One ray to the centre of the disk, softened by blocker distance.
            Disk     ///< One point of the disk at a time, filtered over time and space.
        };

        VkExtent2D Full;                    ///< Actual world viewport.
        UInt4 Grid;                         ///< Sampling lattice in pixels.
        std::array<gpu::Image, 2> Light;    ///< RGB and effective sample count.
        std::array<gpu::Image, 2> Guide;    ///< Normal, moment or visibility and depth, or air scattering guide.
        gpu::Buffer Reservoirs;             ///< Per-receiver direct candidate and its weight in two generations.
        bool ReservoirFailure = false;      ///< Retry only when replacing the field.
        unsigned Records = 0;               ///< Reservoir records per receiver and generation: two for a bounce path, one for an emitter.
        gpu::Buffer Probes;                 ///< Two independent generations of hashed world-space irradiance.
        bool ProbeFailure = false;          ///< Avoid retrying a failed allocation on every draw.
        bool FilterAir = false;             ///< The other guide holds the reconstructed air signal for composition.
        gpu::Image Direct;                  ///< Direct illumination outside the diffuse filter.
        SunTrace Pixel = SunTrace::Lattice; ///< How the sun is traced at every pixel.
        gpu::Image Sunlight;                ///< Obscured fraction of the sun at every pixel, for a point sun.
        std::unique_ptr<Signals> Disk;      ///< Samples of the solar disk and their filter's storage, for a disk sun.
        std::array<gpu::Image, 2> Held;     ///< Light and guide of the late first-person cells, created on first use.
        raster::Lighting::Sun Sky = {};     ///< Sky that lit the previous frame.
        Vector Minimum = {};                ///< Prior lower extent of animated geometry and presence flag.
        Vector Maximum = {};                ///< Prior upper extent of animated geometry.
        Vector Filter = {};                 ///< Settings used to accumulate diffuse light.
        std::uint64_t Last = UINT64_MAX;    ///< Last submitted frame.
        std::uint64_t Revision = 0;         ///< Streamed geometry generation.
        VkSampleCountFlagBits Samples = {}; ///< Underlying raster coverage.
        unsigned Index = 0;                 ///< Next output.
        unsigned Mode = 0;                  ///< Enabled effects and quality.

        /// @param device Storage owner.
        /// @param commands Initializes the table on a new history generation.
        /// @param valid Whether the previous frame still belongs to this lighting setup.
        /// @param table Two generations of device-local records.
        /// @param failed Skip repeated allocation attempts on the same field.
        /// @param count Records per generation.
        static void PrepareTable(const gpu::Device& device, VkCommandBuffer commands, bool valid, gpu::Buffer& table, bool& failed, VkDeviceSize count)
        {
            if (failed)
                return;
            if (!table.Handle)
            {
                try
                {
                    gpu::Buffer fresh;
                    fresh.Create(device, 2 * count * sizeof(UInt4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
                    table.Swap(fresh);
                    valid = false;
                }
                catch (const std::exception& error)
                {
                    failed = true;
                    foundry::Logger::Warn("rt: light table unavailable, using independent queries, {}", error.what());
                    return;
                }
            }
            if (valid)
                return;
            const VkMemoryBarrier before = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT };
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &before, 0, nullptr, 0, nullptr);
            vkCmdFillBuffer(commands, table.Handle, 0, VK_WHOLE_SIZE, 0);
            const VkMemoryBarrier after = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &after, 0, nullptr, 0, nullptr);
        }

        /// @param device Storage owner.
        /// @param commands Queue initializing the resources.
        /// @param full Destination size.
        /// @param stride Width of a sampling cell.
        /// @param history Retain the previous signal and guide for reprojection.
        /// @param mixed Integrate indirect light separately from direct shadows.
        /// @param filterAir Reconstruct scattered light before upsampling.
        /// @param pixel How to trace the sun at every pixel.
        LightField(const gpu::Device& device, VkCommandBuffer commands, VkExtent2D full, unsigned stride, bool history, bool mixed, bool filterAir, SunTrace pixel) :
            Full(full),
            Grid{ (full.width + stride - 1) / stride, (full.height + stride - 1) / stride, stride, 0 },
            Pixel(pixel)
        {
            std::array<VkImageMemoryBarrier, 6> barriers = {};
            unsigned count = 0;
            FilterAir = filterAir;
            const bool point = pixel == SunTrace::Point;
            if (pixel == SunTrace::Disk)
                Disk = std::make_unique<Signals>(device, commands, full, 1, true, false);
            const std::array images = { &Light[0], &Guide[0], history ? &Light[1] : nullptr, history || filterAir ? &Guide[1] : nullptr, mixed ? &Direct : nullptr, point ? &Sunlight : nullptr };
            for (auto* image : images)
            {
                if (!image)
                    continue;
                const bool screen = image == &Sunlight;
                image->Create(device, screen ? full : VkExtent2D{ Grid[0], Grid[1] }, screen ? VK_FORMAT_R16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT);
                barriers[count++] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image->Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            }
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, count, barriers.data());
        }

        /// Creates the late first-person cells, which only reload frames use.
        /// @param device Storage owner.
        /// @param commands Recording that first writes them.
        void PrepareHeld(const gpu::Device& device, VkCommandBuffer commands)
        {
            if (Held[0].Handle)
                return;
            std::array<VkImageMemoryBarrier, 2> barriers = {};
            for (unsigned i = 0; i < Held.size(); ++i)
            {
                Held[i].Create(device, { Grid[0], Grid[1] }, VK_FORMAT_R16G16B16A16_SFLOAT);
                barriers[i] = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = Held[i].Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            }
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, barriers.size(), barriers.data());
        }
    };

    const gpu::Image* Renderer::Illuminate(const gpu::Pass& pass, const runner::render::PassInfo& info, Submission& frame, const scene::Camera& camera, const scene::Camera& prior, const Options& options, const scene::Geometry& data, const raster::LightSet& lights, VkImageView mask)
    {
        const auto sun = raster::Lighting::Resolve(camera, &data);
        Parameters parameters = {};
        auto& current = parameters.Current;
        current.Direction = sun.Direction;
        current.Direction[3] = .00465f * options.ShadowSoftness;
        current.Tint = sun.Tint;
        parameters.Ambient = sun.Ambient;
        parameters.Tables[2] = static_cast<std::uint32_t>(actors.Positions.size() * 3);
        if (!actors.Attributes.empty())
            parameters.Tables[3] = parameters.Tables[2] + static_cast<std::uint32_t>(actors.Indices.size());
        if (actors.Changed)
        {
            std::copy_n(actors.Minimum.begin(), 3, current.Minimum.begin());
            std::copy_n(actors.Maximum.begin(), 3, current.Maximum.begin());
            current.Minimum[3] = 1;
        }
        parameters.Specular = { options.ReflectionStrength, options.ReflectionDistance, options.ReflectionRoughness, 0 };
        std::copy_n(options.Water.begin(), 4, parameters.Water.begin());
        parameters.Trace = { options.Shadows, options.Indirect, options.Quality, static_cast<unsigned>(info.Frame) };
        // A tile may last have seen grass eight frames ago. Include departed
        // strips until every phase can refresh its previous visibility.
        auto& low = parameters.WindMinimum;
        auto& high = parameters.WindMaximum;
        std::array<Vector, 2> patch = {};
        if (actors.Wind)
        {
            std::copy_n(actors.WindLow.begin(), 3, patch[0].begin());
            std::copy_n(actors.WindHigh.begin(), 3, patch[1].begin());
            patch[0][3] = 1;
        }
        low = patch[0];
        high = patch[1];
        for (const auto& bounds : wind)
        {
            if (!bounds[0][3])
                continue;
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                low[axis] = low[3] ? std::min(low[axis], bounds[0][axis]) : bounds[0][axis];
                high[axis] = low[3] ? std::max(high[axis], bounds[1][axis]) : bounds[1][axis];
            }
            low[3] = 1;
        }
        wind[info.Frame % wind.size()] = patch;
        const auto& medium = data.Air;
        const float density = options.Volume ? medium.Density : 0;
        parameters.Air = { density * medium.Scattering, density * (medium.Absorption + medium.Scattering), low[3], medium.Anisotropy };
        const bool cache = options.Tracing != Mode::Full;
        const bool diffuse = options.DenoiseGI();
        parameters.Filter = { diffuse ? float(options.GIHistory) : 0.f, float(std::min(options.GIHistory, options.MovingHistory)), options.Reach, float(cache) };
        changes.clear();
        for (unsigned i = 0; i < 2; ++i)
        {
            if (const auto& mesh = data.Units[i]; mesh && !mesh->Reflectance.empty())
                parameters.Counts[2 + i] = static_cast<unsigned>(mesh->Indices.size());
            if (const auto& unit = frame.Geometry->Units[i])
                parameters.Tables[i] = unit->MaterialOffset;
        }

        const VkExtent2D full = { info.Size.Width, info.Size.Height };
        const LightField* previous = nullptr;
        using SunTrace = LightField::SunTrace;
        const auto prepare = [&](std::shared_ptr<LightField>& field, unsigned stride, unsigned mode, UInt4& grid, bool history, bool mixed = false, SunTrace pixel = SunTrace::Lattice)
        {
            if (!mode)
            {
                field.reset();
                return;
            }
            const bool filterAir = &field == &air && parameters.Air[0] > 0;
            if (!field || field->FilterAir != filterAir || bool(field->Light[1].Handle) != history || bool(field->Direct.Handle) != mixed || field->Pixel != pixel || field->Full.width != full.width || field->Full.height != full.height || field->Grid[2] != stride)
                field = std::make_shared<LightField>(device, pass.Commands, full, stride, history, mixed, filterAir, pixel);
            auto& t = *field;
            mode |= options.Quality << 4;
            mode |= unsigned(options.JitterCache) << 6;
            // Changing the medium affects attenuation on the source segment too.
            mode |= unsigned(options.Volume) << 24;
            // The static cutout coverage in the direct cache depends on the source disk.
            if (&field == &surface && options.Shadows)
                mode |= unsigned(std::round(100 * options.ShadowSoftness)) << 7;
            if (&field == &surface && options.ShareRays)
                mode |= 8;
            grid = t.Grid;
            const Vector filter = &field == &surface && options.Indirect ? parameters.Filter : Vector{};
            if (history && t.Filter == filter && t.Last != UINT64_MAX && t.Last + 1 == info.Frame && t.Revision == data.LightRevision && t.Mode == mode && t.Samples == pass.Samples && prior.Depth == camera.Depth && sun.SameSource(t.Sky))
            {
                previous = &t;
                grid[3] = 1;
            }
            t.Filter = filter;
            t.Mode = mode;
        };
        constexpr unsigned SurfaceSteps[] = { 4, 3, 2, 2 };
        constexpr unsigned AirSteps[] = { 8, 6, 5, 4 };
        const auto stride = SurfaceSteps[options.Quality];
        const VkDeviceSize cells = VkDeviceSize((full.width + stride - 1) / stride) * ((full.height + stride - 1) / stride);
        // Spatiotemporal reservoirs keep their stochastic estimates in the
        // filtered diffuse history. Bounce paths take two records per receiver
        // and an emitter one. Outside Cached, light resampling covers every
        // local emitter; Cached keeps its hybrid for dim fixtures.
        const bool bounces = options.BounceReservoirs && options.Indirect;
        const bool emitters = options.Resample && options.Shadows && options.Indirect && options.Tracing != Mode::Cached;
        const unsigned wanted = (bounces ? 2u : 0u) + (emitters ? 1u : 0u);
        const unsigned records = programs.SupportsReservoirs && cells * 2 * wanted * sizeof(UInt4) <= device.Properties.limits.maxStorageBufferRange ? wanted : 0u;
        const bool probes = programs.SupportsProbes && diffuse && options.Tracing == Mode::Cached && !records;
        const bool resample = options.Resample && options.Shadows && programs.SupportsReservoirs && options.Tracing == Mode::Cached && !records &&
                              (!options.Indirect || probes) && data.Lights.size() >= 3 && cells * 2 * sizeof(UInt4) <= device.Properties.limits.maxStorageBufferRange;
        // Pending submissions keep the previous buffer alive through their own field.
        if (surface && ((!probes && surface->Probes.Handle) || (!resample && !records && surface->Reservoirs.Handle) || (surface->Reservoirs.Handle && surface->Records != records)))
            surface.reset();
        // Ultra traces the sun at every pixel: a shadow edge on the lattice
        // steps in whole cells. Cached keeps reusing the lattice's sun rays.
        // A sun with a disk samples it, and the filters integrate the penumbra.
        auto pixelSun = SunTrace::Lattice;
        if (options.Shadows && options.Quality == 3 && options.Tracing != Mode::Cached)
            pixelSun = options.ShadowSoftness > 0 ? SunTrace::Disk : SunTrace::Point;
        prepare(surface, SurfaceSteps[options.Quality], unsigned(options.Shadows) | (unsigned(options.Indirect) << 1) | (unsigned(resample) << 2) | (records << 25), parameters.Ground, options.Indirect ? diffuse : cache, options.Shadows && diffuse, pixelSun);
        if (probes)
            LightField::PrepareTable(device, pass.Commands, parameters.Ground[3], surface->Probes, surface->ProbeFailure, 1u << 19);
        if (resample && (!probes || surface->Probes.Handle))
            LightField::PrepareTable(device, pass.Commands, parameters.Ground[3], surface->Reservoirs, surface->ReservoirFailure, cells);
        if (records)
        {
            LightField::PrepareTable(device, pass.Commands, parameters.Ground[3], surface->Reservoirs, surface->ReservoirFailure, records * cells);
            surface->Records = records;
        }
        // Every tracing mode accumulates the scattering estimate over frames,
        // or each frame repeats one noise pattern. Only Cached stops tracing
        // converged cells.
        prepare(air, AirSteps[options.Quality], unsigned((parameters.Air[1] > 0 && options.View == Debug::Off) || options.View == Debug::Scattering), parameters.Volume, true);
        const bool specular = options.Reflects() && !options.DeferredReflections && mask && pass.Colour.View;
        // The cache encodes distances from .002 through 120 m and reserves
        // the final two material codes for cutouts and transient instances.
        const bool reuse = specular && options.Tracing == Mode::Cached && pass.Samples == VK_SAMPLE_COUNT_1_BIT && !pass.DepthSamples.View && !reflectionFailure &&
                           full.height <= device.Properties.limits.maxImageDimension2D / 3 && options.ReflectionDistance <= 120.f &&
                           std::ranges::all_of(data.Units, [](const auto& mesh)
        {
            return !mesh || mesh->Indices.size() / 3 <= 0x7fff8;
        });
        if (!reuse || (reflections && (reflections->Size.width != full.width || reflections->Size.height != full.height)))
            reflections.reset();
        // Translating even a few millimetres usually invalidates nearly all
        // reflected rays. Skip both the history traffic and the resolve then.
        const auto& eye = camera.ViewToWorld[3];
        const auto& axis = camera.ViewToWorld[2];
        float travel = 0, turn = 0;
        for (unsigned i = 0; i < 3; ++i)
        {
            travel += (eye[i] - reflectionEye[i]) * (eye[i] - reflectionEye[i]);
            turn += (axis[i] - reflectionAxis[i]) * (axis[i] - reflectionAxis[i]);
        }
        reflectionEye = eye;
        reflectionAxis = axis;
        const float scale = full.height * camera.Projection[1];
        const bool stable = reuse && !actors.Wind && travel < 1.e-6f && turn * scale * scale < 4 && info.Sample.X == 0 && info.Sample.Y == 0;
        if (stable && !reflections)
        {
            try
            {
                reflections = std::make_shared<ReflectionField>(device, pass.Commands, full);
            }
            catch (const std::exception& error)
            {
                reflectionFailure = true;
                foundry::Logger::Warn("rt: reflection history unavailable, tracing directly, {}", error.what());
            }
        }
        if (stable && reflections)
        {
            auto& hits = *reflections;
            frame.Reflections = reflections;
            if (hits.Last != UINT64_MAX && hits.Last + 1 == info.Frame && hits.Revision == data.LightRevision && hits.Plants == actors.PlantRevision && hits.Distance == options.ReflectionDistance && prior.Depth == camera.Depth)
                parameters.Specular[3] = 1;
            hits.Last = info.Frame;
            hits.Revision = data.LightRevision;
            hits.Plants = actors.PlantRevision;
            hits.Distance = options.ReflectionDistance;
        }
        // Pack one signal texel per sample. Reuse storage across frame slots
        // under the same compute/fragment dependency as the other light fields.
        const unsigned planes = pass.DepthSamples.View ? unsigned(pass.Samples) : 1;
        const bool filterReflections = (specular || options.DeferredReflections) && options.ReflectionRoughness > 0 && full.height <= device.Properties.limits.maxImageDimension2D / planes;
        if (!filterReflections || radianceSize.width != full.width || radianceSize.height != full.height * planes)
        {
            radiance.reset();
            radianceFailure = false;
            radianceSize = { full.width, full.height * planes };
        }
        if (filterReflections && !radiance && !radianceFailure)
        {
            try
            {
                auto image = std::make_shared<gpu::Image>();
                image->Create(device, radianceSize, VK_FORMAT_R32_UINT);
                const VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image->Handle, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(pass.Commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
                radiance = std::move(image);
            }
            catch (const std::exception& error)
            {
                radianceFailure = true;
                foundry::Logger::Warn("rt: reflection filter unavailable, keeping mirror rays, {}", error.what());
            }
        }
        frame.Radiance = radiance;
        frame.Surface = surface;
        frame.Air = air;
        // Exact direct light of the visible receivers lights reflection hits
        // on the same surfaces. Resampled light is stochastic per receiver.
        const bool lit = surface && surface->Direct.Handle && !records && !resample;
        parameters.Cells = { lit ? 1u : 0u, actors.ForegroundStart, surface ? static_cast<std::uint32_t>(surface->Pixel) : 0u, 0 };
        frame.CellGuide = lit ? &surface->Guide[surface->Index] : nullptr;
        frame.CellLight = lit ? &surface->Direct : nullptr;
        parameters.PreviousView = prior.WorldToView;
        parameters.PreviousLens = prior.Projection;
        if (previous)
        {
            parameters.OldMinimum = previous->Minimum;
            parameters.OldMaximum = previous->Maximum;
            if (previousLights != lights.Sources)
            {
                const auto collect = [&](const auto& from, const auto& to, bool added)
                {
                    for (const auto& source : from)
                    {
                        if (std::ranges::contains(to, source))
                            continue;
                        auto sphere = source.Position;
                        // A flame changing intensity has one footprint and a reusable
                        // bounce history. A moved or extinguished source has neither.
                        if (source.Cone[3] == scene::Emitter::Fire && std::ranges::any_of(to, [&](const auto& other)
                        {
                            return other.Cone[3] == scene::Emitter::Fire && other.Position == sphere;
                        }))
                        {
                            if (!added)
                                continue;
                            sphere[3] = -sphere[3];
                        }
                        changes.push_back(sphere);
                    }
                };
                collect(previousLights, lights.Sources, false);
                collect(lights.Sources, previousLights, true);
            }
        }
        if (!frame.Lights)
            frame.Lights = std::make_unique<gpu::LightBuffer>();
        parameters.Counts[0] = frame.Lights->Update(device, &data, lights.Sources, changes);
        parameters.Counts[1] = static_cast<unsigned>(changes.size());
        previousLights = lights.Sources;
        frame.Write(std::as_bytes(std::span(&parameters, 1)), Submission::LightingBlock);
        // Only the first dependency must also wait on the previous frame's
        // full-screen reads. Within the frame the signal producers are compute.
        constexpr auto Compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        constexpr auto Fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        Order(pass.Commands, Compute | Fragment, Compute);
        Mark(pass.Commands, "Lights");
        const auto table = probes ? surface->Probes.Handle : VK_NULL_HANDLE;
        const auto integrate = [&](LightField& t, Stage trace)
        {
            const auto i = t.Index;
            const bool soften = trace != Stage::Scattering && options.Shadows && options.ShadowSoftness > 0;
            // A sun traced at every pixel replaces the lattice's own sun ray
            // and its penumbra. The raw view shows the disk's samples unfiltered.
            const auto traced = trace == Stage::Scattering ? SunTrace::Lattice : t.Pixel;
            const bool raw = options.View == Debug::RawShadows;
            const bool sunRays = traced == SunTrace::Point;
            const bool sunDisk = traced == SunTrace::Disk;
            const bool penumbra = soften && traced == SunTrace::Lattice;
            // The occlusion's own sets and constants stay bound for its later
            // passes. The sun's samples run through those programs with theirs.
            const auto dispatch = [&](Stage stage, const Inputs& inputs, Stage program = Stage::Fullscreen, std::uint32_t step = 0)
            {
                const bool shared = program == Stage::Fullscreen;
                const auto set = frame.Bind(pass, stage, inputs, step);
                vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, shared ? programs.Get(stage, pass, inputs.Mask != VK_NULL_HANDLE, options.ShareRays && trace != Stage::Scattering) : programs.Get(program, pass));
                vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
                const bool pixel = stage == Stage::SunRays || stage == Stage::SunSamples || !shared;
                const auto width = pixel ? t.Full.width : t.Grid[0];
                const auto height = pixel ? t.Full.height : t.Grid[1];
                vkCmdDispatch(pass.Commands, (width + 7) / 8, (height + 7) / 8, 1);
                const bool filter = trace == Stage::Scattering ? t.FilterAir : diffuse || penumbra || sunRays || sunDisk;
                const bool more = (stage == trace && filter) || stage == Stage::Denoise || (stage == Stage::DenoiseWide && (sunRays || sunDisk)) ||
                                  (stage == Stage::SunSamples && !raw) || stage == Stage::SunTemporal || stage == Stage::SunVariance || (stage == Stage::SunWavelet && step + 1 < Submission::SunSteps);
                Order(pass.Commands, Compute, more ? Compute : Fragment);
                Mark(pass.Commands, Name(stage));
            };
            const auto* direct = t.Direct.Handle ? &t.Direct : nullptr;
            const auto* signal = &t.Light[i];
            const bool history = t.Light[1].Handle != VK_NULL_HANDLE;
            dispatch(trace, { .Previous = history ? &t.Guide[i ^ 1] : nullptr, .History = history ? &t.Light[i ^ 1] : nullptr, .Output = signal, .Mask = trace == Stage::Scattering ? VK_NULL_HANDLE : mask, .Second = &t.Guide[i], .Reservoirs = t.Reservoirs.Handle, .Probes = trace == Stage::Scattering ? VK_NULL_HANDLE : table, .Third = direct });
            const bool volume = trace == Stage::Scattering;
            Keep(pass, volume ? "air-guide" : "surface-guide", t.Guide[i]);
            Keep(pass, volume ? "air-raw" : "surface-raw", *signal);
            if (direct)
                Keep(pass, "surface-direct", *direct);
            if (t.FilterAir)
            {
                // The trace has consumed the previous guide. Leave its new
                // counterpart and the unfiltered history intact for next frame.
                dispatch(Stage::FilterAir, { .Guides = &t.Guide[i], .Signal = signal, .Output = &t.Guide[i ^ 1] });
                Keep(pass, "air-filtered", t.Guide[i ^ 1]);
            }
            else if (diffuse && trace != Stage::Scattering)
            {
                // Reprojection has consumed both old images. Only this frame's
                // unfiltered light and guide survive into the next frame.
                const auto* first = &t.Guide[i ^ 1];
                const auto* result = &t.Light[i ^ 1];
                dispatch(Stage::Denoise, { .Guides = &t.Guide[i], .Signal = signal, .Output = first });
                dispatch(Stage::DenoiseWide, { .Guides = &t.Guide[i], .Signal = first, .History = direct ? direct : signal, .Output = result });
                signal = result;
                Keep(pass, "surface-filtered", *signal);
            }
            else if (penumbra)
            {
                dispatch(Stage::Penumbra, { .Guides = &t.Guide[i], .Output = signal });
                Keep(pass, "surface-filtered", *signal);
            }
            const gpu::Image* shadow = nullptr;
            if (sunRays)
            {
                dispatch(Stage::SunRays, { .Output = &t.Sunlight, .Mask = mask });
                Keep(pass, "sun-shadow", t.Sunlight);
                shadow = &t.Sunlight;
            }
            if (sunDisk)
            {
                // The occlusion's temporal, variance and wavelet filters
                // integrate the disk. The raw view shows this frame's samples.
                // Its history is the temporal result, not the first wavelet
                // step: fed back, the wavelet would lighten thin shadows more
                // every frame. The history alternates with the first work
                // image, and the spent samples hold the wavelet steps.
                auto& s = *t.Disk;
                const bool valid = s.Last != UINT64_MAX && s.Last + 1 == info.Frame && s.Revision == data.LightRevision && s.Samples == pass.Samples &&
                                   s.Parameters.ShadowSoftness == options.ShadowSoftness && prior.Depth == camera.Depth && sun.SameSource(t.Sky);
                const auto& before = valid ? prior : camera;
                const Effect constants = { before.WorldToView, before.Projection, { s.Size.width, s.Size.height, 1, pass.DepthSamples.View ? static_cast<std::uint32_t>(pass.Samples) : 1u }, { 0, 0, 1, valid ? 1.f : 0.f }, { static_cast<std::uint32_t>(info.Frame), 2 | SparseKernel | SharpSignal, 1, SunHistory } };
                frame.Write(std::as_bytes(std::span(&constants, 1)), Submission::SunBlock);
                const auto index = s.Index;
                const auto* guides = &s.Guides[index];
                const auto* moments = &s.Moments[index];
                dispatch(Stage::SunSamples, { .Output = &s.Noisy, .Mask = mask, .Second = guides });
                Keep(pass, "sun-samples", s.Noisy);
                shadow = &s.Noisy;
                if (!raw)
                {
                    const auto* past = index ? &s.Work[0] : &s.History;
                    const auto* next = index ? &s.History : &s.Work[0];
                    dispatch(Stage::SunTemporal, { .Guides = guides, .Previous = &s.Guides[index ^ 1], .Signal = &s.Noisy, .History = past, .Moments = &s.Moments[index ^ 1], .Output = next, .Mask = mask, .Second = moments }, mask ? Stage::TemporalMasked : Stage::Temporal);
                    dispatch(Stage::SunVariance, { .Guides = guides, .Signal = next, .Moments = moments, .Output = &s.Work[1] }, Stage::Variance);
                    shadow = &s.Work[1];
                    for (std::uint32_t step = 0; step < Submission::SunSteps; ++step)
                    {
                        const auto* output = shadow == &s.Work[1] ? &s.Noisy : &s.Work[1];
                        dispatch(Stage::SunWavelet, { .Guides = guides, .Signal = shadow, .Moments = moments, .Output = output }, step ? Stage::Wavelet : Stage::LocalWavelet, step);
                        shadow = output;
                    }
                    Keep(pass, "sun-filtered", *shadow);
                    s.Index ^= 1;
                    s.Last = info.Frame;
                    s.Revision = data.LightRevision;
                    s.Samples = pass.Samples;
                    s.Parameters = options;
                }
            }
            if (trace != Stage::Scattering)
            {
                const auto apply = mask ? Stage::RelightMasked : Stage::Relight;
                if (options.View >= Debug::RawShadows)
                {
                    diagnostic.Guides = &t.Guide[i];
                    diagnostic.Signal = signal;
                    diagnostic.Sun = shadow;
                }
                pass.Draw(programs.Get(apply, pass, options.View >= Debug::RawShadows), programs.Layout, frame.Bind(pass, apply, { .Guides = &t.Guide[i], .Signal = signal, .History = shadow, .Mask = mask }));
                Mark(pass.Commands, Name(apply));
            }
            if (history)
                t.Index ^= 1;
            t.Last = info.Frame;
            t.Revision = data.LightRevision;
            t.Samples = pass.Samples;
            t.Sky = sun;
            t.Minimum = current.Minimum;
            t.Maximum = current.Maximum;
        };
        if (surface)
        {
            const auto single = table ? Stage::Probes : Stage::Irradiance;
            const auto mixed = table ? Stage::MixedProbes : Stage::Mixed;
            const auto regular = surface->Direct.Handle ? mixed : single;
            const auto sampled = table ? Stage::ResampledProbes : Stage::Resampled;
            const bool direct = surface->Direct.Handle;
            const auto reused = surface->Records == 3   ? (direct ? Stage::ReservoirMixed : Stage::ReservoirIrradiance)
                                : surface->Records == 2 ? (direct ? Stage::BounceMixed : Stage::BounceIrradiance)
                                                        : (direct ? Stage::EmitterMixed : Stage::EmitterIrradiance);
            integrate(*surface, !surface->Reservoirs.Handle ? regular : surface->Records ? reused
                                                                                         : sampled);
        }
        if (specular && (frame.Reflections || frame.Radiance))
        {
            auto* hits = frame.Reflections.get();
            const auto* result = hits ? &hits->Hits[hits->Index] : nullptr;
            const auto* history = hits ? &hits->Hits[hits->Index ^ 1] : nullptr;
            const auto* signal = frame.Radiance.get();
            const auto stage = !signal ? Stage::ReflectionRays : hits ? Stage::RoughCached
                                                                      : Stage::RoughRays;
            const auto set = frame.Bind(pass, stage, { .History = history, .Output = result, .Mask = mask, .Second = signal });
            vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(stage, pass));
            vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
            vkCmdDispatch(pass.Commands, (full.width + 7) / 8, (full.height + 7) / 8, planes);
            Order(pass.Commands, Compute, Fragment);
            Mark(pass.Commands, Name(stage));
            if (signal)
                Keep(pass, "reflection-raw", *signal);
            if (result)
                Keep(pass, "reflection-hits", *result);
            const auto resolve = signal ? Stage::RoughResolve : Stage::ReflectionResolve;
            pass.Draw(programs.Get(resolve, pass, options.View == Debug::Reflections), programs.Layout, frame.Bind(pass, resolve, { .History = signal ? signal : result, .Mask = mask }));
            Mark(pass.Commands, Name(resolve));
            if (hits)
                hits->Index ^= 1;
        }
        else if (specular)
        {
            pass.Draw(programs.Get(Stage::Specular, pass, options.View == Debug::Reflections), programs.Layout, frame.Bind(pass, Stage::Specular, { .Mask = mask }));
            Mark(pass.Commands, Name(Stage::Specular));
        }
        if (air)
            integrate(*air, Stage::Scattering);
        return diffuse ? &surface->Light[surface->Index ^ 1] : nullptr;
    }

    void Renderer::Foreground(const gpu::Pass& pass, const runner::render::PassInfo& info, bool relight, bool reflect)
    {
        auto& frame = frames.at(pass.Slot);
        if (lastSlot != pass.Slot || !frame.Geometry || !frame.Geometry->Scene.Handle || !frame.Lights)
            return;
        const auto mask = pass.ReadStencil(info.Depth);
        if (!mask)
            return;
        // Earlier callbacks of this slot may have switched recordings; start a new interval.
        Mark(pass.Commands, {});
        constexpr auto Compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        constexpr auto Fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        if (relight)
        {
            // The cells share the world's lattice. Its field exists whenever
            // the constants enable direct light, the only reader of the cells.
            Inputs cells = { .Mask = mask };
            if (auto* field = frame.Surface.get())
            {
                field->PrepareHeld(device, pass.Commands);
                // The previous late foreground may still read these cells.
                Order(pass.Commands, Compute | Fragment, Compute);
                const auto set = frame.Bind(pass, Stage::ForegroundCells, { .Output = &field->Held[0], .Mask = mask, .Second = &field->Held[1] });
                vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(Stage::ForegroundCells, pass));
                vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
                vkCmdDispatch(pass.Commands, (field->Grid[0] + 7) / 8, (field->Grid[1] + 7) / 8, 1);
                Order(pass.Commands, Compute, Fragment);
                Mark(pass.Commands, Name(Stage::ForegroundCells));
                cells.Guides = &field->Held[1];
                cells.Signal = &field->Held[0];
            }
            pass.Draw(programs.Get(Stage::Foreground, pass), programs.Layout, frame.Bind(pass, Stage::Foreground, cells));
            Mark(pass.Commands, Name(Stage::Foreground));
        }
        if (!reflect || !pass.Colour.View)
            return;
        const auto* signal = frame.Radiance.get();
        const unsigned planes = pass.DepthSamples.View ? unsigned(pass.Samples) : 1;
        if (!signal || radianceSize.width != info.Size.Width || radianceSize.height != info.Size.Height * planes)
        {
            pass.Draw(programs.Get(Stage::ForegroundSpecular, pass), programs.Layout, frame.Bind(pass, Stage::ForegroundSpecular, { .Mask = mask }));
            Mark(pass.Commands, Name(Stage::ForegroundSpecular));
            return;
        }
        // The world resolve has consumed the temporary radiance. Never overwrite
        // its cached intersections or the descriptor sets still in flight.
        Order(pass.Commands, Compute | Fragment, Compute);
        const auto set = frame.Bind(pass, Stage::ForegroundRays, { .Mask = mask, .Second = signal });
        vkCmdBindPipeline(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Get(Stage::ForegroundRays, pass));
        vkCmdBindDescriptorSets(pass.Commands, VK_PIPELINE_BIND_POINT_COMPUTE, programs.Layout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(pass.Commands, (info.Size.Width + 7) / 8, (info.Size.Height + 7) / 8, planes);
        Order(pass.Commands, Compute, Fragment);
        Mark(pass.Commands, Name(Stage::ForegroundRays));
        pass.Draw(programs.Get(Stage::RoughResolve, pass), programs.Layout, frame.Bind(pass, Stage::ForegroundResolve, { .History = signal, .Mask = mask }));
        Mark(pass.Commands, Name(Stage::ForegroundResolve));
    }

    void Renderer::DrawAir(runner::render::Backend& backend, const runner::render::PassInfo& info, Submission& frame, VkImageView mask)
    {
        if (!frame.Air)
            return;
        // The reflection input predates shading and occlusion. Resolve the
        // destination only when the medium needs the finished surface colour.
        const auto pass = gpu::Pass::Open(backend, info, !diagnostic.Source.Color);
        if (!pass)
            return;
        const auto& field = *frame.Air;
        const auto index = field.Light[1].Handle ? field.Index ^ 1 : 0;
        const auto* signal = field.FilterAir ? &field.Guide[index ^ 1] : &field.Light[index];
        const auto apply = mask ? Stage::HazeMasked : Stage::Haze;
        if (diagnostic.Source.Color)
        {
            diagnostic.Guides = &field.Guide[index];
            diagnostic.Signal = signal;
            diagnostic.Air = true;
        }
        Mark(pass->Commands, {});
        pass->Draw(programs.Get(apply, *pass), programs.Layout, frame.Bind(*pass, apply, { .Guides = &field.Guide[index], .Signal = signal, .Mask = mask }));
        Mark(pass->Commands, Name(apply));
    }
}
