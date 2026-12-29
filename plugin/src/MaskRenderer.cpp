#include "MaskRenderer.h"

#include "Config.h"
#include "VolumeMaskShader.h"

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
        // Avoid touching skin/body shapes (kFace flag or SkinTint/FaceGen material feature)
        bool isSkin = false;
        if (auto* effect = geom->GetGeometryRuntimeData().properties[RE::BSGeometry::States::kEffect].get()) {
            if (auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(effect)) {
                if (shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFace)) {
                    isSkin = true;
                } else if (auto* mat = shader->material) {
                    const auto feat = mat->GetFeature();
                    if (feat == RE::BSShaderMaterial::Feature::kSkinTint ||
                        feat == RE::BSShaderMaterial::Feature::kFaceGen ||
                        feat == RE::BSShaderMaterial::Feature::kFaceGenRGBTint) {
                        isSkin = true;
                    }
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

    SKSE::GetTaskInterface()->AddTask([actorID = actor->GetFormID(), threshold, state]() {
        auto* act = RE::TESForm::LookupByID<RE::Actor>(actorID);
        if (!act) {
            return;
        }
        // Phase 3: Upload 3D local tear volumes to D3D11 constant buffer (b11) for CS shader
        if (act->IsPlayerRef()) {
            VolumeMaskShader::GetSingleton().UploadAndBind(state);
        }
        // Phase 1 fallback: Modulate NiAlphaProperty cutout threshold on armor geometry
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
        if (act->IsPlayerRef()) {
            VolumeMaskShader::GetSingleton().ClearBinding();
        }
        if (auto* root = act->Get3D(false)) {
            TraverseAndApplyAlpha(root, 128, true);
        }
    });
}

}  // namespace ArmorTear
