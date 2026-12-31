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
        // Upload 3D local tear volumes (CB13) into the multi-actor pool for Player + NPCs.
        VolumeMaskShader::GetSingleton().SetActorState(act->GetFormID(), state);
    });
}

void MaskRenderer::ResetTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor) {
    if (!actor || !armor) {
        return;
    }

    SKSE::GetTaskInterface()->AddTask([actorID = actor->GetFormID()]() {
        VolumeMaskShader::GetSingleton().ClearActorBinding(actorID);
    });
}

}  // namespace ArmorTear
