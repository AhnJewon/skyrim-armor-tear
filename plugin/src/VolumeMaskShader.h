#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DamageState.h"

#include <atomic>
#include <d3d11.h>
#include <wrl/client.h>

namespace ArmorTear {

// 16-byte aligned GPU constant buffer matching shaders/ArmorTearVolumeMask.hlsl (register b13, CB13[18])
struct alignas(16) ArmorTearVolumeCBData {
    float actorWorldPosYaw[4]{};            // xyz = player true world pos, w = player yaw Z (rad)
    float centerRadius[kMaxTearVolumes][4]{};
    float params[kMaxTearVolumes][4]{};
    std::uint32_t volumeCount = 0;
    float edgeDarkenWidth = 2.2f;
    float edgeDarkenStrength = 0.45f;
    float tearStageNorm = 0.0f;
};

static_assert(sizeof(ArmorTearVolumeCBData) == 18 * 16, "CB13 layout must match ArmorTearVolumeMask.hlsl (18 float4s)");

class VolumeMaskShader {
public:
    static constexpr UINT kConstantBufferSlot = 13;

    static VolumeMaskShader& GetSingleton();

    // Hooks ID3D11DeviceContext::PSSetShader (vtable slot 9) on the game's real D3D11 immediate context.
    // Works with Streamline D3D12 Frame Generation proxy and guarantees all D3D11 calls run on the render thread.
    bool InstallRenderHook();

    // Game-thread only: stages CPU data (zero D3D11 calls here).
    void SetActiveState(const TearState& state);
    void ClearBinding();

    // Render-thread only (invoked from HookedPSSetShader).
    void OnRenderThreadPSSetShader(ID3D11DeviceContext* ctx);

private:
    VolumeMaskShader() = default;
    void StageCPUDataFromGameThread();
    void EnsureTickerStarted();

    using PSSetShaderFn = void(STDMETHODCALLTYPE*)(
        ID3D11DeviceContext*,
        ID3D11PixelShader*,
        ID3D11ClassInstance* const*,
        UINT);
    static void STDMETHODCALLTYPE HookedPSSetShader(
        ID3D11DeviceContext* ctx,
        ID3D11PixelShader* ps,
        ID3D11ClassInstance* const* classInstances,
        UINT numClassInstances);

    static inline PSSetShaderFn _origPSSetShader = nullptr;
    static inline ID3D11DeviceContext* _targetContext = nullptr;

    std::mutex _cpuMutex;
    TearState _activeState{};
    ArmorTearVolumeCBData _stagedCB{};
    bool _hookInstalled = false;
    bool _tickerStarted = false;
    std::atomic<bool> _hasActiveState{ false };
    std::atomic<bool> _taskPending{ false };
    std::atomic<bool> _cbDirty{ true };

    // Render-thread owned D3D11 resources (never touched from game/worker threads)
    Microsoft::WRL::ComPtr<ID3D11Buffer> _buffer;
    bool _loggedFirstHookCall = false;
    bool _loggedBufferInit = false;
    bool _loggedFirstUpload = false;
};

}  // namespace ArmorTear
