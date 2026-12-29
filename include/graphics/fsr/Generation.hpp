#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <foundry/host/render/vulkan/Presentation.hpp>
#include <graphics/fsr/Interpolation.hpp>
#include <graphics/fsr/OutputRate.hpp>

#include <condition_variable>
#include <thread>

namespace graphics::fsr
{
    /// Native FidelityFX frame interpolation and ordered Vulkan presentation.
    class GRAPHICS_API Generation final : public foundry::host::render::vulkan::Presentation
    {
    public:
        /// @param shaders Directory of the optical flow and interpolation programs.
        explicit Generation(runner::package::Path shaders) :
            directory(std::move(shaders))
        {
        }

        /// @param pass Device supplied by the first colour pass.
        /// @param alternative Optional presentation provider for surfaces outside the native shader path.
        void Discover(const gpu::Pass& pass, Presentation* alternative);

        /// @return Whether device discovery has run.
        bool IsReady() const noexcept
        {
            return physical != VK_NULL_HANDLE;
        }

        /// @return Whether this device can execute the packaged shaders.
        bool CanGenerate() const noexcept
        {
            return supported || fallback;
        }

        /// @return Whether to restore standard presentation.
        bool HasFailed() const noexcept
        {
            return failed;
        }

        /// @param backend Current playback backend.
        /// @param owner Scene observer retaining this provider.
        /// @param enabled Whether to request frame generation for the upcoming frame.
        /// @return Whether the renderer accepted the selection.
        bool Request(foundry::host::render::Backend& backend, foundry::host::render::PassObserver& owner, bool enabled) noexcept;

        /// @param frame Reconstruction data in the current submission.
        void SetSignals(History* frame) noexcept
        {
            signals = frame;
        }

        /// @param index Completed renderer slot.
        /// @param enabled Whether to retain current history.
        void Retire(std::uint64_t index, bool enabled);
        /// @param backend Renderer with the final composed picture.
        /// @param frame Current source and frame number.
        /// @param capture Optional motion recording for this submission only.
        void Record(foundry::host::render::Backend& backend, const foundry::host::render::PresentInfo& frame, gpu::Capture* capture);
        /// @param info Output shape, usage and colour space.
        /// @param queues Reserved queues.
        /// @param functions WSI operations for this swapchain.
        /// @return Replacement swapchain or null on failure.
        VkSwapchainKHR Open(const VkSwapchainCreateInfoKHR& info, const foundry::host::render::vulkan::PresentationQueues& queues, foundry::host::render::vulkan::SwapchainFunctions& functions) noexcept override;
        /// @param commands Recording before the final blit.
        /// @param frame Real frame to follow the generated one.
        void Prepare(VkCommandBuffer commands, const foundry::host::render::PresentInfo& frame) noexcept override;
        /// Waits until all presentation requests have reached WSI.
        void Drain() noexcept override;
        /// Releases the swapchain after the renderer drains the device.
        void Close() noexcept override;

    private:
        /// A source and its generated frame, kept until the presentation queue takes ownership.
        struct Pair
        {
            std::uint32_t Source = 0;             ///< Real image index.
            VkSemaphore Ready = {};               ///< Renderer submission signal.
            std::uint32_t Extra = UINT32_MAX;     ///< Generated image, UINT32_MAX when none was free.
            std::chrono::microseconds Delay = {}; ///< Initial half interval before consecutive GPU samples.
            /// Point for this pair, independent of the next recording.
            foundry::host::render::vulkan::FrameCompletion Completion;
        };

        /// @param device Device owning the swapchain.
        /// @param chain Native swapchain selected on the playback thread.
        /// @param timeout Zero for an optional image, infinite for the real frame.
        /// @param semaphore Signalled on acquisition.
        /// @param fence Optional acquisition fence.
        /// @param index Acquired image on success.
        /// @return Swapchain result, including surface changes.
        static VKAPI_ATTR VkResult VKAPI_CALL Acquire(VkDevice device, VkSwapchainKHR chain, std::uint64_t timeout, VkSemaphore semaphore, VkFence fence, std::uint32_t* index) noexcept;
        /// @param queue Drawing queue, already submitted by the renderer.
        /// @param info Renderer image to present.
        /// @return Result of the handoff or previous asynchronous error.
        static VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue queue, const VkPresentInfoKHR* info) noexcept;
        /// Sends each pair to WSI on a dedicated queue.
        void Run() noexcept;
        /// @param index Swapchain image to release.
        /// @param wait Rendering dependency for this image.
        void Show(std::uint32_t index, VkSemaphore wait) noexcept;
        /// @param commands Renderer recording.
        /// @param destination Acquired swapchain image.
        /// @param frame Source picture whose aspect and placement must match.
        void Transfer(VkCommandBuffer commands, VkImage destination, const foundry::host::render::PresentInfo& frame) const noexcept;
        Presentation* fallback = nullptr;                     ///< Alternative owned by the same scene observer.
        bool delegated = false;                               ///< The alternative currently owns the presentation chain.
        runner::package::Path directory;                      ///< Shader modules.
        VkPhysicalDevice physical = {};                       ///< Renderer adapter.
        VkDevice device = {};                                 ///< Renderer device.
        bool supported = false;                               ///< Required compute features.
        bool failed = false;                                  ///< Permanent failure on this device.
        History* signals = nullptr;                           ///< Resolved scene for the current frame.
        std::unique_ptr<gpu::Dispatch> programs;              ///< Pipelines shared across resizes.
        std::shared_ptr<Interpolation> history;               ///< Previous colour and motion.
        std::vector<std::shared_ptr<Interpolation>> retained; ///< Kept until slot completion.
        std::uint32_t slot = 0;                               ///< Slot used to acquire a generated output.
        std::uint64_t recorded = UINT64_MAX;                  ///< Frame associated with the generated output.
        VkSwapchainKHR chain = {};                            ///< Owned WSI swapchain.
        VkExtent2D size = {};                                 ///< Output dimensions.
        VkQueue present = {};                                 ///< Dedicated WSI queue.
        std::vector<VkImage> images;                          ///< Borrowed from the swapchain.
        std::vector<VkSemaphore> acquired;                    ///< Recycled with renderer slots.
        std::vector<VkSemaphore> ready;                       ///< Recycled on image acquisition.
        std::uint32_t extra = UINT32_MAX;                     ///< Pending image for the current recording.
        /// Playback thread handoff for this recording.
        foundry::host::render::vulkan::PresentationSubmission submission;
        std::thread worker;                ///< Independently paced presentation.
        std::mutex mutex;                  ///< Protects the pending pair and serializes access to the swapchain.
        std::condition_variable changed;   ///< Wakeup for submission or shutdown.
        Pair job;                          ///< Bounded to one outstanding pair.
        bool busy = false;                 ///< Worker has a pair.
        bool stopping = false;             ///< Worker exit requested.
        bool review = false;               ///< Surface advisory pending for the next source acquisition, protected by mutex.
        VkResult acquisition = VK_SUCCESS; ///< Playback thread acquisition status.
        VkResult status = VK_SUCCESS;      ///< Asynchronous WSI result, read only after Drain.
        OutputRate outputRate;             ///< Output including generated frames on this swapchain.
        std::uint64_t sources = 0;         ///< Total source frames.
        std::uint64_t presents = 0;        ///< Successful presentation requests.
    };
}
