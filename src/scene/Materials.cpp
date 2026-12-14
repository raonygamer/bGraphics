#include <graphics/scene/Effects.hpp>

#include <algorithm>
#include <cmath>

namespace graphics::scene
{
    namespace
    {
        constexpr std::uint8_t FirstPerson = 0x20; ///< Visible pixels from the viewmodel list.
        constexpr std::uint8_t Transparent = 0x80; ///< Exclude cutouts and blended depth from occlusion.
        constexpr std::uint8_t Reflective = 0x40;  ///< Environment-mapped surface.
        constexpr std::uint32_t Linear = 0x2601;   ///< Kelvin linear fog function.
        constexpr std::size_t FogLimit = 18;       ///< Xbox vertex program constant c18.z.

        /// @param state Current Kelvin method and vertex constant state.
        /// @param atmosphere Retained fog parameters for the next camera.
        void CaptureFog(const runner::nv2a::Kelvin& state, raster::Environment& atmosphere)
        {
            using namespace runner::nv2a::kelvin;
            if (!state.Value(SetFogEnable) || state.Value(SetFogMode) != Linear)
                return;
            const float slope = -state.FloatValue(SetFogParams + 4);
            const float offset = 2.f - state.FloatValue(SetFogParams);
            if (!(slope > 0) || !std::isfinite(slope) || !std::isfinite(offset))
                return;
            const float limit = state.GetConstants()[FogLimit][2];
            const auto colour = state.Value(SetFogColor);
            atmosphere.Fade = { slope, offset, limit > 0 ? std::clamp(slope * limit + offset, 0.f, 1.f) : 1.f, 0 };
            atmosphere.Colour = { float(colour & 255) / 255.f, float((colour >> 8) & 255) / 255.f, float((colour >> 16) & 255) / 255.f, 0 };
        }
    }

    void Effects::SceneDraw(const runner::nv2a::Kelvin& registers, const runner::shader::nv2a::FragmentShaderKey& fragment, runner::render::DrawCall& call) noexcept
    {
        using namespace runner::render;
        auto& state = call.State;
        if (!state.DepthTest || !state.DepthWrite)
            return;
        const bool motion = motionRequested.load(std::memory_order_relaxed);
        const bool materials = classify.load(std::memory_order_relaxed);
        if (!motion && !materials)
            return;
        if (motion)
            poses.Capture(host.Renderer->GetFrameIndex(), registers, call);
        if (materials && !foreground)
            CaptureFog(registers, atmosphere);
        if (state.Stencil.Enable || call.Pipeline.DepthFormat != Format::Depth24Stencil8)
            return;
        std::uint8_t reference = 0;
        if (call.Pipeline.Blend.Enable || fragment.AlphaTest || fragment.AlphaKill)
            reference = Transparent;
        else if (std::ranges::find(fragment.Textures, runner::shader::nv2a::TextureKind::Cube) != fragment.Textures.end())
            reference = Reflective;
        if (foreground)
            reference |= FirstPerson;
        state.Stencil = { .Enable = true, .Pass = StencilOperation::Replace, .Reference = reference, .WriteMask = Transparent | Reflective | FirstPerson };
        atmosphere.Classified = true;
    }
}
