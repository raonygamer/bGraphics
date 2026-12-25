#include <graphics/gpu/Timer.hpp>

#include <foundry/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <format>

namespace graphics::gpu
{
    namespace
    {
        /// @return Steady clock in nanoseconds, comparable with CLOCK_MONOTONIC on Linux.
        std::int64_t Now() noexcept
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }

    Timer::Timer(const Device& device, const Pass& pass) :
        owner(device.Handle),
        period(device.Properties.limits.timestampPeriod),
        points(pass.SlotCount)
    {
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pass.PhysicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(pass.PhysicalDevice, &count, families.data());
        const auto family = pass.GetQueueFamilies()[0];
        const auto bits = family < count ? families[family].timestampValidBits : 0;
        if (!bits || period <= 0)
        {
            foundry::Logger::Warn("rt: gpu timing unavailable, queue family {} has no timestamps", family);
            return;
        }
        const auto compute = pass.GetQueueFamilies()[1];
        const auto valid = compute < count ? families[compute].timestampValidBits : 0;
        asyncMask = valid >= 64 ? UINT64_MAX : (std::uint64_t(1) << valid) - 1;
        asyncSlots.resize(pass.SlotCount);
        mask = bits >= 64 ? UINT64_MAX : (std::uint64_t(1) << bits) - 1;
        const VkQueryPoolCreateInfo info = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = (Capacity + 2) * pass.SlotCount };
        Check(vkCreateQueryPool(owner, &info, nullptr, &pool), "vkCreateQueryPool");
        results.resize(2 * Capacity);
        start = Now();
        foundry::Logger::Info("rt: gpu timing, {} slots, {:.3f} ns/tick, {} bits", pass.SlotCount, period, bits);
    }

    Timer::~Timer()
    {
        if (pool)
            vkDestroyQueryPool(owner, pool, nullptr);
    }

    bool Timer::IsAvailable() const noexcept
    {
        return pool != VK_NULL_HANDLE;
    }

    void Timer::Begin(const Pass& pass)
    {
        current = UINT32_MAX;
        if (!pool || pass.Slot >= points.size())
            return;
        const auto now = Now();
        if (previousFrame)
            longestFrame = std::max(longestFrame, now - previousFrame);
        previousFrame = now;
        TrackGap(now, "BetweenFrames");
        Collect(pass.Slot);
        current = pass.Slot;
        vkCmdResetQueryPool(pass.Commands, pool, current * Capacity, Capacity);
        Mark(pass.Commands, {});
        ++cpuFrames;
        cpuStart = Now();
    }

    void Timer::MarkCPU(std::string_view label)
    {
        if (current == UINT32_MAX)
            return;
        const auto now = Now();
        auto total = std::ranges::find(cpu, label, &Total::Label);
        if (total == cpu.end())
            total = cpu.insert(cpu.end(), { label });
        total->Nanoseconds += double(now - cpuStart);
        cpuStart = now;
    }

    void Timer::AsyncBuild(VkCommandBuffer commands, bool begin)
    {
        if (current == UINT32_MAX || !asyncMask)
            return;
        // The drawing queue can reset its range concurrently. Reset these
        // two timestamps on the queue that owns the independent builds.
        const auto first = Capacity * std::uint32_t(points.size()) + 2 * current;
        if (begin)
            vkCmdResetQueryPool(commands, pool, first, 2);
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, first + !begin);
        asyncSlots[current] = !begin;
    }

    void Timer::TrackGap(std::int64_t now, std::string_view label) noexcept
    {
        // GPU timestamps exclude synchronous pipeline creation and time spent waiting
        // for the next recording. Keep those gaps visible even in a busy half-second.
        if (previousMark && now - previousMark > longestGap)
        {
            longestGap = now - previousMark;
            slowest = label;
        }
        previousMark = now;
    }

    void Timer::Mark(VkCommandBuffer commands, std::string_view label)
    {
        if (current == UINT32_MAX)
            return;
        auto& written = points[current];
        auto boundary = label;
        if (boundary.empty())
            boundary = written.empty() ? "Begin" : "BetweenPasses";
        TrackGap(Now(), boundary);
        if (written.size() == Capacity)
            return;
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, current * Capacity + std::uint32_t(written.size()));
        written.push_back({ label, commands });
    }

    void Timer::Collect(std::uint32_t slot)
    {
        auto& written = points[slot];
        const auto count = std::uint32_t(written.size());
        if (asyncSlots[slot])
        {
            asyncSlots[slot] = false;
            const auto first = Capacity * std::uint32_t(points.size()) + 2 * slot;
            std::uint64_t ticks[2]{};
            if (vkGetQueryPoolResults(owner, pool, first, 2, sizeof(ticks), ticks, sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            {
                buildTime += double((ticks[1] - ticks[0]) & asyncMask) * period;
                ++buildFrames;
            }
        }
        if (count < 2)
        {
            written.clear();
            return;
        }
        // The slot has returned, so every query it wrote is complete. Availability
        // still guards against a submission the backend dropped.
        const auto status = vkGetQueryPoolResults(owner, pool, slot * Capacity, count, count * 2 * sizeof(std::uint64_t), results.data(), 2 * sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (status == VK_SUCCESS || status == VK_NOT_READY)
        {
            double span = 0;
            for (std::uint32_t i = 1; i < count; ++i)
            {
                const auto& point = written[i];
                if (point.Label.empty() || point.Commands != written[i - 1].Commands || !results[2 * i + 1] || !results[2 * i - 1])
                    continue;
                const double elapsed = double((results[2 * i] - results[2 * i - 2]) & mask) * period;
                span += elapsed;
                auto total = std::ranges::find(totals, point.Label, &Total::Label);
                if (total == totals.end())
                    total = totals.insert(totals.end(), { point.Label });
                total->Nanoseconds += elapsed;
            }
            frames.push_back(span);
        }
        written.clear();
        if (!frames.empty() && Now() - start >= Period)
            Report();
    }

    void Timer::Report()
    {
        const auto end = Now();
        const auto count = frames.size();
        std::ranges::sort(frames);
        auto line = std::format("rt: gpu {}..{} ms, {} frames, median {:.3f} ms, p95 {:.3f} ms", start / 1000000, end / 1000000, count, frames[count / 2] * 1e-6, frames[std::min(count - 1, count * 95 / 100)] * 1e-6);
        line += std::format(", GPU.Max {:.3f}, Frame.Max {:.3f}, Wall.{} {:.3f}", frames.back() * 1e-6, longestFrame * 1e-6, slowest, longestGap * 1e-6);
        longestFrame = 0;
        longestGap = 0;
        slowest = {};
        for (const auto& total : totals)
            line += std::format(", {} {:.3f}", total.Label, total.Nanoseconds * 1e-6 / double(count));
        if (buildFrames)
            line += std::format(", ParallelBLAS {:.3f} ({} builds)", buildTime * 1e-6 / buildFrames, buildFrames);
        for (const auto& total : cpu)
            line += std::format(", CPU.{} {:.3f}", total.Label, total.Nanoseconds * 1e-6 / cpuFrames);
        foundry::Logger::Info("{}", line);
        cpuFrames = 0;
        cpu.clear();
        buildFrames = 0;
        buildTime = 0;
        frames.clear();
        totals.clear();
        start = end;
    }
}
