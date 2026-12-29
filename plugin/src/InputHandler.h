#pragma once

namespace ArmorTear {

class InputHandler : public RE::BSTEventSink<RE::InputEvent*> {
public:
    static InputHandler& GetSingleton();

    void Register();

    RE::BSEventNotifyControl ProcessEvent(
        RE::InputEvent* const* event,
        RE::BSTEventSource<RE::InputEvent*>* source) override;

private:
    InputHandler() = default;
    static void HandleRepairHotkey();
    static void HandleLockHotkey();
};

}  // namespace ArmorTear
