#include "MaskRenderer.h"

#include "Config.h"
#include "VolumeMaskShader.h"

namespace ArmorTear {

MaskRenderer& MaskRenderer::GetSingleton() {
    static MaskRenderer instance;
    return instance;
}

void MaskRenderer::ApplyTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor, const TearState& state) {
    if (!actor || !armor) {
        return;
    }

    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enabled) {
        return;
    }

    SKSE::GetTaskInterface()->AddTask([actorID = actor->GetFormID(), state]() {
        auto* act = RE::TESForm::LookupByID<RE::Actor>(actorID);
        if (!act) {
            return;
        }
        // Upload 3D local tear volumes (CB13) for Community Shaders Lighting.hlsl & Utility.hlsl.
        // Legacy NiAlphaProperty threshold modulation was removed because it eroded un-torn alpha-tested fishnets.
        if (act->IsPlayerRef()) {
            VolumeMaskShader::GetSingleton().SetActiveState(state);
        }
    });
}

void MaskRenderer::ResetTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor) {
    if (!actor || !armor) {
        return;
    }

    SKSE::GetTaskInterface()->AddTask([actorID = actor->GetFormID()]() {
        auto* act = RE::TESForm::LookupByID<RE::Actor>(actorID);
        if (!act) {
            return;
        }
        if (act->IsPlayerRef()) {
            VolumeMaskShader::GetSingleton().ClearBinding();
        }
    });
}

}  // namespace ArmorTear
