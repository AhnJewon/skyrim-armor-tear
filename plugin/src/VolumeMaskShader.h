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
    float minClipZ = 62.0f;
};

static_assert(sizeof(ArmorTearVolumeCBData) == 18 * 16, "CB13 layout must match ArmorTearVolumeMask.hlsl (18 float4s)");

// 16-byte aligned GPU constant buffer for depth-prepass tear PS (register b12)
struct alignas(16) DepthTearCBData {
    float invWorldToClip[4][4]{};           // Inverse of NiCamera::worldToCam (clip -> true Skyrim world)
    float viewportParams[4]{};              // xy = topLeft, zw = 1/width, 1/height
};

static_assert(sizeof(DepthTearCBData) == 5 * 16, "DepthTearCB must be 16-byte aligned");

class VolumeMaskShader {
public:
    static constexpr UINT kConstantBufferSlot = 13;
    static constexpr UINT kDepthCBSlot = 12;

    static VolumeMaskShader& GetSingleton();

    // Hooks BSLightingShader & BSUtilityShader SetupGeometry/RestoreGeometry (slots 0x06 / 0x07).
    // - BSUtilityShader (camera depth prepass only, skipping shadow maps): binds a tiny SV_Position-only
    //   depth-tear pixel shader so intact armor writes normal Z-depth (preserving AO/shadows/color!)
    //   while torn pixels discard depth so skin/background behind holes pass Z-test cleanly.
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
    void BindCB13IfNeeded(ID3D11DeviceContext* ctx, ID3D11Buffer* desired);
    void RecordPerfSample(std::int64_t qpcTicks, bool isArmorDraw);
    static bool Invert4x4(const float m[4][4], float out[4][4]);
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
    float _stagedInvWorldToClip[4][4]{};
    bool _hasValidInvMat = false;
    bool _hookInstalled = false;
    bool _tickerStarted = false;
    std::atomic<bool> _hasActiveState{ false };
    std::atomic<bool> _taskPending{ false };
    std::atomic<bool> _cbDirty{ true };
    std::atomic<bool> _needsInvMat{ false };

    // Render-thread owned D3D11 resources (never touched from game/worker threads)
    Microsoft::WRL::ComPtr<ID3D11Buffer> _activeBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _emptyBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _depthCB;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> _depthTearPS;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _armorLightingDSS;

    // Render-thread state-tracking cache & lightweight QPC profiler
    ID3D11Buffer* _boundCB13 = nullptr;
    std::int64_t _perfWindowStartQpc = 0;
    std::int64_t _perfQpcFreq = 0;
    std::int64_t _perfAccumTicks = 0;
    std::uint64_t _perfTotalHooks = 0;
    std::uint64_t _perfArmorDraws = 0;
    std::uint64_t _perfCB13Binds = 0;
    std::uint64_t _perfGpuUploads = 0;

    // Per-draw saved state (render thread only)
    Microsoft::WRL::ComPtr<ID3D11PixelShader> _savedUtilPS;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _savedUtilCB12;
    bool _utilPSOverridden = false;

    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _savedLightDSS;
    UINT _savedLightStencilRef = 0;
    bool _lightDepthOverridden = false;

    bool _loggedFirstHookCall = false;
    bool _loggedBufferInit = false;
    bool _loggedFirstUpload = false;
    bool _loggedFirstArmorBind = false;
    bool _loggedFirstDepthPS = false;
    bool _loggedFirstUtilCB13 = false;
    bool _loggedFirstUtilSkip = false;
};

}  // namespace ArmorTear
