#pragma once

#include <graphics/Export.hpp>

#include <foundry/host/render/vulkan/Presentation.hpp>
#include <graphics/fsr/OutputRate.hpp>
#include <graphics/fsr/windows/Provider.hpp>

#include <framegeneration/include/ffx_framegeneration.h>
#include <framegeneration/include/vk/ffx_api_framegeneration_vk.h>

#include <atomic>

namespace graphics::fsr
{
    class History;
}

namespace graphics::fsr::windows
{

    /// Drives the SDK swapchain and interpolator from the same device and submitted scene.
    class GRAPHICS_API Generation final : public foundry::host::render::vulkan::Presentation
    {
    public:
        /// @param source SDK entry points and renderer device.
        explicit Generation(const Provider& source) :
            provider(source),
            api(source.GetAPI())
        {
        }

        /// @return Whether the last attempt failed on this device.
        bool HasFailed() const noexcept
        {
            return failed.load(std::memory_order_relaxed);
        }

        /// @param frame Resolved inputs for the current submission or null before a new frame.
        void SetSignals(const History* frame) noexcept
        {
            signals = frame;
        }

        /// @param info Output shape, usage and colour space.
        /// @param queues Three independently synchronized renderer queues.
        /// @param functions Presentation entry points to install on success.
        /// @return Replacement swapchain or null on failure.
        VkSwapchainKHR Open(const VkSwapchainCreateInfoKHR& info, const foundry::host::render::vulkan::PresentationQueues& queues, foundry::host::render::vulkan::SwapchainFunctions& functions) noexcept override;
        /// @param commands Recording after acquisition and before final blit.
        /// @param frame Frame to present.
        void Prepare(VkCommandBuffer commands, const foundry::host::render::PresentInfo& frame) noexcept override;
        /// Waits for the SDK's presentation worker.
        void Drain() noexcept override;
        /// Releases effect, swapchain and function table in dependency order.
        void Close() noexcept override;

    private:
        /// @param format HUD-free scene format or undefined when the final image is the only input.
        /// @return Whether the interpolation context is ready.
        bool Create(VkFormat format) noexcept;
        /// @param frame Current scene, null when deactivating.
        /// @return Whether the configuration was accepted.
        bool Configure(const History* frame) noexcept;
        /// @param operation Failed operation.
        /// @param result SDK return value.
        void Fail(const char* operation, ffxReturnCode_t result) noexcept;
        /// @param description Dispatch on the presentation command buffer.
        /// @param user The instance that configured this swapchain.
        /// @return Interpolator result.
        static ffxReturnCode_t Generate(ffxDispatchDescFrameGeneration* description, void* user) noexcept;

        const Provider& provider;                                                ///< Loader and device outlive the swapchain.
        const ffxFunctions& api;                                                 ///< Borrowed dispatch table.
        std::atomic<bool> failed = { false };                                    ///< Signals fallback to the owner.
        const History* signals = nullptr;                                        ///< Borrowed until the presentation call returns.
        ffxCreateContextDescFrameGenerationSwapChainVersionVK chainVersion = {}; ///< Swapchain API contract.
        ffxCreateContextDescFrameGenerationSwapChainVK chainInfo = {};           ///< Persistent swapchain creation chain.
        ffxQueryDescSwapchainReplacementFunctionsVK operations = {};             ///< Returned swapchain operations.
        ffxContext chain = nullptr;                                              ///< Presentation provider context.
        VkSwapchainKHR swapchain = VK_NULL_HANDLE;                               ///< Owned by the SDK.
        ffxCreateBackendVKDesc backend = {};                                     ///< Renderer device for generation.
        ffxCreateContextDescFrameGenerationVersion version = {};                 ///< Generation API contract.
        ffxCreateContextDescFrameGenerationHudless scene = {};                   ///< Optional UI extraction format.
        ffxCreateContextDescFrameGeneration create = {};                         ///< Effect dimensions and transfer function.
        ffxContext effect = nullptr;                                             ///< Interpolation context.
        OutputRate outputRate;                                                   ///< Output including generated frames on this swapchain.
        std::uint64_t submitted = 0;                                             ///< Real frames supplied to the current swapchain.
        std::uint64_t serial = 0;                                                ///< Monotonic configuration and dispatch identifier.
        std::uint64_t last = UINT64_MAX;                                         ///< Last scene submitted for generation.
        VkFormat hudless = VK_FORMAT_UNDEFINED;                                  ///< Format of the image used to separate the HUD.
        bool active = false;                                                     ///< Current swapchain configuration.
    };
}
