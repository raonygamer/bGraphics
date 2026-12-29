#include <foundry/Logger.hpp>
#include <graphics/fsr/History.hpp>
#include <graphics/fsr/windows/Generation.hpp>
#include <graphics/fsr/windows/Resource.hpp>

#include <cmath>

namespace graphics::fsr::windows
{
    bool Generation::Create(VkFormat format) noexcept
    {
        const auto& info = chainInfo.createInfo;
        const auto size = info.imageExtent;
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backend.deviceContext = provider.GetDevice();
        version.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION, &backend.header };
        version.version = FFX_FRAMEGENERATION_VERSION;
        scene.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS, &version.header };
        hudless = format;
        if (format != VK_FORMAT_UNDEFINED)
            scene.hudlessBackBufferFormat = ffxApiGetSurfaceFormatVK(format);
        create.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, format == VK_FORMAT_UNDEFINED ? &version.header : &scene.header };
        create.flags = info.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE : 0;
        create.displaySize = { size.width, size.height };
        create.maxRenderSize = create.displaySize;
        create.backBufferFormat = ffxApiGetSurfaceFormatVK(info.imageFormat);
        const auto result = api.CreateContext(&effect, &create.header, nullptr);
        if (result != FFX_API_RETURN_OK || !effect)
        {
            Fail("context", result);
            return false;
        }
        foundry::Logger::Info("fsr: frame generation {}x{}", size.width, size.height);
        return true;
    }

    bool Generation::Configure(const History* frame) noexcept
    {
        ffxConfigureDescFrameGeneration config = {};
        config.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
        config.swapChain = swapchain;
        config.frameGenerationCallback = Generate;
        config.frameGenerationCallbackUserContext = this;
        config.frameGenerationEnabled = frame != nullptr;
        const auto size = chainInfo.createInfo.imageExtent;
        config.generationRect = { 0, 0, static_cast<int>(size.width), static_cast<int>(size.height) };
        if (frame && hudless != VK_FORMAT_UNDEFINED)
            config.HUDLessColor = Resource(frame->Picture.Handle, hudless, frame->Output, true);
        config.frameID = ++serial;
        const auto result = api.Configure(&effect, &config.header);
        if (result != FFX_API_RETURN_OK)
        {
            Fail("configuration", result);
            return false;
        }
        active = frame != nullptr;
        if (!active)
            last = UINT64_MAX;
        return true;
    }

    void Generation::Prepare(VkCommandBuffer commands, const foundry::host::render::PresentInfo& frame) noexcept
    {
        const auto sources = submitted++;
        const auto size = chainInfo.createInfo.imageExtent;
        if (HasFailed() || !signals || signals->Last != frame.Frame || signals->Output.width != size.width || signals->Output.height != size.height)
        {
            outputRate.Reset();
            if (active)
                Configure(nullptr);
            return;
        }
        const auto& h = *signals;
        VkFormat format = VK_FORMAT_UNDEFINED;
        // This fallback receives the ungraded scene. Let the provider use the
        // composed back buffer when a comparison would classify grading as HUD.
        if (!frame.HDR10 && !frame.GammaRamp && !frame.ColourRows)
            format = h.PictureFormat;
        if (effect && hudless != format)
        {
            outputRate.Reset();
            if (active)
                Configure(nullptr);
            Drain();
            api.DestroyContext(&effect, nullptr);
            effect = nullptr;
        }
        if ((!effect && !Create(format)) || !Configure(&h))
        {
            outputRate.Reset();
            return;
        }

        const auto& camera = h.Previous;
        ffxDispatchDescFrameGenerationPrepareV2 prepare = {};
        prepare.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
        prepare.commandList = commands;
        prepare.frameID = serial;
        prepare.renderSize = { h.Input.width, h.Input.height };
        prepare.jitterOffset = { h.Jitter[0], h.Jitter[1] };
        prepare.motionVectorScale = { float(h.Input.width), float(h.Input.height) };
        prepare.frameTimeDelta = h.Delta * 1000.f;
        prepare.reset = h.Cut || last == UINT64_MAX || last + 1 != h.Last;
        prepare.cameraNear = -camera.Depth[1] / camera.Depth[0];
        prepare.cameraFar = camera.Depth[1] / (1.f - camera.Depth[0]);
        prepare.cameraFovAngleVertical = 2.f * std::atan(1.f / camera.Projection[1]);
        prepare.viewSpaceToMetersFactor = 1.f;
        prepare.depth = Resource(h.Depth.Handle, VK_FORMAT_R32_SFLOAT, h.Input, true);
        prepare.motionVectors = Resource(h.Velocity.Handle, VK_FORMAT_R32G32_SFLOAT, h.Input, true);
        for (int i = 0; i < 3; ++i)
        {
            prepare.cameraRight[i] = camera.ViewToWorld[0][i];
            prepare.cameraUp[i] = camera.ViewToWorld[1][i];
            prepare.cameraForward[i] = camera.ViewToWorld[2][i];
            prepare.cameraPosition[i] = camera.ViewToWorld[3][i];
        }
        const auto result = api.Dispatch(&effect, &prepare.header);
        if (result != FFX_API_RETURN_OK)
        {
            outputRate.Reset();
            Fail("preparation", result);
            Configure(nullptr);
            return;
        }
        if (prepare.reset)
            outputRate.Reset();
        else if (operations.pOutGetLastPresentCountFFXAPI)
            outputRate.Sample(sources, [this]
            {
                return operations.pOutGetLastPresentCountFFXAPI(swapchain);
            });
        last = h.Last;
    }

    ffxReturnCode_t Generation::Generate(ffxDispatchDescFrameGeneration* description, void* user) noexcept
    {
        auto& self = *static_cast<Generation*>(user);
        if (self.chainInfo.createInfo.imageColorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT)
        {
            description->backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ;
            description->minMaxLuminance[0] = 0.f;
            description->minMaxLuminance[1] = 1000.f;
        }
        const auto result = self.api.Dispatch(&self.effect, &description->header);
        if (result != FFX_API_RETURN_OK)
            self.Fail("dispatch", result);
        return result;
    }
}
