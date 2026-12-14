#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
struct IDXGISwapChain;
namespace hksr::framework {
class ApplicationService;
}
namespace hksr::framework::ui {
class Overlay {
  public:
    Overlay();
    // No game calls. Draws only the menu, using the borrowed DXGI swap chain.
    // Errors are reported independently; they don't stop character lifecycle.
    // The application and mouse receiver outlive Draw/Stop; the receiver only
    // publishes a request and must not call the game from a render/window thread.
    void Draw(IDXGISwapChain* chain, ApplicationService&, std::function<void(bool)> request_mouse);
    void Stop();
    // When managed by Hksr.ModHost, route WndProc through the host's shared
    // priority bus instead of installing a separate GWLP_WNDPROC hook.
    void SetExternalWndProcMode(bool enabled);
    bool HandleExternalWndProc(void* hwnd, std::uint32_t msg, std::uintptr_t wparam, std::intptr_t lparam);
    // Optional ModHost virtual pointer bus hooks (nullptr/empty when standalone or on older hosts).
    struct VirtualPointerRect {
        float min_x = 0.0f;
        float min_y = 0.0f;
        float max_x = 0.0f;
        float max_y = 0.0f;
    };
    struct VirtualPointerEvent {
        std::uint8_t button = 0;
        std::uint8_t down = 0;
    };
    struct VirtualPointerInput {
        bool active = false;
        bool is_owner = false;
        float client_x = 0.0f;
        float client_y = 0.0f;
        std::int32_t scroll_delta = 0;
        std::uint32_t event_count = 0;
        VirtualPointerEvent events[16]{};
    };
    struct VirtualPointerHooks {
        std::function<bool(VirtualPointerInput&)> consume;
        std::function<void(bool visible, float display_w, float display_h, const VirtualPointerRect* rects,
                           std::size_t rect_count, bool has_active_drag)>
            update_layout;
        std::function<bool()> is_active;
    };
    void SetVirtualPointerHooks(VirtualPointerHooks hooks);
    std::string Error() const;
    // Optional research observation; no cursor changes or game calls.
    std::string InputState() const;
    // Call from the existing extension worker, never from Draw/Window.
    void ConfigurePreferences(std::filesystem::path file);
    void SetAssetReadLog(std::function<void(const std::string&)> log);
    std::string FlushPreferences();

  private:
    struct State;
    State* state_; // process-resident while a window-procedure chain may refer to it
};
}
