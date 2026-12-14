#include "Overlay.hpp"
#include <hksr/framework/application/ApplicationService.hpp>
#include "Menu.hpp"
#include "MouseRouting.hpp"
#include "UiPreferences.hpp"
#include "UiFonts.hpp"
#include <Windows.h>
#include <d3d11_1.h>
#include <wrl/client.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <filesystem>
#include <stdexcept>
#include <sstream>
#include <cfloat>
#include <cstring>
#include <vector>
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace hksr::framework::ui {
using Microsoft::WRL::ComPtr;
namespace {
constexpr auto property = L"HKSR.CharacterFramework.Menu";
void Require(HRESULT hr, const char* operation) {
    if (FAILED(hr))
        throw std::runtime_error(std::string(operation) + " HRESULT=" + std::to_string(static_cast<unsigned long>(hr)));
}
struct ContextScope {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    explicit ContextScope(ImGuiContext* context) {
        ImGui::SetCurrentContext(context);
    }
    ~ContextScope() {
        ImGui::SetCurrentContext(previous);
    }
};
struct DeviceScope {
    ID3D11DeviceContext1* context;
    ComPtr<ID3DDeviceContextState> previous;
    DeviceScope(ID3D11DeviceContext1* ctx, ID3DDeviceContextState* own) : context(ctx) {
        context->SwapDeviceContextState(own, &previous);
    }
    ~DeviceScope() {
        // Drop the UI state's back-buffer binding BEFORE saving it. Holding
        // an RTV in an inactive context state would prevent ResizeBuffers.
        context->ClearState();
        context->SwapDeviceContextState(previous.Get(), nullptr);
    }
};
}
struct Overlay::State {
    std::recursive_mutex mutex;
    HWND window = nullptr;
    WNDPROC previous = nullptr;
    ImGuiContext* imgui = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext1> context;
    ComPtr<ID3DDeviceContextState> render_state;
    bool win32 = false, dx11 = false, visible = true, stopped = false, failed = false;
    bool external_wndproc = false;
    bool foreground = true, toggle_down = false;
    Overlay::VirtualPointerHooks vp_hooks;
    bool vp_was_active = false;
    std::uint32_t vp_held_mask = 0;
    ApplicationService* application = nullptr;
    std::function<void(bool)> request_mouse;
    MouseRouting mouse_routes, raw_routes;
    unsigned long long mouse_sent = 0, mouse_blocked = 0, raw_sent = 0, raw_blocked = 0;
    UINT last_mouse = 0;
    bool last_mouse_blocked = false;
    unsigned char keys[256]{}; // 1: down forwarded to game, 2: owned by menu
    std::string error;
    Menu menu;
    std::filesystem::path preferences;
    bool initial_camera_presentations = false, preferences_applied = false, preferences_ready = false;
    std::uint64_t preference_revision = 0;
    std::optional<bool> saved_camera_presentations;
    FollowPolicy initial_follow_policy;
    std::uint64_t follow_policy_revision = 0;
    bool follow_preferences_ready = false;
    std::optional<FollowPolicy> saved_follow_policy;
    std::filesystem::path formations_file;
    FollowFormationLibrary initial_follow_formations = DefaultFollowFormationLibrary();
    std::uint64_t follow_formations_revision = 0;
    bool formations_ready = false;
    std::optional<FollowFormationLibrary> saved_follow_formations;
    std::filesystem::path package_history_file;
    std::uint64_t saved_package_history_revision = 0;
    std::uint64_t font_package_history_revision = 0;
    ImVector<ImWchar> font_ranges;
    std::shared_ptr<const api::CharacterCatalog> font_rows;
    std::shared_ptr<const api::CharacterSkinCatalog> font_skins;
    std::vector<std::shared_ptr<const LocalInteraction>> font_interactions;
    void RefreshFonts(const ApplicationSnapshot& snapshot) {
        const auto catalog = snapshot.catalog.get();
        std::vector<std::shared_ptr<const LocalInteraction>> interactions;
        for (const auto& actor : snapshot.characters)
            if (actor.package.local_interaction)
                interactions.push_back(actor.package.local_interaction);
        const auto rows = catalog ? catalog->rows : nullptr;
        const auto skins = catalog ? catalog->skins : nullptr;
        const auto history_rev = menu.ExternalPackageHistoryRevision();
        if (rows == font_rows && skins == font_skins && interactions == font_interactions &&
            history_rev == font_package_history_revision)
            return;
        font_rows = rows;
        font_skins = skins;
        font_interactions = std::move(interactions);
        font_package_history_revision = history_rev;
        std::string names;
        auto append = [&](const auto& name) {
            names += name;
            names += '\n';
        };
        for (const auto& record : menu.ExternalPackageHistory()) {
            append(record.display_name);
            append(record.id);
            append(record.descriptor_file);
        }
        if (font_rows) {
            for (const auto& row : font_rows->npcs.rows)
                append(row.name);
            for (const auto& row : font_rows->players.rows) {
                append(row.name);
                append(row.path_name);
                append(row.default_skin_name);
            }
        }
        if (font_skins)
            for (const auto& row : font_skins->rows)
                append(row.name);
        for (const auto& profile : font_interactions) {
            append(profile->nameplate);
            append(profile->nameplate_icon);
            append(profile->prompt);
            for (const auto& [key, node] : profile->dialogue) {
                (void)key;
                append(node.text);
                for (const auto& choice : node.choices)
                    append(choice.label);
            }
        }
        auto ranges = BuildUiGlyphRanges(names);
        if (ranges.Size == font_ranges.Size &&
            std::memcmp(ranges.Data, font_ranges.Data, ranges.size_in_bytes()) == 0)
            return;
        ImGui_ImplDX11_InvalidateDeviceObjects();
        ImGui::GetIO().Fonts->Clear();
        font_ranges.swap(ranges);
        AddUiFonts(font_ranges.Data);
        if (!ImGui_ImplDX11_CreateDeviceObjects())
            throw std::runtime_error("UI font texture creation failed");
    }
    void DrawInteractionLabels(const ApplicationSnapshot& snapshot) {
        auto* draw = ImGui::GetBackgroundDrawList();
        const auto screen = ImGui::GetIO().DisplaySize;
        for (const auto& actor : snapshot.characters) {
            if (!actor.active || !actor.interaction || !actor.interaction->viewport)
                continue;
            const auto& view = *actor.interaction;
            const auto point = *view.viewport;
            auto text = view.nameplate;
            if (view.conversation && !view.text.empty()) {
                if (!text.empty())
                    text += '\n';
                text += view.text;
            } else if (view.nearby && !view.prompt.empty() && !visible) {
                if (!text.empty())
                    text += '\n';
                text += view.prompt + "  [Alt+H]";
            }
            if (text.empty())
                continue;
            const auto wrap = std::min(360.0f, screen.x * .35f);
            const auto size = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
            const ImVec2 pos{point.x * screen.x - size.x / 2, (1 - point.y) * screen.y - size.y};
            draw->AddRectFilled({pos.x - 6, pos.y - 3}, {pos.x + size.x + 6, pos.y + size.y + 3},
                                IM_COL32(18, 18, 23, 203), 4);
            draw->AddText(nullptr, 0, pos, IM_COL32(255, 255, 255, 255), text.c_str(), nullptr, wrap);
        }
    }
    bool Inside(POINT point) const {
        if (!visible || !foreground)
            return false;
        ImGuiWindow* hovered = nullptr;
        // Use this event's position, not last frame's WantCaptureMouse. This
        // includes actual popup/child bounds and ImGui's resize hit margins.
        ImGui::FindHoveredWindowEx(ImVec2(static_cast<float>(point.x), static_cast<float>(point.y)), true, &hovered,
                                   nullptr);
        return hovered != nullptr;
    }
    // Returns true if the message was consumed (caller must not forward to game).
    // For consumed WM_INPUT, calls DefWindowProcW so Windows cleans up HRAWINPUT.
    bool ProcessMessageLocked(HWND target_window, UINT msg, WPARAM w, LPARAM l) {
        bool handled = false;
        if (imgui && window == target_window && !stopped) {
            ContextScope scope(imgui);
            const bool toggle = (msg == WM_SYSKEYDOWN || msg == WM_KEYDOWN) && w == 'H' && (l & (1LL << 29));
            if (toggle) {
                if (!toggle_down)
                    visible = !visible;
                toggle_down = true;
                handled = true;
            }
            if ((msg == WM_KEYUP || msg == WM_SYSKEYUP) && w == 'H')
                toggle_down = false;
            try {
                auto& io = ImGui::GetIO();
                if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATEAPP && !w)) {
                    foreground = false;
                    toggle_down = false;
                    mouse_routes.Reset();
                    raw_routes.Reset();
                    io.AddFocusEvent(false);
                }
                if (msg == WM_SETFOCUS || (msg == WM_ACTIVATEAPP && w)) {
                    foreground = true;
                    io.AddFocusEvent(true);
                }
                const bool mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
                const bool vp_active = vp_hooks.is_active && vp_hooks.is_active();
                if (vp_active && (mouse || msg == WM_SETCURSOR)) {
                    return false;
                }
                // Continue delivering releases/focus while hidden so a
                // captured button never stays stuck on the next opening.
                const bool release = msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP ||
                                     msg == WM_XBUTTONUP || msg == WM_KEYUP || msg == WM_SYSKEYUP ||
                                     msg == WM_KILLFOCUS || msg == WM_SETFOCUS || msg == WM_DESTROY;
                if (visible || release)
                    ImGui_ImplWin32_WndProcHandler(target_window, msg, w, l);
                const bool keyboard = msg >= WM_KEYFIRST && msg <= WM_KEYLAST;
                const bool cursor_mode = visible && foreground;
                if (request_mouse)
                    request_mouse(cursor_mode);
                if (!vp_active && foreground && msg == WM_INPUT) {
                    RAWINPUT packet{};
                    UINT bytes = sizeof(packet);
                    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(l), RID_INPUT, &packet, &bytes,
                                        sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
                        packet.header.dwType == RIM_TYPEMOUSE) {
                        POINT point{};
                        GetCursorPos(&point);
                        ScreenToClient(target_window, &point);
                        const bool inside = Inside(point);
                        bool capture = raw_routes.Motion(inside);
                        const auto flags = packet.data.mouse.usButtonFlags;
                        for (unsigned i = 0; i < 5; ++i) {
                            if (flags & (1u << (2 * i)))
                                capture = raw_routes.Button(i, true, inside);
                            if (flags & (2u << (2 * i)))
                                capture = raw_routes.Button(i, false, inside);
                        }
                        if (capture) {
                            ++raw_blocked;
                            DefWindowProcW(target_window, msg, w, l);
                            return true;
                        }
                        ++raw_sent;
                    }
                }
                if (mouse && foreground) {
                    POINT point{static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l))};
                    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)
                        ScreenToClient(target_window, &point);
                    const bool inside = Inside(point);
                    bool capture = mouse_routes.Motion(inside);
                    switch (msg) {
                    case WM_LBUTTONDOWN:
                    case WM_LBUTTONDBLCLK:
                        capture = mouse_routes.Button(0, true, inside);
                        break;
                    case WM_LBUTTONUP:
                        capture = mouse_routes.Button(0, false, inside);
                        break;
                    case WM_RBUTTONDOWN:
                    case WM_RBUTTONDBLCLK:
                        capture = mouse_routes.Button(1, true, inside);
                        break;
                    case WM_RBUTTONUP:
                        capture = mouse_routes.Button(1, false, inside);
                        break;
                    case WM_MBUTTONDOWN:
                    case WM_MBUTTONDBLCLK:
                        capture = mouse_routes.Button(2, true, inside);
                        break;
                    case WM_MBUTTONUP:
                        capture = mouse_routes.Button(2, false, inside);
                        break;
                    case WM_XBUTTONDOWN:
                    case WM_XBUTTONDBLCLK:
                        capture = mouse_routes.Button(HIWORD(w) == XBUTTON1 ? 3 : 4, true, inside);
                        break;
                    case WM_XBUTTONUP:
                        capture = mouse_routes.Button(HIWORD(w) == XBUTTON1 ? 3 : 4, false, inside);
                        break;
                    }
                    if (capture)
                        handled = true;
                    if (capture)
                        ++mouse_blocked;
                    else
                        ++mouse_sent;
                    if (msg != WM_MOUSEMOVE) {
                        last_mouse = msg;
                        last_mouse_blocked = capture;
                    }
                }
                if (cursor_mode && keyboard && io.WantCaptureKeyboard)
                    handled = true;
                if (keyboard && w < 256) {
                    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
                        if (!(l & (1LL << 30)))
                            keys[w] = handled ? 2 : 1;
                    } else if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
                        // Pair Alt/other releases with the receiver of the
                        // corresponding down, even if focus moved meanwhile.
                        if (keys[w])
                            handled = keys[w] == 2;
                        keys[w] = 0;
                    }
                }
                if (cursor_mode && msg == WM_SYSCOMMAND && (w & 0xfff0) == SC_KEYMENU)
                    handled = true;
            } catch (...) {
            } // never unwind through the game's window proc
        }
        if (msg == WM_NCDESTROY) {
            if (!external_wndproc)
                RemovePropW(target_window, property);
            window = nullptr;
            previous = nullptr;
        }
        return handled;
    }
    static LRESULT CALLBACK Window(HWND window, UINT msg, WPARAM w, LPARAM l) {
        auto* state = static_cast<State*>(GetPropW(window, property));
        if (!state)
            return DefWindowProcW(window, msg, w, l);
        WNDPROC original = nullptr;
        bool handled = false;
        {
            std::lock_guard<std::recursive_mutex> lock(state->mutex);
            original = state->previous;
            // Inactive states remain valid forwarders if another mod has
            // chained above us. Never overwrite that mod's WNDPROC on stop.
            handled = state->ProcessMessageLocked(window, msg, w, l);
        }
        if (handled)
            return 0;
        return original ? CallWindowProcW(original, window, msg, w, l) : DefWindowProcW(window, msg, w, l);
    }
    void Release() {
        if (vp_hooks.update_layout)
            vp_hooks.update_layout(false, 0.0f, 0.0f, nullptr, 0, false);
        vp_was_active = false;
        vp_held_mask = 0;
        if (request_mouse)
            request_mouse(false);
        // Keep a pass-through input forwarder until WM_NCDESTROY. Restoring a
        // WNDPROC then deleting its state cannot prove other threads/overlays
        // no longer hold a call into it. The module and this state are pinned.
        if (imgui) {
            auto* old = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(imgui);
            if (dx11)
                ImGui_ImplDX11_Shutdown();
            if (win32)
                ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext(imgui);
            ImGui::SetCurrentContext(old == imgui ? nullptr : old);
            imgui = nullptr;
        }
        dx11 = win32 = false;
        font_ranges.clear();
        font_rows.reset();
        font_skins.reset();
        render_state.Reset();
        context.Reset();
        device.Reset();
    }
    void Initialize(ID3D11Device* input, HWND target) {
        if (window && window != target)
            throw std::runtime_error("UI window changed while an input chain remains installed");
        device = input;
        ComPtr<ID3D11Device1> device1;
        Require(device.As(&device1), "ID3D11Device1");
        device1->GetImmediateContext1(&context);
        const auto level = device->GetFeatureLevel();
        const auto flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0u;
        Require(device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr,
                                                  &render_state),
                "UI context state");
        auto* old = ImGui::GetCurrentContext();
        imgui = ImGui::CreateContext();
        ImGui::SetCurrentContext(old);
        ContextScope scope(imgui);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
        font_ranges = BuildUiGlyphRanges();
        AddUiFonts(font_ranges.Data);
        if (!(win32 = ImGui_ImplWin32_Init(target)))
            throw std::runtime_error("Win32 UI initialization failed");
        if (!(dx11 = ImGui_ImplDX11_Init(device.Get(), context.Get())))
            throw std::runtime_error("D3D UI initialization failed");
        if (!window) {
            if (external_wndproc) {
                window = target;
            } else {
                if (GetPropW(target, property))
                    throw std::runtime_error("UI input owner already exists");
                window = target;
                if (!SetPropW(target, property, this)) {
                    window = nullptr;
                    throw std::runtime_error("UI input property failed");
                }
                SetLastError(0);
                previous =
                    reinterpret_cast<WNDPROC>(SetWindowLongPtrW(target, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Window)));
                if (!previous && GetLastError()) {
                    RemovePropW(target, property);
                    window = nullptr;
                    throw std::runtime_error("UI input attachment failed");
                }
            }
        }
    }
};
Overlay::Overlay() : state_(new State) {}
void Overlay::SetAssetReadLog(std::function<void(const std::string&)> log) {
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->menu.SetAssetReadLog(std::move(log));
}
void Overlay::ConfigurePreferences(std::filesystem::path file) {
    const bool camera_presentations = ReadCameraPresentations(file);
    const FollowPolicy follow_policy = ReadFollowPolicy(file);
    const auto formations_path = file.parent_path() / L"formations.json";
    const FollowFormationLibrary formations = ReadFollowFormations(formations_path);
    const auto package_history_path = file.parent_path() / L"external-packages.json";
    auto package_history = ReadExternalPackageHistory(package_history_path);
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->preferences = std::move(file);
    state_->formations_file = formations_path;
    state_->package_history_file = package_history_path;
    state_->initial_camera_presentations = camera_presentations;
    state_->saved_camera_presentations = camera_presentations;
    state_->initial_follow_policy = follow_policy;
    state_->saved_follow_policy = follow_policy;
    state_->initial_follow_formations = formations;
    state_->saved_follow_formations = formations;
    const bool has_package_history = !package_history.empty();
    state_->menu.SetExternalPackageHistory(std::move(package_history));
    state_->saved_package_history_revision = state_->menu.ExternalPackageHistoryRevision();
    state_->font_package_history_revision =
        has_package_history ? static_cast<std::uint64_t>(-1) : state_->saved_package_history_revision;
}
std::string Overlay::FlushPreferences() {
    std::filesystem::path file;
    std::filesystem::path formations_path;
    std::filesystem::path package_history_path;
    std::optional<bool> camera;
    std::optional<FollowPolicy> follow_policy;
    std::optional<FollowFormationLibrary> follow_formations;
    std::optional<std::vector<ExternalPackageRecord>> package_history;
    std::uint64_t package_history_revision = 0;
    {
        std::lock_guard<std::recursive_mutex> lock(state_->mutex);
        file = state_->preferences;
        formations_path = state_->formations_file;
        package_history_path = state_->package_history_file;
        package_history_revision = state_->menu.ExternalPackageHistoryRevision();
        if (package_history_revision != state_->saved_package_history_revision)
            package_history = state_->menu.ExternalPackageHistory();
        if (state_->application) {
            const auto snapshot = state_->application->Snapshot();
            if (snapshot.prepared && state_->preferences_ready &&
                snapshot.camera_presentations_revision >= state_->preference_revision &&
                state_->saved_camera_presentations != snapshot.camera_presentations)
                camera = snapshot.camera_presentations;
            if (snapshot.prepared && state_->follow_preferences_ready &&
                snapshot.global_follow_policy_revision >= state_->follow_policy_revision &&
                state_->saved_follow_policy != snapshot.global_follow_policy)
                follow_policy = snapshot.global_follow_policy;
            if (snapshot.prepared && state_->formations_ready &&
                snapshot.follow_formations_revision >= state_->follow_formations_revision &&
                state_->saved_follow_formations != snapshot.follow_formations)
                follow_formations = snapshot.follow_formations;
        }
    }
    if (file.empty() || (!camera && !follow_policy && !follow_formations && !package_history))
        return {};
    bool saved = true;
    if (camera)
        saved = WriteCameraPresentations(file, *camera) && saved;
    if (follow_policy)
        saved = WriteFollowPolicy(file, *follow_policy) && saved;
    if (follow_formations && !formations_path.empty())
        saved = WriteFollowFormations(formations_path, *follow_formations) && saved;
    if (package_history && !package_history_path.empty())
        saved = WriteExternalPackageHistory(package_history_path, *package_history) && saved;
    {
        std::lock_guard<std::recursive_mutex> lock(state_->mutex);
        if (saved) {
            if (camera)
                state_->saved_camera_presentations = *camera;
            if (follow_policy)
                state_->saved_follow_policy = *follow_policy;
            if (follow_formations)
                state_->saved_follow_formations = *follow_formations;
            if (package_history)
                state_->saved_package_history_revision = package_history_revision;
        }
        state_->menu.SettingsSaved(saved);
    }
    return saved ? std::string{} : "Preferences could not be saved: " + file.u8string();
}
void Overlay::Draw(IDXGISwapChain* chain, ApplicationService& application, std::function<void(bool)> request_mouse) {
    auto& s = *state_;
    std::lock_guard<std::recursive_mutex> lock(s.mutex);
    if (!chain || s.stopped || s.failed)
        return;
    s.application = &application;
    s.request_mouse = std::move(request_mouse);
    try {
        const auto snapshot = application.Snapshot();
        if (!s.preferences_applied && snapshot.prepared && !snapshot.closing) {
            s.preference_revision = snapshot.camera_presentations_revision + 1;
            s.follow_policy_revision = snapshot.global_follow_policy_revision + 1;
            s.follow_formations_revision = snapshot.follow_formations_revision + 1;
            application.Post(SetCameraPresentations{s.initial_camera_presentations},
                             [state = &s](const CommandReply& reply) {
                                 std::lock_guard<std::recursive_mutex> lock(state->mutex);
                                 state->preferences_ready = reply.accepted;
                             });
            application.Post(SetGlobalFollowPolicy{s.initial_follow_policy},
                             [state = &s](const CommandReply& reply) {
                                 std::lock_guard<std::recursive_mutex> lock(state->mutex);
                                 state->follow_preferences_ready = reply.accepted;
                             });
            application.Post(SetFollowFormations{s.initial_follow_formations},
                             [state = &s](const CommandReply& reply) {
                                 std::lock_guard<std::recursive_mutex> lock(state->mutex);
                                 state->formations_ready = reply.accepted;
                             });
            s.preferences_applied = true;
        }
        DXGI_SWAP_CHAIN_DESC description{};
        Require(chain->GetDesc(&description), "swap-chain description");
        if (!description.OutputWindow || !IsWindow(description.OutputWindow))
            return;
        if (s.imgui && !s.window)
            s.Release(); // previous HWND received WM_NCDESTROY
        // One menu on its original window, not every auxiliary swap chain.
        if (s.window && s.window != description.OutputWindow)
            return;
        ComPtr<ID3D11Device> device;
        Require(chain->GetDevice(IID_PPV_ARGS(&device)), "swap-chain device");
        if (s.device && s.device.Get() != device.Get())
            s.Release();
        if (!s.imgui)
            s.Initialize(device.Get(), description.OutputWindow);
        ContextScope imgui(s.imgui);
        DeviceScope state(s.context.Get(), s.render_state.Get());
        s.RefreshFonts(snapshot);
        const bool foreground = GetForegroundWindow() == s.window;
        s.foreground = foreground; // reconcile real OS ownership, not only received focus messages
        s.request_mouse(s.visible && foreground);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        if (s.vp_hooks.consume) {
            Overlay::VirtualPointerInput vp{};
            if (s.vp_hooks.consume(vp)) {
                auto& io = ImGui::GetIO();
                if (vp.active) {
                    if (!s.vp_was_active) {
                        io.AddFocusEvent(true);
                        s.vp_was_active = true;
                    }
                    if (vp.is_owner)
                        io.AddMousePosEvent(vp.client_x, vp.client_y);
                    else
                        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                    for (std::uint32_t i = 0; i < vp.event_count && i < 16u; ++i) {
                        const auto& ev = vp.events[i];
                        if (ev.button < 2u) {
                            io.AddMouseButtonEvent(ev.button, ev.down != 0u);
                            if (ev.down)
                                s.vp_held_mask |= (1u << ev.button);
                            else
                                s.vp_held_mask &= ~(1u << ev.button);
                        }
                    }
                    if (vp.is_owner && vp.scroll_delta != 0)
                        io.AddMouseWheelEvent(0.0f, static_cast<float>(vp.scroll_delta));
                } else if (s.vp_was_active) {
                    for (std::uint32_t i = 0; i < vp.event_count && i < 16u; ++i) {
                        const auto& ev = vp.events[i];
                        if (ev.button < 2u)
                            io.AddMouseButtonEvent(ev.button, ev.down != 0u);
                    }
                    for (int b = 0; b < 2; ++b) {
                        if (s.vp_held_mask & (1u << b))
                            io.AddMouseButtonEvent(b, false);
                    }
                    s.vp_held_mask = 0;
                    s.vp_was_active = false;
                    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                    io.AddFocusEvent(foreground);
                }
            }
        }
        ImGui::NewFrame();
        if (!snapshot.closing)
            s.DrawInteractionLabels(snapshot);
        if (s.visible && !snapshot.closing)
            s.menu.Draw(application, snapshot);
        if (s.vp_hooks.update_layout) {
            if (s.visible && !snapshot.closing) {
                std::vector<Overlay::VirtualPointerRect> rects;
                if (ImGuiContext* g = ImGui::GetCurrentContext()) {
                    for (ImGuiWindow* w : g->Windows) {
                        if (!w || !w->WasActive || w->Hidden || (w->Flags & ImGuiWindowFlags_NoInputs))
                            continue;
                        constexpr float kPad = 6.0f;
                        rects.push_back({w->Pos.x - kPad, w->Pos.y - kPad, w->Pos.x + w->Size.x + kPad,
                                         w->Pos.y + w->Size.y + kPad});
                    }
                    const bool active_drag = (g->ActiveId != 0 || g->MovingWindow != nullptr);
                    const auto& io = ImGui::GetIO();
                    s.vp_hooks.update_layout(!rects.empty(), io.DisplaySize.x, io.DisplaySize.y,
                                             rects.empty() ? nullptr : rects.data(), rects.size(), active_drag);
                }
            } else {
                s.vp_hooks.update_layout(false, 0.0f, 0.0f, nullptr, 0, false);
            }
        }
        ImGui::Render();
        if (!ImGui::GetDrawData()->CmdListsCount)
            return;
        ComPtr<ID3D11Texture2D> buffer;
        Require(chain->GetBuffer(0, IID_PPV_ARGS(&buffer)), "UI back buffer");
        ComPtr<ID3D11RenderTargetView> view;
        Require(s.device->CreateRenderTargetView(buffer.Get(), nullptr, &view), "UI target");
        auto* rtv = view.Get();
        s.context->OMSetRenderTargets(1, &rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    } catch (const std::exception& error) {
        s.error = error.what();
        s.failed = true;
        s.Release();
    } catch (...) {
        s.error = "unknown UI overlay failure";
        s.failed = true;
        s.Release();
    }
}
void Overlay::Stop() {
    auto& s = *state_;
    std::lock_guard<std::recursive_mutex> lock(s.mutex);
    s.stopped = true;
    s.Release();
    s.application = nullptr;
    s.request_mouse = {};
}
void Overlay::SetExternalWndProcMode(bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->external_wndproc = enabled;
}
void Overlay::SetVirtualPointerHooks(VirtualPointerHooks hooks) {
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->vp_hooks = std::move(hooks);
}
bool Overlay::HandleExternalWndProc(void* hwnd, std::uint32_t msg, std::uintptr_t wparam, std::intptr_t lparam) {
    auto& s = *state_;
    std::lock_guard<std::recursive_mutex> lock(s.mutex);
    return s.ProcessMessageLocked(static_cast<HWND>(hwnd), static_cast<UINT>(msg), static_cast<WPARAM>(wparam),
                                  static_cast<LPARAM>(lparam));
}
std::string Overlay::Error() const {
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    return state_->error;
}
std::string Overlay::InputState() const {
    auto& s = *state_;
    std::lock_guard<std::recursive_mutex> lock(s.mutex);
    std::ostringstream out;
    out << "menu=" << s.visible << " reported_foreground=" << s.foreground
        << " ui_language=" << LanguageCode(s.menu.GetLanguage());
    if (s.imgui) {
        ContextScope scope(s.imgui);
        const auto& io = ImGui::GetIO();
        out << " imgui_mouse=" << io.WantCaptureMouse << " imgui_keyboard=" << io.WantCaptureKeyboard;
    }
    CURSORINFO cursor{sizeof(cursor)};
    RECT clip{};
    out << " foreground=" << (s.window && GetForegroundWindow() == s.window)
        << " alt=" << ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);
    out << " buttons=" << ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) << ','
        << ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) << " mouse_sent=" << s.mouse_sent
        << " mouse_blocked=" << s.mouse_blocked << " raw_sent=" << s.raw_sent << " raw_blocked=" << s.raw_blocked
        << " last_mouse=" << s.last_mouse << " last_blocked=" << s.last_mouse_blocked;
    if (GetCursorInfo(&cursor))
        out << " cursor_flags=" << cursor.flags;
    if (GetClipCursor(&clip))
        out << " clip=" << clip.left << ',' << clip.top << ',' << clip.right << ',' << clip.bottom;
    return out.str();
}
}
