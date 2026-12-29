#include "VolumeMaskShader.h"

#include "Config.h"
#include "RE/R/Renderer.h"

namespace ArmorTear {

VolumeMaskShader& VolumeMaskShader::GetSingleton() {
    static VolumeMaskShader instance;
    return instance;
}

bool VolumeMaskShader::Initialize() {
    std::scoped_lock lock(_mutex);
    if (_buffer) {
        return true;
    }
    if (_initAttempted) {
        return false;
    }
    _initAttempted = true;

    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer) {
        logs::warn("BSGraphics::Renderer unavailable; deferring VolumeMaskShader init.");
        _initAttempted = false;
        return false;
    }

    auto* device = reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder);
    if (!device) {
        logs::warn("D3D11Device pointer unavailable; VolumeMaskShader disabled.");
        return false;
    }

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(ArmorTearVolumeCBData);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    const HRESULT hr = device->CreateBuffer(&desc, nullptr, _buffer.GetAddressOf());
    if (FAILED(hr)) {
        logs::error("Failed to create ArmorTearVolumeCB D3D11 buffer (HRESULT=0x{:08X}).", static_cast<std::uint32_t>(hr));
        return false;
    }

    logs::info("Initialized Phase 3 VolumeMaskShader D3D11 constant buffer (slot b{}).", kConstantBufferSlot);
    return true;
}

void VolumeMaskShader::UploadAndBind(const TearState& state) {
    const auto& cfg = Config::GetSingleton().GetSettings();
    if (!cfg.enableVolumeShader) {
        return;
    }
    if (!_buffer && !Initialize()) {
        return;
    }

    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer) {
        return;
    }
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!context) {
        return;
    }

    ArmorTearVolumeCBData cb{};
    cb.volumeCount = static_cast<std::uint32_t>((std::min)(state.volumes.size(), kMaxTearVolumes));
    cb.edgeDarkenWidth = cfg.edgeDarkenWidth;
    cb.edgeDarkenStrength = cfg.edgeDarkenStrength;
    cb.tearStageNorm = std::clamp(static_cast<float>(state.stage) / 4.0f, 0.0f, 1.0f);

    for (std::uint32_t i = 0; i < cb.volumeCount; ++i) {
        const auto& v = state.volumes[i];
        cb.centerRadius[i][0] = v.localX;
        cb.centerRadius[i][1] = v.localY;
        cb.centerRadius[i][2] = v.localZ;
        cb.centerRadius[i][3] = v.radius;
        cb.params[i][0] = v.jaggedness;
        cb.params[i][1] = cb.tearStageNorm;
        cb.params[i][2] = v.seed;
        cb.params[i][3] = 0.0f;
    }

    std::scoped_lock lock(_mutex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &cb, sizeof(cb));
        context->Unmap(_buffer.Get(), 0);
        ID3D11Buffer* raw = _buffer.Get();
        context->PSSetConstantBuffers(kConstantBufferSlot, 1, &raw);
    }
}

void VolumeMaskShader::ClearBinding() {
    if (!_buffer) {
        return;
    }
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer) {
        return;
    }
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!context) {
        return;
    }

    ArmorTearVolumeCBData empty{};
    std::scoped_lock lock(_mutex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(_buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &empty, sizeof(empty));
        context->Unmap(_buffer.Get(), 0);
        ID3D11Buffer* raw = _buffer.Get();
        context->PSSetConstantBuffers(kConstantBufferSlot, 1, &raw);
    }
}

}  // namespace ArmorTear
