#pragma once

namespace ArmorTear {

class HitTracker :
    public RE::BSTEventSink<RE::TESHitEvent>,
    public RE::BSTEventSink<RE::TESEquipEvent> {
public:
    static HitTracker& GetSingleton();

    void Register();

    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESHitEvent* event,
        RE::BSTEventSource<RE::TESHitEvent>* source) override;

    RE::BSEventNotifyControl ProcessEvent(
        const RE::TESEquipEvent* event,
        RE::BSTEventSource<RE::TESEquipEvent>* source) override;

private:
    HitTracker() = default;
    static float ComputeTearDamage(const RE::TESHitEvent* event);
};

}  // namespace ArmorTear
