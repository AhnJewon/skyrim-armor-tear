#include "Config.h"
#include "DamageState.h"
#include "HitTracker.h"
#include "InputHandler.h"
#include "VolumeMaskShader.h"

#include <ShlObj.h>
#include <spdlog/sinks/base_sink.h>
#include <Windows.h>

namespace {

// Direct Win32 CreateFileW / WriteFile sink to avoid CRT bad-file-descriptor issues under MO2 USVFS.
class Win32FileSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit Win32FileSink(const std::filesystem::path& path) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        _handle = CreateFileW(
            path.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (_handle == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            OutputDebugStringA(("[SkyrimArmorTear] CreateFileW failed err=" + std::to_string(err) + "\n").c_str());
            // Fallback to local plugin folder if Documents/SKSE is blocked
            const auto fb = std::filesystem::path(L"Data\\SKSE\\Plugins\\SkyrimArmorTear.log");
            _handle = CreateFileW(fb.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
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
