#include "HitTracker.h"

#include "Config.h"
#include "DamageState.h"
#include "ExposureBridge.h"
#include "MaskRenderer.h"

#include <cmath>

namespace ArmorTear {

namespace {

enum class ArmorMatClass {
    Cloth,
    Light,
    Heavy
};

ArmorMatClass ClassifyArmorMaterial(const RE::TESObjectARMO* armor) {
    if (!armor) {
        return ArmorMatClass::Light;
    }

    // 1. Check explicit material keywords first (vanilla & standard mod armors)
    static constexpr const char* kHeavyKeywords[] = {
        "ArmorMaterialIron", "ArmorMaterialIronBanded", "ArmorMaterialSteel",
        "ArmorMaterialSteelPlate", "ArmorMaterialDwarven", "ArmorMaterialOrcish",
        "ArmorMaterialEbony", "ArmorMaterialDaedric", "ArmorMaterialDragonplate",
        "ArmorMaterialImperialHeavy", "ArmorMaterialBlades", "ArmorMaterialFalmer",
        "DLC1ArmorMaterialDawnguard", "DLC2ArmorMaterialBonemoldHeavy",
        "DLC2ArmorMaterialNordicHeavy", "DLC2ArmorMaterialStalhrimHeavy"
    };
    for (const char* kw : kHeavyKeywords) {
        if (armor->HasKeywordString(kw)) {
            return ArmorMatClass::Heavy;
        }
    }

    static constexpr const char* kLightKeywords[] = {
        "ArmorMaterialLeather", "ArmorMaterialHide", "ArmorMaterialStudded",
        "ArmorMaterialScaled", "ArmorMaterialElven", "ArmorMaterialElvenGilded",
        "ArmorMaterialGlass", "ArmorMaterialDragonscale", "ArmorMaterialForsworn",
        "ArmorMaterialImperialStudded", "ArmorMaterialImperialLight",
        "ArmorMaterialStormcloak", "ArmorMaterialThievesGuild",
        "ArmorMaterialDarkBrotherhood", "ArmorMaterialNightingale",
        "DLC2ArmorMaterialChitinLight", "DLC2ArmorMaterialStalhrimLight"
    };
    for (const char* kw : kLightKeywords) {
        if (armor->HasKeywordString(kw)) {
            return ArmorMatClass::Light;
        }
    }

    if (armor->HasKeywordString("ArmorClothing") ||
        armor->HasKeywordString("ClothingBody") ||
        armor->HasKeywordString("ClothingRich") ||
        armor->HasKeywordString("ClothingPoor")) {
        return ArmorMatClass::Cloth;
    }

    // 2. Fallback to mandatory TESObjectARMO ArmorType (100% reliable on custom outfits)
    const auto armorType = armor->GetArmorType();
    if (armorType == RE::BIPED_MODEL::ArmorType::kClothing) {
        return ArmorMatClass::Cloth;
    }
    if (armorType == RE::BIPED_MODEL::ArmorType::kHeavyArmor) {
        return ArmorMatClass::Heavy;
    }
    return ArmorMatClass::Light;
}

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

    // Map torso surface cylinder (~14 units radius)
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

    // Diagonal slash/tear orientation in [-1.15, +1.15] rad
    const float normAng = static_cast<float>((hash >> 8) % 100u) / 100.0f;
    vol.slashAngle = (normAng * 2.0f - 1.0f) * 1.15f;

    // Select 3x3 pattern family based on custom weapon_rules*.json -> standard WEAPON_TYPE -> random fallback:
    //   0..2 = Slash A/B/C (clean needle-tip cuts: swords/daggers/katanas/rapiers)
    //   3..5 = Tear  A/B/C (jagged sawtooth tears: axes, claws, whips, halberds, power attacks)
    //   6..8 = Rip   A/B/C (irregular holes/starbursts: maces, warhammers, spears, arrows, spells, beast bites)
    const std::uint32_t subVariant = (hash >> 16) % 3u;
    const bool isPower = event->flags.any(RE::TESHitEvent::Flag::kPowerAttack);
    std::uint32_t familyBase = ((hash >> 20) % 3u) * 3u;  // Default for unknown custom attacks: Random (Slash/Tear/Rip)
    float baseJagged = (familyBase == 0u) ? 0.22f : 0.84f;

    bool isNonHumanoidBeast = false;
    if (event->cause) {
        if (auto* attacker = event->cause->As<RE::Actor>()) {
            isNonHumanoidBeast = !attacker->HasKeywordString("ActorTypeNPC");
        }
    }

    if (auto* srcForm = RE::TESForm::LookupByID(event->source)) {
        if (auto* weap = srcForm->As<RE::TESObjectWEAP>()) {
            // Tier 1 & 2: Data-driven custom weapon rules (weapon_rules.json + weapon_rules_*.json addons)
            if (auto customRule = Config::GetSingleton().MatchWeaponRule(weap)) {
                if (customRule->pattern == WeaponPatternFamily::Slash) {
                    familyBase = isPower ? 3u : 0u;
                    baseJagged = isPower ? 0.78f : 0.22f;
                } else if (customRule->pattern == WeaponPatternFamily::Tear) {
                    familyBase = 3u;
                    baseJagged = 0.82f;
                } else if (customRule->pattern == WeaponPatternFamily::Rip) {
                    familyBase = 6u;
                    baseJagged = 0.86f;
                } else {
                    familyBase = ((hash >> 20) % 3u) * 3u;
                    baseJagged = (familyBase == 0u) ? 0.22f : 0.84f;
                }
            } else {
                // Tier 3: Standard Skyrim WEAPON_TYPE mapping
                const auto wtype = weap->GetWeaponType();
                if (isNonHumanoidBeast && wtype == RE::WEAPON_TYPE::kHandToHandMelee) {
                    // Beast bites/mauls (wolves, bears, sabrecats): Rip (6..8)
                    familyBase = 6u;
                    baseJagged = 0.86f;
                } else if (wtype == RE::WEAPON_TYPE::kOneHandSword ||
                    wtype == RE::WEAPON_TYPE::kTwoHandSword ||
                    wtype == RE::WEAPON_TYPE::kOneHandDagger) {
                    familyBase = isPower ? 3u : 0u;
                    baseJagged = isPower ? 0.78f : 0.22f;
                } else if (wtype == RE::WEAPON_TYPE::kOneHandAxe ||
                           (wtype == RE::WEAPON_TYPE::kTwoHandAxe && !weap->HasKeywordString("WeapTypeWarhammer")) ||
                           wtype == RE::WEAPON_TYPE::kHandToHandMelee) {
                    familyBase = 3u;
                    baseJagged = 0.82f;
                } else {
                    // Mace, Warhammer, Bow, Crossbow, Staff
                    familyBase = 6u;
                    baseJagged = 0.86f;
                }
            }
        } else if (srcForm->As<RE::SpellItem>() || srcForm->As<RE::EnchantmentItem>()) {
            familyBase = 6u;
            baseJagged = 0.88f;
        }
    } else if (isNonHumanoidBeast) {
        familyBase = 6u;
        baseJagged = 0.86f;
    }

    vol.patternId = static_cast<float>(familyBase + subVariant);
    vol.jaggedness = baseJagged;

    const float dmgScale = std::clamp(tearDmg / 15.0f, 0.7f, 1.8f);
    vol.radius = std::clamp(cfg.baseTearRadius * dmgScale, 3.5f, cfg.maxTearRadius);

    // Anchor hit position to the nearest animated torso bone (Pelvis / Spine / Spine1 / Spine2) so holes
    // stay locked onto the outfit surface during walking, hip sway, combat stance, and crouching.
    if (auto* root3D = target->Get3D(false)) {
        std::uint32_t desiredBone = 1u;  // Pelvis (< 75)
        const char* boneName = "NPC Pelvis [Pelv]";
        if (vol.localZ >= 93.0f) {
            desiredBone = 2u;
            boneName = "NPC Spine2 [Spn2]";
        } else if (vol.localZ >= 84.0f) {
            desiredBone = 4u;
            boneName = "NPC Spine1 [Spn1]";
        } else if (vol.localZ >= 75.0f) {
            desiredBone = 3u;
            boneName = "NPC Spine [Spn0]";
        }
        if (auto* bone = root3D->GetObjectByName(boneName)) {
            const auto actorPos = target->GetPosition();
            const float yaw = target->GetAngleZ();
            const float s = std::sin(yaw);
            const float c = std::cos(yaw);
            // Inverse of shader's localPos = (rel.x*c - rel.y*s, rel.x*s + rel.y*c, rel.z)
            const float hitWx = actorPos.x + (vol.localX * c + vol.localY * s);
            const float hitWy = actorPos.y + (-vol.localX * s + vol.localY * c);
            const float hitWz = actorPos.z + vol.localZ;

            const float dx = hitWx - bone->world.translate.x;
            const float dy = hitWy - bone->world.translate.y;
            const float dz = hitWz - bone->world.translate.z;
            const auto& m = bone->world.rotate.entry;
            const float invScale = 1.0f / std::max(bone->world.scale, 1e-4f);

            vol.boneType = desiredBone;
            vol.boneLocalX = (m[0][0] * dx + m[1][0] * dy + m[2][0] * dz) * invScale;
            vol.boneLocalY = (m[0][1] * dx + m[1][1] * dy + m[2][1] * dz) * invScale;
            vol.boneLocalZ = (m[0][2] * dx + m[1][2] * dy + m[2][2] * dz) * invScale;
        }
    }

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
            const auto customRule = Config::GetSingleton().MatchWeaponRule(weap);
            if (customRule && customRule->damageMultiplier > 0.0f) {
                mult = customRule->damageMultiplier;
            } else {
                const auto type = weap->GetWeaponType();
                const bool isWarhammer = (type == RE::WEAPON_TYPE::kTwoHandAxe) && weap->HasKeywordString("WeapTypeWarhammer");
                if (isWarhammer || type == RE::WEAPON_TYPE::kOneHandMace) {
                    mult = cfg.bluntMultiplier;
                } else if (type == RE::WEAPON_TYPE::kOneHandSword ||
                    type == RE::WEAPON_TYPE::kOneHandDagger ||
                    type == RE::WEAPON_TYPE::kOneHandAxe ||
                    type == RE::WEAPON_TYPE::kTwoHandSword ||
                    type == RE::WEAPON_TYPE::kTwoHandAxe) {
                    mult = cfg.slashMultiplier;
                }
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
    if (!targetActor->IsPlayerRef()) {
        if (cfg.playerOnly) {
            return RE::BSEventNotifyControl::kContinue;
        }
        if (!targetActor->HasKeywordString("ActorTypeNPC") || targetActor->IsChild()) {
            return RE::BSEventNotifyControl::kContinue;
        }
        if (cfg.npcFemaleOnly && (!targetActor->GetActorBase() || !targetActor->GetActorBase()->IsFemale())) {
            return RE::BSEventNotifyControl::kContinue;
        }
        if (cfg.npcFollowersOnly && !targetActor->IsPlayerTeammate()) {
            return RE::BSEventNotifyControl::kContinue;
        }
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

    // Phase 4: Material / ArmorType filter & multiplier
    const auto matClass = ClassifyArmorMaterial(bodyArmor);
    float matMult = 1.0f;
    if (matClass == ArmorMatClass::Cloth) {
        if (!cfg.allowCloth) {
            return RE::BSEventNotifyControl::kContinue;
        }
        matMult = cfg.clothMultiplier;
    } else if (matClass == ArmorMatClass::Light) {
        if (!cfg.allowLightArmor) {
            return RE::BSEventNotifyControl::kContinue;
        }
        matMult = cfg.lightArmorMultiplier;
    } else {
        if (!cfg.allowHeavyArmor) {
            return RE::BSEventNotifyControl::kContinue;
        }
        matMult = cfg.heavyArmorMultiplier;
    }

    const float npcMult = targetActor->IsPlayerRef() ? 1.0f : cfg.npcDamageMultiplier;
    const float tearDmg = std::max(0.5f, ComputeTearDamage(event) * matMult * npcMult);
    const TearVolume hitVol = ComputeHitVolume(event, targetActor, tearDmg);
    const auto next = DamageStateManager::GetSingleton().ApplyDamage(
        targetActor->GetFormID(), bodyArmor->GetFormID(), tearDmg, hitVol);

    float maxMergedRadius = 0.0f;
    for (const auto& v : next.volumes) {
        if (v.radius > maxMergedRadius) {
            maxMergedRadius = v.radius;
        }
    }
    logs::info("Hit Actor {:08X} Armor {:08X} (mat={}) -> stage {} (durability {:.1f}/{:.1f}, volumes {}, pat={}, localZ {:.1f}, hitR {:.1f}, maxR {:.1f})",
               targetActor->GetFormID(), bodyArmor->GetFormID(),
               matClass == ArmorMatClass::Cloth ? "cloth" : (matClass == ArmorMatClass::Light ? "light" : "heavy"),
               next.stage, next.durability, next.maxDurability, next.volumes.size(),
               static_cast<int>(hitVol.patternId), hitVol.localZ, hitVol.radius, maxMergedRadius);
    MaskRenderer::GetSingleton().ApplyTearVisual(targetActor, bodyArmor, next);
    if (targetActor->IsPlayerRef()) {
        ExposureBridge::GetSingleton().SyncPlayerExposure(targetActor, next, true);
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

    // Only act on Body-slot armor equip/unequip so unequipping gloves/boots/helmet never wipes body tears
    if (!armor->HasPartOf(RE::BGSBipedObjectForm::BipedObjectSlot::kBody)) {
        return RE::BSEventNotifyControl::kContinue;
    }

    if (event->equipped) {
        if (const auto st = DamageStateManager::GetSingleton().GetState(actor->GetFormID(), armor->GetFormID())) {
            if (st->stage > 0 || !st->volumes.empty()) {
                MaskRenderer::GetSingleton().ApplyTearVisual(actor, armor, *st);
                if (actor->IsPlayerRef()) {
                    ExposureBridge::GetSingleton().SyncPlayerExposure(actor, *st, false);
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        }
        if (actor->IsPlayerRef()) {
            ExposureBridge::GetSingleton().Reset(actor);
        }
    } else {
        if (Config::GetSingleton().GetSettings().repairOnUnequip) {
            DamageStateManager::GetSingleton().Repair(actor->GetFormID(), armor->GetFormID());
        }
        MaskRenderer::GetSingleton().ResetTearVisual(actor, armor);
        if (actor->IsPlayerRef()) {
            ExposureBridge::GetSingleton().Reset(actor);
        }
    }

    return RE::BSEventNotifyControl::kContinue;
}

}  // namespace ArmorTear
