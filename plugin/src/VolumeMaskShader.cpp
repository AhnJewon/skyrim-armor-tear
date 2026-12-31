#include "VolumeMaskShader.h"

#include "Config.h"
#include "RE/B/BSRenderManager.h"
#include "RE/N/NiSkinData.h"
#include "RE/N/NiSkinInstance.h"

#include <chrono>
#include <cmath>
#include <d3dcompiler.h>
#include <thread>
#include <Windows.h>

namespace ArmorTear {

namespace {

// Tiny SV_Position-only depth-prepass pixel shader.
// Reconstructs true Skyrim world position from SV_Position + invWorldToClip,
// then runs the exact same 3D volume tear discard (+0.20 unit margin to prevent cyan rim).
constexpr const char* kDepthTearHLSL = R"(
#define ARMOR_TEAR_MAX_VOLUMES 8

cbuffer DepthTearCB : register(b12)
{
    row_major float4x4 g_InvWorldToClip;
    float4 g_ViewportParams; // xy = topLeft, zw = 1/width, 1/height
};

cbuffer ArmorTearVolumeCB : register(b13)
{
    float4 g_SkinToRoot[3];
    float4 g_TearCenterRadius[ARMOR_TEAR_MAX_VOLUMES];
    float4 g_TearParams[ARMOR_TEAR_MAX_VOLUMES];
    uint   g_TearVolumeCount;
    float  g_EdgeDarkenWidth;
    float  g_EdgeDarkenStrength;
    float  g_MinClipZ;
};

float ArmorTearHash31(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float ArmorTearNoise3D(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);

    float n000 = ArmorTearHash31(i + float3(0, 0, 0));
    float n100 = ArmorTearHash31(i + float3(1, 0, 0));
    float n010 = ArmorTearHash31(i + float3(0, 1, 0));
    float n110 = ArmorTearHash31(i + float3(1, 1, 0));
    float n001 = ArmorTearHash31(i + float3(0, 0, 1));
    float n101 = ArmorTearHash31(i + float3(1, 0, 1));
    float n011 = ArmorTearHash31(i + float3(0, 1, 1));
    float n111 = ArmorTearHash31(i + float3(1, 1, 1));

    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    float nxy0 = lerp(nx00, nx10, f.y);
    float nxy1 = lerp(nx01, nx11, f.y);
    return lerp(nxy0, nxy1, f.z);
}

void main(float4 svPos : SV_Position)
{
    if (g_TearVolumeCount == 0)
    {
        return;
    }

    float2 uv = (svPos.xy - g_ViewportParams.xy) * g_ViewportParams.zw;
    float4 ndc = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, svPos.z, 1.0);
    float4 worldH = mul(g_InvWorldToClip, ndc);
    if (abs(worldH.w) < 1e-6)
    {
        return;
    }
    float3 localPos = worldH.xyz / worldH.w;

    [unroll]
    for (uint i = 0; i < ARMOR_TEAR_MAX_VOLUMES; ++i)
    {
        if (i >= g_TearVolumeCount)
        {
            break;
        }
        float3 center = g_TearCenterRadius[i].xyz;
        float  radius = g_TearCenterRadius[i].w + 0.20; // Tiny margin prevents cyan border
        float  jagged = g_TearParams[i].x;
        float  seed   = g_TearParams[i].z;

        float dist = length(localPos - center);
        float n1 = ArmorTearNoise3D(localPos * 0.45 + seed);
        float n2 = ArmorTearNoise3D(localPos * 1.60 - seed * 0.7);
        float noiseOffset = ((n1 * 0.65 + n2 * 0.35) - 0.5) * 2.0 * jagged * radius * 0.45;
        if (dist + noiseOffset < radius)
        {
            discard;
        }
    }
}
)";

}  // namespace

VolumeMaskShader& VolumeMaskShader::GetSingleton() {
    static VolumeMaskShader instance;
    return instance;
}

bool VolumeMaskShader::Invert4x4(const float m[4][4], float out[4][4]) {
    double a[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            a[r][c] = m[r][c];
            a[r][c + 4] = (r == c) ? 1.0 : 0.0;
        }
    }

    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        double best = std::fabs(a[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            if (std::fabs(a[r][col]) > best) {
                best = std::fabs(a[r][col]);
                pivot = r;
            }
        }
        if (best < 1e-12) {
            return false;
        }
        if (pivot != col) {
            for (int c = 0; c < 8; ++c) {
                std::swap(a[col][c], a[pivot][c]);
            }
        }
        const double diag = a[col][col];
        for (int c = 0; c < 8; ++c) {
            a[col][c] /= diag;
        }
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double factor = a[r][col];
            for (int c = 0; c < 8; ++c) {
                a[r][c] -= factor * a[col][c];
            }
        }
    }

    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r][c] = static_cast<float>(a[r][c + 4]);
        }
    }
    return true;
}

void VolumeMaskShader::HookedLightingSetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags) {
    _origLightingSetup(self, pass, flags);
    if (pass) {
        if (Config::GetSingleton().GetSettings().enableVolumeShader) {
            GetSingleton().OnLightingSetupGeometry(pass);
        } else {
            auto& s = GetSingleton();
            if (s._boundCB13 != nullptr && s._boundCB13 != s._emptyBuffer.Get()) {
                if (auto* r = RE::BSRenderManager::GetSingleton()) {
                    if (auto* ctx = reinterpret_cast<ID3D11DeviceContext*>(r->GetRuntimeData().context)) {
                        s.BindCB13IfNeeded(ctx, s._emptyBuffer.Get());
                    }
                }
            }
        }
    }
}

void VolumeMaskShader::HookedLightingRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags) {
    GetSingleton().OnLightingRestoreGeometry();
    _origLightingRestore(self, pass, renderFlags);
}

void VolumeMaskShader::HookedUtilitySetupGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t flags) {
    _origUtilitySetup(self, pass, flags);
    if (pass && Config::GetSingleton().GetSettings().enableVolumeShader) {
        GetSingleton().OnUtilitySetupGeometry(pass);
    }
}

void VolumeMaskShader::HookedUtilityRestoreGeometry(RE::BSShader* self, RE::BSRenderPass* pass, std::uint32_t renderFlags) {
    GetSingleton().OnUtilityRestoreGeometry();
    _origUtilityRestore(self, pass, renderFlags);
}

bool VolumeMaskShader::InstallRenderHook() {
    std::scoped_lock lock(_cpuMutex);
    if (_hookInstalled) {
        return true;
    }

    REL::Relocation<std::uintptr_t> lightingVtbl{ RE::VTABLE_BSLightingShader[0] };
    _origLightingSetup = lightingVtbl.write_vfunc(0x06, HookedLightingSetupGeometry);
    _origLightingRestore = lightingVtbl.write_vfunc(0x07, HookedLightingRestoreGeometry);

    REL::Relocation<std::uintptr_t> utilityVtbl{ RE::VTABLE_BSUtilityShader[0] };
    _origUtilitySetup = utilityVtbl.write_vfunc(0x06, HookedUtilitySetupGeometry);
    _origUtilityRestore = utilityVtbl.write_vfunc(0x07, HookedUtilityRestoreGeometry);

    _hookInstalled = true;
    logs::info("Installed BSLightingShader & BSUtilityShader Setup/RestoreGeometry hooks (CB b{}, game tid={}).",
               kConstantBufferSlot, GetCurrentThreadId());
    return true;
}

void VolumeMaskShader::StageCPUDataFromGameThread() {
    const auto& cfg = Config::GetSingleton().GetSettings();
    ArmorTearVolumeCBData cb{};
    float invMat[4][4]{};
    bool invOk = false;

    const bool active = _hasActiveState.load(std::memory_order_relaxed);
    if (active && _needsInvMat.load(std::memory_order_relaxed)) {
        if (auto* cam = RE::Main::WorldRootCamera()) {
            invOk = Invert4x4(cam->GetRuntimeData().worldToCam, invMat);
        }
    }

    bool changed = false;
    {
        std::scoped_lock lock(_cpuMutex);
        if (active) {
            // Identity skinToRoot matrix (overridden per-draw only on offset submeshes).
            cb.skinToRoot[0][0] = 1.0f; cb.skinToRoot[0][1] = 0.0f; cb.skinToRoot[0][2] = 0.0f; cb.skinToRoot[0][3] = 0.0f;
            cb.skinToRoot[1][0] = 0.0f; cb.skinToRoot[1][1] = 1.0f; cb.skinToRoot[1][2] = 0.0f; cb.skinToRoot[1][3] = 0.0f;
            cb.skinToRoot[2][0] = 0.0f; cb.skinToRoot[2][1] = 0.0f; cb.skinToRoot[2][2] = 1.0f; cb.skinToRoot[2][3] = 0.0f;

            // Pre-skinned ModelPosition mode: store bind-pose coordinates directly.
            // Lighting.hlsl & Utility.hlsl discard in model space, so tears stay locked
            // 0.0mm to vertices during walk/run/combat/crouch/HDT-SMP with zero 60Hz updates!
            cb.volumeCount = static_cast<std::uint32_t>((std::min)(_activeState.volumes.size(), kMaxTearVolumes));
            cb.edgeDarkenWidth = cfg.edgeDarkenWidth;
            cb.edgeDarkenStrength = cfg.edgeDarkenStrength;
            cb.minClipZ = (std::min)(cfg.minTearHeightZ, cfg.maxTearHeightZ);

            for (std::uint32_t i = 0; i < cb.volumeCount; ++i) {
                const auto& v = _activeState.volumes[i];
                cb.centerRadius[i][0] = v.localX;
                cb.centerRadius[i][1] = v.localY;
                cb.centerRadius[i][2] = v.localZ;
                cb.centerRadius[i][3] = v.radius;
                cb.params[i][0] = v.jaggedness;
                cb.params[i][1] = v.patternId;
                cb.params[i][2] = v.seed;
                cb.params[i][3] = v.slashAngle;
            }
        }
        if (std::memcmp(&_stagedCB, &cb, sizeof(cb)) != 0) {
            _stagedCB = cb;
            changed = true;
        }
        if (invOk) {
            std::memcpy(_stagedInvWorldToClip, invMat, sizeof(invMat));
            _hasValidInvMat = true;
        }
    }
    if (changed) {
        _cbDirty.store(true, std::memory_order_release);
    }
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

bool VolumeMaskShader::EnsureRenderResources(ID3D11Device* device) {
    if (_activeBuffer && _offsetActiveBuffer && _emptyBuffer && _depthCB && _depthTearPS) {
        return true;
    }
    if (!device) {
        return false;
    }

    if (!_activeBuffer) {
        D3D11_BUFFER_DESC dynDesc{};
        dynDesc.ByteWidth = sizeof(ArmorTearVolumeCBData);
        dynDesc.Usage = D3D11_USAGE_DYNAMIC;
        dynDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        dynDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&dynDesc, nullptr, _activeBuffer.GetAddressOf()))) {
            return false;
        }
    }

    if (!_offsetActiveBuffer) {
        D3D11_BUFFER_DESC dynDesc{};
        dynDesc.ByteWidth = sizeof(ArmorTearVolumeCBData);
        dynDesc.Usage = D3D11_USAGE_DYNAMIC;
        dynDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        dynDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&dynDesc, nullptr, _offsetActiveBuffer.GetAddressOf()))) {
            return false;
        }
    }

    if (!_emptyBuffer) {
        ArmorTearVolumeCBData zeroData{};
        D3D11_BUFFER_DESC immDesc{};
        immDesc.ByteWidth = sizeof(ArmorTearVolumeCBData);
        immDesc.Usage = D3D11_USAGE_IMMUTABLE;
        immDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem = &zeroData;
        if (FAILED(device->CreateBuffer(&immDesc, &initData, _emptyBuffer.GetAddressOf()))) {
            return false;
        }
    }

    if (!_depthCB) {
        D3D11_BUFFER_DESC dDesc{};
        dDesc.ByteWidth = sizeof(DepthTearCBData);
        dDesc.Usage = D3D11_USAGE_DYNAMIC;
        dDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        dDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&dDesc, nullptr, _depthCB.GetAddressOf()))) {
            return false;
        }
    }

    if (!_depthTearPS) {
        Microsoft::WRL::ComPtr<ID3DBlob> psBlob;
        Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
        const HRESULT hr = D3DCompile(
            kDepthTearHLSL,
            std::strlen(kDepthTearHLSL),
            "ArmorTearDepthPS.hlsl",
            nullptr,
            nullptr,
            "main",
            "ps_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3,
            0,
            psBlob.GetAddressOf(),
            errBlob.GetAddressOf());
        if (FAILED(hr) || !psBlob) {
            if (errBlob) {
                logs::error("ArmorTearDepthPS compile error: {}", static_cast<const char*>(errBlob->GetBufferPointer()));
            }
            return false;
        }
        if (FAILED(device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, _depthTearPS.GetAddressOf()))) {
            return false;
        }
    }

    if (!_loggedBufferInit) {
        _loggedBufferInit = true;
        logs::info("Created CB13 buffers + runtime ArmorTearDepthPS on render thread (tid={}).", GetCurrentThreadId());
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

    const auto& rt = geom->GetGeometryRuntimeData();
    if (!rt.skinInstance) {
        return false;
    }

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

    // Phase 4: Respect per-slot tear toggles (Body / Hands / Feet / Head) via player's BipedAnim
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (auto biped = player->GetBiped()) {
        auto matchesSlot = [&](RE::BIPED_OBJECT slot) -> bool {
            const auto* slotObj = biped->objects[slot].partClone.get();
            if (!slotObj) {
                return false;
            }
            for (const RE::NiAVObject* cur = geom; cur; cur = cur->parent) {
                if (cur == slotObj) {
                    return true;
                }
            }
            return false;
        };

        if (matchesSlot(RE::BIPED_OBJECT::kFeet) || matchesSlot(RE::BIPED_OBJECT::kCalves)) {
            return cfg.tearFeet;
        }
        if (matchesSlot(RE::BIPED_OBJECT::kHands) || matchesSlot(RE::BIPED_OBJECT::kForearms)) {
            return cfg.tearHands;
        }
        if (matchesSlot(RE::BIPED_OBJECT::kHead) || matchesSlot(RE::BIPED_OBJECT::kHair) ||
            matchesSlot(RE::BIPED_OBJECT::kCirclet) || matchesSlot(RE::BIPED_OBJECT::kLongHair)) {
            return cfg.tearHead;
        }
        if (matchesSlot(RE::BIPED_OBJECT::kBody)) {
            return cfg.tearBody;
        }
    }

    return cfg.tearBody;
}

void VolumeMaskShader::BindCB13IfNeeded(ID3D11DeviceContext* ctx, ID3D11Buffer* desired) {
    if (_boundCB13 != desired) {
        ctx->PSSetConstantBuffers(kConstantBufferSlot, 1, &desired);
        _boundCB13 = desired;
        ++_perfCB13Binds;
    }
}

void VolumeMaskShader::RecordPerfSample(std::int64_t qpcTicks, bool isArmorDraw) {
    _perfAccumTicks += qpcTicks;
    ++_perfTotalHooks;
    if (isArmorDraw) {
        ++_perfArmorDraws;
    }

    if (_perfQpcFreq == 0) {
        LARGE_INTEGER freq{}, now{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&now);
        _perfQpcFreq = freq.QuadPart > 0 ? freq.QuadPart : 1;
        _perfWindowStartQpc = now.QuadPart;
        return;
    }

    // Check window expiry only every 1024 hook calls to keep profiler cost negligible
    if ((_perfTotalHooks & 1023u) != 0) {
        return;
    }

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double elapsedSec = static_cast<double>(now.QuadPart - _perfWindowStartQpc) / static_cast<double>(_perfQpcFreq);
    if (elapsedSec >= 10.0) {
        const double totalMs = (static_cast<double>(_perfAccumTicks) * 1000.0) / static_cast<double>(_perfQpcFreq);
        const double msPerSec = totalMs / elapsedSec;
        const double usPerFrame60 = (msPerSec * 1000.0) / 60.0;
        const double hooksPerSec = static_cast<double>(_perfTotalHooks) / elapsedSec;
        const double armorPerSec = static_cast<double>(_perfArmorDraws) / elapsedSec;
        const double bindsPerSec = static_cast<double>(_perfCB13Binds) / elapsedSec;
        const double uploadsPerSec = static_cast<double>(_perfGpuUploads) / elapsedSec;
        const double skipPct = _perfTotalHooks > 0
            ? (1.0 - static_cast<double>(_perfCB13Binds) / static_cast<double>(_perfTotalHooks)) * 100.0
            : 100.0;

        if (Config::GetSingleton().GetSettings().logPerfStats) {
            logs::info("[Perf {:.1f}s] active={}, hooks={:.0f}/s, armorDraws={:.0f}/s, cb13Binds={:.0f}/s ({:.1f}% skipped), gpuUploads={:.1f}/s, cpu={:.3f} ms/s ({:.2f} us/frame@60fps)",
                       elapsedSec, _hasActiveState.load(std::memory_order_relaxed),
                       hooksPerSec, armorPerSec, bindsPerSec, skipPct, uploadsPerSec, msPerSec, usPerFrame60);
        }

        _perfWindowStartQpc = now.QuadPart;
        _perfAccumTicks = 0;
        _perfTotalHooks = 0;
        _perfArmorDraws = 0;
        _perfCB13Binds = 0;
        _perfGpuUploads = 0;
    }
}

bool VolumeMaskShader::IsIdentityTransform(const RE::NiTransform& xf) {
    constexpr float kEps = 1e-3f;
    if (std::fabs(xf.translate.x) > kEps ||
        std::fabs(xf.translate.y) > kEps ||
        std::fabs(xf.translate.z) > kEps ||
        std::fabs(xf.scale - 1.0f) > kEps) {
        return false;
    }
    const auto& r = xf.rotate.entry;
    return std::fabs(r[0][0] - 1.0f) <= kEps && std::fabs(r[0][1]) <= kEps && std::fabs(r[0][2]) <= kEps &&
           std::fabs(r[1][0]) <= kEps && std::fabs(r[1][1] - 1.0f) <= kEps && std::fabs(r[1][2]) <= kEps &&
           std::fabs(r[2][0]) <= kEps && std::fabs(r[2][1]) <= kEps && std::fabs(r[2][2] - 1.0f) <= kEps;
}

void VolumeMaskShader::ComputeInverseTransform3x4(const RE::NiTransform& xf, float out[3][4]) {
    const auto& R = xf.rotate.entry;
    const auto& t = xf.translate;
    const float safeScale = (std::fabs(xf.scale) > 1e-5f) ? xf.scale : 1.0f;
    const float invS = 1.0f / safeScale;

    for (int r = 0; r < 3; ++r) {
        out[r][0] = R[0][r] * invS;
        out[r][1] = R[1][r] * invS;
        out[r][2] = R[2][r] * invS;
        out[r][3] = -(out[r][0] * t.x + out[r][1] * t.y + out[r][2] * t.z);
    }
}

ID3D11Buffer* VolumeMaskShader::ResolveActiveBufferForGeometry(ID3D11DeviceContext* ctx, RE::BSGeometry* geom) {
    if (!geom) {
        return _activeBuffer.Get();
    }
    const auto& rt = geom->GetGeometryRuntimeData();
    const auto* skinInst = rt.skinInstance.get();
    const auto* skinData = skinInst ? skinInst->skinData.get() : nullptr;
    if (!skinData || IsIdentityTransform(skinData->rootParentToSkin)) {
        return _activeBuffer.Get();
    }

    float inv3x4[3][4]{};
    ComputeInverseTransform3x4(skinData->rootParentToSkin, inv3x4);

    if (_offsetBufferDirty || std::memcmp(inv3x4, _lastOffsetSkinToRoot, sizeof(inv3x4)) != 0) {
        ArmorTearVolumeCBData offsetCB = _lastUploadedBaseCB;
        std::memcpy(offsetCB.skinToRoot, inv3x4, sizeof(inv3x4));

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(_offsetActiveBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &offsetCB, sizeof(offsetCB));
            ctx->Unmap(_offsetActiveBuffer.Get(), 0);
            std::memcpy(_lastOffsetSkinToRoot, inv3x4, sizeof(inv3x4));
            _offsetBufferDirty = false;
            ++_perfGpuUploads;

            if (!_loggedFirstOffsetSubmesh) {
                _loggedFirstOffsetSubmesh = true;
                const auto& xf = skinData->rootParentToSkin;
                const char* geomName = geom->name.c_str() ? geom->name.c_str() : "<unnamed>";
                logs::info("Applied NiSkinData::rootParentToSkin inverse for offset submesh '{}' (trans=({:.1f},{:.1f},{:.1f}), scale={:.2f}).",
                           geomName, xf.translate.x, xf.translate.y, xf.translate.z, xf.scale);
            }
        } else {
            return _activeBuffer.Get();
        }
    }

    return _offsetActiveBuffer.Get();
}

void VolumeMaskShader::OnUtilitySetupGeometry(RE::BSRenderPass* pass) {
    if (!pass) {
        return;
    }

    const bool active = _hasActiveState.load(std::memory_order_relaxed);
    if (!active && _boundCB13 != nullptr && _boundCB13 == _emptyBuffer.Get()) {
        RecordPerfSample(0, false);
        return;
    }

    LARGE_INTEGER t0{}, t1{};
    QueryPerformanceCounter(&t0);

    auto* renderer = RE::BSRenderManager::GetSingleton();
    auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
    auto* ctx = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
    if (!device || !ctx || !EnsureRenderResources(device)) {
        return;
    }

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
            _lastUploadedBaseCB = localCopy;
            _offsetBufferDirty = true;
            ++_perfGpuUploads;
        } else {
            _cbDirty.store(true, std::memory_order_release);
        }
    }

    const bool useActive = active && IsPlayerArmorGeometry(pass->geometry);

    // State-tracked CB13 bind: skips redundant PSSetConstantBuffers on thousands of non-armor draws
    BindCB13IfNeeded(ctx, useActive ? ResolveActiveBufferForGeometry(ctx, pass->geometry) : _emptyBuffer.Get());

    if (!useActive) {
        QueryPerformanceCounter(&t1);
        RecordPerfSample(t1.QuadPart - t0.QuadPart, false);
        return;
    }

    ctx->PSGetShader(_savedUtilPS.ReleaseAndGetAddressOf(), nullptr, nullptr);
    const bool hasExistingPS = (_savedUtilPS != nullptr);

    if (hasExistingPS) {
        // Patched Utility.hlsl PS is already bound (RENDER_DEPTH / ALPHA_TEST) and reads CB13 directly.
        _savedUtilPS.Reset();
        if (!_loggedFirstUtilCB13) {
            _loggedFirstUtilCB13 = true;
            D3D11_VIEWPORT vp{};
            UINT numVP = 1;
            ctx->RSGetViewports(&numVP, &vp);
            logs::info("Bound CB13 to existing Utility.hlsl PS on player armor (passEnum=0x{:X}, vp={}x{}, tid={}).",
                       pass->passEnum, static_cast<int>(vp.Width), static_cast<int>(vp.Height), GetCurrentThreadId());
        }
        QueryPerformanceCounter(&t1);
        RecordPerfSample(t1.QuadPart - t0.QuadPart, true);
        return;
    }

    D3D11_VIEWPORT vp{};
    UINT numVP = 1;
    ctx->RSGetViewports(&numVP, &vp);
    const bool isSquareOrInvalid = (numVP == 0 || vp.Width < 64.0f || vp.Height < 64.0f || std::fabs(vp.Width - vp.Height) < 2.0f);

    if (isSquareOrInvalid) {
        if (!_loggedFirstUtilSkip) {
            _loggedFirstUtilSkip = true;
            logs::info("Skipped null-PS depth override on square/shadow viewport (passEnum=0x{:X}, vp={}x{}, numVP={}).",
                       pass->passEnum, static_cast<int>(vp.Width), static_cast<int>(vp.Height), numVP);
        }
        QueryPerformanceCounter(&t1);
        RecordPerfSample(t1.QuadPart - t0.QuadPart, true);
        return;
    }

    // Lazily enable worldToCam inversion only if null-PS depth path is ever hit
    _needsInvMat.store(true, std::memory_order_relaxed);

    DepthTearCBData depthData{};
    ArmorTearVolumeCBData volCopy{};
    bool matOk = false;
    {
        std::scoped_lock lock(_cpuMutex);
        matOk = _hasValidInvMat;
        if (matOk) {
            std::memcpy(depthData.invWorldToClip, _stagedInvWorldToClip, sizeof(depthData.invWorldToClip));
        }
        volCopy = _stagedCB;
    }
    if (!matOk || volCopy.volumeCount == 0) {
        QueryPerformanceCounter(&t1);
        RecordPerfSample(t1.QuadPart - t0.QuadPart, true);
        return;
    }

    depthData.viewportParams[0] = vp.TopLeftX;
    depthData.viewportParams[1] = vp.TopLeftY;
    depthData.viewportParams[2] = 1.0f / vp.Width;
    depthData.viewportParams[3] = 1.0f / vp.Height;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(_depthCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &depthData, sizeof(depthData));
        ctx->Unmap(_depthCB.Get(), 0);
    }

    ctx->PSGetConstantBuffers(kDepthCBSlot, 1, _savedUtilCB12.ReleaseAndGetAddressOf());
    ID3D11Buffer* dcb = _depthCB.Get();
    ctx->PSSetConstantBuffers(kDepthCBSlot, 1, &dcb);
    ctx->PSSetShader(_depthTearPS.Get(), nullptr, 0);
    _utilPSOverridden = true;

    if (!_loggedFirstDepthPS) {
        _loggedFirstDepthPS = true;
        logs::info("Bound ArmorTearDepthPS fallback on null-PS camera depth prepass (passEnum=0x{:X}, vp={}x{}, tid={}).",
                   pass->passEnum, static_cast<int>(vp.Width), static_cast<int>(vp.Height), GetCurrentThreadId());
    }
    QueryPerformanceCounter(&t1);
    RecordPerfSample(t1.QuadPart - t0.QuadPart, true);
}

void VolumeMaskShader::OnUtilityRestoreGeometry() {
    if (!_utilPSOverridden) {
        return;
    }
    _utilPSOverridden = false;
    auto* renderer = RE::BSRenderManager::GetSingleton();
    if (auto* ctx = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr) {
        ctx->PSSetShader(_savedUtilPS.Get(), nullptr, 0);
        ID3D11Buffer* prev12 = _savedUtilCB12.Get();
        ctx->PSSetConstantBuffers(kDepthCBSlot, 1, &prev12);
    }
    _savedUtilPS.Reset();
    _savedUtilCB12.Reset();
}

void VolumeMaskShader::OnLightingSetupGeometry(RE::BSRenderPass* pass) {
    if (!_loggedFirstHookCall) {
        _loggedFirstHookCall = true;
        logs::info("HookedLightingSetupGeometry first call on render thread (tid={}).", GetCurrentThreadId());
    }

    const bool active = _hasActiveState.load(std::memory_order_relaxed);
    if (!active && _boundCB13 != nullptr && _boundCB13 == _emptyBuffer.Get()) {
        RecordPerfSample(0, false);
        return;
    }

    LARGE_INTEGER t0{}, t1{};
    QueryPerformanceCounter(&t0);

    auto* renderer = RE::BSRenderManager::GetSingleton();
    auto* device = renderer ? reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder) : nullptr;
    auto* ctx = renderer ? reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context) : nullptr;
    if (!device || !ctx || !EnsureRenderResources(device)) {
        return;
    }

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
            _lastUploadedBaseCB = localCopy;
            _offsetBufferDirty = true;
            ++_perfGpuUploads;

            if (!_loggedFirstUpload && localCopy.volumeCount > 0) {
                _loggedFirstUpload = true;
                logs::info("First GPU CB13 upload succeeded (tid={}, volumeCount={}, minClipZ={:.1f}).",
                           GetCurrentThreadId(), localCopy.volumeCount, localCopy.minClipZ);
            }
        } else {
            _cbDirty.store(true, std::memory_order_release);
        }
    }

    const bool useActive = active && IsPlayerArmorGeometry(pass->geometry);
    if (useActive && !_loggedFirstArmorBind) {
        _loggedFirstArmorBind = true;
        const char* geomName = pass->geometry->name.c_str() ? pass->geometry->name.c_str() : "<unnamed>";
        logs::info("First player armor draw bound to active CB13 (native depth): '{}' (tid={}).",
                   geomName, GetCurrentThreadId());
    }

    BindCB13IfNeeded(ctx, useActive ? ResolveActiveBufferForGeometry(ctx, pass->geometry) : _emptyBuffer.Get());

    QueryPerformanceCounter(&t1);
    RecordPerfSample(t1.QuadPart - t0.QuadPart, useActive);
}

void VolumeMaskShader::OnLightingRestoreGeometry() {
    // Native DepthStencilState is preserved untouched for opaque, alpha-tested, and alpha-blended meshes.
}

}  // namespace ArmorTear
