#include "DamageState.h"

#include "Config.h"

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

TearState DamageStateManager::ApplyDamage(RE::FormID actorID, RE::FormID armorID, float damageAmount) {
    std::scoped_lock lock(_mutex);
    const auto& cfg = Config::GetSingleton().GetSettings();
    const ArmorKey key{ actorID, armorID };

    auto& st = _states[key];
    if (st.hitCount == 0 && st.maxDurability == 100.0f && st.durability == 100.0f) {
        st.maxDurability = cfg.baseDurability;
        st.durability = cfg.baseDurability;
    }

    st.durability = std::max(0.0f, st.durability - std::max(0.0f, damageAmount));
    st.hitCount += 1;
    st.stage = ComputeStage(st.durability, st.maxDurability);
    return st;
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

    const auto count = static_cast<std::uint32_t>(mgr._states.size());
    intfc->WriteRecordData(count);
    for (const auto& [key, state] : mgr._states) {
        intfc->WriteRecordData(key.actorFormID);
        intfc->WriteRecordData(key.armorFormID);
        intfc->WriteRecordData(state.durability);
        intfc->WriteRecordData(state.maxDurability);
        intfc->WriteRecordData(state.stage);
        intfc->WriteRecordData(state.hitCount);
    }
    logs::info("Saved {} armor tear states to cosave.", count);
}

void DamageStateManager::OnLoad(SKSE::SerializationInterface* intfc) {
    auto& mgr = GetSingleton();
    mgr.Clear();

    std::uint32_t type = 0;
    std::uint32_t version = 0;
    std::uint32_t length = 0;

    while (intfc->GetNextRecordInfo(type, version, length)) {
        if (type != kRecordTypeStates || version != kRecordVersion) {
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

            RE::FormID newActor = 0;
            RE::FormID newArmor = 0;
            if (intfc->ResolveFormID(oldActor, newActor) && intfc->ResolveFormID(oldArmor, newArmor)) {
                mgr._states[ArmorKey{ newActor, newArmor }] = st;
            }
        }
        logs::info("Loaded {} armor tear states from cosave.", mgr._states.size());
    }
}

void DamageStateManager::OnRevert(SKSE::SerializationInterface*) {
    GetSingleton().Clear();
}

}  // namespace ArmorTear
