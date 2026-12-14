#include <graphics/antialiasing/SMAA.hpp>

#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <runner/nv2a/GPUThread.hpp>
#include <runner/render/Backend.hpp>
#include <runner/render/Renderer.hpp>

#include <fstream>
#include <span>
#include <vector>

namespace graphics::antialiasing
{
    namespace
    {
        using namespace runner::render;

        /// @tparam T Element type of the packaged data.
        /// @param path Binary file from the selected mod.
        /// @param expected Exact element count for lookup tables, zero for shader modules.
        /// @return Complete data or an empty vector for an unreadable or malformed asset.
        template <typename T>
        std::vector<T> Read(const std::filesystem::path& path, std::size_t expected = 0)
        {
            std::ifstream file(path, std::ios::binary | std::ios::ate);
            const std::streamoff bytes = file.tellg();
            if (bytes <= 0 || bytes > 1024 * 1024 || bytes % sizeof(T) || (expected && static_cast<std::size_t>(bytes) != expected * sizeof(T)))
                return {};
            std::vector<T> data(static_cast<std::size_t>(bytes) / sizeof(T));
            if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()), bytes))
                return {};
            return data;
        }

        /// @param renderer Recording side, before title execution.
        /// @param size Dimensions of the table.
        /// @param bytes Packed R or RG reference data.
        /// @return Single-mip table in the renderer's native texture format.
        TextureHandle Lookup(Renderer& renderer, Extent size, std::span<const std::uint8_t> bytes)
        {
            std::vector<std::uint32_t> pixels(size.Width * size.Height);
            const auto channels = bytes.size() / pixels.size();
            for (std::size_t i = 0; i < pixels.size(); ++i)
            {
                pixels[i] = 0xFF000000u | (std::uint32_t{ bytes[i * channels] } << 16);
                if (channels == 2)
                    pixels[i] |= std::uint32_t{ bytes[i * channels + 1] } << 8;
            }
            const auto handle = renderer.CreateTexture({ .Size = size });
            renderer.UpdateTexture(handle, 0, 0, std::as_bytes(std::span(pixels)), size.Width * 4);
            return handle;
        }
    }

    SMAA::SMAA(const foundry::ModContext& context) :
        host(context.Runner)
    {
        auto& renderer = *host.Renderer;
        if (renderer.GetCapabilities().Backend == BackendKind::Null)
            return;
        available = Load(context.Directory / "assets");
        if (!available)
        {
            foundry::Logger::Warn("SMAA shaders or lookup tables unavailable");
            return;
        }
        edges = renderer.ReserveTarget();
        weights = renderer.ReserveTarget();
        renderer.AddObserver(*this);
    }

    bool SMAA::Load(const std::filesystem::path& assets)
    {
        const auto table = assets / "tables" / "smaa";
        const auto coverage = Read<std::uint8_t>(table / "Area.bin", 160 * 560 * 2);
        const auto endpoints = Read<std::uint8_t>(table / "Search.bin", 64 * 16);
        if (coverage.empty() || endpoints.empty())
            return false;
        const auto folder = assets / "shaders" / "smaa";
        constexpr std::array Names{ "Edges", "Weights", "Blend" };
        constexpr std::uint32_t Magic = 0x07230203u;
        std::array<std::vector<std::uint32_t>, Names.size()> vertices, fragments;
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            vertices[i] = Read<std::uint32_t>(folder / (std::string(Names[i]) + ".vert.spv"));
            fragments[i] = Read<std::uint32_t>(folder / (std::string(Names[i]) + ".frag.spv"));
            if (vertices[i].size() < 5 || vertices[i].front() != Magic || fragments[i].size() < 5 || fragments[i].front() != Magic)
                return false;
        }
        auto& renderer = *host.Renderer;
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            stages[i].Vertex = renderer.CreateShader(ShaderStage::Vertex, vertices[i]);
            stages[i].Fragment = renderer.CreateShader(ShaderStage::Fragment, fragments[i]);
        }
        area = Lookup(renderer, { 160, 560 }, coverage);
        search = Lookup(renderer, { 64, 16 }, endpoints);
        return true;
    }

    SMAA::~SMAA()
    {
        if (!available)
            return;
        if (host.GPUThread)
            host.GPUThread->Finish();
        auto& renderer = *host.Renderer;
        renderer.RemoveObserver(*this);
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

    void SMAA::Configure(bool enabled, bool foreground) noexcept
    {
        const auto active = foreground ? Layer::Output : Layer::Scene;
        requested.store(enabled ? active : Layer::Off, std::memory_order_relaxed);
    }

    void SMAA::FrameBegin(Backend& backend, const FrameInfo&)
    {
        layer = requested.load(std::memory_order_relaxed);
        if (layer == Layer::Off && extent.Width)
            Resize(backend, {});
    }

    void SMAA::BeforeInterface(Backend& backend, const SceneInfo& scene)
    {
        if (layer == Layer::Scene)
            Filter(backend, scene.Source, scene.Size);
    }

    void SMAA::Present(Backend& backend, const PresentInfo& present)
    {
        if (layer == Layer::Output && present.Shown)
            Filter(backend, present.Source, present.Size);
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
            const TargetDescription description{ .Size = size, .PixelFormat = Format::BGRA8 };
            backend.CreateTarget(edges, description);
            backend.CreateTarget(weights, description);
            foundry::Logger::Info("SMAA {}x{} {}", size.Width, size.Height, layer == Layer::Scene ? "before HUD" : "with HUD");
        }
    }

    void SMAA::Filter(Backend& backend, TargetHandle source, Extent size)
    {
        if (!source || !size.Width || !size.Height)
            return;
        if (size != extent)
            Resize(backend, size);
        const float width = static_cast<float>(size.Width);
        const float height = static_cast<float>(size.Height);
        const std::array metrics{ 1.f / width, 1.f / height, width, height };
        const std::array destinations{ edges, weights, source };
        DrawCall draw;
        draw.State.Viewport = { 0, 0, size.Width, size.Height };
        draw.State.Scissor = draw.State.Viewport;
        draw.Count = 3;
        draw.VertexUniforms = { std::as_bytes(std::span(metrics)), 0 };
        draw.FragmentUniforms = draw.VertexUniforms;
        draw.Pipeline.ColorFormat = Format::BGRA8;
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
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
            const PassInfo pass{ .Frame = backend.GetFrameIndex(), .Index = UINT32_MAX, .Color = destinations[i], .Depth = {}, .Size = size };
            backend.BeginPass(pass);
            if (i == 0)
                backend.Clear(pass, { .Color = true, .Area = draw.State.Viewport });
            backend.Draw(pass, draw);
            backend.EndPass(pass);
        }
    }
}
