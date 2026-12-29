#include <foundry/Logger.hpp>
#include <graphics/fsr/windows/Generation.hpp>

namespace graphics::fsr::windows
{
    VkSwapchainKHR Generation::Open(const VkSwapchainCreateInfoKHR& info, const foundry::host::render::vulkan::PresentationQueues& queues, foundry::host::render::vulkan::SwapchainFunctions& functions) noexcept
    {
        if (HasFailed())
            return VK_NULL_HANDLE;
        chainVersion.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_VK;
        chainVersion.version = FFX_FRAMEGENERATION_SWAPCHAIN_VK_VERSION;
        chainInfo.header = { FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK, &chainVersion.header };
        chainInfo.physicalDevice = provider.GetDevice().vkPhysicalDevice;
        chainInfo.device = provider.GetDevice().vkDevice;
        chainInfo.swapchain = &swapchain;
        chainInfo.createInfo = info;
        chainInfo.gameQueue = { queues.Drawing.Handle, queues.Drawing.Family, nullptr };
        chainInfo.presentQueue = { queues.Presenting.Handle, queues.Presenting.Family, nullptr };
        chainInfo.imageAcquireQueue = { queues.Acquisition.Handle, queues.Acquisition.Family, nullptr };
        const auto status = api.CreateContext(&chain, &chainInfo.header, nullptr);
        if (status != FFX_API_RETURN_OK || !swapchain)
        {
            Fail("swapchain", status);
            Close();
            return VK_NULL_HANDLE;
        }

        operations.header.type = FFX_API_QUERY_DESC_TYPE_FGSWAPCHAIN_FUNCTIONS_VK;
        const auto query = api.Query(&chain, &operations.header);
        if (query != FFX_API_RETURN_OK || !operations.pOutGetSwapchainImagesKHR || !operations.pOutAcquireNextImageKHR || !operations.pOutQueuePresentKHR || !operations.pOutDestroySwapchainFFXAPI)
        {
            Fail("presentation functions", query);
            Close();
            return VK_NULL_HANDLE;
        }
        functions = { operations.pOutGetSwapchainImagesKHR, operations.pOutAcquireNextImageKHR, operations.pOutQueuePresentKHR, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        return swapchain;
    }

    void Generation::Fail(const char* operation, ffxReturnCode_t result) noexcept
    {
        if (!failed.exchange(true, std::memory_order_relaxed))
            foundry::Logger::Warn("fsr: frame generation {} failed ({}), restoring ordinary presentation", operation, result);
    }

    void Generation::Drain() noexcept
    {
        if (!chain)
            return;
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsVK wait = {};
        wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FGSWAPCHAIN_WAIT_FOR_PRESENTS_VK;
        const auto result = api.Dispatch(&chain, &wait.header);
        if (result != FFX_API_RETURN_OK)
            Fail("wait", result);
    }

    void Generation::Close() noexcept
    {
        if (submitted && operations.pOutGetLastPresentCountFFXAPI)
            foundry::Logger::Info("fsr: {} source frames, {} swapchain presents", submitted, operations.pOutGetLastPresentCountFFXAPI(swapchain));
        outputRate.Reset();
        submitted = 0;
        if (active)
            Configure(nullptr);
        if (effect)
            api.DestroyContext(&effect, nullptr);
        effect = nullptr;
        if (chain)
            api.DestroyContext(&chain, nullptr);
        chain = nullptr;
        if (swapchain && operations.pOutDestroySwapchainFFXAPI)
            operations.pOutDestroySwapchainFFXAPI(chainInfo.device, swapchain, nullptr, nullptr);
        swapchain = VK_NULL_HANDLE;
        operations = {};
        active = false;
        last = UINT64_MAX;
    }
}
