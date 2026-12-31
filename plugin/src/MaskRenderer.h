#pragma once

#include "DamageState.h"

namespace ArmorTear {

/**
 * Runtime visual controller for Community Shaders 3D volume discard tear masking.
 */
class MaskRenderer {
public:
    static MaskRenderer& GetSingleton();

    void ApplyTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor, const TearState& state);
    void ResetTearVisual(RE::Actor* actor, RE::TESObjectARMO* armor);

private:
    MaskRenderer() = default;
};

}  // namespace ArmorTear
