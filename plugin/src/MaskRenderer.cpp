#include "MaskRenderer.h"

#include "Config.h"

namespace ArmorTear {

MaskRenderer& MaskRenderer::GetSingleton() {
    static MaskRenderer instance;
    return instance;
}

void MaskRenderer::TraverseAndApplyAlpha(RE::NiAVObject* node, std::uint8_t threshold, bool reset) {
    if (!node) {
        return;
    }

    if (auto* geom = node->AsGeometry()) {
        // Avoid touching skin/body shapes (which use BSLightingShaderProperty with kFace / kSkinTint)
        bool isSkin = false;
        if (auto* effect = geom->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get()) {
            if (auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(effect)) {
                if (shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFace,
                                      RE::BSShaderProperty::EShaderPropertyFlag::kSkinTint)) {
                    isSkin = true;
                }
            }
        }

        if (!isSkin) {
            auto& prop = geom->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kProperty];
            if (auto* alphaProp = netimmerse_cast<RE::NiAlphaProperty*>(prop.get())) {
                // Only modulate cutout / alpha-tested meshes; preserve existing sheer/blending meshes
                if (!alphaProp->GetAlphaBlending()) {
                    alphaProp->alphaThreshold = reset ? 128 : threshold;
                }
            }
        }
    }

    if (auto* niNode = node->AsNode()) {
        for (auto& child : niNode->GetChildren()) {
            TraverseAndApplyAlpha(child.get(), threshold, reset);
        }
    }
}

void MaskRenderer::ApplyTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor, const TearState& state) {
    if (!actor || !armor) {
        return;
    }

    const auto& cfg = Config::GetSingleton().GetSettings();
    const auto idx = std::min<std::size_t>(state.stage, 4);
    const auto threshold = cfg.stageThresholds[idx];

    SKSE::GetTaskInterface()->AddTask([actorID = actor->GetFormID(), threshold]() {
        auto* act = RE::TESForm::LookupByID<RE::Actor>(actorID);
        if (!act) {
            return;
        }
        if (auto* root = act->Get3D(false)) {
            TraverseAndApplyAlpha(root, threshold, false);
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
        if (auto* root = act->Get3D(false)) {
            TraverseAndApplyAlpha(root, 128, true);
        }
    });
}

}  // namespace ArmorTear
