#pragma once

#include "DamageState.h"

namespace ArmorTear {

/**
 * Runtime visual controller for Phase 1 alpha-threshold tear masking.
 *
 * Designed with an abstraction boundary so Phase 2 Community Shaders
 * 3D volume discard shader parameters can plug in alongside or instead
 * of NiAlphaProperty threshold modulation.
 */
class MaskRenderer {
public:
    static MaskRenderer& GetSingleton();

    void ApplyTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor, const TearState& state);
    void ResetTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor);

private:
    MaskRenderer() = default;
    static void TraverseAndApplyAlpha(RE::NiAVObject* node, std::uint8_t threshold, bool reset);
};

}  // namespace ArmorTear
