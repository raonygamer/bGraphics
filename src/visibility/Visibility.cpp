#include <graphics/visibility/Visibility.hpp>

#include <foundry/GAllocator.hpp>
#include <foundry/Logger.hpp>
#include <foundry/Mod.hpp>
#include <foundry/black/Display.hpp>
#include <foundry/game/CodeSearch.hpp>
#include <foundry/game/CodeSite.hpp>
#include <graphics/black/GroundCover.hpp>
#include <graphics/black/ParticleRange.hpp>

#include <algorithm>
#include <array>

namespace graphics::visibility
{
    namespace
    {
        using bjit::guest::Register;
        using bjit::hook::InstructionContext;
        using foundry::GPointer;
        using foundry::game::CodeSite;

        /// The mesh search sees XMM0 after recording true distance and honouring manual detail.
        constexpr CodeSite Mesh = { 0x001C8427, "8D 4C 87 24 EB 03 8D 49 00 0F 2F 01" };

        /// Queries comparing measured distances in XMM0 with object and ground thresholds.
        constexpr CodeSite Distances[] = {
            { 0x001CA677, "0F 2F 05 ? ? ? ? 76 25 8B 13 8B CB FF 52 68" },
            { 0x001D0FB1, "0F 2F 05 ? ? ? ? 76 25 8B 03 8B CB FF 50 68" },
            { 0x001CA942, "0F 2F 05 ? ? ? ? 0F 87 F7 00 00 00 8B 83" },
            { 0x0016086D, "F3 0F 5C 80 30 04 00 00 F3 0F 5E 80 34 04 00 00" },
            { 0x0017DAD3, "0F 2F 05 ? ? ? ? 76 6B C6 86 30 02 00 00 01" },
        };

        /// Queries where XMM0 holds the far threshold, including the particle scale before multiplication.
        constexpr CodeSite Limits[] = {
            { 0x001CA69C, "0F 2F C8 0F 87 C6 01 00 00 8B 83 18 01" },
            { 0x001D0FD6, "0F 2F C8 0F 87 9E 03 00 00 8A 83 F5 01" },
            { 0x001CA77A, "0F 2F 83 C0 00 00 00 0F 86 8E 00 00 00" },
            { 0x001CB465, "0F 2F 83 C0 00 00 00 76 31 6A 00 EB 07" },
            { 0x001D12C1, "0F 2F 83 C0 00 00 00 76 43 6A 00 57 50" },
            { 0x0016DF94, "F3 0F 59 C1 F3 0F 11 44 24 20 F3 0F 10 82 88" },
            { 0x0015ADA8, "8B 47 54 F3 0F 10 0D ? ? ? ? 89 54 24 10" },
        };

        /// Squared distance before the fade interval.
        constexpr CodeSite Squared = { 0x0016A1D8, "F3 0F 5C 05 ? ? ? ? F3 0F 59 05" };
        /// Object squared cutoff in XMM2.
        constexpr CodeSite Props = { 0x001CA65F, "0F 2F CA 0F 87 03 02 00 00 8B D3" };
        /// Character model detail comparison, with distance in XMM1.
        constexpr CodeSite Character = { 0x001C5655, "8B C6 75 4C 85 F6 7E 71 8D 14 B5" };
        /// The clipped particle distance feeds the subtraction after the fade scale.
        constexpr CodeSite Fade = { 0x0016DFFB, "F3 0F 59 D9 F3 0F 5C D3 F3 0F 10 1D" };
        /// Capacity branch just before a patch is appended.
        constexpr CodeSite Cover = { 0x00160919, "83 F8 3F 7D 28 8B 75 08 C1 E0 04" };
        /// First instruction after BLACK initializes its seven draw queues.
        /// @note USA 0x1EE5CD loads Display::Current, then calls the queue initializer at 0x1EE5E5.
        constexpr CodeSite Lists = { 0x001EE5EA, "8B 15 ? ? ? ? 8B 85 28 5B 00 00" };

        /// Preserve the relative particle fade after the cutoff is scaled.
        /// @param cpu Live particle registers at the fade calculation.
        void ScaleFade(InstructionContext& cpu)
        {
            const GPointer<const black::ParticleRange> particle(cpu.GetRegister(Register::EDI));
            const GPointer<const black::ParticleFrustum> frustum(cpu.GetRegister(Register::EDX));
            const auto cut = std::min(particle->FarCut * cpu.GetXMM(1).F32[0], frustum->FarCut);
            if (cut > 0.f)
                cpu.GetXMM(3).F32[0] *= cpu.GetXMM(2).F32[0] / cut;
        }

        /// Keep the closest patches when the original list fills.
        /// @param cpu Live patch registers before the capacity check.
        void KeepNearest(InstructionContext& cpu)
        {
            if (cpu.GetRegister(Register::EAX) < std::tuple_size_v<decltype(black::GroundCover::Patches)>)
                return;
            const GPointer<black::GroundCover> cover(cpu.GetRegister(Register::EBX));
            const auto last = std::ranges::max_element(cover->Patches, {}, &black::GroundPatch::Distance);
            const float distance = cpu.GetXMM(2).F32[0];
            if (distance < last->Distance)
            {
                const GPointer<const black::PatchFrame> frame(cpu.GetRegister(Register::EBP));
                last->ID = frame->ID;
                last->Distance = distance;
                last->Scale = cpu.GetXMM(1).F32[0];
                last->Detail = static_cast<std::uint8_t>(cpu.GetRegister(Register::ECX));
                last->Alternate = cpu.GetRegister(Register::EDX) == 2;
            }
        }
    }

    Visibility::Visibility(const foundry::ModContext& context) :
        hooks(context.Hooks)
    {
        constexpr CodeSite Other[] = { Squared, Props, Mesh, Character, Fade, Cover, Lists };
        const foundry::game::CodeSearch code(*context.Runner.Machine);
        supported = Present(code, "draw distances", Distances) && Present(code, "draw limits", Limits) && Present(code, "visibility", Other);
    }

    bool Visibility::IsSupported() const noexcept
    {
        return supported;
    }

    void Visibility::SetDistance(unsigned multiplier, bool fullDetail)
    {
        if (!supported)
            return;
        if (!detailInstalled && (fullDetail || multiplier > 1))
            InstallDetail();
        detail.store(fullDetail ? 0.f : 1.f / float(multiplier), std::memory_order_relaxed);
        if (!installed && multiplier > 1)
            Install();
        reach.store(multiplier, std::memory_order_relaxed);
    }

    void Visibility::InstallDetail()
    {
        const auto select = [this](const CodeSite& site, unsigned lane)
        {
            hooks.HookInstruction(site.Address, [this, lane](InstructionContext& cpu)
            {
                cpu.GetXMM(lane).F32[0] *= detail.load(std::memory_order_relaxed);
            });
        };
        select(Mesh, 0);
        select(Character, 1);
        detailInstalled = true;
    }

    void Visibility::Install()
    {
        const auto scale = [this](const CodeSite& site, unsigned lane, bool squared, bool limit)
        {
            hooks.HookInstruction(site.Address, [this, lane, squared, limit](InstructionContext& cpu)
            {
                const unsigned factor = reach.load(std::memory_order_relaxed);
                if (factor <= 1)
                    return;
                const auto distance = static_cast<float>(squared ? factor * factor : factor);
                auto& value = cpu.GetXMM(lane).F32[0];
                if (limit)
                    value *= distance;
                else
                    value /= distance;
            });
        };
        for (const auto& site : Distances)
            scale(site, 0, false, false);
        for (const auto& site : Limits)
            scale(site, 0, false, true);
        scale(Squared, 0, true, false);
        scale(Props, 2, true, true);
        hooks.HookInstruction(Fade.Address, [this](InstructionContext& cpu)
        {
            if (reach.load(std::memory_order_relaxed) > 1)
                ScaleFade(cpu);
        });
        hooks.HookInstruction(Cover.Address, [this](InstructionContext& cpu)
        {
            if (reach.load(std::memory_order_relaxed) > 1)
                KeepNearest(cpu);
        });
        hooks.HookInstruction(Lists.Address, [this](InstructionContext&)
        {
            if (reach.load(std::memory_order_relaxed) > 1)
                ExtendLists();
        });
        installed = true;
    }

    void Visibility::ExtendLists()
    {
        auto* display = black::Display::Get();
        if (!display)
            return;
        constexpr std::array<unsigned, 4> Capacity = { 4096, 0, 2048, 512 };
        constexpr auto Bytes = (Capacity[0] + Capacity[2] + Capacity[3]) * (sizeof(black::DrawEntry) + sizeof(black::DrawOrder));
        if (!storage)
        {
            storage = foundry::GAllocator::Allocate<std::byte>(Bytes);
            if (!storage)
            {
                foundry::Logger::Warn("Draw lists: guest allocation failed");
                return;
            }
            foundry::Logger::Info("Draw list storage: {} bytes", Bytes);
        }
        auto cursor = storage;
        for (std::size_t index = 0; index < Capacity.size(); ++index)
        {
            auto& list = display->SceneLists[index];
            const unsigned capacity = Capacity[index];
            if (capacity <= list.Capacity || list.Count)
                continue;
            list.Entries = cursor.As<black::DrawEntry>();
            cursor = cursor + capacity * sizeof(black::DrawEntry);
            if (list.Order)
                list.Order = cursor.As<black::DrawOrder>();
            cursor = cursor + capacity * sizeof(black::DrawOrder);
            list.Capacity = capacity;
        }
    }
}
