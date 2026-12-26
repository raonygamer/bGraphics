#include <algorithm>
#include <foundry/Logger.hpp>
#include <foundry/host/render/vulkan/Picture.hpp>
#include <graphics/fsr/FramePacer.hpp>
#include <graphics/fsr/Generation.hpp>

namespace graphics::fsr
{
    namespace
    {
        /// Swapchain owner used by the native presentation callbacks from Open through Close.
        thread_local Generation* Current = nullptr;
    }

    VkSwapchainKHR Generation::Open(const VkSwapchainCreateInfoKHR& info, const foundry::host::render::vulkan::PresentationQueues& queues, foundry::host::render::vulkan::SwapchainFunctions& functions) noexcept
    {
        if (failed)
            return VK_NULL_HANDLE;
        try
        {
            VkSurfaceCapabilitiesKHR limits = {};
            gpu::Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, info.surface, &limits), "presentation capabilities");
            auto request = info;
            // The worker holds a pair while the renderer records the next one.
            // A compositor returns replaced images only after its own pass, so
            // the generated image needs one more than the images held here.
            request.minImageCount = std::max(info.minImageCount, limits.minImageCount + 4);
            if (limits.maxImageCount)
                request.minImageCount = std::min(request.minImageCount, limits.maxImageCount);
            if (!supported || request.minImageCount < limits.minImageCount + 2 || info.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR || info.imageExtent.width < 128 || info.imageExtent.height < 128)
            {
                if (!fallback)
                    throw std::runtime_error("unsupported interpolation surface");
                const auto replacement = fallback->Open(info, queues, functions);
                delegated = replacement != VK_NULL_HANDLE;
                failed = !delegated;
                return replacement;
            }
            const std::uint32_t families[] = { queues.Drawing.Family, queues.Presenting.Family };
            if (families[0] != families[1])
            {
                request.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
                request.queueFamilyIndexCount = 2;
                request.pQueueFamilyIndices = families;
            }
            draw = queues.Drawing.Handle;
            present = queues.Presenting.Handle;
            size = info.imageExtent;
            gpu::Check(vkCreateSwapchainKHR(device, &request, nullptr, &chain), "interpolation swapchain");
            std::uint32_t count = 0;
            gpu::Check(vkGetSwapchainImagesKHR(device, chain, &count, nullptr), "presentation image count");
            images.resize(count);
            gpu::Check(vkGetSwapchainImagesKHR(device, chain, &count, images.data()), "presentation images");
            acquired.resize(retained.size());
            ready.resize(count);
            constexpr VkSemaphoreCreateInfo Binary = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            for (auto& semaphore : acquired)
                gpu::Check(vkCreateSemaphore(device, &Binary, nullptr, &semaphore), "acquisition semaphore");
            for (auto& semaphore : ready)
                gpu::Check(vkCreateSemaphore(device, &Binary, nullptr, &semaphore), "presentation semaphore");
            constexpr VkFenceCreateInfo Fence = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
            gpu::Check(vkCreateFence(device, &Fence, nullptr, &complete), "presentation fence");
            worker = std::thread(&Generation::Run, this);
            Current = this;
            functions = { vkGetSwapchainImagesKHR, Acquire, Present };
            foundry::Logger::Info("fsr: native frame generation {}x{}", size.width, size.height);
            return chain;
        }
        catch (const std::exception& error)
        {
            failed = true;
            foundry::Logger::Warn("fsr: restoring standard presentation, {}", error.what());
            Close();
            return VK_NULL_HANDLE;
        }
    }

    void Generation::Transfer(VkCommandBuffer commands, VkImage destination, const foundry::host::render::PresentInfo& frame) const noexcept
    {
        const auto source = history->Output.Handle;
        constexpr VkImageSubresourceRange Range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        const auto blit = foundry::host::render::vulkan::PictureBlit(frame.Size, size, frame.Aspect);
        VkImageMemoryBarrier barriers[] = {
            { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = source, .subresourceRange = Range },
            { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = destination, .subresourceRange = Range }
        };
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
        if (blit.dstOffsets[1].x != int(size.width) || blit.dstOffsets[1].y != int(size.height))
        {
            constexpr VkClearColorValue Black = {};
            vkCmdClearColorImage(commands, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &Black, 1, &Range);
            auto cleared = barriers[1];
            cleared.oldLayout = cleared.newLayout;
            cleared.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &cleared);
        }
        vkCmdBlitImage(commands, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
        for (auto& barrier : barriers)
        {
            barrier.srcAccessMask = barrier.dstAccessMask;
            barrier.dstAccessMask = 0;
            barrier.oldLayout = barrier.newLayout;
        }
        barriers[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barriers[0].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
    }

    VkResult Generation::Acquire(VkDevice device, VkSwapchainKHR chain, std::uint64_t timeout, VkSemaphore semaphore, VkFence fence, std::uint32_t* index) noexcept
    {
        auto& self = *Current;
        std::unique_lock lock(self.mutex);
        // Forward an asynchronous presentation advisory on a source acquisition.
        // The optional extra image must never consume the renderer's notification.
        const auto acquire = [&](std::uint64_t wait)
        {
            const auto result = vkAcquireNextImageKHR(device, chain, wait, semaphore, fence, index);
            if (timeout == UINT64_MAX && self.review && (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR))
            {
                self.review = false;
                return VK_SUBOPTIMAL_KHR;
            }
            return result;
        };
        if (timeout == UINT64_MAX && self.busy)
        {
            // The worker may still need to present an image before one is
            // available. Try once without blocking, then let it finish the pair.
            const auto result = acquire(0);
            if (result != VK_NOT_READY && result != VK_TIMEOUT)
                return result;
            self.changed.wait(lock, [&self]
            {
                return !self.busy;
            });
        }
        return acquire(timeout);
    }

    void Generation::Prepare(VkCommandBuffer commands, const foundry::host::render::PresentInfo& frame) noexcept
    {
        if (delegated)
            return fallback->Prepare(commands, frame);
        acquisition = VK_SUCCESS;
        extra = UINT32_MAX;
        if (recorded != frame.Frame || !history || frame.HDR10)
            return;
        const auto result = Acquire(device, chain, 0, acquired[slot], VK_NULL_HANDLE, &extra);
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        {
            extra = UINT32_MAX;
            if (result != VK_NOT_READY && result != VK_TIMEOUT)
                acquisition = result;
            return;
        }
        constexpr VkPipelineStageFlags TransferStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &acquired[slot], .pWaitDstStageMask = &TransferStage };
        acquisition = vkQueueSubmit(draw, 1, &submit, VK_NULL_HANDLE);
        if (acquisition == VK_SUCCESS)
            Transfer(commands, images[extra], frame);
    }

    VkResult Generation::Present(VkQueue queue, const VkPresentInfoKHR* info) noexcept
    {
        auto& self = *Current;
        // Draw the next pair while the presentation queue paces the previous one.
        self.Drain();
        // A missed acquisition can still be part of an interpolated interval.
        // A missing scene, including a menu, ends that interval immediately.
        if (self.recorded == UINT64_MAX)
            self.outputRate.Reset();
        else
            self.outputRate.Sample(self.sources, [&self]
            {
                return self.presents;
            });
        if (self.acquisition != VK_SUCCESS)
            return self.acquisition;
        if (self.status != VK_SUCCESS)
            return self.status;
        if (self.recorded == UINT64_MAX)
        {
            ++self.sources;
            self.Show(*info->pImageIndices, *info->pWaitSemaphores);
            return self.status;
        }
        // Without a free image for the generated frame, the source still keeps
        // its deadline. Showing it now would put it right behind the last one.
        const bool paired = self.extra != UINT32_MAX;
        const VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .signalSemaphoreCount = paired ? 1u : 0u, .pSignalSemaphores = paired ? &self.ready[self.extra] : nullptr };
        const auto result = vkQueueSubmit(queue, 1, &submit, self.complete);
        if (result != VK_SUCCESS)
            return result;
        const auto delay = std::chrono::microseconds(static_cast<long long>(std::clamp(self.signals->Delta, 0.f, 0.05f) * 500000.f));
        {
            std::lock_guard lock(self.mutex);
            self.job = { *info->pImageIndices, *info->pWaitSemaphores, self.extra, delay };
            self.busy = true;
        }
        self.changed.notify_one();
        return VK_SUCCESS;
    }

    void Generation::Show(std::uint32_t index, VkSemaphore wait) noexcept
    {
        const VkPresentInfoKHR info = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &wait, .swapchainCount = 1, .pSwapchains = &chain, .pImageIndices = &index };
        std::lock_guard lock(mutex);
        const auto result = vkQueuePresentKHR(present, &info);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
            ++presents;
        if (result == VK_SUBOPTIMAL_KHR)
            review = true;
        else if (result != VK_SUCCESS && status >= VK_SUCCESS)
            status = result;
    }

    void Generation::Run() noexcept
    {
        FramePacer pacer;
        std::unique_lock lock(mutex);
        while (true)
        {
            changed.wait(lock, [this]
            {
                return busy || stopping;
            });
            if (stopping)
                return;
            lock.unlock();
            ++sources;
            status = vkWaitForFences(device, 1, &complete, VK_TRUE, UINT64_MAX);
            if (status == VK_SUCCESS)
                status = vkResetFences(device, 1, &complete);
            if (status == VK_SUCCESS)
            {
                const auto deadlines = pacer.Schedule(sources, History::Clock::now(), job.Delay);
                if (job.Extra != UINT32_MAX)
                {
                    std::this_thread::sleep_until(deadlines.Generated);
                    Show(job.Extra, ready[job.Extra]);
                }
                if (status >= VK_SUCCESS)
                {
                    std::this_thread::sleep_until(deadlines.Source);
                    Show(job.Source, job.Ready);
                }
            }
            lock.lock();
            busy = false;
            changed.notify_one();
        }
    }

    void Generation::Drain() noexcept
    {
        if (delegated)
            return fallback->Drain();
        std::unique_lock lock(mutex);
        changed.wait(lock, [this]
        {
            return !busy;
        });
    }

    void Generation::Close() noexcept
    {
        if (delegated)
        {
            delegated = false;
            return fallback->Close();
        }
        if (Current == this)
            Current = nullptr;
        if (worker.joinable())
        {
            Drain();
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            changed.notify_one();
            worker.join();
            stopping = false;
        }
        if (sources)
            foundry::Logger::Info("fsr: {} source frames, {} swapchain presents", sources, presents);
        outputRate.Reset();
        sources = 0;
        presents = 0;
        review = false;
        status = VK_SUCCESS;
        recorded = UINT64_MAX;
        history.reset();
        for (auto semaphore : acquired)
            vkDestroySemaphore(device, semaphore, nullptr);
        for (auto semaphore : ready)
            vkDestroySemaphore(device, semaphore, nullptr);
        vkDestroyFence(device, complete, nullptr);
        complete = VK_NULL_HANDLE;
        acquired.clear();
        ready.clear();
        images.clear();
        vkDestroySwapchainKHR(device, chain, nullptr);
        chain = VK_NULL_HANDLE;
    }
}
