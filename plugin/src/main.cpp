#include "Config.h"
#include "DamageState.h"
#include "HitTracker.h"
#include "InputHandler.h"
#include "VolumeMaskShader.h"

namespace {

void SetupLog() {
    auto path = logs::log_directory();
    if (!path) {
        return;
    }
    *path /= "SkyrimArmorTear.log";
    auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
    auto logger = std::make_shared<spdlog::logger>("global", std::move(sink));
    spdlog::set_default_logger(std::move(logger));
    spdlog::set_level(spdlog::level::debug);
    spdlog::flush_on(spdlog::level::debug);
}

void OnSKSEMessage(SKSE::MessagingInterface::Message* msg) {
    if (msg->type == SKSE::MessagingInterface::kDataLoaded) {
        ArmorTear::Config::GetSingleton().Load();
        ArmorTear::HitTracker::GetSingleton().Register();
        ArmorTear::InputHandler::GetSingleton().Register();
        ArmorTear::VolumeMaskShader::GetSingleton().InstallPresentHook();
        logs::info("SkyrimArmorTear initialized (manifest plugins: {}).",
                   ArmorTear::Config::GetSingleton().GetManifestCount());
    }
}

}  // namespace

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    SKSE::Init(skse);
    SetupLog();

    logs::info("SkyrimArmorTear v0.1.0 loading...");

    if (auto* messaging = SKSE::GetMessagingInterface()) {
        messaging->RegisterListener(OnSKSEMessage);
    }

    if (auto* serialization = SKSE::GetSerializationInterface()) {
        serialization->SetUniqueID(ArmorTear::DamageStateManager::kSerializationUniqueID);
        serialization->SetSaveCallback(ArmorTear::DamageStateManager::OnSave);
        serialization->SetLoadCallback(ArmorTear::DamageStateManager::OnLoad);
        serialization->SetRevertCallback(ArmorTear::DamageStateManager::OnRevert);
    }

    return true;
}
