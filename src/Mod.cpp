#include <graphics/Settings.hpp>

#include <foundry/Mod.hpp>
#include <foundry/Runtime.hpp>
#include <foundry/display/DisplaySettings.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <foundry/host/nv2a/GPU.hpp>
#include <foundry/host/render/Renderer.hpp>

#include <algorithm>
#include <array>
#include <string_view>

namespace graphics
{
    namespace
    {
        /// @note The reload post-effect tests its active flag before the first pass. Its zero branch leads
        /// to the shared epilogue. Both sites are verified after release translation.
        constexpr std::array<foundry::game::CodeSite, 2> BlurSites = { { { { 0x0017B239 }, "8A 85 B6 00 00 00 84 C0 0F 84 63 01 00 00" },
                                                                         { { 0x0017B3AA }, "5F 5E 5B 5D 83 C4 08 C2 04 00" } } };

        /// @param name Selected renderer's device name. RADV normally includes the chip in parentheses.
        /// @return Whether the driver identifies Navi 33 or a board sold exclusively with that chip.
        constexpr bool IsNavi33(std::string_view name) noexcept
        {
            if (name.starts_with("AMD "))
                name.remove_prefix(4);
            const auto suffix = name.find(" (");
            if (suffix != name.npos)
            {
                auto chip = name.substr(suffix + 2);
                if (chip.starts_with("RADV "))
                    chip.remove_prefix(5);
                chip = chip.substr(0, chip.find_first_of(",)"));
                if (chip == "NAVI33" || chip == "Navi 33" || chip == "GFX1102" || chip == "gfx1102")
                    return true;
                name = name.substr(0, suffix);
            }
            constexpr std::string_view Boards[] = {
                "NAVI33", "Navi 33", "GFX1102", "gfx1102", "Radeon RX 7300", "Radeon RX 7400", "Radeon RX 7500",
                "Radeon RX 7600", "Radeon RX 7600 XT", "Radeon RX 7600M", "Radeon RX 7600M XT", "Radeon RX 7600S",
                "Radeon RX 7650 GRE", "Radeon RX 7700S", "Radeon PRO W7400", "Radeon PRO W7500", "Radeon PRO W7600"
            };
            return std::ranges::contains(Boards, name);
        }

        static_assert(IsNavi33("AMD Radeon Graphics (RADV NAVI33)") && IsNavi33("AMD Radeon RX 7600 XT"));
        static_assert(IsNavi33("AMD Radeon Graphics (gfx1102, LLVM)") && !IsNavi33("AMD Radeon Graphics (RADV NAVI330)"));
        static_assert(IsNavi33("AMD Radeon RX 7700S") && !IsNavi33("AMD Radeon RX 7700 XT (RADV NAVI32)"));
        static_assert(!IsNavi33("AMD Radeon RX 7600X") && !IsNavi33("AMD Radeon Graphics (RADV GFX1100)"));

        /// A mod lifetime owns both the settings and the texture worker.
        class Graphics
        {
        public:
            /// @param context Borrowed bFoundry configuration and hooks.
            /// @param supportsBlur Whether the instruction sites have been verified.
            Graphics(foundry::ModContext& context, bool supportsBlur) :
                gpu(*context.Host.GPU),
                textures(*context.Runner.Disc, context.Host.GPU->GetTextureCache(), context.Directory, context.DataDirectory),
                settings(context, textures, supportsBlur)
            {
                if (supportsBlur)
                {
                    context.Hooks.HookInstruction(BlurSites.front().Address, [this](bjit::hook::InstructionContext& cpu)
                    {
                        if (!settings.IsBlurEnabled())
                            cpu.ContinueAt(BlurSites.back().Address);
                    });
                }
                gpu.SetTextureSampling(&Settings::Filter);
                // Temporary fix for Navi 33 while the Linux firmware lacks graphics UserQ.
                // Use the presenter's measured frame time, including when MONITOR is set to unlimited.
                const auto& caps = context.Host.Renderer->GetCapabilities();
                if (BGRAPHICS_LINUX && caps.FrameTiming && IsNavi33(caps.DeviceName))
                    pacedDisplay = foundry::GetRuntime().GetFeatures().GetDisplay();
                if (pacedDisplay)
                {
                    pacedDisplay->SetFrameBudgetCeiling(95);
                    foundry::Logger::Info("Temporary Linux Navi 33 workaround, 95% GPU time ceiling on {}", caps.DeviceName);
                }
            }

            /// Return pacing and sampling to the user's preferences at shutdown.
            ~Graphics()
            {
                if (pacedDisplay)
                    pacedDisplay->SetFrameBudgetCeiling(0);
                gpu.SetTextureSampling(nullptr);
                gpu.SetSamples(1, 1);
            }

        private:
            foundry::host::nv2a::GPU& gpu;                             ///< Owner of the sampling callback.
            TextureSource textures;                                    ///< Disconnected after the settings are removed.
            Settings settings;                                         ///< Settings contributed to the display pages.
            foundry::display::DisplaySettings* pacedDisplay = nullptr; ///< Runtime that accepted the temporary ceiling.
        };

        /// Exists between the loader's Start and Stop callbacks.
        std::unique_ptr<Graphics> Active;

        /// @param context Loader-owned services.
        /// @return Whether the module started successfully.
        bool Start(foundry::ModContext& context)
        {
            if (context.Runner.Version != runner::Context::CurrentVersion || !context.Host.GPU || !context.Host.Renderer || !context.Runner.Disc || !context.Runner.Machine || Active)
                return false;
            foundry::Mod::Initialize(context);
            try
            {
                const bool blur = foundry::game::Present(foundry::game::CodeSearch(*context.Runner.Machine), "reload blur", BlurSites);
                Active = std::make_unique<Graphics>(context, blur);
                return true;
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Error("Startup failed: {}", error.what());
                return false;
            }
        }

        /// Unregisters the page and drains generation before unloading.
        void Stop()
        {
            Active.reset();
        }
    }
}

/// @param version bFoundry mod ABI requested by the loader.
/// @return This library's callback table, or null for an incompatible loader.
FOUNDRY_EXPORT const foundry::ModModule* FoundryQueryMod(std::uint32_t version)
{
    static constexpr foundry::ModModule Module = { foundry::ModABIVersion, sizeof(foundry::ModModule), &graphics::Start, &graphics::Stop, FOUNDRY_MOD_NAMESPACE };
    return version == Module.Version ? &Module : nullptr;
}
