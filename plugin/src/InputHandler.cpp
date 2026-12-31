#include "InputHandler.h"

#include "Config.h"
#include "DamageState.h"
#include "ExposureBridge.h"
#include "MaskRenderer.h"
#include "VolumeMaskShader.h"

namespace ArmorTear {

InputHandler& InputHandler::GetSingleton() {
    static InputHandler instance;
    return instance;
}

void InputHandler::Register() {
    if (auto* inputMgr = RE::BSInputDeviceManager::GetSingleton()) {
        inputMgr->AddEventSink(this);
        const auto& cfg = Config::GetSingleton().GetSettings();
        logs::info("Registered InputHandler (Lock=0x{:X}, Repair=0x{:X}).", cfg.lockHotkey, cfg.repairHotkey);
    } else {
        logs::warn("BSInputDeviceManager unavailable; hotkeys disabled.");
    }

    if (auto* ui = RE::UI::GetSingleton()) {
        ui->AddEventSink<RE::MenuOpenCloseEvent>(this);
        logs::info("Registered JournalMenu close hook for live MCM hot-reload.");
    }
}

RE::BSEventNotifyControl InputHandler::ProcessEvent(
    const RE::MenuOpenCloseEvent* event,
    RE::BSTEventSource<RE::MenuOpenCloseEvent>*) {
    if (event && !event->opening && event->menuName == RE::JournalMenu::MENU_NAME) {
        Config::GetSingleton().Load();
        const auto& cfg = Config::GetSingleton().GetSettings();
        if (!cfg.enabled || !cfg.enableVolumeShader) {
            VolumeMaskShader::GetSingleton().ClearAllBindings();
        } else {
            VolumeMaskShader::GetSingleton().PruneDisallowedNpcs();
        }
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            if (auto* bodyArmor = player->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody)) {
                if (auto st = DamageStateManager::GetSingleton().GetState(player->GetFormID(), bodyArmor->GetFormID())) {
                    if (!st->volumes.empty() && cfg.enabled && cfg.enableVolumeShader) {
                        MaskRenderer::GetSingleton().ApplyTearVisual(player, bodyArmor, *st);
                    }
                    ExposureBridge::GetSingleton().SyncPlayerExposure(player, *st, false);
                } else {
                    ExposureBridge::GetSingleton().Reset(player);
                }
            } else {
                ExposureBridge::GetSingleton().Reset(player);
            }
        }
        logs::debug("Hot-reloaded settings after JournalMenu/MCM close.");
    }
    return RE::BSEventNotifyControl::kContinue;
}

void InputHandler::HandleRepairHotkey() {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) {
        return;
    }
    auto* armor = player->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
    if (!armor) {
        return;
    }

    DamageStateManager::GetSingleton().Repair(player->GetFormID(), armor->GetFormID());
    MaskRenderer::GetSingleton().ResetTearVisual(player, armor);
    ExposureBridge::GetSingleton().Reset(player);

    if (Config::GetSingleton().GetSettings().showNotifications) {
        RE::DebugNotification("Armor Tear: Outfit repaired.");
    }
    logs::info("Player repaired armor {:08X} via hotkey.", armor->GetFormID());
}

void InputHandler::HandleLockHotkey() {
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player) {
        return;
    }
    auto* armor = player->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
    if (!armor) {
        return;
    }

    const bool nowLocked = DamageStateManager::GetSingleton().ToggleLock(player->GetFormID(), armor->GetFormID());
    if (Config::GetSingleton().GetSettings().showNotifications) {
        RE::DebugNotification(nowLocked
            ? "Armor Tear: Current tear state LOCKED."
            : "Armor Tear: Tear state UNLOCKED.");
    }
    logs::info("Player toggled lock on armor {:08X} -> {}", armor->GetFormID(), nowLocked ? "LOCKED" : "UNLOCKED");
}

RE::BSEventNotifyControl InputHandler::ProcessEvent(
    RE::InputEvent* const* event,
    RE::BSTEventSource<RE::InputEvent*>*) {
    if (!event) {
        return RE::BSEventNotifyControl::kContinue;
    }

    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enabled) {
        return RE::BSEventNotifyControl::kContinue;
    }

    if (auto* ui = RE::UI::GetSingleton()) {
        if (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME)) {
            return RE::BSEventNotifyControl::kContinue;
        }
    }

    for (auto* e = *event; e != nullptr; e = e->next) {
        if (e->GetEventType() != RE::INPUT_EVENT_TYPE::kButton) {
            continue;
        }
        auto* btn = e->AsButtonEvent();
        if (!btn || !btn->IsDown() || btn->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
            continue;
        }

        const auto code = btn->GetIDCode();
        if (cfg.repairHotkey != 0 && code == cfg.repairHotkey) {
            HandleRepairHotkey();
        } else if (cfg.lockHotkey != 0 && code == cfg.lockHotkey) {
            HandleLockHotkey();
        }
    }

    return RE::BSEventNotifyControl::kContinue;
}

}  // namespace ArmorTear
