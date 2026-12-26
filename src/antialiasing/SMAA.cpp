#include <graphics/antialiasing/SMAA.hpp>

#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/host/nv2a/GPUThread.hpp>
#include <foundry/host/render/Backend.hpp>
#include <foundry/host/render/Renderer.hpp>

#include <runner/package/Input.hpp>
#include <span>
#include <vector>

namespace graphics::antialiasing
{
    namespace
    {
        using namespace foundry::host::render;

        /// @tparam T Element type of the packaged data.
        /// @param path Binary file from the selected mod.
        /// @param expected Exact element count for lookup tables, zero for shader modules.
        /// @return Complete data or an empty vector for an unreadable or malformed asset.
        template <typename T>
        std::vector<T> Read(const runner::package::Path& path, std::size_t expected = 0)
        {
            runner::package::Input file(path, std::ios::binary | std::ios::ate);
            const std::streamoff bytes = file.tellg();
            if (bytes <= 0 || bytes > 1024 * 1024 || bytes % sizeof(T) || (expected && static_cast<std::size_t>(bytes) != expected * sizeof(T)))
                return {};
            std::vector<T> data(static_cast<std::size_t>(bytes) / sizeof(T));
            if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()), bytes))
                return {};
            return data;
        }

        /// @param renderer Playback device recording this frame.
        /// @param handle Reserved lookup texture.
        /// @param size Dimensions of the table.
        /// @param bytes Packed R or RG reference data.
        void Lookup(Backend& renderer, TextureHandle handle, Extent size, std::span<const std::uint8_t> bytes)
        {
            std::vector<std::uint32_t> pixels(size.Width * size.Height);
            const auto channels = bytes.size() / pixels.size();
            for (std::size_t i = 0; i < pixels.size(); ++i)
            {
                pixels[i] = 0xFF000000u | (std::uint32_t{ bytes[i * channels] } << 16);
                if (channels == 2)
                    pixels[i] |= std::uint32_t{ bytes[i * channels + 1] } << 8;
            }
            renderer.CreateTexture(handle, { .Size = size });
            renderer.UpdateTexture(handle, 0, 0, std::as_bytes(std::span(pixels)), size.Width * 4);
        }
    }

    /// Staged only between enabling the filter and its first frame.
    struct SMAA::Package
    {
        std::vector<std::uint8_t> Coverage;                  ///< Interleaved area coefficients.
        std::vector<std::uint8_t> Endpoints;                 ///< Edge search distances.
        std::array<std::vector<std::uint32_t>, 3> Vertices;  ///< Fullscreen programs.
        std::array<std::vector<std::uint32_t>, 3> Fragments; ///< Edge, weight and blending programs.
    };

    SMAA::SMAA(const foundry::ModContext& context) :
        host(context.Host),
        assets(context.Directory / "assets")
    {
        auto& renderer = *host.Renderer;
        if (renderer.GetCapabilities().Backend == BackendKind::Null)
            return;
        available = bool(Load());
        if (!available)
        {
            foundry::Logger::Warn("smaa: shaders or lookup tables unavailable");
            return;
        }
        for (auto& stage : stages)
        {
            stage.Vertex = renderer.ReserveShader();
            stage.Fragment = renderer.ReserveShader();
        }
        area = renderer.ReserveTexture();
        search = renderer.ReserveTexture();
        edges = renderer.ReserveTarget();
        weights = renderer.ReserveTarget();
        renderer.AddObserver(*this);
    }

    std::unique_ptr<SMAA::Package> SMAA::Load() const
    {
        auto package = std::make_unique<Package>();
        const auto table = assets / "tables" / "smaa";
        package->Coverage = Read<std::uint8_t>(table / "Area.bin", 160 * 560 * 2);
        package->Endpoints = Read<std::uint8_t>(table / "Search.bin", 64 * 16);
        if (package->Coverage.empty() || package->Endpoints.empty())
            return {};
        const auto folder = assets / "shaders" / "smaa";
        constexpr std::array Names = { "Edges", "Weights", "Blend" };
        constexpr std::uint32_t Magic = 0x07230203u;
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            auto& vertex = package->Vertices[i];
            auto& fragment = package->Fragments[i];
            vertex = Read<std::uint32_t>(folder / (std::string(Names[i]) + ".vert.spv"));
            fragment = Read<std::uint32_t>(folder / (std::string(Names[i]) + ".frag.spv"));
            if (vertex.size() < 5 || vertex.front() != Magic || fragment.size() < 5 || fragment.front() != Magic)
                return {};
        }
        return package;
    }

    void SMAA::Upload(Backend& backend, const Package& package)
    {
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            backend.CreateShader(stages[i].Vertex, ShaderStage::Vertex, package.Vertices[i]);
            backend.CreateShader(stages[i].Fragment, ShaderStage::Fragment, package.Fragments[i]);
        }
        Lookup(backend, area, { 160, 560 }, package.Coverage);
        Lookup(backend, search, { 64, 16 }, package.Endpoints);
    }

    SMAA::~SMAA()
    {
        if (!available)
            return;
        if (host.GPUThread)
            host.GPUThread->Finish();
        auto& renderer = *host.Renderer;
        renderer.RemoveObserver(*this);
        if (layer == Layer::Off)
            return;
        if (extent.Width)
        {
            renderer.DestroyTarget(edges);
            renderer.DestroyTarget(weights);
        }
        renderer.DestroyTexture(area);
        renderer.DestroyTexture(search);
        for (auto stage : stages)
        {
            renderer.DestroyShader(stage.Vertex);
            renderer.DestroyShader(stage.Fragment);
        }
    }

    bool SMAA::IsAvailable() const noexcept
    {
        return available;
    }

    void SMAA::Configure(bool enabled, bool foreground)
    {
        if (!available)
            return;
        const auto previous = requested.load(std::memory_order_relaxed);
        const auto active = foreground ? Layer::Output : Layer::Scene;
        const auto next = enabled ? active : Layer::Off;
        if (previous == next)
            return;
        if (enabled && previous == Layer::Off)
        {
            auto data = Load();
            if (!data)
            {
                foundry::Logger::Warn("smaa: assets unavailable");
                return;
            }
            std::scoped_lock lock(packageMutex);
            pending = std::move(data);
        }
        requested.store(next, std::memory_order_release);
        if (!enabled)
        {
            std::scoped_lock lock(packageMutex);
            pending.reset();
        }
    }

    void SMAA::FrameBegin(Backend& backend, const FrameInfo&)
    {
        const auto next = requested.load(std::memory_order_acquire);
        if (next == Layer::Off)
        {
            if (layer == Layer::Off)
                return;
            Resize(backend, {});
            backend.DestroyTexture(area);
            backend.DestroyTexture(search);
            for (const auto& stage : stages)
            {
                backend.DestroyShader(stage.Vertex);
                backend.DestroyShader(stage.Fragment);
            }
        }
        else if (layer == Layer::Off)
        {
            std::unique_ptr<Package> package;
            {
                std::scoped_lock lock(packageMutex);
                package = std::move(pending);
            }
            if (!package)
                return;
            Upload(backend, *package);
        }
        layer = next;
    }

    void SMAA::BeforeInterface(Backend& backend, const SceneInfo& scene)
    {
        if (layer == Layer::Scene)
            Filter(backend, scene.Source, scene.Size, backend.GetCapabilities().TitleColor);
    }

    void SMAA::Present(Backend& backend, const PresentInfo& present)
    {
        if (layer == Layer::Output && present.Shown)
            Filter(backend, present.Source, present.Size, present.SourceFormat);
    }

    void SMAA::Resize(Backend& backend, Extent size)
    {
        if (extent.Width)
        {
            backend.DestroyTarget(edges);
            backend.DestroyTarget(weights);
        }
        extent = size;
        if (size.Width)
        {
            const TargetDescription description = { .Size = size, .PixelFormat = Format::BGRA8 };
            backend.CreateTarget(edges, description);
            backend.CreateTarget(weights, description);
            foundry::Logger::Info("smaa: {}x{} {}", size.Width, size.Height, layer == Layer::Scene ? "before HUD" : "with HUD");
        }
    }

    void SMAA::Filter(Backend& backend, TargetHandle source, Extent size, Format format)
    {
        if (!source || !size.Width || !size.Height)
            return;
        if (size != extent)
            Resize(backend, size);
        const float width = static_cast<float>(size.Width);
        const float height = static_cast<float>(size.Height);
        const std::array metrics = { 1.f / width, 1.f / height, width, height };
        const std::array destinations = { edges, weights, source };
        DrawCall draw;
        draw.State.Viewport = { 0, 0, size.Width, size.Height };
        draw.State.Scissor = draw.State.Viewport;
        draw.Count = 3;
        draw.VertexUniforms = { std::as_bytes(std::span(metrics)), 0 };
        draw.FragmentUniforms = draw.VertexUniforms;
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            // Edges and weights are SMAA's own; the blend writes the source back in its format.
            draw.Pipeline.ColorFormat = i == 2 ? format : Format::BGRA8;
            draw.Pipeline.VertexShader = stages[i].Vertex;
            draw.Pipeline.FragmentShader = stages[i].Fragment;
            draw.Textures = {};
            for (auto& slot : draw.Textures)
                slot.Sampler.U = slot.Sampler.V = AddressMode::ClampToEdge;
            draw.Textures[0].Target = i == 1 ? edges : source;
            if (i == 1)
            {
                draw.Textures[1].Texture = area;
                draw.Textures[2].Texture = search;
            }
            else if (i == 2)
                draw.Textures[1].Target = weights;
            const PassInfo pass = { .Frame = backend.GetFrameIndex(), .Index = UINT32_MAX, .Color = destinations[i], .Depth = {}, .Size = size };
            backend.BeginPass(pass);
            if (i == 0)
                backend.Clear(pass, { .Color = true, .Area = draw.State.Viewport });
            backend.Draw(pass, draw);
            backend.EndPass(pass);
        }
    }
}
