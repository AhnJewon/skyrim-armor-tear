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

void VolumeMaskShader::HookedSetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags) {
    // Chain original (includes Community Shaders' SetupGeometry hook) first
    _origSetupGeometry(self, pass, flags);

    if (pass && Config::GetSingleton().GetSettings().enableVolumeShader) {
        GetSingleton().OnSetupGeometry(pass);
    }
}

bool VolumeMaskShader::InstallRenderHook() {
    std::scoped_lock lock(_cpuMutex);
    if (_hookInstalled) {
        return true;
    }

    REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSLightingShader[0] };
    _origSetupGeometry = vtbl.write_vfunc(0x06, HookedSetupGeometry);
    _hookInstalled = true;
    logs::info("Installed BSLightingShader::SetupGeometry vfunc hook (slot 0x06 -> CB b{}, game tid={}).",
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

bool VolumeMaskShader::EnsureBuffersCreated() {
    if (_activeBuffer && _emptyBuffer) {
        return true;
    }

    auto* renderer = RE::BSRenderManager::GetSingleton();
    auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
    if (!device) {
        return false;
    }

    D3D11_BUFFER_DESC dynDesc{};
    dynDesc.ByteWidth = sizeof(ArmorTearVolumeCBData);
    dynDesc.Usage = D3D11_USAGE_DYNAMIC;
    dynDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    dynDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    const HRESULT hr1 = device->CreateBuffer(&dynDesc, nullptr, _activeBuffer.GetAddressOf());

    ArmorTearVolumeCBData zeroData{};
    D3D11_BUFFER_DESC immDesc{};
    immDesc.ByteWidth = sizeof(ArmorTearVolumeCBData);
    immDesc.Usage = D3D11_USAGE_IMMUTABLE;
    immDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = &zeroData;

    const HRESULT hr2 = device->CreateBuffer(&immDesc, &initData, _emptyBuffer.GetAddressOf());

    if (FAILED(hr1) || FAILED(hr2)) {
        if (!_loggedBufferInit) {
            _loggedBufferInit = true;
            logs::error("CreateBuffer failed (active=0x{:08X}, empty=0x{:08X}).",
                        static_cast<std::uint32_t>(hr1), static_cast<std::uint32_t>(hr2));
        }
        return false;
    }

    if (!_loggedBufferInit) {
        _loggedBufferInit = true;
        logs::info("Created active + empty ArmorTearVolumeCB buffers on render thread (tid={}, slot b{}, {} bytes).",
                   GetCurrentThreadId(), kConstantBufferSlot, sizeof(ArmorTearVolumeCBData));
    }
    return true;
}

bool VolumeMaskShader::IsPlayerArmorGeometry(RE::BSGeometry* geom) {
    if (!geom) {
        return false;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    if (!player || geom->GetUserData() != player) {
        return false;
    }

    // Must be skinned geometry (excludes rigid weapons, shields, and props)
    const auto& rt = geom->GetGeometryRuntimeData();
    if (!rt.skinInstance) {
        return false;
    }

    // Exclude player skin, face, hair, and eyes
    if (auto* effect = rt.properties[RE::BSGeometry::States::kEffect].get()) {
        if (auto* shader = netimmerse_cast<RE::BSLightingShaderProperty*>(effect)) {
            if (shader->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kFace)) {
                return false;
            }
            if (auto* mat = shader->material) {
                const auto feat = mat->GetFeature();
                if (feat == RE::BSShaderMaterial::Feature::kFaceGen ||
                    feat == RE::BSShaderMaterial::Feature::kFaceGenRGBTint ||
                    feat == RE::BSShaderMaterial::Feature::kHairTint ||
                    feat == RE::BSShaderMaterial::Feature::kEye) {
                    return false;
                }
            }
        }
    }

    return true;
}

void VolumeMaskShader::OnSetupGeometry(RE::BSRenderPass* pass) {
    if (!_loggedFirstHookCall) {
        _loggedFirstHookCall = true;
        logs::info("HookedSetupGeometry first call on render thread (tid={}).", GetCurrentThreadId());
    }

    auto* renderer = RE::BSRenderManager::GetSingleton();
    auto* ctx = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
    if (!ctx || !EnsureBuffersCreated()) {
        return;
    }

    const bool active = _hasActiveState.load(std::memory_order_relaxed);
    if (active && _cbDirty.exchange(false, std::memory_order_acq_rel)) {
        ArmorTearVolumeCBData localCopy{};
        {
            std::scoped_lock lock(_cpuMutex);
            localCopy = _stagedCB;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(_activeBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &localCopy, sizeof(localCopy));
            ctx->Unmap(_activeBuffer.Get(), 0);

            if (!_loggedFirstUpload && localCopy.volumeCount > 0) {
                _loggedFirstUpload = true;
                logs::info("First GPU CB13 upload succeeded (tid={}, volumeCount={}, playerPos=({:.1f},{:.1f},{:.1f}), yaw={:.2f}).",
                           GetCurrentThreadId(), localCopy.volumeCount,
                           localCopy.actorWorldPosYaw[0], localCopy.actorWorldPosYaw[1],
                           localCopy.actorWorldPosYaw[2], localCopy.actorWorldPosYaw[3]);
            }
        }
    }

    const bool useActive = active && IsPlayerArmorGeometry(pass->geometry);
    if (useActive && !_loggedFirstArmorBind) {
        _loggedFirstArmorBind = true;
        const char* geomName = pass->geometry->name.c_str() ? pass->geometry->name.c_str() : "<unnamed>";
        logs::info("First player armor draw bound to active CB13: '{}' (tid={}).", geomName, GetCurrentThreadId());
    }

    ID3D11Buffer* buf = useActive ? _activeBuffer.Get() : _emptyBuffer.Get();
    ctx->PSSetConstantBuffers(kConstantBufferSlot, 1, &buf);
}

}  // namespace ArmorTear
