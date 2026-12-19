#pragma once

#include <graphics/gpu/Resources.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace recorder
{
    /// Writes recorded frames to one file of packed RGB pictures, on its own thread.
    ///
    /// Owns the readback buffers. The playback thread takes one for each frame and hands it back filled. Their number is
    /// bounded, so a slow disk holds the frame rate back instead of losing frames.
    class FrameWriter
    {
    public:
        /// Layout shared by every frame of a recording.
        struct Format
        {
            std::uint32_t Width = 0;  ///< Texels per row.
            std::uint32_t Height = 0; ///< Rows.
            bool BlueFirst = false;   ///< Whether the texels are BGRA rather than RGBA.

            /// @return Whether two frames can share a file.
            bool operator==(const Format&) const = default;

            /// @return Bytes of one four-channel frame.
            std::size_t GetSize() const noexcept
            {
                return std::size_t(Width) * Height * 4;
            }
        };

        /// @param path File to replace.
        /// @param frame Layout of every frame.
        FrameWriter(const std::filesystem::path& path, const Format& frame);
        /// Writes what was submitted, then stops.
        ~FrameWriter();
        FrameWriter(const FrameWriter&) = delete;
        FrameWriter& operator=(const FrameWriter&) = delete;

        /// Takes an idle buffer, waiting for the disk once the bound is reached.
        ///
        /// @param pass Recording scope used to allocate a missing buffer.
        /// @return Mapped buffer of one frame, or null once writing has failed.
        std::unique_ptr<graphics::gpu::Buffer> Take(const graphics::gpu::Pass& pass);
        /// @param texels Buffer from Take() whose copy has completed on the device.
        /// @param last Whether to write the average of the frames submitted since the last picture.
        void Submit(std::unique_ptr<graphics::gpu::Buffer> texels, bool last);

        /// @return Layout given at construction.
        const Format& GetFormat() const noexcept
        {
            return format;
        }

        /// @return Pictures written so far.
        std::uint32_t GetWritten() const;
        /// @return Failure text, empty while all is well.
        std::string GetError() const;

    private:
        /// One frame waiting for the thread.
        struct Job
        {
            std::unique_ptr<graphics::gpu::Buffer> Texels; ///< Filled readback buffer.
            bool Last = false;                             ///< Whether it completes a picture.
        };

        /// Runs until stopped and out of jobs.
        void Run();
        /// @param texels Four-channel frame to add to the sum.
        void Add(const std::uint8_t* texels);
        /// Writes the average and clears the sum.
        void Write();

        Format format;                                            ///< Layout of every frame.
        std::ofstream file;                                       ///< Destination, used by the thread only.
        std::vector<std::uint16_t> sum;                           ///< RGB totals of the current picture.
        std::vector<std::uint8_t> picture;                        ///< Averaged row-packed RGB.
        std::uint32_t summed = 0;                                 ///< Frames in the sum.
        mutable std::mutex lock;                                  ///< Guards everything below.
        std::condition_variable changed;                          ///< Signals jobs, idle buffers, failure and stopping.
        std::deque<Job> jobs;                                     ///< Frames in recording order.
        std::vector<std::unique_ptr<graphics::gpu::Buffer>> idle; ///< Buffers ready for reuse.
        std::uint32_t allocated = 0;                              ///< Buffers created so far.
        std::uint32_t written = 0;                                ///< Pictures in the file.
        std::string error;                                        ///< First failure.
        bool stopping = false;                                    ///< No further job will come.
        std::jthread worker;                                      ///< Last, so that it joins before the rest goes.
    };
}
