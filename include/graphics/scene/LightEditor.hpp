#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <foundry/ui/debug/DebugTab.hpp>
#include <graphics/scene/LightProfile.hpp>

#include <future>
#include <map>

namespace graphics::scene
{
    /// Title-thread owner of editable profiles. The render thread sees only published snapshots.
    class GRAPHICS_API LightEditor final : public foundry::ui::debug::DebugTab
    {
    public:
        /// @param assets Installed lighting directory.
        /// @param data Per-user overrides.
        LightEditor(const runner::package::Path& assets, const std::filesystem::path& data);
        /// @param area Unit that has completed fixture extraction.
        /// @param fixtures Original world-space emitters in deterministic extraction order.
        void Supply(Area area, std::span<const Fixture> fixtures);
        /// @param present Presence of the emitting parts in the current unit, in profile order.
        void Observe(std::span<const std::uint8_t> present);
        /// @param area Current gameplay unit, or zero unit at level exit.
        /// @param position Camera origin for placing a new source.
        /// @return Whether the published lighting needs replacing.
        bool Select(Area area, Fixture::Point position);
        /// @param area Resident unit.
        /// @return Its current settings, if known.
        const LightProfile* Find(Area area) const;
        /// @param path Subtab keys selected in F7.
        /// @return Live values for the current unit or a navigation hint.
        Page Describe(Path path) const override;
        /// @param path Subtab keys selected in F7.
        /// @param row Stable key of the selected control.
        /// @param direction Negative for decrease, positive for increase, zero for confirmation.
        /// @return Whether the control accepted the edit.
        bool Change(Path path, Key row, int direction) override;

    private:
        /// Separate the inferred defaults from editable state.
        struct Entry
        {
            LightProfile Defaults; ///< Packaged sky and local geometry inference.
            LightProfile Current;  ///< Last override or unsaved edits.
        };

        /// @param path Current navigation path.
        /// @return Whether the path still belongs to the active unit.
        bool Valid(Path path) const;
        /// Collect completed IO without waiting for the worker.
        void Poll();

        std::filesystem::path directory;                    ///< Writable root.
        std::map<Area, Entry> units;                        ///< Session edits survive streaming.
        Area active = {};                                   ///< Gameplay unit.
        Fixture::Point camera = {};                         ///< Camera origin at last capture.
        bool dirty = false;                                 ///< Pending change to renderer inputs.
        bool fine = false;                                  ///< Small editing increments.
        std::vector<std::uint8_t> presence;                 ///< Object states copied only when publishing a change.
        std::string status;                                 ///< Feedback on the root page.
        Area pending = {};                                  ///< Unit owned by the file operation.
        std::future<std::optional<LightProfile>> operation; ///< Save returns empty, reload returns a validated profile.
    };
}
