#include "ExposureBridge.h"

#include "Config.h"

#include <algorithm>
#include <array>

namespace ArmorTear {

ExposureBridge& ExposureBridge::GetSingleton() {
    static ExposureBridge instance;
    return instance;
}

void ExposureBridge::Initialize() {
    std::lock_guard lock(_mutex);
    if (_initialized) {
        return;
    }
    _initialized = true;

    auto* dh = RE::TESDataHandler::GetSingleton();
    if (!dh) {
        logs::warn("ExposureBridge: TESDataHandler unavailable.");
        return;
    }

    // 1. Local invisible Slot-61 proxy armor (SkyrimArmorTear.esp | 0x801)
    _proxyArmor = dh->LookupForm<RE::TESObjectARMO>(0x801, "SkyrimArmorTear.esp");

    // 2. SexLabAroused.esm / OSL Aroused soft integration
    _hasOSLAroused = (dh->LookupModByName("OSLAroused.esp") != nullptr);
    _slaNakedFaction = dh->LookupForm<RE::TESFaction>(0x077F87, "SexLabAroused.esm");
    _slaExposureFaction = dh->LookupForm<RE::TESFaction>(0x025837, "SexLabAroused.esm");
    _slaArousalFaction = dh->LookupForm<RE::TESFaction>(0x03FC36, "SexLabAroused.esm");

    _kwEroticArmor = dh->LookupForm<RE::BGSKeyword>(0x08C7F6, "SexLabAroused.esm");
    _kwHalfNaked = dh->LookupForm<RE::BGSKeyword>(0x08E855, "SexLabAroused.esm");
    _kwHalfNakedBikini = dh->LookupForm<RE::BGSKeyword>(0x08E854, "SexLabAroused.esm");
    _kwBraBikini = dh->LookupForm<RE::BGSKeyword>(0x08E856, "SexLabAroused.esm");
    _kwTransparent = dh->LookupForm<RE::BGSKeyword>(0x08F3FD, "SexLabAroused.esm");
    _kwLewdLeotard = dh->LookupForm<RE::BGSKeyword>(0x08F401, "SexLabAroused.esm");

    _allTrackedKeywords.clear();
    for (auto* kw : std::array<RE::BGSKeyword*, 6>{
             _kwEroticArmor, _kwHalfNaked, _kwHalfNakedBikini,
             _kwBraBikini, _kwTransparent, _kwLewdLeotard }) {
        if (kw) {
            _allTrackedKeywords.push_back(kw);
        }
    }

    // 3. SexLab Approach Redux soft integration
    _slappPlayerNaked = dh->LookupForm<RE::TESGlobal>(0xAA0BAC, "SexLab Approach.esp");
    _slappWearingNudeStat = dh->LookupForm<RE::TESGlobal>(0xC54505, "SexLab Approach.esp");
    _slappDetectOutfit = dh->LookupForm<RE::TESGlobal>(0xBC68BB, "SexLab Approach.esp");

    // 4. Optional Advanced Nudity Detection (A.N.D.) factions
    _andNudeFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_NudeActorFaction");
    _andToplessFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_ToplessFaction");
    _andBottomlessFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_BottomlessFaction");
    _andShowingChestFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_ShowingChestFaction");
    _andShowingGenitalsFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_ShowingGenitalsFaction");
    _andShowingAssFaction = RE::TESForm::LookupByEditorID<RE::TESFaction>("AND_ShowingAssFaction");

    const bool hasSlapp = (_slappPlayerNaked || _slappWearingNudeStat || _slappDetectOutfit);
    const bool hasAnd = (_andNudeFaction || _andToplessFaction || _andBottomlessFaction ||
                         _andShowingChestFaction || _andShowingGenitalsFaction || _andShowingAssFaction);

    logs::info(
        "ExposureBridge initialized: ProxyArmor={} ({:08X}), OSLAroused={}, SLA_Factions={}, SLA_Keywords={}/6, SLApproach={}, AND={}",
        _proxyArmor != nullptr,
        _proxyArmor ? _proxyArmor->GetFormID() : 0u,
        _hasOSLAroused,
        _slaNakedFaction != nullptr,
        _allTrackedKeywords.size(),
        hasSlapp,
        hasAnd);
}

ExposureStatus ExposureBridge::AnalyzeExposure(const TearState& st) const {
    ExposureStatus out{};
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enableExposure || (st.stage == 0 && st.volumes.empty())) {
        return out;
    }

    // Bind-pose coordinates: +localY = front, -localY = back
    for (const auto& v : st.volumes) {
        if (v.localY > -2.0f && v.radius >= 4.5f && (v.localZ + v.radius) >= 91.0f && (v.localZ - v.radius) <= 104.0f) {
            out.chestExposed = true;
        }
        if (v.localY > -2.0f && v.radius >= 4.5f && (v.localZ + v.radius) >= 64.0f && (v.localZ - v.radius) <= 76.0f) {
            out.groinExposed = true;
        }
        if (v.localY < 2.0f && v.radius >= 5.0f && (v.localZ + v.radius) >= 66.0f && (v.localZ - v.radius) <= 79.0f) {
            out.assExposed = true;
        }
    }

    if (st.stage >= 1) {
        out.level = 1;
    }
    if (st.stage >= cfg.exposureMinStage ||
        (cfg.zoneExposureBoost && (out.chestExposed || out.groinExposed || out.assExposed))) {
        out.level = 2;
    }
    if (st.stage >= 4 || (cfg.zoneExposureBoost && out.chestExposed && out.groinExposed)) {
        out.level = 3;
    }

    return out;
}

void ExposureBridge::SyncPlayerExposure(RE::Actor* actor, const std::optional<TearState>& state, bool triggerPulse) {
    if (!actor || !actor->IsPlayerRef()) {
        return;
    }

    ExposureStatus target{};
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (state.has_value() && cfg.enabled && cfg.enableExposure) {
        target = AnalyzeExposure(*state);
    }

    if (auto* taskIntfc = SKSE::GetTaskInterface()) {
        taskIntfc->AddTask([this, target, triggerPulse]() {
            ApplyOnMainThread(target, triggerPulse);
        });
    } else {
        ApplyOnMainThread(target, triggerPulse);
    }
}

void ExposureBridge::Reset(RE::Actor* actor) {
    SyncPlayerExposure(actor, std::nullopt, false);
}

void ExposureBridge::ApplyOnMainThread(ExposureStatus target, bool triggerPulse) {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) {
        return;
    }

    const auto& cfg = Config::GetSingleton().GetSettings();
    auto* equipMgr = RE::ActorEquipManager::GetSingleton();

    std::uint8_t prevLevel = 0;
    bool stateChanged = false;
    {
        std::lock_guard lock(_mutex);
        prevLevel = _lastStatus.level;
        stateChanged = !(target == _lastStatus);

        // 1. Proxy armor (Slot 61, NonPlayable, Invisible) for dynamic player-only SLA/SLApp keywords
        if (_proxyArmor && equipMgr) {
            const bool wantProxy = (target.level >= 2 && cfg.syncSexLabApproach);
            if (wantProxy) {
                std::vector<RE::BGSKeyword*> desired;
                if (target.level == 2) {
                    if (_kwEroticArmor) desired.push_back(_kwEroticArmor);
                    if (_kwHalfNaked) desired.push_back(_kwHalfNaked);
                    if (target.chestExposed && _kwBraBikini) desired.push_back(_kwBraBikini);
                    if ((target.groinExposed || target.assExposed) && _kwLewdLeotard) desired.push_back(_kwLewdLeotard);
                } else {
                    if (_kwEroticArmor) desired.push_back(_kwEroticArmor);
                    if (_kwHalfNaked) desired.push_back(_kwHalfNaked);
                    if (_kwHalfNakedBikini) desired.push_back(_kwHalfNakedBikini);
                    if (_kwBraBikini) desired.push_back(_kwBraBikini);
                    if (_kwTransparent) desired.push_back(_kwTransparent);
                }

                const bool kwChanged = (desired != _lastAppliedKeywords);
                if (kwChanged) {
                    for (auto* kw : _allTrackedKeywords) {
                        _proxyArmor->RemoveKeyword(kw);
                    }
                    for (auto* kw : desired) {
                        _proxyArmor->AddKeyword(kw);
                    }
                    _lastAppliedKeywords = desired;
                }

                const auto counts = player->GetInventoryCounts();
                const auto it = counts.find(_proxyArmor);
                const std::int32_t owned = (it != counts.end()) ? it->second : 0;
                if (owned <= 0) {
                    player->AddObjectToContainer(_proxyArmor, nullptr, 1, nullptr);
                }

                const bool isWorn = (player->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kFX01) == _proxyArmor);
                if (!isWorn || kwChanged) {
                    if (isWorn && kwChanged) {
                        equipMgr->UnequipObject(player, _proxyArmor, nullptr, 1, nullptr, false, true, false, false);
                    }
                    equipMgr->EquipObject(player, _proxyArmor, nullptr, 1, nullptr, false, true, false, false);
                }
                _proxyEquipped = true;
            } else {
                const auto counts = player->GetInventoryCounts();
                const auto it = counts.find(_proxyArmor);
                const std::int32_t owned = (it != counts.end()) ? it->second : 0;
                if (_proxyEquipped || owned > 0) {
                    equipMgr->UnequipObject(player, _proxyArmor, nullptr, 1, nullptr, false, true, false, false);
                    if (owned > 0) {
                        player->RemoveItem(_proxyArmor, owned, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
                    }
                    for (auto* kw : _allTrackedKeywords) {
                        _proxyArmor->RemoveKeyword(kw);
                    }
                    _lastAppliedKeywords.clear();
                    _proxyEquipped = false;
                }
            }
        }

        // 2. SexLab Approach globals
        if (cfg.syncSexLabApproach) {
            if (target.level == 2) {
                if (_slappWearingNudeStat) _slappWearingNudeStat->value = 1.0f;
                if (_slappDetectOutfit) _slappDetectOutfit->value = 1.0f;
                if (_slappApplied && _slappNakedSet) {
                    if (_slappPlayerNaked) _slappPlayerNaked->value = 0.0f;
                    _slappNakedSet = false;
                }
                _slappApplied = true;
            } else if (target.level >= 3) {
                if (_slappWearingNudeStat) _slappWearingNudeStat->value = 2.0f;
                if (_slappPlayerNaked) _slappPlayerNaked->value = 1.0f;
                if (_slappDetectOutfit) _slappDetectOutfit->value = 1.0f;
                _slappApplied = true;
                _slappNakedSet = true;
            } else if (_slappApplied) {
                if (_slappWearingNudeStat) _slappWearingNudeStat->value = 0.0f;
                if (_slappPlayerNaked) _slappPlayerNaked->value = 0.0f;
                _slappApplied = false;
                _slappNakedSet = false;
            }
        } else if (_slappApplied) {
            if (_slappWearingNudeStat) _slappWearingNudeStat->value = 0.0f;
            if (_slappPlayerNaked) _slappPlayerNaked->value = 0.0f;
            _slappApplied = false;
            _slappNakedSet = false;
        }

        // 3. SexLabAroused sla_Naked faction
        if (_slaNakedFaction) {
            if (target.level >= 3) {
                player->AddToFaction(_slaNakedFaction, 0);
                _slaNakedApplied = true;
            } else if (_slaNakedApplied) {
                player->AddToFaction(_slaNakedFaction, -2);
                _slaNakedApplied = false;
            }
        }

        // 4. Optional A.N.D. factions (only touch factions if previously set by us or currently active)
        auto syncAndFaction = [&](RE::TESFaction* fac, bool active, bool& appliedFlag) {
            if (!fac) return;
            if (active) {
                player->AddToFaction(fac, 1);
                appliedFlag = true;
            } else if (appliedFlag) {
                player->AddToFaction(fac, 0);
                appliedFlag = false;
            }
        };
        syncAndFaction(_andNudeFaction, target.level >= 3, _andNudeApplied);
        syncAndFaction(_andToplessFaction, target.chestExposed, _andChestApplied);
        syncAndFaction(_andShowingChestFaction, target.chestExposed, _andShowingChestApplied);
        syncAndFaction(_andBottomlessFaction, target.groinExposed, _andGroinApplied);
        syncAndFaction(_andShowingGenitalsFaction, target.groinExposed, _andShowingGenitalsApplied);
        syncAndFaction(_andShowingAssFaction, target.assExposed, _andAssApplied);

        _lastStatus = target;
    }

    if (stateChanged) {
        logs::info(
            "Exposure state -> level={} (chest={}, groin={}, ass={}, proxy={}, slapp={}, osl={})",
            target.level, target.chestExposed, target.groinExposed, target.assExposed,
            _proxyEquipped, _slappApplied, _hasOSLAroused);

        if (cfg.showNotifications && target.level > prevLevel && target.level >= 2) {
            if (target.level >= 3) {
                RE::DebugNotification("Armor Tear: Heavily exposed!");
            } else if (target.chestExposed || target.groinExposed) {
                RE::DebugNotification("Armor Tear: Chest/Groin exposed!");
            } else {
                RE::DebugNotification("Armor Tear: Outfit exposure increased.");
            }
        }
    }

    // 5. OSL Aroused pulse (cooldown 5s unless exposure level just escalated)
    if (triggerPulse && _hasOSLAroused && target.level >= 1 && cfg.arousalGainScale > 0.0f) {
        const auto now = std::chrono::steady_clock::now();
        bool shouldPulse = (target.level > prevLevel) || !_hasPulsedOnce;
        if (!shouldPulse) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - _lastPulseTime).count();
            shouldPulse = (elapsed >= 5000);
        }
        if (shouldPulse) {
            _lastPulseTime = now;
            _hasPulsedOnce = true;
            DispatchOSLArousalPulse(player, target.level);
        }
    }
}

void ExposureBridge::DispatchOSLArousalPulse(RE::PlayerCharacter* player, std::uint8_t level) {
    auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
    if (!vm || !player) {
        return;
    }

    const float scale = Config::GetSingleton().GetSettings().arousalGainScale;
    const float playerDelta = (level == 1 ? 3.0f : (level == 2 ? 7.0f : 12.0f)) * scale;
    const float npcDelta = (level == 1 ? 2.0f : (level == 2 ? 6.0f : 10.0f)) * scale;

    auto sendCall = [vm](RE::Actor* actor, float delta) {
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb;
        auto* args = RE::MakeFunctionArguments(std::move(actor), std::move(delta));
        vm->DispatchStaticCall("OSLArousedNative", "ModifyArousal", args, cb);
    };

    sendCall(player, playerDelta);

    // Nearby adult NPCs within 1200 units (capped at 12 per pulse)
    std::size_t affected = 0;
    if (auto* procLists = RE::ProcessLists::GetSingleton()) {
        const auto pPos = player->GetPosition();
        for (auto& handle : procLists->highActorHandles) {
            if (affected >= 12) {
                break;
            }
            auto actorPtr = handle.get();
            auto* npc = actorPtr.get();
            if (!npc || npc->IsPlayerRef() || npc->IsDead() || npc->IsChild()) {
                continue;
            }
            if (!npc->HasKeywordString("ActorTypeNPC")) {
                continue;
            }
            const float dist = pPos.GetDistance(npc->GetPosition());
            if (dist <= 1200.0f) {
                sendCall(npc, npcDelta);
                ++affected;
            }
        }
    }

    logs::debug("ExposureBridge: OSL Aroused pulse level={} (player +{:.1f}, {} nearby NPCs +{:.1f})",
                level, playerDelta, affected, npcDelta);
}

}  // namespace ArmorTear
