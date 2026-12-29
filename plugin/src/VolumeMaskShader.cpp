#include "VolumeMaskShader.h"

#include "Config.h"
#include "RE/B/BSRenderManager.h"

#include <chrono>
#include <thread>
#include <Windows.h>

namespace ArmorTear {

VolumeMaskShader& VolumeMaskShader::GetSingleton() {
    static VolumeMaskShader instance;
    return instance;
}

void STDMETHODCALLTYPE VolumeMaskShader::HookedPSSetShader(
    ID3D11DeviceContext* ctx,
    ID3D11PixelShader* ps,
    ID3D11ClassInstance* const* classInstances,
    UINT numClassInstances) {
    _origPSSetShader(ctx, ps, classInstances, numClassInstances);

    if (ps != nullptr && ctx == _targetContext && Config::GetSingleton().GetSettings().enableVolumeShader) {
        GetSingleton().OnRenderThreadPSSetShader(ctx);
    }
}

bool VolumeMaskShader::InstallRenderHook() {
    std::scoped_lock lock(_cpuMutex);
    if (_hookInstalled) {
        return true;
    }

    auto* renderer = RE::BSRenderManager::GetSingleton();
    if (!renderer) {
        logs::warn("BSRenderManager unavailable; cannot install PSSetShader hook yet.");
        return false;
    }

    auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!context) {
        logs::warn("ID3D11DeviceContext pointer unavailable; VolumeMaskShader hook skipped.");
        return false;
    }

    // ID3D11DeviceContext::PSSetShader is COM vtable slot 9
    auto** vtable = *reinterpret_cast<void***>(context);
    constexpr std::size_t kPSSetShaderIndex = 9;

    DWORD oldProtect = 0;
    if (!VirtualProtect(&vtable[kPSSetShaderIndex], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        logs::error("VirtualProtect failed on ID3D11DeviceContext vtable (err={}).", GetLastError());
        return false;
    }

    _targetContext = context;
    _origPSSetShader = reinterpret_cast<PSSetShaderFn>(vtable[kPSSetShaderIndex]);
    vtable[kPSSetShaderIndex] = reinterpret_cast<void*>(&HookedPSSetShader);

    DWORD dummy = 0;
    VirtualProtect(&vtable[kPSSetShaderIndex], sizeof(void*), oldProtect, &dummy);

    _hookInstalled = true;
    logs::info("Installed render-thread ID3D11DeviceContext::PSSetShader hook (slot b{}, game tid={}).",
               kConstantBufferSlot, GetCurrentThreadId());
    return true;
}

void VolumeMaskShader::EnsureTickerStarted() {
    if (_tickerStarted) {
        return;
    }
    _tickerStarted = true;

    // CPU-only 60Hz ticker: dispatches a game-thread task that ONLY copies player pos/yaw into _stagedCB.
    // ZERO D3D11 calls happen on the game thread or this timer thread.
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
                    s.StageCPUDataFromGameThread();
                    s._taskPending.store(false, std::memory_order_release);
                });
            } else {
                self._taskPending.store(false, std::memory_order_release);
            }
        }
    }).detach();
}

void VolumeMaskShader::StageCPUDataFromGameThread() {
    const auto& cfg = Config::GetSingleton().GetSettings();
    ArmorTearVolumeCBData cb{};

    {
        std::scoped_lock lock(_cpuMutex);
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
        _stagedCB = cb;
    }
    _cbDirty.store(true, std::memory_order_release);
}

void VolumeMaskShader::SetActiveState(const TearState& state) {
    if (!_hookInstalled) {
        InstallRenderHook();
    }
    {
        std::scoped_lock lock(_cpuMutex);
        _activeState = state;
        const bool active = !state.volumes.empty();
        _hasActiveState.store(active, std::memory_order_release);
        if (active) {
            EnsureTickerStarted();
        }
    }
    StageCPUDataFromGameThread();
}

void VolumeMaskShader::ClearBinding() {
    {
        std::scoped_lock lock(_cpuMutex);
        _hasActiveState.store(false, std::memory_order_release);
        _activeState = {};
        _stagedCB = {};
    }
    _cbDirty.store(true, std::memory_order_release);
}

void VolumeMaskShader::OnRenderThreadPSSetShader(ID3D11DeviceContext* ctx) {
    if (!_loggedFirstHookCall) {
        _loggedFirstHookCall = true;
        logs::info("HookedPSSetShader first call on render thread (tid={}).", GetCurrentThreadId());
    }

    if (!_buffer) {
        auto* renderer = RE::BSRenderManager::GetSingleton();
        auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
        if (!device) {
            return;
        }

        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(ArmorTearVolumeCBData);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        const HRESULT hr = device->CreateBuffer(&desc, nullptr, _buffer.GetAddressOf());
        if (FAILED(hr)) {
            if (!_loggedBufferInit) {
                _loggedBufferInit = true;
                logs::error("CreateBuffer failed on render thread (HRESULT=0x{:08X}).", static_cast<std::uint32_t>(hr));
            }
            return;
        }
        if (!_loggedBufferInit) {
            _loggedBufferInit = true;
            logs::info("Created ArmorTearVolumeCB on render thread (tid={}, slot b{}, {} bytes).",
                       GetCurrentThreadId(), kConstantBufferSlot, sizeof(ArmorTearVolumeCBData));
        }
    }

    if (_cbDirty.exchange(false, std::memory_order_acq_rel)) {
        ArmorTearVolumeCBData localCopy{};
        {
            std::scoped_lock lock(_cpuMutex);
            localCopy = _stagedCB;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &localCopy, sizeof(localCopy));
            ctx->Unmap(_buffer.Get(), 0);

            if (!_loggedFirstUpload && localCopy.volumeCount > 0) {
                _loggedFirstUpload = true;
                logs::info("First GPU CB13 upload succeeded (tid={}, volumeCount={}, playerPos=({:.1f},{:.1f},{:.1f}), yaw={:.2f}).",
                           GetCurrentThreadId(), localCopy.volumeCount,
                           localCopy.actorWorldPosYaw[0], localCopy.actorWorldPosYaw[1],
                           localCopy.actorWorldPosYaw[2], localCopy.actorWorldPosYaw[3]);
            }
        }
    }

    // Bind slot b13 right after PSSetShader so Lighting.hlsl always sees live CB13 data
    ID3D11Buffer* raw = _buffer.Get();
    ctx->PSSetConstantBuffers(kConstantBufferSlot, 1, &raw);
}

}  // namespace ArmorTear
