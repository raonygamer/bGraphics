#include <recorder/Recorder.hpp>

namespace recorder
{
    namespace
    {
        std::unique_ptr<Recorder> Active; ///< Exists between the loader's Start and Stop callbacks.

        /// @param context Loader-owned services.
        /// @return Whether the mod started.
        bool Start(foundry::ModContext& context)
        {
            if (context.Runner.Version != runner::Context::CurrentVersion || !context.Host.Renderer || !context.Host.Direct3D || !context.Runner.Machine || Active)
                return false;
            foundry::Mod::Initialize(context);
            try
            {
                Active = std::make_unique<Recorder>(context);
                return true;
            }
            catch (const std::exception& error)
            {
                foundry::Logger::Error("start failed: {}", error.what());
                return false;
            }
        }

        /// Detaches from the renderer before the hooks go.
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
    static constexpr foundry::ModModule Module = { foundry::ModABIVersion, sizeof(foundry::ModModule), &recorder::Start, &recorder::Stop, FOUNDRY_MOD_NAMESPACE };
    return version == Module.Version ? &Module : nullptr;
}
