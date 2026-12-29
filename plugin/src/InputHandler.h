#pragma once

namespace ArmorTear {

class InputHandler :
    public RE::BSTEventSink<RE::InputEvent*>,
    public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    static InputHandler& GetSingleton();

    void Register();

    RE::BSEventNotifyControl ProcessEvent(
        RE::InputEvent* const* event,
        RE::BSTEventSource<RE::InputEvent*>* source) override;

    RE::BSEventNotifyControl ProcessEvent(
        const RE::MenuOpenCloseEvent* event,
        RE::BSTEventSource<RE::MenuOpenCloseEvent>* source) override;

private:
    InputHandler() = default;
    static void HandleRepairHotkey();
    static void HandleLockHotkey();
};

}  // namespace ArmorTear
