#pragma once

#include <graphics/Export.hpp>

#include <runner/package/Path.hpp>

#include <graphics/gpu/Resources.hpp>
#include <graphics/rt/Options.hpp>

#include <stop_token>

#include <array>
#include <filesystem>
#include <map>
#include <string_view>
#include <tuple>

namespace graphics::rt
{
    /// GPU entry points sharing the view and effect constants.
    enum class Stage
    {
        Occlusion,           ///< Reconstruct guides and trace the hemisphere.
        OcclusionMasked,     ///< Guides and hemisphere queries with grass coverage.
        Temporal,            ///< History reprojection and moments.
        TemporalMasked,      ///< History reprojection that follows first-person receivers with the camera.
        Variance,            ///< Short-history spatial variance.
        Wavelet,             ///< Edge-stopping filtering.
        Refine,              ///< Per-pixel tracing on unsupported thin surfaces.
        RefineMasked,        ///< Thin receivers with grass coverage from the world pass.
        Composite,           ///< Visibility applied to the world.
        DebugView,           ///< Static geometry or depth agreement.
        Cached,              ///< World-space reuse with live rays close to animated geometry.
        Masked,              ///< Keep the first-person model and transparent draws out of the late composite.
        LocalWavelet,        ///< First wavelet pass with shared neighbourhoods.
        Heatmap,             ///< Unfiltered diagnostic values for the AO grid.
        SunTemporal,         ///< Separate bindings for the temporal filter of the sun sampled over its disk.
        SunVariance,         ///< Separate bindings for that sun's short-history variance.
        SunWavelet,          ///< Separate bindings for that sun's wavelet iterations.
        JointOcclusion,      ///< Hemisphere rays from the sun's receivers, packed with its samples.
        JointTemporal,       ///< Reprojection and moments of occlusion and the sun together.
        JointVariance,       ///< Short-history variance of both.
        JointWavelet,        ///< First wavelet pass of both. Each then takes its wider ones alone.
        Irradiance,          ///< Surface visibility or indirect light.
        Mixed,               ///< Direct visibility over independently accumulated indirect light.
        Probes,              ///< Diffuse queries with world-space irradiance samples.
        MixedProbes,         ///< World-space samples and direct lighting.
        Resampled,           ///< Reuse local emitter samples for direct lighting.
        ResampledProbes,     ///< Combine emitter reservoirs with irradiance probes.
        BounceIrradiance,    ///< Indirect light resampled through bounce reservoirs.
        BounceMixed,         ///< Direct visibility over reservoir-resampled indirect light.
        EmitterIrradiance,   ///< Local emitters resampled through reservoirs into the diffuse history.
        EmitterMixed,        ///< Direct visibility over reservoir-resampled local emitters.
        ReservoirIrradiance, ///< Bounce paths and local emitters both resampled through reservoirs.
        ReservoirMixed,      ///< Direct visibility over resampled bounce paths and local emitters.
        SunSamples,          ///< One sample of the solar disk at every pixel for its temporal filter.
        Scattering,          ///< Integrated illumination in the air.
        FilterAir,           ///< Spatial reconstruction of the scattering integral.
        Denoise,             ///< Variance-guided diffuse light filter.
        DenoiseWide,         ///< Dilated second pass and direct visibility resolve.
        Penumbra,            ///< Filter sky visibility without the GI denoiser.
        RoughRays,           ///< Trace and shade the incident specular signal.
        RoughCached,         ///< Reproject or trace and shade for the rough resolve.
        ReflectionRays,      ///< Reproject or trace single-sample intersections.
        ForegroundRays,      ///< Rough reflection rays only for the late foreground.
        ForegroundCells,     ///< Light the late foreground on the lighting lattice.
        Relight,             ///< Apply opaque lighting.
        RelightMasked,       ///< Apply lighting outside the foreground.
        Haze,                ///< Add single scattering.
        HazeMasked,          ///< Add scattering outside the foreground.
        Specular,            ///< Trace image reflections on glossy receivers.
        RoughResolve,        ///< Filter the specular signal before blending.
        ReflectionResolve,   ///< Shade the current hit with current lighting.
        Foreground,          ///< Light the viewmodel drawn over the blurred scene.
        ForegroundSpecular,  ///< Direct reflections for late foreground materials.
        ForegroundResolve,   ///< Separate bindings for a second rough resolve in the same submission.
        Fullscreen           ///< Full-screen triangle.
    };

    /// @param stage Entry point.
    /// @return Its enumerator name, which also names its shader module.
    GRAPHICS_API std::string_view Name(Stage stage) noexcept;

    /// Cached observer pipelines for a single device.
    class GRAPHICS_API Programs
    {
    public:
        /// @param device Active device.
        /// @param path Folder containing the compiled SPIR-V modules.
        Programs(const gpu::Device& device, runner::package::Path path);
        /// Frees all cached pipelines and layouts after the final submission.
        ~Programs();
        /// No two owners may release these handles.
        Programs(const Programs&) = delete;
        /// Device ownership is fixed.
        Programs& operator=(const Programs&) = delete;

        /// @param direct Whether to separate direct from indirect light.
        /// @param probes Whether probe storage is available.
        /// @param reservoirs Whether sampling storage is available.
        /// @param records Records allocated per receiver.
        /// @return Surface compute stage for this receiver layout.
        static Stage Surface(bool direct, bool probes, bool reservoirs, unsigned records) noexcept;

        /// Prepares likely single-sample compute pipelines before the first world draw.
        /// @param options Snapshot of the initial lighting settings.
        /// @param stop Stop between creations once playback takes ownership of the cache.
        void Prepare(const Options& options, std::stop_token stop);

        /// @param stage Program to run.
        /// @param pass Target format and sample count.
        /// @param variant Show a single signal or select the alternate compute program.
        /// @param share Specialize the diffuse and AO programs for sharing.
        /// @return A cached compute or full-screen pipeline.
        VkPipeline Get(Stage stage, const gpu::Pass& pass, bool variant = false, bool share = false);
        bool SupportsReservoirs = false;                 ///< Space for direct lighting sample banks.
        bool SupportsProbes = false;                     ///< Extra compute storage binding available on this device.
        VkDescriptorSetLayout Bindings = VK_NULL_HANDLE; ///< Descriptor layout common to the pass sequence.
        VkPipelineLayout Layout = VK_NULL_HANDLE;        ///< One set per invocation.

    private:
        /// @param stage Compute stage.
        /// @param multi Whether to read individual depth samples.
        /// @param variant Masked or diagnostic shader.
        /// @param share Specialize for shared visibility.
        /// @return The cached compute pipeline.
        VkPipeline Compute(Stage stage, bool multi, bool variant, bool share);

        /// @param stage Source program.
        /// @param multi Whether to read individual depth samples.
        /// @param variant Select the surface stencil or diagnostic compute variant.
        /// @return Lazily loaded shader module.
        VkShaderModule Load(Stage stage, bool multi, bool variant = false);
        /// @param stage Fragment program.
        /// @param pass Render attachment and sample count.
        /// @param show Show the visibility buffer directly.
        /// @return Full-screen triangle pipeline.
        VkPipeline Composite(Stage stage, const gpu::Pass& pass, bool show);
        VkDevice owner;                                                                                 ///< Device used for all creations.
        runner::package::Path directory;                                                                ///< SPIR-V directory.
        std::map<std::tuple<Stage, bool, bool>, VkShaderModule> modules;                                ///< Shaders used by one or more pipelines.
        std::map<std::tuple<Stage, VkFormat, VkSampleCountFlagBits, bool, bool>, VkPipeline> pipelines; ///< Backend variations.
    };
}
