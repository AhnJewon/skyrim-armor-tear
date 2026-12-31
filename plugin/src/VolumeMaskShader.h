#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DamageState.h"

#include <array>
#include <atomic>
#include <d3d11.h>
#include <wrl/client.h>

namespace ArmorTear {

// 16-byte aligned GPU constant buffer matching shaders/ArmorTearVolumeMask.hlsl (register b13, CB13[20])
struct alignas(16) ArmorTearVolumeCBData {
    float skinToRoot[3][4]{
        { 1.0f, 0.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f, 0.0f }
    };                                      // 3x4 inverse of NiSkinData::rootParentToSkin
    float centerRadius[kMaxTearVolumes][4]{};
    float params[kMaxTearVolumes][4]{};
    std::uint32_t volumeCount = 0;
    float edgeDarkenWidth = 2.2f;
    float edgeDarkenStrength = 0.45f;
    float minClipZ = 66.0f;
};

static_assert(sizeof(ArmorTearVolumeCBData) == 20 * 16, "CB13 layout must match ArmorTearVolumeMask.hlsl (20 float4s)");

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
    static constexpr std::size_t kMaxActiveActors = 16;  // 1 reserved for player + up to 15 concurrent NPCs
    static constexpr RE::FormID kPlayerFormID = 0x14;

    static VolumeMaskShader& GetSingleton();

    // Hooks BSLightingShader & BSUtilityShader SetupGeometry/RestoreGeometry (slots 0x06 / 0x07).
    // Both Lighting.hlsl and Utility.hlsl evaluate the exact same pre-skinned ModelPosition 3D volume
    // discard using CB13, so native DepthFunc (EQUAL) is preserved for opaque armor, alpha-tested
    // fishnets, and alpha-blended sheer fabrics simultaneously — with zero drift and zero 60Hz ticker.
    bool InstallRenderHook();

    // Game-thread only: manages per-actor staging table (zero D3D11 calls here).
    void SetActorState(RE::FormID actorID, const TearState& state);
    void ClearActorBinding(RE::FormID actorID);
    void ClearAllBindings();
    void PruneDisallowedNpcs();

    // Backwards-compatible wrappers
    void SetActiveState(const TearState& state);
    void ClearBinding();

    // Render-thread callbacks
    void OnLightingSetupGeometry(RE::BSRenderPass* pass);
    void OnLightingRestoreGeometry();
    void OnUtilitySetupGeometry(RE::BSRenderPass* pass);
    void OnUtilityRestoreGeometry();

private:
    struct StagedActorSlot {
        bool occupied = false;
        RE::FormID actorFormID = 0;
        std::uint64_t lastTouchedSeq = 0;
        TearState state{};
        ArmorTearVolumeCBData cb{};
        std::uint64_t revision = 0;
    };

    struct RenderActorSlot {
        bool occupied = false;
        RE::FormID actorFormID = 0;
        std::uint64_t revision = 0;
        ArmorTearVolumeCBData baseCB{};
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    };

    VolumeMaskShader() = default;
    static void PopulateCBData(const TearState& state, ArmorTearVolumeCBData& cb);
    void RecomputeActiveFlagLocked();
    bool EnsureRenderResources(ID3D11Device* device);
    void SyncRenderSlotsIfDirty(ID3D11Device* device, ID3D11DeviceContext* ctx);
    int MatchActorArmorSlot(RE::BSGeometry* geom) const;
    ID3D11Buffer* ResolveActiveBufferForGeometry(ID3D11DeviceContext* ctx, RE::BSGeometry* geom, int slotIdx);
    void BindCB13IfNeeded(ID3D11DeviceContext* ctx, ID3D11Buffer* desired);
    void RecordPerfSample(std::int64_t qpcTicks, bool isArmorDraw);
    static bool IsIdentityTransform(const RE::NiTransform& xf);
    static void ComputeInverseTransform3x4(const RE::NiTransform& xf, float out[3][4]);
    static bool Invert4x4(const float m[4][4], float out[4][4]);

    static void HookedLightingSetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags);
    static void HookedLightingRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags);
    static void HookedUtilitySetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags);
    static void HookedUtilityRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags);

    static inline REL::Relocation<decltype(HookedLightingSetupGeometry)> _origLightingSetup;
    static inline REL::Relocation<decltype(HookedLightingRestoreGeometry)> _origLightingRestore;
    static inline REL::Relocation<decltype(HookedUtilitySetupGeometry)> _origUtilitySetup;
    static inline REL::Relocation<decltype(HookedUtilityRestoreGeometry)> _origUtilityRestore;

    std::mutex _cpuMutex;
    std::array<StagedActorSlot, kMaxActiveActors> _stagedSlots{};
    std::uint64_t _touchSeq = 0;
    float _stagedInvWorldToClip[4][4]{};
    bool _hasValidInvMat = false;
    bool _hookInstalled = false;
    std::atomic<bool> _hasActiveState{ false };
    std::atomic<bool> _tableDirty{ false };
    std::atomic<bool> _needsInvMat{ false };

    // Render-thread owned D3D11 resources (never touched from game/worker threads)
    std::array<RenderActorSlot, kMaxActiveActors> _renderSlots{};
    Microsoft::WRL::ComPtr<ID3D11Buffer> _offsetActiveBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _emptyBuffer;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _depthCB;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> _depthTearPS;

    // Cached per-submesh offset state (render thread only)
    int _lastOffsetSlotIdx = -1;
    float _lastOffsetSkinToRoot[3][4]{};
    bool _offsetBufferDirty = true;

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

    bool _loggedBufferInit = false;
    bool _loggedFirstHookCall = false;
    bool _loggedFirstUpload = false;
    bool _loggedFirstArmorBind = false;
    bool _loggedFirstUtilCB13 = false;
    bool _loggedFirstUtilSkip = false;
    bool _loggedFirstDepthPS = false;
    bool _loggedFirstOffsetSubmesh = false;
};

}  // namespace ArmorTear
