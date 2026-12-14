#include <graphics/fsr/Reconstruction.hpp>
#include <graphics/fsr/windows/SuperResolution.hpp>

#include <cmath>
#include <format>
#include <stdexcept>

namespace graphics::fsr
{
    namespace
    {
        /// @param image Resolved single-sample resource.
        /// @param format Vulkan storage format.
        /// @param size Signal extent.
        /// @param writable General layout for internal signals, read-only layout for title colour.
        /// @return Borrowed image descriptor with the original resource state.
        FfxApiResource Resource(VkImage image, VkFormat format, VkExtent2D size, bool writable)
        {
            VkImageCreateInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            info.imageType = VK_IMAGE_TYPE_2D;
            info.format = format;
            info.extent = { size.width, size.height, 1 };
            info.mipLevels = 1;
            info.arrayLayers = 1;
            info.samples = VK_SAMPLE_COUNT_1_BIT;
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
            if (writable)
                info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
            return ffxApiGetResourceVK(image, ffxApiGetImageResourceDescriptionVK(image, info, 0), writable ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_COMPUTE_READ);
        }
    }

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

    void SuperResolution::Run(const Reconstruction& frame, const runner::render::vulkan::Input& colour, bool reset)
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
        dispatch.motionVectorScale = { 1.f, 1.f };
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
