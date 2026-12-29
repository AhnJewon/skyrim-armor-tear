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

HRESULT STDMETHODCALLTYPE VolumeMaskShader::HookedPresent(
    IDXGISwapChain* swapChain,
    UINT syncInterval,
    UINT flags) {
    // Runs strictly on the D3D11 render thread at frame boundary (no draw calls in flight).
    if (Config::GetSingleton().GetSettings().enableVolumeShader) {
        GetSingleton().RenderThreadUpdate(swapChain);
    }
    return _origPresent(swapChain, syncInterval, flags);
}

bool VolumeMaskShader::InstallPresentHook() {
    std::scoped_lock lock(_cpuMutex);
    if (_hookInstalled) {
        return true;
    }

    auto* renderer = RE::BSRenderManager::GetSingleton();
    if (!renderer) {
        logs::warn("BSRenderManager unavailable; cannot install Present hook yet.");
        return false;
    }

    auto* swapChain = renderer->GetRuntimeData().swapChain;
    if (!swapChain) {
        logs::warn("IDXGISwapChain pointer unavailable; VolumeMaskShader hook skipped.");
        return false;
    }

    // IDXGISwapChain::Present is vtable slot 8 across DXGI 1.0 - 1.6
    auto** vtable = *reinterpret_cast<void***>(swapChain);
    constexpr std::size_t kPresentIndex = 8;

    DWORD oldProtect = 0;
    if (!VirtualProtect(&vtable[kPresentIndex], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        logs::error("VirtualProtect failed on IDXGISwapChain vtable (err={}).", GetLastError());
        return false;
    }

    _origPresent = reinterpret_cast<PresentFn>(vtable[kPresentIndex]);
    vtable[kPresentIndex] = reinterpret_cast<void*>(&HookedPresent);

    DWORD dummy = 0;
    VirtualProtect(&vtable[kPresentIndex], sizeof(void*), oldProtect, &dummy);

    _hookInstalled = true;
    logs::info("Installed render-thread IDXGISwapChain::Present hook (slot b{}, game thread={}).",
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
        InstallPresentHook();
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

void VolumeMaskShader::RenderThreadUpdate(IDXGISwapChain* swapChain) {
    if (!swapChain) {
        return;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(device.GetAddressOf()))) || !device) {
        return;
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(context.GetAddressOf());
    if (!context) {
        return;
    }

    if (!_buffer) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(ArmorTearVolumeCBData);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        const HRESULT hr = device->CreateBuffer(&desc, nullptr, _buffer.GetAddressOf());
        if (FAILED(hr)) {
            if (!_loggedRenderInit) {
                _loggedRenderInit = true;
                logs::error("RenderThread CreateBuffer failed (HRESULT=0x{:08X}).", static_cast<std::uint32_t>(hr));
            }
            return;
        }
        if (!_loggedRenderInit) {
            _loggedRenderInit = true;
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
        if (SUCCEEDED(context->Map(_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &localCopy, sizeof(localCopy));
            context->Unmap(_buffer.Get(), 0);
        }
    }

    // Bind slot b13 every frame on the render thread so it stays valid for the upcoming frame's lighting passes
    ID3D11Buffer* raw = _buffer.Get();
    context->PSSetConstantBuffers(kConstantBufferSlot, 1, &raw);
}

}  // namespace ArmorTear
