#pragma once

#include <graphics/Export.hpp>

#include <graphics/fsr/windows/Provider.hpp>
#include <upscalers/include/ffx_upscale.h>

namespace graphics::fsr
{
    struct Reconstruction;

    /// Persistent context for one reconstruction history and one renderer device.
    class GRAPHICS_API SuperResolution
    {
    public:
        /// @param provider Device and loaded SDK.
        /// @param input Current render dimensions.
        /// @param output Fitted output dimensions.
        SuperResolution(const Provider& provider, VkExtent2D input, VkExtent2D output);
        /// Destroys the context after all referencing frame slots retire.
        ~SuperResolution();
        /// Retains sole ownership of the context and its descriptor chain.
        SuperResolution(const SuperResolution&) = delete;
        /// Prevents replacing an active context.
        SuperResolution& operator=(const SuperResolution&) = delete;

        /// @param frame Current signals.
        /// @param colour The scene before HUD rendering.
        /// @param reset Discard feedback on a cut.
        void Run(const Reconstruction& frame, const foundry::host::render::vulkan::Input& colour, bool reset);

    private:
        const ffxFunctions& api;                          ///< Library outlives all contexts.
        ffxCreateBackendVKDesc backend = {};              ///< Active device.
        ffxCreateContextDescUpscaleVersion contract = {}; ///< Header version.
        ffxOverrideVersion selection = {};                ///< Explicit device-supported identifier.
        ffxCreateContextDescUpscale create = {};          ///< Resolution bounds and colour space.
        ffxContext handle = nullptr;                      ///< Driver implementation.
    };
}
