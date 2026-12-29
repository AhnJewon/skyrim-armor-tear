#pragma once

namespace ArmorTear {

struct ArmorKey {
    RE::FormID actorFormID;
    RE::FormID armorFormID;

    bool operator==(const ArmorKey& other) const noexcept = default;
};

struct ArmorKeyHash {
    std::size_t operator()(const ArmorKey& k) const noexcept {
        return (static_cast<std::size_t>(k.actorFormID) << 32) ^ static_cast<std::size_t>(k.armorFormID);
    }
};

struct TearState {
    float durability = 100.0f;
    float maxDurability = 100.0f;
    std::uint8_t stage = 0;  // 0 (intact) .. 4 (heavily torn)
    std::uint32_t hitCount = 0;
};

class DamageStateManager {
public:
    static constexpr std::uint32_t kSerializationUniqueID = 'ATRS';
    static constexpr std::uint32_t kRecordTypeStates = 'STAT';
    static constexpr std::uint32_t kRecordVersion = 1;

    static DamageStateManager& GetSingleton();

    TearState ApplyDamage(RE::FormID actorID, RE::FormID armorID, float damageAmount);
    void Repair(RE::FormID actorID, RE::FormID armorID);
    void RepairAllForActor(RE::FormID actorID);
    std::optional<TearState> GetState(RE::FormID actorID, RE::FormID armorID) const;
    void Clear();

    static void OnSave(SKSE::SerializationInterface* intfc);
    static void OnLoad(SKSE::SerializationInterface* intfc);
    static void OnRevert(SKSE::SerializationInterface* intfc);

private:
    DamageStateManager() = default;
    static std::uint8_t ComputeStage(float durability, float maxDurability);

    mutable std::mutex _mutex;
    std::unordered_map<ArmorKey, TearState, ArmorKeyHash> _states;
};

}  // namespace ArmorTear
