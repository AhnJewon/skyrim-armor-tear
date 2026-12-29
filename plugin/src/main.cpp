#include "Config.h"
#include "DamageState.h"
#include "HitTracker.h"
#include "InputHandler.h"
#include "VolumeMaskShader.h"

#include <ShlObj.h>
#include <Windows.h>

namespace {

std::filesystem::path ResolveSKSELogPath() {
    PWSTR docsPath = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docsPath)) && docsPath) {
        base = std::filesystem::path(docsPath) / L"My Games" / L"Skyrim Special Edition" / L"SKSE";
        CoTaskMemFree(docsPath);
    } else if (auto fallback = logs::log_directory()) {
        base = *fallback;
    } else {
        base = std::filesystem::path("Data/SKSE/Plugins");
    }

    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    return base / L"SkyrimArmorTear.log";
}

void SetupLog() {
    const auto logPath = ResolveSKSELogPath();
    try {
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logPath.string(), true);
        auto logger = std::make_shared<spdlog::logger>("global", std::move(sink));
        logger->set_error_handler([](const std::string& msg) {
            OutputDebugStringA(("[SkyrimArmorTear spdlog error] " + msg + "\n").c_str());
        });
        spdlog::set_default_logger(std::move(logger));
        spdlog::set_level(spdlog::level::debug);
        spdlog::flush_on(spdlog::level::info);
    } catch (const std::exception& e) {
        OutputDebugStringA(("[SkyrimArmorTear SetupLog failed] " + std::string(e.what()) + "\n").c_str());
    }
}

void OnSKSEMessage(SKSE::MessagingInterface::Message* msg) {
    if (msg->type == SKSE::MessagingInterface::kDataLoaded) {
        ArmorTear::Config::GetSingleton().Load();
        ArmorTear::HitTracker::GetSingleton().Register();
        ArmorTear::InputHandler::GetSingleton().Register();
        ArmorTear::VolumeMaskShader::GetSingleton().InstallRenderHook();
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
