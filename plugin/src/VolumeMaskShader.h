#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DamageState.h"

#include <atomic>
#include <d3d11.h>
#include <dxgi.h>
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

    // Installs the IDXGISwapChain::Present vtable hook so all D3D11 calls run strictly on the render thread.
    bool InstallPresentHook();

    // Game-thread only: stages CPU data (zero D3D11 calls here).
    void SetActiveState(const TearState& state);
    void ClearBinding();

    // Render-thread only (invoked from HookedPresent): uploads staged CB and binds slot b13.
    void RenderThreadUpdate(IDXGISwapChain* swapChain);

private:
    VolumeMaskShader() = default;
    void StageCPUDataFromGameThread();
    void EnsureTickerStarted();

    using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
    static HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags);
    static inline PresentFn _origPresent = nullptr;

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
    bool _loggedRenderInit = false;
};

}  // namespace ArmorTear
