#pragma once

#include <graphics/Export.hpp>

#include <graphics/TextureSource.hpp>
#include <graphics/antialiasing/SMAA.hpp>
#include <graphics/scene/Effects.hpp>
#include <graphics/visibility/Visibility.hpp>

#include <chrono>
#include <foundry/I18n.hpp>
#include <foundry/host/render/DrawTypes.hpp>
#include <foundry/mods/CachePresets.hpp>
#include <foundry/ui/options/ModSettingsPage.hpp>
#include <vector>

/// bRunner graphics resources owned by the running title.
namespace foundry::host::nv2a
{
    class GPU;
}

namespace graphics
{
    /// The bFoundry settings page and its task controls.
    class GRAPHICS_API Settings
    {
    public:
        /// @param context bFoundry registration and data directories.
        /// @param source Texture worker owned by this mod.
        /// @param supportsBlur Whether both code sites matched this title.
        Settings(const foundry::ModContext& context, TextureSource& source, bool supportsBlur);
        /// Releases the availability rule on the shared render scale row before unloading.
        ~Settings();
        /// @return Whether the original transient blur should run.
        bool IsBlurEnabled() const;
        /// @param sampler Original filter description for a cached title image.
        /// @param levels Available mip chain length.
        static void Filter(foundry::host::render::SamplerDescription& sampler, std::uint32_t levels) noexcept;

    private:
        /// Copies player preferences to the worker as a single recipe.
        void Apply();
        /// @return Texture generation and scheduling settings for the current page.
        upscale::Options GetTextureOptions() const;
        /// @param name Imported texture folder. Keeps the local scheduling options.
        void SelectPreset(std::string_view name);
        /// @param raster Target for the shared shader controls.
        void AddShaders(foundry::ui::options::OptionPage& raster);
        /// @return Whether the active preset admits ray queries.
        bool AllowsTracing() const;
        /// @param row Original lighting switch.
        /// @return Saved switch that applies to the active lighting method.
        std::size_t LightingSetting(std::size_t row) const;
        /// @return Rendering values after master switches and preset precedence.
        raster::Options GetShading() const;
        /// @param row Setting definition index.
        /// @return Whether it can be used in the current state.
        bool IsAvailable(std::size_t row) const;
        /// @param row Action or status definition index.
        /// @return Current progress or confirmation text.
        std::string Describe(std::size_t row) const;
        /// @param row Action chosen in the menu.
        void Activate(std::size_t row);
        foundry::host::nv2a::GPU& gpu;                           ///< Presentation state shared with the scene and HUD.
        std::vector<std::uint8_t> samples;                       ///< Counts supported by both depth and colour.
        antialiasing::SMAA filter;                               ///< Ordered scene and foreground filtering.
        visibility::Visibility visibility;                       ///< Owns title visibility probes.
        scene::Effects effects;                                  ///< Ordered world passes and scene resolve.
        TextureSource& textures;                                 ///< Outlives the page.
        bool supportsBC7;                                        ///< Active backend accepts compressed uploads.
        float maxFilter;                                         ///< Device sampling limit.
        bool hasBlur;                                            ///< Instruction sites present.
        std::chrono::steady_clock::time_point confirmUntil = {}; ///< Second press deadline for deletion.
        std::unique_ptr<foundry::I18n::Source> messages;         ///< Owns the package catalog until after all rows are gone.
        bool selecting = false;                                  ///< Publish an imported recipe once, after restoring all its fields.
        foundry::mods::CachePresets presets;                     ///< Background transfer of generated textures.
        foundry::ui::options::ModSettingsPage page;              ///< Owns the rows and persistent values.
        foundry::events::EventBus::Subscription warning;         ///< First visit to texture generation settings.
    };
}
