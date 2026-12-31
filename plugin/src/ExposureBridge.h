#pragma once

#include "DamageState.h"

#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

namespace ArmorTear {

struct ExposureStatus {
    std::uint8_t level = 0;  // 0=covered, 1=lightly torn, 2=skimpy/half-naked, 3=heavily exposed/nude
    bool chestExposed = false;
    bool groinExposed = false;
    bool assExposed = false;

    bool operator==(const ExposureStatus& other) const noexcept = default;
};

class ExposureBridge {
public:
    static ExposureBridge& GetSingleton();

    void Initialize();
    [[nodiscard]] ExposureStatus AnalyzeExposure(const TearState& st) const;
    void SyncPlayerExposure(RE::Actor* actor, const std::optional<TearState>& state, bool triggerPulse);
    void Reset(RE::Actor* actor);

private:
    ExposureBridge() = default;
    void ApplyOnMainThread(ExposureStatus target, bool triggerPulse);
    void DispatchOSLArousalPulse(RE::PlayerCharacter* player, std::uint8_t level);

    mutable std::mutex _mutex;
    bool _initialized = false;
    bool _hasOSLAroused = false;

    // Proxy invisible armor (Slot 61, NonPlayable) defined in SkyrimArmorTear.esp
    RE::TESObjectARMO* _proxyArmor = nullptr;
    bool _proxyEquipped = false;
    std::vector<RE::BGSKeyword*> _lastAppliedKeywords;

    // SexLabAroused.esm soft-linked forms
    RE::TESFaction* _slaNakedFaction = nullptr;
    RE::TESFaction* _slaExposureFaction = nullptr;
    RE::TESFaction* _slaArousalFaction = nullptr;
    RE::BGSKeyword* _kwEroticArmor = nullptr;
    RE::BGSKeyword* _kwHalfNaked = nullptr;
    RE::BGSKeyword* _kwHalfNakedBikini = nullptr;
    RE::BGSKeyword* _kwBraBikini = nullptr;
    RE::BGSKeyword* _kwTransparent = nullptr;
    RE::BGSKeyword* _kwLewdLeotard = nullptr;
    std::vector<RE::BGSKeyword*> _allTrackedKeywords;
    bool _slaNakedApplied = false;

    // SexLab Approach.esp soft-linked globals
    RE::TESGlobal* _slappPlayerNaked = nullptr;
    RE::TESGlobal* _slappWearingNudeStat = nullptr;
    RE::TESGlobal* _slappDetectOutfit = nullptr;
    bool _slappApplied = false;
    bool _slappNakedSet = false;

    // Optional Advanced Nudity Detection (A.N.D.) factions
    RE::TESFaction* _andNudeFaction = nullptr;
    RE::TESFaction* _andToplessFaction = nullptr;
    RE::TESFaction* _andBottomlessFaction = nullptr;
    RE::TESFaction* _andShowingChestFaction = nullptr;
    RE::TESFaction* _andShowingGenitalsFaction = nullptr;
    RE::TESFaction* _andShowingAssFaction = nullptr;
    bool _andNudeApplied = false;
    bool _andChestApplied = false;
    bool _andShowingChestApplied = false;
    bool _andGroinApplied = false;
    bool _andShowingGenitalsApplied = false;
    bool _andAssApplied = false;

    ExposureStatus _lastStatus{};
    std::chrono::steady_clock::time_point _lastPulseTime{};
    bool _hasPulsedOnce = false;
};

}  // namespace ArmorTear
