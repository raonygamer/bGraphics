#include <foundry/Logger.hpp>
#include <graphics/fsr/windows/Provider.hpp>
#include <upscalers/include/ffx_upscale.h>

#include <charconv>
#include <vector>

namespace graphics::fsr
{
    namespace
    {
        /// @param folder Fully qualified mod asset directory.
        /// @param filename Signed SDK component.
        /// @return Owned handle or null on systems without this component.
        HMODULE Load(const std::filesystem::path& folder, const wchar_t* filename)
        {
            return LoadLibraryExW((folder / filename).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }

    Provider::Provider(const runner::package::Path& directory)
    {
        try
        {
            files.emplace(directory / "amd_fidelityfx_loader_vk.dll", runner::platform::NativeFile::Kind::Library);
        }
        catch (const std::exception& error)
        {
            ready = true;
            foundry::Logger::Warn("fsr: provider files unavailable ({})", error.what());
            return;
        }
        const auto folder = files->GetPath().parent_path();
        generator = Load(folder, L"amd_fidelityfx_framegeneration_vk.dll");
        upscaler = Load(folder, L"amd_fidelityfx_upscaler_vk.dll");
        loader = Load(folder, L"amd_fidelityfx_loader_vk.dll");
        if (loader)
            ffxLoadFunctions(&api, loader);
        ready = !upscaler || !loader || !api.CreateContext || !api.DestroyContext || !api.Dispatch || !api.Query;
        if (ready)
            foundry::Logger::Warn("fsr: signed provider could not be loaded, using built-in compute passes");
    }

    Provider::~Provider()
    {
        if (loader)
            FreeLibrary(loader);
        if (upscaler)
            FreeLibrary(upscaler);
        if (generator)
            FreeLibrary(generator);
    }

    void Provider::Discover(const gpu::Pass& pass)
    {
        ready = true;
        if (pass.GetAPIVersion() < VK_API_VERSION_1_2)
            return;
        derivatives = pass.HasLinearDerivatives();
        device = { pass.Device, pass.PhysicalDevice, pass.GetDeviceProcAddr };
        std::uint64_t count = 0;
        ffxQueryDescGetVersions query = {};
        query.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        query.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        query.device = &device;
        query.outputCount = &count;
        const auto result = api.Query(nullptr, &query.header);
        if (result != FFX_API_RETURN_OK || !count)
        {
            foundry::Logger::Info("fsr: no device provider advertised (result {})", result);
            return;
        }
        std::vector<std::uint64_t> ids(count);
        std::vector<const char*> names(count);
        query.versionIds = ids.data();
        query.versionNames = names.data();
        if (api.Query(nullptr, &query.header) != FFX_API_RETURN_OK || count > ids.size())
            return;
        foundry::Logger::Info("fsr: {} device provider(s), preferred {}", count, names.front() ? names.front() : "unnamed");
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::string_view name = names[i] ? names[i] : "";
            const auto digit = name.find_first_of("0123456789");
            if (digit == name.npos)
                continue;
            unsigned major = 0;
            const auto parsed = std::from_chars(name.data() + digit, name.data() + name.size(), major);
            if (parsed.ec == std::errc() && major == 4 && ids[i])
            {
                version = ids[i];
                foundry::Logger::Info("fsr: available on renderer device: {}", name);
                return;
            }
        }
    }

    void Provider::Disable(std::string_view error)
    {
        version = 0;
        foundry::Logger::Warn("fsr: FSR 4 unavailable ({}), returning to FSR 3", error);
    }
}
