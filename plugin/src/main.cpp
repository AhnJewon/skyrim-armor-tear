#include "Config.h"
#include "DamageState.h"
#include "ExposureBridge.h"
#include "HitTracker.h"
#include "InputHandler.h"
#include "MaskRenderer.h"
#include "VolumeMaskShader.h"

#include <ShlObj.h>
#include <spdlog/sinks/base_sink.h>
#include <Windows.h>

namespace {

// Direct Win32 CreateFileW / WriteFile sink to avoid CRT bad-file-descriptor issues under MO2 USVFS.
class Win32FileSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit Win32FileSink(const std::filesystem::path& primaryPath) {
        std::vector<std::filesystem::path> candidates;
        candidates.push_back(primaryPath);

        // Fallback 1: Game directory Data\SKSE\Plugins\SkyrimArmorTear.log (absolute path, USVFS-safe)
        wchar_t exeBuf[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
            auto gameDir = std::filesystem::path(exeBuf).parent_path();
            candidates.push_back(gameDir / L"Data" / L"SKSE" / L"Plugins" / L"SkyrimArmorTear.log");
        }
        // Fallback 2: Relative Data\SKSE\Plugins
        candidates.push_back(std::filesystem::path(L"Data\\SKSE\\Plugins\\SkyrimArmorTear.log"));
        // Fallback 3: %TEMP%\SkyrimArmorTear.log
        wchar_t tmpBuf[MAX_PATH]{};
        if (GetTempPathW(MAX_PATH, tmpBuf) > 0) {
            candidates.push_back(std::filesystem::path(tmpBuf) / L"SkyrimArmorTear.log");
        }

        for (const auto& cand : candidates) {
            std::error_code ec;
            if (cand.has_parent_path()) {
                std::filesystem::create_directories(cand.parent_path(), ec);
            }
            HANDLE h = CreateFileW(
                cand.c_str(),
                GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                _handle = h;
                _resolvedPath = cand;
                break;
            }
            const DWORD err = GetLastError();
            OutputDebugStringA(("[SkyrimArmorTear] CreateFileW failed for '" + cand.string() + "' err=" + std::to_string(err) + "\n").c_str());
        }
        if (_handle == INVALID_HANDLE_VALUE) {
            OutputDebugStringA("[SkyrimArmorTear] ERROR: All log file candidates failed!\n");
        }
    }

    ~Win32FileSink() override {
        if (_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(_handle);
            _handle = INVALID_HANDLE_VALUE;
        }
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (_handle == INVALID_HANDLE_VALUE) {
            return;
        }
        spdlog::memory_buf_t formatted;
        formatter_->format(msg, formatted);
        DWORD written = 0;
        WriteFile(_handle, formatted.data(), static_cast<DWORD>(formatted.size()), &written, nullptr);
    }

    void flush_() override {
        if (_handle != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(_handle);
        }
    }

private:
    HANDLE _handle = INVALID_HANDLE_VALUE;
    std::filesystem::path _resolvedPath;
};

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
    return base / L"SkyrimArmorTear.log";
}

void SetupLog() {
    const auto logPath = ResolveSKSELogPath();
    auto sink = std::make_shared<Win32FileSink>(logPath);
    auto logger = std::make_shared<spdlog::logger>("global", std::move(sink));
    spdlog::set_default_logger(std::move(logger));
    spdlog::set_level(spdlog::level::debug);
    spdlog::flush_on(spdlog::level::info);
}

void OnSKSEMessage(SKSE::MessagingInterface::Message* msg) {
    if (msg->type == SKSE::MessagingInterface::kDataLoaded) {
        ArmorTear::Config::GetSingleton().Load();
        ArmorTear::ExposureBridge::GetSingleton().Initialize();
        ArmorTear::HitTracker::GetSingleton().Register();
        ArmorTear::InputHandler::GetSingleton().Register();
        ArmorTear::VolumeMaskShader::GetSingleton().InstallRenderHook();
        logs::info("SkyrimArmorTear initialized (manifest plugins: {}).",
                   ArmorTear::Config::GetSingleton().GetManifestCount());
    } else if (msg->type == SKSE::MessagingInterface::kPostLoadGame) {
        if (auto* taskIntfc = SKSE::GetTaskInterface()) {
            taskIntfc->AddTask([]() {
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (!player) {
                    ArmorTear::VolumeMaskShader::GetSingleton().ClearBinding();
                    return;
                }
                auto* bodyArmor = player->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
                if (bodyArmor) {
                    if (auto st = ArmorTear::DamageStateManager::GetSingleton().GetState(
                            player->GetFormID(), bodyArmor->GetFormID())) {
                        if (!st->volumes.empty()) {
                            ArmorTear::MaskRenderer::GetSingleton().ApplyTearVisual(player, bodyArmor, *st);
                            ArmorTear::ExposureBridge::GetSingleton().SyncPlayerExposure(player, *st, false);
                            logs::info("Restored tear visual after load (armor {:08X}, stage {}, volumes {}, locked={}).",
                                       bodyArmor->GetFormID(), st->stage, st->volumes.size(), st->locked);
                            return;
                        }
                    }
                }
                ArmorTear::VolumeMaskShader::GetSingleton().ClearBinding();
                ArmorTear::ExposureBridge::GetSingleton().Reset(player);
                logs::info("Cleared tear visual after load (no active tear state on equipped body armor).");
            });
        }
    } else if (msg->type == SKSE::MessagingInterface::kNewGame) {
        ArmorTear::VolumeMaskShader::GetSingleton().ClearBinding();
        ArmorTear::ExposureBridge::GetSingleton().Reset(RE::PlayerCharacter::GetSingleton());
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
