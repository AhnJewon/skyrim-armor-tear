#pragma once

namespace ArmorTear {

static constexpr std::size_t kMaxTearVolumes = 8;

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

struct TearVolume {
    float localX = 0.0f;
    float localY = 0.0f;
    float localZ = 80.0f;  // Approximate chest height in Skyrim units
    float radius = 6.5f;
    float jaggedness = 0.65f;
    float seed = 1.0f;
    float patternId = 3.0f;   // 0..2 Slash A/B/C, 3..5 Tear A/B/C, 6..8 Rip A/B/C
    float slashAngle = 0.0f;  // Orientation in radians on torso tangent plane
    // Legacy bone-anchor fields kept for v5 cosave binary compatibility.
    // Phase 5 uses pre-skinned ModelPosition (bind-pose localX/Y/Z) directly in HLSL.
    // boneType: 0 = bind-pose ModelPosition / legacy, 1 = Pelvis, 2 = Spine2, 3 = Spine, 4 = Spine1
    std::uint32_t boneType = 0;
    float boneLocalX = 0.0f;
    float boneLocalY = 0.0f;
    float boneLocalZ = 0.0f;
};

struct TearState {
    float durability = 100.0f;
    float maxDurability = 100.0f;
    std::uint8_t stage = 0;  // 0 (intact) .. 4 (heavily torn)
    std::uint32_t hitCount = 0;
    bool locked = false;     // When true, prevents any further tearing or volume growth
    std::vector<TearVolume> volumes;
};

class DamageStateManager {
public:
    static constexpr std::uint32_t kSerializationUniqueID = 'ATRS';
    static constexpr std::uint32_t kRecordTypeStates = 'STAT';
    static constexpr std::uint32_t kRecordVersionV1 = 1;
    static constexpr std::uint32_t kRecordVersionV2 = 2;
    static constexpr std::uint32_t kRecordVersionV3 = 3;
    static constexpr std::uint32_t kRecordVersionV4 = 4;
    static constexpr std::uint32_t kRecordVersion = 5;

    static DamageStateManager& GetSingleton();

    TearState ApplyDamage(RE::FormID actorID, RE::FormID armorID, float damageAmount, const TearVolume& hitVolume);
    bool ToggleLock(RE::FormID actorID, RE::FormID armorID);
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
