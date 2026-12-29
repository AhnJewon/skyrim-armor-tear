#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DamageState.h"

#include <atomic>
#include <d3d11.h>
#include <thread>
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

    bool Initialize();
    void SetActiveState(const TearState& state);
    void ClearBinding();
    [[nodiscard]] bool IsReady() const noexcept { return _buffer != nullptr; }

private:
    VolumeMaskShader() = default;
    void UploadCurrentFrame();
    void EnsureTickerStarted();

    std::mutex _mutex;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _buffer;
    bool _initAttempted = false;
    bool _tickerStarted = false;
    std::atomic<bool> _hasActiveState{ false };
    std::atomic<bool> _taskPending{ false };
    TearState _activeState{};
};

}  // namespace ArmorTear
