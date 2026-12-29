#include "VolumeMaskShader.h"

#include "Config.h"
#include "RE/B/BSRenderManager.h"

#include <chrono>

namespace ArmorTear {

VolumeMaskShader& VolumeMaskShader::GetSingleton() {
    static VolumeMaskShader instance;
    return instance;
}

bool VolumeMaskShader::Initialize() {
    if (_buffer) {
        return true;
    }
    if (_initAttempted) {
        return false;
    }
    _initAttempted = true;

    auto* renderer = RE::BSRenderManager::GetSingleton();
    if (!renderer) {
        logs::warn("BSRenderManager unavailable; deferring VolumeMaskShader init.");
        _initAttempted = false;
        return false;
    }

    auto* device = reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder);
    if (!device) {
        logs::warn("D3D11Device pointer unavailable; VolumeMaskShader disabled.");
        return false;
    }

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(ArmorTearVolumeCBData);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    const HRESULT hr = device->CreateBuffer(&desc, nullptr, _buffer.GetAddressOf());
    if (FAILED(hr)) {
        logs::error("Failed to create ArmorTearVolumeCB D3D11 buffer (HRESULT=0x{:08X}).", static_cast<std::uint32_t>(hr));
        return false;
    }

    logs::info("Initialized Phase 3 VolumeMaskShader D3D11 constant buffer (slot b{}, {} bytes).",
               kConstantBufferSlot, sizeof(ArmorTearVolumeCBData));
    return true;
}

void VolumeMaskShader::EnsureTickerStarted() {
    if (_tickerStarted) {
        return;
    }
    _tickerStarted = true;

    // Lightweight 60Hz timer thread that dispatches at most ONE main-thread task at a time.
    // Never calls AddTask recursively from inside an AddTask callback (which freezes SKSE's same-frame drain loop).
    std::thread([]() {
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            auto& self = VolumeMaskShader::GetSingleton();
            if (!self._hasActiveState.load(std::memory_order_relaxed)) {
                continue;
            }
            if (self._taskPending.exchange(true, std::memory_order_acq_rel)) {
                continue;
            }
            if (auto* taskIntfc = SKSE::GetTaskInterface()) {
                taskIntfc->AddTask([]() {
                    auto& s = VolumeMaskShader::GetSingleton();
                    s.UploadCurrentFrame();
                    s._taskPending.store(false, std::memory_order_release);
                });
            } else {
                self._taskPending.store(false, std::memory_order_release);
            }
        }
    }).detach();
}

void VolumeMaskShader::SetActiveState(const TearState& state) {
    {
        std::scoped_lock lock(_mutex);
        _activeState = state;
        const bool active = !state.volumes.empty();
        _hasActiveState.store(active, std::memory_order_release);
        if (active) {
            EnsureTickerStarted();
        }
    }
    UploadCurrentFrame();
}

void VolumeMaskShader::UploadCurrentFrame() {
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enableVolumeShader) {
        return;
    }

    std::scoped_lock lock(_mutex);
    if (!_buffer && !Initialize()) {
        return;
    }

    auto* renderer = RE::BSRenderManager::GetSingleton();
    if (!renderer) {
        return;
    }
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!context) {
        return;
    }

    ArmorTearVolumeCBData cb{};
    if (_hasActiveState.load(std::memory_order_relaxed)) {
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            const auto pos = player->GetPosition();
            cb.actorWorldPosYaw[0] = pos.x;
            cb.actorWorldPosYaw[1] = pos.y;
            cb.actorWorldPosYaw[2] = pos.z;
            cb.actorWorldPosYaw[3] = player->GetAngleZ();
        }

        cb.volumeCount = static_cast<std::uint32_t>((std::min)(_activeState.volumes.size(), kMaxTearVolumes));
        cb.edgeDarkenWidth = cfg.edgeDarkenWidth;
        cb.edgeDarkenStrength = cfg.edgeDarkenStrength;
        cb.tearStageNorm = std::clamp(static_cast<float>(_activeState.stage) / 4.0f, 0.0f, 1.0f);

        for (std::uint32_t i = 0; i < cb.volumeCount; ++i) {
            const auto& v = _activeState.volumes[i];
            cb.centerRadius[i][0] = v.localX;
            cb.centerRadius[i][1] = v.localY;
            cb.centerRadius[i][2] = v.localZ;
            cb.centerRadius[i][3] = v.radius;
            cb.params[i][0] = v.jaggedness;
            cb.params[i][1] = cb.tearStageNorm;
            cb.params[i][2] = v.seed;
            cb.params[i][3] = 0.0f;
        }
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &cb, sizeof(cb));
        context->Unmap(_buffer.Get(), 0);
        ID3D11Buffer* raw = _buffer.Get();
        context->PSSetConstantBuffers(kConstantBufferSlot, 1, &raw);
    }
}

void VolumeMaskShader::ClearBinding() {
    {
        std::scoped_lock lock(_mutex);
        _hasActiveState.store(false, std::memory_order_release);
        _activeState = {};
    }
    UploadCurrentFrame();
}

}  // namespace ArmorTear
