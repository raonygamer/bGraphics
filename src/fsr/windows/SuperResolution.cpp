#include <graphics/fsr/Reconstruction.hpp>
#include <graphics/fsr/windows/Resource.hpp>
#include <graphics/fsr/windows/SuperResolution.hpp>

#include <cmath>
#include <format>
#include <stdexcept>

namespace graphics::fsr
{
    SuperResolution::SuperResolution(const Provider& provider, VkExtent2D input, VkExtent2D output) :
        api(provider.GetAPI())
    {
        backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        backend.deviceContext = provider.GetDevice();
        contract.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, &backend.header };
        contract.version = FFX_UPSCALER_VERSION;
        selection.header = { FFX_API_DESC_TYPE_OVERRIDE_VERSION, &contract.header };
        selection.versionId = provider.GetVersion();
        create.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &selection.header };
        create.flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        create.maxRenderSize = { input.width, input.height };
        create.maxUpscaleSize = { output.width, output.height };
        const auto result = api.CreateContext(&handle, &create.header, nullptr);
        if (result != FFX_API_RETURN_OK || !handle)
        {
            if (handle)
                api.DestroyContext(&handle, nullptr);
            throw std::runtime_error(std::format("context creation returned {}", result));
        }
    }

    SuperResolution::~SuperResolution()
    {
        api.DestroyContext(&handle, nullptr);
    }

    void SuperResolution::Run(const Reconstruction& frame, const foundry::host::render::vulkan::Input& colour, bool reset)
    {
        const auto& images = frame.Images;
        const auto& depth = frame.Camera.Depth;
        ffxDispatchDescUpscale dispatch = {};
        dispatch.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        dispatch.commandList = frame.Pass.Commands;
        dispatch.color = Resource(colour.Image, colour.Format, images.Input, false);
        dispatch.depth = Resource(images.Depth.Handle, VK_FORMAT_R32_SFLOAT, images.Input, true);
        dispatch.motionVectors = Resource(images.Velocity.Handle, VK_FORMAT_R32G32_SFLOAT, images.Input, true);
        dispatch.output = Resource(images.Picture.Handle, VK_FORMAT_R16G16B16A16_SFLOAT, images.Output, true);
        dispatch.jitterOffset = { frame.Jitter[0], frame.Jitter[1] };
        dispatch.motionVectorScale = { float(images.Input.width), float(images.Input.height) };
        dispatch.renderSize = create.maxRenderSize;
        dispatch.upscaleSize = create.maxUpscaleSize;
        dispatch.sharpness = frame.Sharpness;
        dispatch.enableSharpening = frame.Sharpness > 0;
        dispatch.frameTimeDelta = frame.Delta * 1000.f;
        dispatch.preExposure = 1.f;
        dispatch.reset = reset;
        dispatch.cameraNear = -depth[1] / depth[0];
        dispatch.cameraFar = depth[1] / (1.f - depth[0]);
        dispatch.cameraFovAngleVertical = 2.f * std::atan(1.f / frame.Camera.Projection[1]);
        dispatch.viewSpaceToMetersFactor = 1.f;
        dispatch.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        const auto result = api.Dispatch(&handle, &dispatch.header);
        if (result != FFX_API_RETURN_OK)
            throw std::runtime_error(std::format("dispatch returned {}", result));
        gpu::Synchronize(frame.Pass.Commands);
    }
}
