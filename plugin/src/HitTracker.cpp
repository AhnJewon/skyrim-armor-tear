#include "HitTracker.h"

#include "Config.h"
#include "DamageState.h"
#include "MaskRenderer.h"

#include <cmath>

namespace ArmorTear {

namespace {

TearVolume ComputeHitVolume(const RE::TESHitEvent* event, RE::Actor* target, float tearDmg) {
    const auto& cfg = Config::GetSingleton().GetSettings();
    TearVolume vol{};

    // Estimate local hit direction from aggressor to target in target's actor-local frame
    float localAngle = 0.0f;
    if (event->cause) {
        const auto tPos = target->GetPosition();
        const auto cPos = event->cause->GetPosition();
        const float dx = cPos.x - tPos.x;
        const float dy = cPos.y - tPos.y;
        const float worldAngle = std::atan2(dx, dy);
        localAngle = worldAngle - target->GetAngleZ();
    }

    // Map torso surface cylinder (~14 units radius, Z=65..105 for waist-to-chest)
    const float torsoRadius = 14.0f;
    vol.localX = std::sin(localAngle) * torsoRadius;
    vol.localY = std::cos(localAngle) * torsoRadius;

    // Varied height across configurable lower-to-upper body Z range (seeded per hit so repeated hits spread naturally)
    static std::atomic<std::uint32_t> hitSeq{ 0 };
    const std::uint32_t seq = hitSeq.fetch_add(1, std::memory_order_relaxed);
    const std::uint32_t hash = ((event->source + seq * 131u + 1u) * 2654435761u) ^ target->GetFormID() ^ static_cast<std::uint32_t>(tearDmg * 17.0f);
    const float normZ = static_cast<float>(hash % 100u) / 100.0f;
    const float minZ = (std::min)(cfg.minTearHeightZ, cfg.maxTearHeightZ);
    const float maxZ = (std::max)(cfg.minTearHeightZ, cfg.maxTearHeightZ);
    vol.localZ = minZ + normZ * (maxZ - minZ);
    vol.seed = static_cast<float>(hash % 1000u) * 0.13f;

    const float dmgScale = std::clamp(tearDmg / 15.0f, 0.7f, 1.8f);
    vol.radius = std::clamp(cfg.baseTearRadius * dmgScale, 3.5f, cfg.maxTearRadius);
    vol.jaggedness = event->flags.any(RE::TESHitEvent::Flag::kPowerAttack) ? 0.85f : 0.60f;
    return vol;
}

}  // namespace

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
    const TearVolume hitVol = ComputeHitVolume(event, targetActor, tearDmg);
    const auto next = DamageStateManager::GetSingleton().ApplyDamage(
        targetActor->GetFormID(), bodyArmor->GetFormID(), tearDmg, hitVol);

    float maxMergedRadius = 0.0f;
    for (const auto& v : next.volumes) {
        if (v.radius > maxMergedRadius) {
            maxMergedRadius = v.radius;
        }
    }
    logs::info("Hit Actor {:08X} Armor {:08X} -> stage {} (durability {:.1f}/{:.1f}, volumes {}, localZ {:.1f}, hitR {:.1f}, maxR {:.1f})",
               targetActor->GetFormID(), bodyArmor->GetFormID(), next.stage,
               next.durability, next.maxDurability, next.volumes.size(), hitVol.localZ, hitVol.radius, maxMergedRadius);
    MaskRenderer::GetSingleton().ApplyTearVisual(targetActor, bodyArmor, next);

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
        if (const auto st = DamageStateManager::GetSingleton().GetState(actor->GetFormID(), armor->GetFormID())) {
            if (st->stage > 0 || !st->volumes.empty()) {
                MaskRenderer::GetSingleton().ApplyTearVisual(actor, armor, *st);
            }
        }
    } else {
        if (Config::GetSingleton().GetSettings().repairOnUnequip) {
            DamageStateManager::GetSingleton().Repair(actor->GetFormID(), armor->GetFormID());
        }
        MaskRenderer::GetSingleton().ResetTearVisual(actor, armor);
    }

    return RE::BSEventNotifyControl::kContinue;
}

}  // namespace ArmorTear
