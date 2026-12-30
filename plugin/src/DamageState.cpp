#include "DamageState.h"

#include "Config.h"
#include "VolumeMaskShader.h"

#include <cmath>

namespace ArmorTear {

DamageStateManager& DamageStateManager::GetSingleton() {
    static DamageStateManager instance;
    return instance;
}

std::uint8_t DamageStateManager::ComputeStage(float durability, float maxDurability) {
    if (maxDurability <= 0.0f) {
        return 0;
    }
    const float ratio = std::clamp(durability / maxDurability, 0.0f, 1.0f);
    if (ratio > 0.80f) return 0;
    if (ratio > 0.60f) return 1;
    if (ratio > 0.40f) return 2;
    if (ratio > 0.20f) return 3;
    return 4;
}

TearState DamageStateManager::ApplyDamage(
    RE::FormID actorID,
    RE::FormID armorID,
    float damageAmount,
    const TearVolume& hitVolume) {
    std::scoped_lock lock(_mutex);
    const auto& cfg = Config::GetSingleton().GetSettings();
    const ArmorKey key{ actorID, armorID };

    auto& st = _states[key];
    if (st.hitCount == 0 && st.maxDurability == 100.0f && st.durability == 100.0f) {
        st.maxDurability = cfg.baseDurability;
        st.durability = cfg.baseDurability;
    }

    // Preserve exact current tear state if locked per-armor or globally
    if (st.locked || cfg.globalLock) {
        return st;
    }

    st.durability = std::max(0.0f, st.durability - std::max(0.0f, damageAmount));
    st.hitCount += 1;
    st.stage = ComputeStage(st.durability, st.maxDurability);

    // Merge into nearby tear volume if within merge distance, otherwise append up to kMaxTearVolumes
    bool merged = false;
    for (auto& existing : st.volumes) {
        const float dx = existing.localX - hitVolume.localX;
        const float dy = existing.localY - hitVolume.localY;
        const float dz = existing.localZ - hitVolume.localZ;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < existing.radius * 0.85f) {
            existing.radius = std::min(cfg.maxTearRadius, existing.radius + hitVolume.radius * 0.35f);
            existing.jaggedness = std::clamp(std::max(existing.jaggedness, hitVolume.jaggedness), 0.0f, 1.0f);
            merged = true;
            break;
        }
    }

    if (!merged) {
        if (st.volumes.size() < kMaxTearVolumes) {
            st.volumes.push_back(hitVolume);
        } else {
            // Expand the oldest volume when cap is reached
            auto& oldest = st.volumes[st.hitCount % kMaxTearVolumes];
            oldest.radius = std::min(cfg.maxTearRadius, oldest.radius + 1.5f);
        }
    }

    return st;
}

bool DamageStateManager::ToggleLock(RE::FormID actorID, RE::FormID armorID) {
    std::scoped_lock lock(_mutex);
    const auto& cfg = Config::GetSingleton().GetSettings();
    const ArmorKey key{ actorID, armorID };
    auto& st = _states[key];
    if (st.hitCount == 0 && st.maxDurability == 100.0f && st.durability == 100.0f) {
        st.maxDurability = cfg.baseDurability;
        st.durability = cfg.baseDurability;
    }
    st.locked = !st.locked;
    return st.locked;
}

void DamageStateManager::Repair(RE::FormID actorID, RE::FormID armorID) {
    std::scoped_lock lock(_mutex);
    _states.erase(ArmorKey{ actorID, armorID });
}

void DamageStateManager::RepairAllForActor(RE::FormID actorID) {
    std::scoped_lock lock(_mutex);
    for (auto it = _states.begin(); it != _states.end();) {
        if (it->first.actorFormID == actorID) {
            it = _states.erase(it);
        } else {
            ++it;
        }
    }
}

std::optional<TearState> DamageStateManager::GetState(RE::FormID actorID, RE::FormID armorID) const {
    std::scoped_lock lock(_mutex);
    if (auto it = _states.find(ArmorKey{ actorID, armorID }); it != _states.end()) {
        return it->second;
    }
    return std::nullopt;
}

void DamageStateManager::Clear() {
    std::scoped_lock lock(_mutex);
    _states.clear();
}

void DamageStateManager::OnSave(SKSE::SerializationInterface* intfc) {
    auto& mgr = GetSingleton();
    std::scoped_lock lock(mgr._mutex);

    if (!intfc->OpenRecord(kRecordTypeStates, kRecordVersion)) {
        logs::error("Failed to open cosave record for ArmorTear states.");
        return;
    }

    // Skip temporary dynamically-spawned NPCs (0xFFxxxxxx) to prevent cosave bloat
    std::uint32_t savedCount = 0;
    for (const auto& [key, state] : mgr._states) {
        if ((key.actorFormID >> 24) != 0xFFu) {
            ++savedCount;
        }
    }
    intfc->WriteRecordData(savedCount);
    for (const auto& [key, state] : mgr._states) {
        if ((key.actorFormID >> 24) == 0xFFu) {
            continue;
        }
        intfc->WriteRecordData(key.actorFormID);
        intfc->WriteRecordData(key.armorFormID);
        intfc->WriteRecordData(state.durability);
        intfc->WriteRecordData(state.maxDurability);
        intfc->WriteRecordData(state.stage);
        intfc->WriteRecordData(state.hitCount);
        const std::uint8_t lockedByte = state.locked ? 1 : 0;
        intfc->WriteRecordData(lockedByte);

        const auto volCount = static_cast<std::uint32_t>((std::min)(state.volumes.size(), kMaxTearVolumes));
        intfc->WriteRecordData(volCount);
        for (std::uint32_t v = 0; v < volCount; ++v) {
            intfc->WriteRecordData(state.volumes[v]);
        }
    }
    logs::info("Saved {} armor tear states (v5 with lock + bone-anchored 3D pattern volumes) to cosave.", savedCount);
}

void DamageStateManager::OnLoad(SKSE::SerializationInterface* intfc) {
    auto& mgr = GetSingleton();
    mgr.Clear();

    std::uint32_t type = 0;
    std::uint32_t version = 0;
    std::uint32_t length = 0;

    while (intfc->GetNextRecordInfo(type, version, length)) {
        if (type != kRecordTypeStates ||
            (version != kRecordVersionV1 && version != kRecordVersionV2 &&
             version != kRecordVersionV3 && version != kRecordVersionV4 &&
             version != kRecordVersion)) {
            continue;
        }

        std::uint32_t count = 0;
        if (!intfc->ReadRecordData(count)) {
            break;
        }

        std::scoped_lock lock(mgr._mutex);
        for (std::uint32_t i = 0; i < count; ++i) {
            RE::FormID oldActor = 0;
            RE::FormID oldArmor = 0;
            TearState st{};
            if (!intfc->ReadRecordData(oldActor) ||
                !intfc->ReadRecordData(oldArmor) ||
                !intfc->ReadRecordData(st.durability) ||
                !intfc->ReadRecordData(st.maxDurability) ||
                !intfc->ReadRecordData(st.stage) ||
                !intfc->ReadRecordData(st.hitCount)) {
                break;
            }

            if (version >= kRecordVersionV3) {
                std::uint8_t lockedByte = 0;
                if (!intfc->ReadRecordData(lockedByte)) {
                    break;
                }
                st.locked = (lockedByte != 0);
            }

            if (version >= kRecordVersionV2) {
                std::uint32_t volCount = 0;
                if (!intfc->ReadRecordData(volCount)) {
                    break;
                }
                if (volCount > static_cast<std::uint32_t>(kMaxTearVolumes)) {
                    volCount = static_cast<std::uint32_t>(kMaxTearVolumes);
                }
                st.volumes.resize(volCount);
                for (std::uint32_t v = 0; v < volCount; ++v) {
                    if (version >= kRecordVersion) {
                        if (!intfc->ReadRecordData(st.volumes[v])) {
                            break;
                        }
                    } else if (version >= kRecordVersionV4) {
                        struct LegacyV4TearVolume {
                            float localX, localY, localZ, radius, jaggedness, seed, patternId, slashAngle;
                        } legacy{};
                        if (!intfc->ReadRecordData(legacy)) {
                            break;
                        }
                        st.volumes[v].localX = legacy.localX;
                        st.volumes[v].localY = legacy.localY;
                        st.volumes[v].localZ = legacy.localZ;
                        st.volumes[v].radius = legacy.radius;
                        st.volumes[v].jaggedness = legacy.jaggedness;
                        st.volumes[v].seed = legacy.seed;
                        st.volumes[v].patternId = legacy.patternId;
                        st.volumes[v].slashAngle = legacy.slashAngle;
                        st.volumes[v].boneType = 0;
                    } else {
                        // Legacy v2/v3 TearVolume had 6 floats (without patternId/slashAngle)
                        struct LegacyTearVolume {
                            float localX, localY, localZ, radius, jaggedness, seed;
                        } legacy{};
                        if (!intfc->ReadRecordData(legacy)) {
                            break;
                        }
                        st.volumes[v].localX = legacy.localX;
                        st.volumes[v].localY = legacy.localY;
                        st.volumes[v].localZ = legacy.localZ;
                        st.volumes[v].radius = legacy.radius;
                        st.volumes[v].jaggedness = legacy.jaggedness;
                        st.volumes[v].seed = legacy.seed;
                        st.volumes[v].patternId = 3.0f;
                        st.volumes[v].slashAngle = 0.0f;
                        st.volumes[v].boneType = 0;
                    }
                }
            }

            RE::FormID newActor = 0;
            RE::FormID newArmor = 0;
            if (intfc->ResolveFormID(oldActor, newActor) && intfc->ResolveFormID(oldArmor, newArmor)) {
                mgr._states[ArmorKey{ newActor, newArmor }] = std::move(st);
            }
        }
        logs::info("Loaded {} armor tear states (v{}) from cosave.", mgr._states.size(), version);
    }
}

void DamageStateManager::OnRevert(SKSE::SerializationInterface*) {
    GetSingleton().Clear();
    VolumeMaskShader::GetSingleton().ClearBinding();
}

}  // namespace ArmorTear
