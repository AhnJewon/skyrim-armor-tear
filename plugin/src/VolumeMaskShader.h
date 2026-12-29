#pragma once

#include "DamageState.h"

#include <d3d11.h>
#include <wrl/client.h>

namespace ArmorTear {

// 16-byte aligned GPU constant buffer matching shaders/ArmorTearVolumeMask.hlsl (register b11)
struct alignas(16) ArmorTearVolumeCBData {
    float centerRadius[kMaxTearVolumes][4]{};
    float params[kMaxTearVolumes][4]{};
    std::uint32_t volumeCount = 0;
    float edgeDarkenWidth = 2.2f;
    float edgeDarkenStrength = 0.45f;
    float tearStageNorm = 0.0f;
};

static_assert(sizeof(ArmorTearVolumeCBData) % 16 == 0, "D3D11 constant buffer must be 16-byte aligned");

class VolumeMaskShader {
public:
    static constexpr UINT kConstantBufferSlot = 11;

    static VolumeMaskShader& GetSingleton();

    bool Initialize();
    void UploadAndBind(const TearState& state);
    void ClearBinding();
    [[nodiscard]] bool IsReady() const noexcept { return _buffer != nullptr; }

private:
    VolumeMaskShader() = default;

    std::mutex _mutex;
    Microsoft::WRL::ComPtr<ID3D11Buffer> _buffer;
    bool _initAttempted = false;
};

}  // namespace ArmorTear
