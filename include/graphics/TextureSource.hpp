#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/assets/MaterialLibrary.hpp>
#include <graphics/upscale/Cache.hpp>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace graphics
{
    /// Supplies baked-lighting overrides and player-generated images. Only the worker touches files.
    class GRAPHICS_API TextureSource final : public foundry::host::nv2a::TextureProvider
    {
    public:
        /// @param source Mounted game disc.
        /// @param destination GPU-side texture cache.
        /// @param package Mod directory.
        /// @param data Writable mod data directory.
        TextureSource(const runner::Disc& source, foundry::host::nv2a::TextureCache& destination, const runner::package::Path& package, const std::filesystem::path& data);
        /// Detaches from drawing before waiting for an in-flight inference.
        ~TextureSource();
        /// @param baked Whether to sample original lightmaps.
        /// @param enhanced Whether to stream generated images.
        /// @param settings Active recipe.
        /// @param refresh Recount and rescan after selecting imported files, even for the same recipe.
        void Configure(bool baked, bool enhanced, const upscale::Options& settings, bool refresh = false);
        /// @param enabled Whether traced lighting replaces the painted lighting, so unlit sets replace the colour.
        void SetUnlit(bool enabled);

        /// @return Unlit sets, published once the worker has read them.
        const assets::MaterialLibrary& GetMaterials() const noexcept
        {
            return materials;
        }

        /// Starts or resumes generation without waiting for any network or disc access.
        void Generate();
        /// Requests cancellation at the next image boundary.
        void Stop();
        /// Removes generated files from this mod's texture directory.
        void Clear();
        /// @return Task or cached image count for the settings page.
        std::string Status() const;
        /// @return Whether a generation or deletion is pending or running.
        bool IsBusy() const;
        /// @return Whether there are missing images in the selected recipe.
        bool CanGenerate() const;
        /// @return Whether the worker can still accept a stop request.
        bool CanStop() const;
        /// @return Fraction generated, or a negative value when idle.
        float GetProgress() const;
        /// @return Estimated generation time left, or a dash when idle.
        std::string GetETA() const;
        /// @return Resume or completion caption on the generator.
        std::string GetGenerationLabel() const;
        /// @return Disk space consumed by all recipes.
        std::uintmax_t GetCacheBytes() const noexcept;
        /// Resolves one cached title image without waiting on the worker.
        /// @param format Encoded Xbox format and dimensions.
        /// @param hash Full native content fingerprint.
        /// @param current ID still bound by the GPU, or zero.
        /// @return A matching staged image, the resident ID, or the native fallback.
        foundry::host::nv2a::TextureChoice Resolve(std::uint32_t format, std::uint64_t hash, std::uint64_t current) noexcept override;

    private:
        /// Work for one recipe. All other actions are read-only lookups.
        enum class Task
        {
            Idle,     ///< Wait for a cache read.
            Generate, ///< Produce missing images.
            Clear     ///< Remove the player's generated files.
        };

        /// A decoded image awaiting the next draw that samples this hash.
        struct Upload
        {
            std::uint64_t Hash;                                             ///< Source fingerprint.
            std::shared_ptr<const foundry::host::nv2a::TextureImage> Image; ///< Validated upload data.
        };

        /// @param stop Shutdown token.
        void Run(std::stop_token stop);
        /// @param stop Shutdown between directories or files.
        void Measure(std::stop_token stop);
        /// Publishes flat per-atlas lighting once, without doing disc I/O on the draw thread.
        /// @param stop Shutdown between textures.
        void Flatten(std::stop_token stop);
        /// Services an immutable recipe until the player changes it.
        /// @param stop Shutdown token.
        /// @param version ID to discard stale work after changing settings.
        /// @param settings Snapshot of inference parameters.
        void Serve(std::stop_token stop, std::uint64_t version, const upscale::Options& settings);
        /// Reads one requested DDS without holding the queue lock.
        /// @param cache Active recipe.
        /// @param hash Requested texture.
        /// @param version Active recipe ID.
        void Read(const upscale::Cache& cache, std::uint64_t hash, std::uint64_t version);
        /// Discards old content and wakes the worker. Caller owns the mutex.
        void Reset();
        const runner::Disc& disc;                                                                             ///< Disc lives through Stop.
        foundry::host::nv2a::TextureCache& gpu;                                                               ///< GPU cache receiving images.
        const runner::package::Path models;                                                                   ///< Compute assets.
        const std::filesystem::path root;                                                                     ///< Per-player generated images.
        const runner::package::Path sets;                                                                     ///< Unlit texture sets in the package.
        assets::MaterialLibrary materials;                                                                    ///< Read once after the disc index.
        std::atomic<bool> unlit = false;                                                                      ///< Replace colours with unlit sets.
        std::unordered_map<std::uint64_t, std::shared_ptr<const foundry::host::nv2a::TextureImage>> lighting; ///< Constant image for each non-empty lightmap.
        std::atomic<bool> flatReady = false;                                                                  ///< Read lighting only after all entries have been published.
        std::atomic<std::uintmax_t> diskBytes = 0;                                                            ///< All cache variants measured by the worker.
        assets::Catalog catalog;                                                                              ///< Published once, never changed while visible.
        std::atomic<bool> indexed = false;                                                                    ///< Release after the last catalog mutation.
        std::atomic<bool> lightmaps = true;                                                                   ///< Runtime toggle.
        std::atomic<bool> hd = false;                                                                         ///< Use cached images.
        mutable std::mutex mutex;                                                                             ///< Protects the work queue, recipe and display state.
        std::condition_variable_any wake;                                                                     ///< Work, cancellation and timeout notifications.
        bool measure = true;                                                                                  ///< Recount cache files on first use and after a preset import.
        std::uint64_t revision = 1;                                                                           ///< Wakes the worker for a new index, recipe or action.
        std::uint64_t epoch = 2;                                                                              ///< Recipe ID. One denotes a flat lighting image.
        upscale::Options options;                                                                             ///< Next generation settings.
        Task task = Task::Idle;                                                                               ///< Player request.
        bool cancel = false;                                                                                  ///< Finish current texture without starting another.
        std::string eta;                                                                                      ///< Estimate published by the generation thread under the task lock.
        std::string status;                                                                                   ///< Progress or failure reason.
        std::size_t total = 0;                                                                                ///< Number of eligible entries.
        std::unordered_set<std::uint64_t> available;                                                          ///< Present files for the current recipe.
        std::deque<std::uint64_t> requests;                                                                   ///< Deduplicated, bounded read queue.
        std::deque<Upload> uploads;                                                                           ///< Bounded by staging bytes.
        std::size_t staged = 0;                                                                               ///< Number of staged pixels.
        std::size_t overrides = 0;                                                                            ///< Lightmap substitutions on the GPU thread.
        std::size_t replacements = 0;                                                                         ///< HD images submitted on the GPU thread.
        std::jthread worker;                                                                                  ///< Last member so all state survives termination.
    };
}
