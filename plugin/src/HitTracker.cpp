#include "HitTracker.h"

#include "Config.h"
#include "DamageState.h"
#include "MaskRenderer.h"

namespace ArmorTear {

HitTracker& HitTracker::GetSingleton() {
    static HitTracker instance;
    return instance;
}

void HitTracker::Register() {
    auto* holder = RE::ScriptEventSourceHolder::GetSingleton();
    if (!holder) {
        logs::error("ScriptEventSourceHolder unavailable; cannot register event sinks.");
        return;
    }
    holder->AddEventSink<RE::TESHitEvent>(this);
    holder->AddEventSink<RE::TESEquipEvent>(this);
    logs::info("Registered TESHitEvent and TESEquipEvent sinks.");
}

float HitTracker::ComputeTearDamage(const RE::TESHitEvent* event) {
    const auto& cfg = Config::GetSingleton().GetSettings();
    float base = 8.0f;
    float mult = 1.0f;

    if (auto* srcForm = RE::TESForm::LookupByID(event->source)) {
        if (auto* weap = srcForm->As<RE::TESObjectWEAP>()) {
            const auto type = weap->GetWeaponType();
            if (type == RE::WEAPON_TYPE::kOneHandSword ||
                type == RE::WEAPON_TYPE::kOneHandDagger ||
                type == RE::WEAPON_TYPE::kOneHandAxe ||
                type == RE::WEAPON_TYPE::kTwoHandSword ||
                type == RE::WEAPON_TYPE::kTwoHandAxe) {
                mult = cfg.slashMultiplier;
            } else if (type == RE::WEAPON_TYPE::kOneHandMace) {
                mult = cfg.bluntMultiplier;
            }
            base = std::max(cfg.minHitDamage, static_cast<float>(weap->GetAttackDamage()) * 0.45f);
        } else if (srcForm->As<RE::SpellItem>() || srcForm->As<RE::EnchantmentItem>()) {
            mult = cfg.magicMultiplier;
            base = 10.0f;
        }
    }

    if (event->flags.any(RE::TESHitEvent::Flag::kPowerAttack)) {
        mult *= cfg.powerAttackMultiplier;
    }
    if (event->flags.any(RE::TESHitEvent::Flag::kHitBlocked)) {
        mult *= 0.35f;
    }

    return std::max(cfg.minHitDamage, base * mult);
}

RE::BSEventNotifyControl HitTracker::ProcessEvent(
    const RE::TESHitEvent* event,
    RE::BSTEventSource<RE::TESHitEvent>*) {
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enabled || !event || !event->target) {
        return RE::BSEventNotifyControl::kContinue;
    }

    auto* targetActor = event->target->As<RE::Actor>();
    if (!targetActor) {
        return RE::BSEventNotifyControl::kContinue;
    }
    if (cfg.playerOnly && !targetActor->IsPlayerRef()) {
        return RE::BSEventNotifyControl::kContinue;
    }

    // Slot 32 (kBody) equipped armor
    auto* bodyArmor = targetActor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
    if (!bodyArmor) {
        return RE::BSEventNotifyControl::kContinue;
    }

    if (cfg.manifestOnly) {
        if (auto* file = bodyArmor->GetFile(0)) {
            if (!Config::GetSingleton().IsPluginInManifest(file->GetFilename())) {
                return RE::BSEventNotifyControl::kContinue;
            }
        }
    }

    const float tearDmg = ComputeTearDamage(event);
    const auto prev = DamageStateManager::GetSingleton().GetState(targetActor->GetFormID(), bodyArmor->GetFormID());
    const auto next = DamageStateManager::GetSingleton().ApplyDamage(targetActor->GetFormID(), bodyArmor->GetFormID(), tearDmg);

    if (!prev.has_value() || prev->stage != next.stage) {
        logs::debug("Actor {:08X} Armor {:08X} reached tear stage {} (durability {:.1f}/{:.1f})",
                    targetActor->GetFormID(), bodyArmor->GetFormID(), next.stage, next.durability, next.maxDurability);
        MaskRenderer::GetSingleton().ApplyTearVisual(targetActor, bodyArmor, next);
    }

    return RE::BSEventNotifyControl::kContinue;
}

RE::BSEventNotifyControl HitTracker::ProcessEvent(
    const RE::TESEquipEvent* event,
    RE::BSTEventSource<RE::TESEquipEvent>*) {
    if (!event || !event->actor) {
        return RE::BSEventNotifyControl::kContinue;
    }

    auto* actor = event->actor->As<RE::Actor>();
    auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(event->baseObject);
    if (!actor || !armor) {
        return RE::BSEventNotifyControl::kContinue;
    }

    if (event->equipped) {
        // Re-apply persisted tear stage when re-equipping damaged armor
        if (const auto st = DamageStateManager::GetSingleton().GetState(actor->GetFormID(), armor->GetFormID())) {
            if (st->stage > 0) {
                MaskRenderer::GetSingleton().ApplyTearVisual(actor, armor, *st);
            }
        }
    } else {
        MaskRenderer::GetSingleton().ResetTearVisual(actor, armor);
    }

    return RE::BSEventNotifyControl::kContinue;
}

}  // namespace ArmorTear
