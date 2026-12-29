#pragma once

#include <graphics/Export.hpp>

#include <graphics/gpu/Resources.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace graphics::gpu
{
    /// Copies the surfaces of one frame to files, for tests and tools.
    ///
    /// The title thread requests a capture. Passes of the next frame add their images as they finish with them, and a
    /// worker writes one NumPy array per surface once the frame's slot returns, so no thread waits on the device.
    /// Without a request each pass only tests a flag.
    class GRAPHICS_API Capture
    {
    public:
        /// Progress of the latest request.
        enum class Stage : std::uint8_t
        {
            Idle,      ///< Nothing requested.
            Armed,     ///< Waiting for the next world pass.
            Recording, ///< Copies belong to a frame in flight.
            Writing,   ///< The worker owns the copies.
            Done,      ///< Files are complete.
            Failed     ///< See Report::Error.
        };

        /// One surface as written to its file.
        struct Entry
        {
            std::string Name;   ///< Pass and role, also the file name without its extension.
            VkExtent2D Size;    ///< Width and height in texels.
            std::string Format; ///< Vulkan format without its prefix, for packed and reordered channels.
        };

        /// Outcome of the latest request.
        struct Report
        {
            Stage Progress = Stage::Idle;    ///< Current step.
            std::uint64_t Frame = 0;         ///< Renderer frame the surfaces belong to.
            std::filesystem::path Directory; ///< Folder of the files.
            std::vector<Entry> Entries;      ///< Surfaces in recording order, filled once done.
            std::string Error;               ///< Failure text.
        };

        /// Starts idle.
        Capture() = default;
        /// Joins the worker. The device must have finished with a recorded frame.
        ~Capture() = default;
        Capture(const Capture&) = delete;
        Capture& operator=(const Capture&) = delete;

        /// Arms the next frame with a world pass, replacing a request that has not started.
        ///
        /// @param directory Folder for the files, created when they are written.
        /// @param motion Capture temporal inputs and interpolation instead of the lighting passes.
        /// @return False while an earlier frame is being recorded or written.
        bool Request(std::filesystem::path directory, bool motion = false);
        /// @return Copy of the current state, callable from any thread.
        Report GetReport() const;

        /// @return Whether the next world pass starts a recording.
        bool IsArmed() const noexcept
        {
            return stage.load(std::memory_order_acquire) == Stage::Armed;
        }

        /// Starts an armed recording or continues this frame's.
        ///
        /// @param pass Recording scope on the playback thread.
        /// @param frame Current renderer frame.
        /// @return Whether the caller should add its surfaces.
        bool Begin(const Pass& pass, std::uint64_t frame);
        /// @param frame Current renderer frame.
        /// @return Whether this frame is being recorded.
        bool IsRecording(std::uint64_t frame) const noexcept;

        /// @return Whether this recording follows motion through reconstruction and frame generation.
        /// @note Only read on the playback thread during the recording. New requests cannot change it then.
        bool CapturesMotion() const noexcept
        {
            return motionRequested;
        }

        /// Copies a mod image in general layout at this point of the recording.
        ///
        /// @param pass Recording scope outside rendering.
        /// @param name Unique name within the frame, also the file name.
        /// @param image Single-layer image.
        void Add(const Pass& pass, std::string_view name, const Image& image);
        /// Copies a renderer target.
        ///
        /// @param pass Recording scope outside rendering.
        /// @param name Unique name within the frame, also the file name.
        /// @param input Borrowed image in shader-read layout.
        /// @param size Extent in texels.
        void Add(const Pass& pass, std::string_view name, const foundry::host::render::vulkan::Input& input, VkExtent2D size);
        /// Hands a finished recording to the worker.
        ///
        /// @param current Frame about to be recorded, whose slot has returned from the device.
        void Retire(std::uint64_t current);

    private:
        /// Copied texels awaiting the device and the worker.
        struct Surface
        {
            Entry Description; ///< Reported to the requester.
            VkFormat Format;   ///< Selects the array type.
            Buffer Texels;     ///< Cached host memory, rows packed.
        };

        /// @param pass Recording scope outside rendering.
        /// @param name Surface name.
        /// @param image Source with a single sample and layer.
        /// @param layout Its layout, restored afterwards.
        /// @param size Extent in texels.
        /// @param format Storage format.
        void Copy(const Pass& pass, std::string_view name, VkImage image, VkImageLayout layout, VkExtent2D size, VkFormat format);
        /// Writes all arrays and publishes the outcome.
        void Write();
        /// @param reason Text for the requester.
        void Fail(std::string reason);

        std::atomic<Stage> stage = Stage::Idle;         ///< Changed under the lock, read without it.
        mutable std::mutex lock;                        ///< Guards the report.
        Report report;                                  ///< Request and outcome.
        std::atomic<std::uint64_t> frame = 0;           ///< Recorded frame.
        bool motionRequested = false;                   ///< Selected under the lock before recording.
        std::uint32_t slots = 1;                        ///< Frames the renderer keeps in flight.
        std::vector<std::unique_ptr<Surface>> surfaces; ///< Owned by playback, then by the worker.
        std::jthread worker;                            ///< Last, so that it joins before the surfaces go.
    };
}
