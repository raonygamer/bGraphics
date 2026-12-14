#include <graphics/Settings.hpp>

#include <foundry/Mod.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <runner/nv2a/GPU.hpp>

#include <array>

namespace graphics
{
    namespace
    {
        /// @note The reload post-effect tests its active flag before the first pass. Its zero branch leads
        /// to the shared epilogue. Both sites are verified after release translation.
        constexpr std::array<foundry::game::CodeSite, 2> BlurSites = { { { { 0x0017B239 }, "8A 85 B6 00 00 00 84 C0 0F 84 63 01 00 00" },
                                                                         { { 0x0017B3AA }, "5F 5E 5B 5D 83 C4 08 C2 04 00" } } };

        /// A mod lifetime owns both the settings and the texture worker.
        class Graphics
        {
        public:
            /// @param context Borrowed bFoundry configuration and hooks.
            /// @param supportsBlur Whether the instruction sites have been verified.
            Graphics(foundry::ModContext& context, bool supportsBlur) :
                gpu(*context.Runner.GPU),
                textures(*context.Runner.Disc, context.Runner.GPU->GetTextureCache(), context.Directory, context.DataDirectory),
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
            }

            /// Stop applying this mod's sampling policy at shutdown.
            ~Graphics()
            {
                gpu.SetTextureSampling(nullptr);
                gpu.SetSamples(1, 1);
            }

        private:
            runner::nv2a::GPU& gpu; ///< Owner of the sampling callback.
            TextureSource textures; ///< Disconnected after the settings are removed.
            Settings settings;      ///< Settings contributed to the display pages.
        };

        /// Exists between the loader's Start and Stop callbacks.
        std::unique_ptr<Graphics> Active;

        /// @param context Loader-owned services.
        /// @return Whether the module started successfully.
        bool Start(foundry::ModContext& context)
        {
            if (context.Runner.Version != runner::Context::CurrentVersion || !context.Runner.GPU || !context.Runner.Renderer || !context.Runner.Disc || !context.Runner.Machine || Active)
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
    static constexpr foundry::ModModule Module = { foundry::ModABIVersion, sizeof(foundry::ModModule), &graphics::Start, &graphics::Stop };
    return version == Module.Version ? &Module : nullptr;
}
