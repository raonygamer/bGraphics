#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <optional>
#include <runner/platform/NativeFile.hpp>

#include <graphics/gpu/Resources.hpp>

#include <api/include/ffx_api_loader.h>
#include <api/include/vk/ffx_api_vk.h>
#include <filesystem>

namespace graphics::fsr
{
    /// Owns Windows SDK modules for the lifetime of the renderer observer.
    class GRAPHICS_API Provider
    {
    public:
        /// @param directory Private package directory containing the signed libraries.
        explicit Provider(const runner::package::Path& directory);
        /// Unloads after the last GPU submission and context.
        ~Provider();
        /// Retains sole ownership of the module handles.
        Provider(const Provider&) = delete;
        /// Prevents replacing a provider in use.
        Provider& operator=(const Provider&) = delete;

        /// @param pass First completed Vulkan scene or menu pass.
        void Discover(const gpu::Pass& pass);

        /// @return Whether the device has been queried.
        bool IsReady() const noexcept
        {
            return ready;
        }

        /// @return True if an FSR 4 version was advertised and has not failed.
        bool HasUpscaler() const noexcept
        {
            return version != 0;
        }

        /// @param error Reason for reverting to the compute implementation.
        void Disable(std::string_view error);

        /// @return Whether the frame interpolation and swapchain entry points are available.
        bool CanGenerate() const noexcept
        {
            return derivatives && generator && device.vkDevice && api.Configure;
        }

        /// @return Chosen signed version identifier.
        std::uint64_t GetVersion() const noexcept
        {
            return version;
        }

        /// @return Entry points belonging to the loaded provider.
        const ffxFunctions& GetAPI() const noexcept
        {
            return api;
        }

        /// @return Device with the renderer's own dispatch table.
        const VkDeviceContext& GetDevice() const noexcept
        {
            return device;
        }

    private:
        std::optional<runner::platform::NativeFile> files; ///< Native sibling DLLs retained until the provider closes.
        HMODULE generator = nullptr;                       ///< Frame interpolation and swapchain provider.
        HMODULE upscaler = nullptr;                        ///< Loaded before the dispatcher resolves its providers.
        HMODULE loader = nullptr;                          ///< Dispatcher.
        ffxFunctions api = {};                             ///< API entry points.
        VkDeviceContext device = {};                       ///< Renderer-owned device.
        std::uint64_t version = 0;                         ///< Preferred supported 4.x release.
        bool derivatives = false;                          ///< Required by the interpolation shader.
        bool ready = false;                                ///< Complete even if the optional provider is missing.
    };
}
