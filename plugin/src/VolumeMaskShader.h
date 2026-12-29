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

    // Hooks BSLightingShader & BSUtilityShader SetupGeometry/RestoreGeometry (slots 0x06 / 0x07).
    // - BSUtilityShader: suppresses depth-prepass writes for torn player armor so skin/background behind holes pass Z-test.
    // - BSLightingShader: binds active CB13 + LESS_EQUAL depth write for torn player armor, empty CB13 for everything else.
    bool InstallRenderHook();

    // Game-thread only: stages CPU data (zero D3D11 calls here).
    void SetActiveState(const TearState& state);
    void ClearBinding();

    // Render-thread callbacks
    void OnLightingSetupGeometry(RE::BSRenderPass* pass);
    void OnLightingRestoreGeometry();
    void OnUtilitySetupGeometry(RE::BSRenderPass* pass);
    void OnUtilityRestoreGeometry();

private:
    VolumeMaskShader() = default;
    void StageCPUDataFromGameThread();
    void EnsureTickerStarted();
    bool EnsureRenderResources(ID3D11Device* device);
    static bool IsPlayerArmorGeometry(RE::BSGeometry* geom);

    static void HookedLightingSetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags);
    static void HookedLightingRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags);
    static void HookedUtilitySetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags);
    static void HookedUtilityRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags);

    static inline REL::Relocation<decltype(HookedLightingSetupGeometry)> _origLightingSetup;
    static inline REL::Relocation<decltype(HookedLightingRestoreGeometry)> _origLightingRestore;
    static inline REL::Relocation<decltype(HookedUtilitySetupGeometry)> _origUtilitySetup;
    static inline REL::Relocation<decltype(HookedUtilityRestoreGeometry)> _origUtilityRestore;

    std::mutex _cpuMutex;
    TearState _activeState{};
    ArmorTearVolumeCBData _stagedCB{};
    bool _hookInstalled = false;
    bool _tickerStarted = false;
    std::atomic<bool> _hasActiveState{ false };
    std::atomic<bool> _taskPending{ false };
    std::atomic<bool> _cbDirty{ true };

    // Render-thread owned D3D11 resources (never touched from game/worker threads)
    Microsoft::WRL::ComPtr<ID3D11Buffer> _activeBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _emptyBuffer;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _noDepthWriteDSS;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _armorLightingDSS;

    // Per-draw saved depth-stencil state (render thread only)
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _savedUtilDSS;
    UINT _savedUtilStencilRef = 0;
    bool _utilDepthOverridden = false;

    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _savedLightDSS;
    UINT _savedLightStencilRef = 0;
    bool _lightDepthOverridden = false;

    bool _loggedFirstHookCall = false;
    bool _loggedBufferInit = false;
    bool _loggedFirstUpload = false;
    bool _loggedFirstArmorBind = false;
    bool _loggedFirstDepthSkip = false;
};

}  // namespace ArmorTear
