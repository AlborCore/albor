#include "albor/platform/windows/platform_window.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <imm.h>
#include <shobjidl_core.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "albor/platform/windows/text_encoding.h"
#include "albor/render/icon_set.h"
#include "albor/render/image_resource.h"

namespace albor
{
    // the win32 encodes the window shares with the clipboard surface, which the calls below name unqualified (§5.3)
    using windows::utf8_from_units;
    using windows::wide_from_utf8;

    // the opaque win32 state, defined here so that no platform type reaches a public header (§3.5, AD-05)
    struct Win32WindowState
    {
        // the framework listener the native window raises events into (§5.3)
        PlatformWindowListener* listener = nullptr;

        // the native window itself, which is null from creation until the window is destroyed
        HWND window = nullptr;

        // whether a frame was requested and not yet drawn, which is per window pacing (AD-18b)
        bool frame_requested = false;

        // whether the window is currently on screen, which win32 does not track for the framework (§5.1)
        bool visible = false;

        // whether a left press is held, which tells a popup shown from that press to leave the capture alone (§5.1)
        bool mouse_down = false;

        // the release a popup owes its owner after forwarding a margin press, or zero when none is owed (§5.2)
        UINT forwarded_release = 0;

        // whether the client area is being tracked, which arms the leave message once per entry (§8.3)
        bool tracking_mouse = false;

        // how many clicks the last press belongs to, which a double or triple click selection reads (§8.3)
        int click_count = 0;

        // the tick the last press arrived at, which the double click window is measured against (§8.3)
        ULONGLONG last_click_time = 0;

        // the client point the last press landed at, which the double click slop is measured against (§8.3)
        POINT last_click_point{};

        // whether the window is a popup, which the show path and the dismissal monitor consult (§5.1)
        bool popup = false;

        // the owner a transient surface follows, which the anchor test reads (§5.1)
        HWND owner = nullptr;

        // the trigger rectangle the popup is anchored to, in the owner's logical client space (§5.1)
        Rect anchor{};

        // the logical extent the popup presents, which every placement scales into the frame (§5.1)
        Size popup_size{};

        // the cast inset the popup card leaves, which the placement and the outside press both read (§5.2)
        float content_inset = 0.0f;

        // the caret rect the framework pushed, which the candidate window is placed by (§8.3)
        Rect text_anchor;

        // whether an anchor was pushed at all, which is what the exclusion is only meaningful under (§8.3)
        bool anchor_valid = false;

        // the document selection the framework pushed, which a reconversion re-checks (§8.3)
        TextInputRange text_selection;

        // whether an input method composition is open, which the end message closes (§8.3)
        bool composing = false;

        // the high surrogate a split utf16 pair waits to complete, where zero marks no pending half (§8.3)
        wchar_t pending_surrogate = 0;

        // the style the window was created with, which a later resize adjusts the frame against (§5.1)
        DWORD style = 0;

        // the big icon the window owns, which the title bar and the switcher show (§5.1)
        HICON big_icon = nullptr;

        // the small icon the window owns, which a small title bar shows (§5.1)
        HICON small_icon = nullptr;
    };

    namespace
    {
        // the name the window class is registered under, which is one per process (§5.3)
        constexpr const wchar_t* WINDOW_CLASS = L"AlborWindow";

        // count a left press against the previous one, which is how win32 reports a triple click (§8.3)
        int click_count_for(Win32WindowState& state, int x, int y) {
            // the time and the slop both come from the system, because the double click is its gesture (§8.3)
            const ULONGLONG now = GetTickCount64();
            // each axis is measured without a sign, because the press may land either side (§8.3)
            const int dx = x >= state.last_click_point.x ? x - state.last_click_point.x : state.last_click_point.x - x;
            // the y axis is measured the same way, because the slop is a rectangle (§8.3)
            const int dy = y >= state.last_click_point.y ? y - state.last_click_point.y : state.last_click_point.y - y;
            // a press inside the window and the slop continues the sequence, which is what a multi click is (§8.3)
            const bool continues = state.click_count > 0 && now - state.last_click_time <= static_cast<ULONGLONG>(GetDoubleClickTime()) && dx <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 && dy <= GetSystemMetrics(SM_CYDOUBLECLK) / 2;
            // the count advances on a continued sequence and starts over otherwise (§8.3)
            state.click_count = continues ? state.click_count + 1 : 1;
            // the press is remembered, because the next one is measured against it (§8.3)
            state.last_click_time = now;
            state.last_click_point = POINT{.x = x, .y = y};
            return state.click_count;
        }

        // the scale factor the window reports, which separates logical pixels from physical ones (AD-27)
        float scale_of(HWND window) {
            // the dpi the window sits under is what the per monitor awareness hands out (AD-27)
            const UINT dpi = GetDpiForWindow(window);
            // a window that reports no dpi falls back to the identity scale, which headless metrics also use (AD-27)
            if (dpi == 0)
                return 1.0f;
            return static_cast<float>(dpi) / 96.0f;
        }

        // the metrics a window reports, which the platform is the authority for (§5.3, AD-27)
        WindowMetrics metrics_of(HWND window, bool translucent) {
            // the client rect is the drawable area, which is what the options and the layout size (§5.3)
            RECT client{};
            // a window that cannot be measured has no metrics to report, which the invalid default carries (§5.3)
            if (!GetClientRect(window, &client))
                return WindowMetrics{};
            // the scale is read once, because the logical size and the metrics both divide by it (AD-27)
            const float scale = scale_of(window);
            // the client size arrives in physical pixels, while the layout measures logical ones (AD-27)
            const Size pixel{static_cast<float>(client.right - client.left), static_cast<float>(client.bottom - client.top)};
            WindowMetrics metrics = WindowMetrics::from_logical(Size{pixel.width / scale, pixel.height / scale}, scale);
            // a popup presents per pixel alpha, which the swap chain and the scene clear both follow (§5.2, §6.2)
            metrics.translucent = translucent;
            return metrics;
        }

        // the portable key each virtual key names, where an unmapped key carries none (§8.3)
        Key key_from_wparam(WPARAM wparam) {
            // the virtual key is narrowed once, because every range and switch below reads it (§8.3)
            const int code = static_cast<int>(wparam);
            // the letters occupy one contiguous range of virtual keys, so one span names every one of them (§18.5)
            if (code >= 'A' && code <= 'Z')
                return static_cast<Key>(static_cast<int>(Key::A) + (code - 'A'));
            // the digits occupy one contiguous range right after the letters (§18.5)
            if (code >= '0' && code <= '9')
                return static_cast<Key>(static_cast<int>(Key::Zero) + (code - '0'));
            // the named keys map one virtual key onto one portable name (§8.3)
            switch (code) {
            case VK_TAB:
                return Key::Tab;
            // the return key and the keypad enter both activate
            case VK_RETURN:
                return Key::Return;
            case VK_ESCAPE:
                return Key::Escape;
            case VK_LEFT:
                return Key::ArrowLeft;
            case VK_RIGHT:
                return Key::ArrowRight;
            case VK_DOWN:
                return Key::ArrowDown;
            case VK_UP:
                return Key::ArrowUp;
            case VK_SPACE:
                return Key::Space;
            // the backspace key removes before the caret, and the forward delete removes at it (§8.3)
            case VK_BACK:
                return Key::Backspace;
            case VK_DELETE:
                return Key::Delete;
            case VK_HOME:
                return Key::Home;
            case VK_PRIOR:
                return Key::PageUp;
            case VK_END:
                return Key::End;
            case VK_NEXT:
                return Key::PageDown;
            case VK_F1:
                return Key::F1;
            case VK_F2:
                return Key::F2;
            case VK_F3:
                return Key::F3;
            case VK_F4:
                return Key::F4;
            case VK_F5:
                return Key::F5;
            case VK_F6:
                return Key::F6;
            case VK_F7:
                return Key::F7;
            case VK_F8:
                return Key::F8;
            case VK_F9:
                return Key::F9;
            case VK_F10:
                return Key::F10;
            case VK_F11:
                return Key::F11;
            case VK_F12:
                return Key::F12;
            // the menu key opens the context menu of what holds the focus (§8.3)
            case VK_APPS:
                return Key::Menu;
            // every other key carries no portable name
            default:
                return Key::None;
            }
        }

        // the modifier keys the keyboard holds, which the key state answers at the moment of the event (§8.3)
        Modifiers modifiers_from_keyboard() {
            // the modifier flags map onto the portable set, one flag per key (§8.3)
            Modifiers modifiers;
            modifiers.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            modifiers.control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            // the alt key is the option, and the windows key is the command, which the portable names carry (§8.3)
            modifiers.option = (GetKeyState(VK_MENU) & 0x8000) != 0;
            modifiers.command = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
            return modifiers;
        }

        // report whether a utf16 unit is text rather than a named key or a chord, which commits none (§8.3)
        bool is_text_unit(wchar_t unit) {
            // a unit below the printable range and the delete control name keys, which the key path already routes (§8.3)
            return unit >= 0x20 && unit != 0x7F;
        }

        // the logical point a client position names, which divides the pixels by the window scale (§8.3, AD-27)
        Point logical_from_client(HWND window, int x, int y) {
            const float scale = scale_of(window);
            return Point{static_cast<float>(x) / scale, static_cast<float>(y) / scale};
        }

        // the dword a registry value carries, which a missing one leaves the fallback untouched for (§8.4)
        bool registry_dword(const wchar_t* key, const wchar_t* value, DWORD& read) {
            // the machine word the converter fills is measured once, because the api takes its size (§8.4)
            DWORD bytes = sizeof(read);
            // the value is read straight into the machine word the theme is named by (§8.4)
            return RegGetValueW(HKEY_CURRENT_USER, key, value, RRF_RT_DWORD, nullptr, &read, &bytes) == ERROR_SUCCESS;
        }

        // read the appearance the system renders with, which is what a theme follows (§5.3, §8.4)
        SystemAppearance system_appearance_report() {
            SystemAppearance report;
            // the scheme is what the user picked for applications, which the personalize key names (§8.4)
            DWORD light = 1;
            // a key that is not there leaves the portable default in place, which names dark (§8.4)
            if (registry_dword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", light))
                report.scheme = light != 0 ? ColorScheme::Light : ColorScheme::Dark;
            // the accent colour is the one the system highlights controls with, in the srgb space (§6.3)
            DWORD colorization = 0;
            // a colour the desktop composition did not pick leaves the portable accent in place (§8.4)
            if (registry_dword(L"Software\\Microsoft\\Windows\\CurrentVersion\\DWM", L"ColorizationColor", colorization)) {
                // the high byte is the intensity the balancer joins the gradient with, which colour ignores (§6.3)
                colorization &= 0xFFFFFFu;
                // the low byte is red, the middle one green and the third blue, which a colourref reads as (§6.3)
                report.accent = Color::rgba(static_cast<float>(colorization & 0xFFu) / 255.0f, static_cast<float>((colorization >> 8) & 0xFFu) / 255.0f, static_cast<float>((colorization >> 16) & 0xFFu) / 255.0f, 1.0f);
            }
            return report;
        }

        // the extended styles each role adds, which a popup floats the composition layer by (§5.1)
        DWORD ex_style_for(const WindowOptions& options) {
            // a popup floats above the ordinary windows and never takes the foreground of its own show (§5.1)
            if (options.role == WindowRole::Popup)
                return WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP;
            return 0;
        }

        // detach a window from the owner win32 lists it under, which is the one child teardown of §5.1
        void detach_from_owner(HWND window) {
            // a missing window and an unowned window have no owner relation to clear (§5.1)
            if (window == nullptr || GetWindow(window, GW_OWNER) == nullptr)
                return;
            // the owner drops the child before it is destroyed, which keeps the owned window list clean (§5.1)
            (void)SetWindowLongPtrW(window, GWLP_HWNDPARENT, 0);
        }

        // place a popup under its owner's anchor and keep it inside the monitor work area (§5.1)
        void position_popup(HWND popup, HWND owner, Rect anchor, Size size, float content_inset);

        // reposition every shown popup an owner anchors, because a moved owner must not leave its list behind (§5.1)
        void reposition_owned_popups(HWND owner);

        // report whether a client point names a spot outside the window frame, which capture delivers (§5.1)
        bool point_is_outside(HWND window, int x, int y) {
            // the point is opened up to the screen space the frame is measured in (§5.1)
            POINT point{x, y};
            ClientToScreen(window, &point);
            // the frame is the outside the click falls into, which the client rect never bounds (§5.1)
            RECT frame{};
            GetWindowRect(window, &frame);
            return PtInRect(&frame, point) == FALSE;
        }

        // report whether a client point falls outside the card a popup inset leaves, which is an outside press (§5.2)
        bool point_is_outside_card(const Win32WindowState* state, HWND window, int x, int y) {
            // a popup that reserves no cast margin is tested against its whole frame (§5.2)
            if (state == nullptr || state->content_inset <= 0.0f)
                return point_is_outside(window, x, y);
            // the point is opened up to the screen space the card is measured in (§5.1)
            POINT point{x, y};
            ClientToScreen(window, &point);
            // the frame is the window the card sits inside, which the client rect already bounds (§5.1)
            RECT frame{};
            GetWindowRect(window, &frame);
            // the inset is logical, so the owner dpi turns it into the frame the point is tested against (§5.3, AD-27)
            const float scale = static_cast<float>(GetDpiForWindow(window)) / 96.0f;
            const LONG inset = static_cast<LONG>(std::lround(static_cast<double>(state->content_inset) * scale));
            // the card is the frame without the cast margin, which is what the popup content covers (§6.2)
            RECT card{frame.left + inset, frame.top + inset, frame.right - inset, frame.bottom - inset};
            return PtInRect(&card, point) == FALSE;
        }

        // report whether a screen point lands on the trigger an owned popup hangs from (§5.1)
        bool point_in_anchor(const Win32WindowState* state, POINT screen) {
            // a popup without an owner has no anchor, so the point is never inside one (§5.1)
            if (state->owner == nullptr)
                return false;
            // the screen point is converted to the owner's client space, where the anchor was recorded (§5.1)
            POINT client = screen;
            if (!ScreenToClient(state->owner, &client))
                return false;
            // the owner dpi turns the logical anchor into the physical coordinates of that client space (§5.3, AD-27)
            const float scale = static_cast<float>(GetDpiForWindow(state->owner)) / 96.0f;
            // the anchor is half open, which is the rectangle the control itself hit tests (§8.3)
            const LONG left = static_cast<LONG>(std::lround(static_cast<double>(state->anchor.x) * scale));
            const LONG top = static_cast<LONG>(std::lround(static_cast<double>(state->anchor.y) * scale));
            const LONG right = static_cast<LONG>(std::lround(static_cast<double>(state->anchor.x + state->anchor.width) * scale));
            const LONG bottom = static_cast<LONG>(std::lround(static_cast<double>(state->anchor.y + state->anchor.height) * scale));
            // the point is inside when it falls in the half open trigger rectangle (§5.1)
            return client.x >= left && client.x < right && client.y >= top && client.y < bottom;
        }

        // the dismissal a popup shares between its outside click monitor and its activation loss (§5.1, §8.4)
        void dismiss_popup(Win32WindowState* state) {
            // an already hidden popup is not dismissed, so its hook never fires a second time (§5.1, §5.2)
            if (state->window == nullptr || !state->visible)
                return;
            // the capture is released first, because it is what holds the clicks outside the popup (§5.1)
            if (GetCapture() == state->window)
                ReleaseCapture();
            // the popup is hidden, which is the whole surface a dismissal takes off screen (§5.1)
            ShowWindow(state->window, SW_HIDE);
            state->visible = false;
            // the framework is told the popup closed, so its owner can re-arm and tear it down (§5.2)
            if (state->listener != nullptr)
                state->listener->on_platform_closed();
        }

        // the popup windows the process holds, which a deactivation is forwarded across (§5.1, §8.4)
        std::vector<std::weak_ptr<Win32WindowState>>& popup_registry() {
            // the registry is process wide, because one deactivation dismisses every popup (§5.1)
            static std::vector<std::weak_ptr<Win32WindowState>> popups;
            return popups;
        }

        // the deactivation of the application, which every shown popup is dismissed through (§5.1, §8.4)
        void dismiss_registered_popups() {
            // the registry is pruned first, because a popup whose framework window is gone is not dismissed (§5.1)
            auto& popups = popup_registry();
            popups.erase(std::remove_if(popups.begin(), popups.end(), [](const std::weak_ptr<Win32WindowState>& weak) { return weak.expired(); }), popups.end());
            // every remaining popup is dismissed through the shared path, so its hook fires exactly once (§5.1, §5.2)
            for (const std::weak_ptr<Win32WindowState>& weak : popups) {
                // a locked state names a live popup, which the shared pointer keeps alive across the hook (§4.2)
                if (std::shared_ptr<Win32WindowState> locked = weak.lock()) {
                    // the dismissal is the shared one, which the outside click also takes (§5.1)
                    dismiss_popup(locked.get());
                }
            }
        }

        // hand the capture to a shown popup after the opening press ends, so outside clicks still dismiss it (§5.1)
        void arm_owned_popup_capture(HWND owner) {
            // the registry is pruned first, because a popup whose framework window is gone holds no capture (§5.1)
            auto& popups = popup_registry();
            popups.erase(std::remove_if(popups.begin(), popups.end(), [](const std::weak_ptr<Win32WindowState>& weak) { return weak.expired(); }), popups.end());
            // the newest shown popup an owner anchors is the surface that receives the next outside press (§5.1)
            for (auto entry = popups.rbegin(); entry != popups.rend(); ++entry) {
                if (std::shared_ptr<Win32WindowState> locked = entry->lock(); locked && locked->popup && locked->visible && locked->owner == owner && locked->window != nullptr) {
                    // the popup takes the capture after the owner received the release, not before it (§5.1)
                    SetCapture(locked->window);
                    return;
                }
            }
        }

        // reposition every shown popup an owner anchors, because a moved owner must not leave its list behind (§5.1)
        void reposition_owned_popups(HWND owner) {
            // the registry is pruned first, because a popup whose framework window is gone is not moved (§5.1)
            auto& popups = popup_registry();
            popups.erase(std::remove_if(popups.begin(), popups.end(), [](const std::weak_ptr<Win32WindowState>& weak) { return weak.expired(); }), popups.end());
            // only a shown popup anchored to this owner follows it, because a hidden surface is placed on show (§5.1)
            for (const std::weak_ptr<Win32WindowState>& weak : popups) {
                if (std::shared_ptr<Win32WindowState> locked = weak.lock(); locked && locked->popup && locked->visible && locked->owner == owner)
                    position_popup(locked->window, owner, locked->anchor, locked->popup_size, locked->content_inset);
            }
        }

        // the press the dismissal swallowed is forwarded, because the click still reaches what the user clicked (§5.1)
        void forward_press(const POINT& screen, UINT code, WPARAM wparam) {
            // the window the press names sits under the screen point, which the capture had held (§5.1)
            const HWND target = WindowFromPoint(screen);
            // a lookup that named nothing has no receiver, which is the quiet drop (§5.1)
            if (target == nullptr)
                return;
            // the forward reaches a window of this process, which is the only one a capture can take (§5.1)
            DWORD target_process = 0;
            GetWindowThreadProcessId(target, &target_process);
            // a press on another application is offered activation, which is the click-through macOS gives (§5.1)
            if (target_process != GetCurrentProcessId()) {
                // the top level window is what activation names, because the click may land on a child (§5.1)
                const HWND root = GetAncestor(target, GA_ROOT);
                // the system may refuse a forced activation, which is why the click is only offered (§5.1)
                SetForegroundWindow(root != nullptr ? root : target);
                return;
            }
            // the point is translated into the target's client space, because the popup and the target differ (§5.1)
            POINT target_point = screen;
            if (!ScreenToClient(target, &target_point))
                return;
            // the translated point is what the target's hit test reads, because the original was popup space (§5.1)
            const LPARAM translated = MAKELPARAM(target_point.x, target_point.y);
            // the message is posted, because a synchronous cross process send could block this thread (§5.1)
            (void)PostMessageW(target, code, wparam, translated);
        }

        // forward a click on the trigger instead of dismissing, so the trigger can toggle its own surface (§5.1)
        bool forward_anchor_press(Win32WindowState* state, HWND popup, const POINT& screen, UINT code, WPARAM wparam) {
            // only a shown popup with an owner and a matching anchor takes this path (§5.1)
            if (!state->popup || !state->visible || state->owner == nullptr || !point_in_anchor(state, screen))
                return false;
            // the capture is released first, because the owner must receive the forwarded press (§5.1)
            if (GetCapture() == popup)
                ReleaseCapture();
            // the owner holds the trigger, so the press is posted there rather than to the popup it covers (§5.1)
            POINT owner_point = screen;
            if (!ScreenToClient(state->owner, &owner_point))
                return true;
            // the translated point is what the owner's hit test reads, because the original was popup space (§5.1)
            (void)PostMessageW(state->owner, code, wparam, MAKELPARAM(owner_point.x, owner_point.y));
            // a release the popup still receives completes this gesture, which it forwards in turn (§5.2)
            state->forwarded_release = code == WM_RBUTTONDOWN || code == WM_RBUTTONDBLCLK ? WM_RBUTTONUP : (code == WM_XBUTTONDOWN || code == WM_XBUTTONDBLCLK ? WM_XBUTTONUP : 0U);
            return true;
        }

        // post the release a forwarded margin press owes the owner, which completes the gesture it began (§5.2)
        void forward_release_owner(Win32WindowState* state, HWND popup, UINT code, WPARAM wparam, LPARAM lparam) {
            // an owner that is gone has no gesture to complete, which the quiet drop reports (§5.1)
            if (state->owner == nullptr)
                return;
            // the popup point is opened to the screen, because the owner measures its own client space (§5.1)
            POINT owner_point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            // a failed conversion keeps the release undelivered, which the owner sees as a cancelled gesture (§5.1)
            if (!ClientToScreen(popup, &owner_point) || !ScreenToClient(state->owner, &owner_point))
                return;
            // the translated point is what the owner's hit test reads, because the original was popup space (§5.1)
            (void)PostMessageW(state->owner, code, wparam, MAKELPARAM(owner_point.x, owner_point.y));
        }

        // the utf8 of one composition string the context carries, empty when it names none (§8.3)
        std::string composition_string(HIMC context, DWORD kind) {
            // the length is measured once in bytes, because the api answers the measure before the copy (§8.3)
            const LONG bytes = ImmGetCompositionStringW(context, kind, nullptr, 0);
            // a string that is not there carries none, which the empty read reports (§8.3)
            if (bytes <= 0)
                return {};
            // the units are read into the measured span, because the marshaller keeps the utf16 form (§8.3)
            std::wstring wide(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
            ImmGetCompositionStringW(context, kind, wide.data(), bytes);
            return utf8_from_units(wide.data(), static_cast<int>(wide.size()));
        }

        // recover a straight colour channel from a premultiplied one, which a win32 icon blends with (§5.1)
        std::uint8_t straight_channel(std::uint8_t channel, std::uint8_t alpha) {
            // a transparent pixel carries no colour, so every channel stays zero (§5.1)
            if (alpha == 0)
                return 0;
            // the channel is divided back out, rounding to the nearest step (§5.1)
            const std::uint32_t scaled = (static_cast<std::uint32_t>(channel) * 255u + alpha / 2u) / alpha;
            // the rounded value saturates at the byte range, because a premultiplied channel may reach it (§5.1)
            return static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, scaled));
        }

        // the bitmap a win32 icon conversion owns, which the scope releases once the icon copies it (§5.1)
        struct BitmapHandle
        {
            // the bitmap the conversion created, which is null until CreateDIBSection answers (§5.1)
            HBITMAP bitmap = nullptr;

            // the bitmap is released when the scope ends, because CreateIconIndirect copies it (§5.1)
            ~BitmapHandle() {
                // a created bitmap is released, which a null handle has no work for (§5.1)
                if (bitmap != nullptr)
                    DeleteObject(bitmap);
            }
        };

        // build a win32 icon from a premultiplied image, which WM_SETICON installs per window (§5.1)
        HICON icon_from_image(const ImageResource& image) {
            // the extent is the square the icon advertises, which the set validated at creation (§6.4)
            const LONG width = static_cast<LONG>(image.width());
            const LONG height = static_cast<LONG>(image.height());
            // the decoded pixels are what the conversion reads (§6.4)
            const std::span<const std::uint8_t> source = image.pixels();
            // the header describes a top down 32-bit bitmap, which is the layout an icon uses (§5.1)
            BITMAPV5HEADER header{};
            header.bV5Size = sizeof(header);
            header.bV5Width = width;
            header.bV5Height = -height;
            header.bV5Planes = 1;
            header.bV5BitCount = 32;
            header.bV5Compression = BI_BITFIELDS;
            header.bV5CSType = LCS_WINDOWS_COLOR_SPACE;
            header.bV5RedMask = 0x00FF0000;
            header.bV5GreenMask = 0x0000FF00;
            header.bV5BlueMask = 0x000000FF;
            header.bV5AlphaMask = 0xFF000000;
            // the screen context is what a dib section is created through (§5.1)
            HDC screen = GetDC(nullptr);
            // the colour bitmap receives the converted pixels, which the icon copies from (§5.1)
            void* color_bits = nullptr;
            // a context the system refused creates no bitmap, which the conversion guard reports as no icon (§5.1)
            BitmapHandle color{screen != nullptr ? CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &color_bits, nullptr, 0) : nullptr};
            // the mask marks every pixel opaque, because the alpha channel carries the shape (§5.1)
            void* mask_bits = nullptr;
            BITMAPINFO mask_info{};
            mask_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            mask_info.bmiHeader.biWidth = width;
            mask_info.bmiHeader.biHeight = height;
            mask_info.bmiHeader.biPlanes = 1;
            mask_info.bmiHeader.biBitCount = 1;
            BitmapHandle mask{screen != nullptr ? CreateDIBSection(screen, &mask_info, DIB_RGB_COLORS, &mask_bits, nullptr, 0) : nullptr};
            // the context is released once both bitmaps exist, because neither keeps it (§5.1)
            if (screen != nullptr)
                ReleaseDC(nullptr, screen);
            // the pixels and the icon are built only when both bitmaps exist (§5.1)
            HICON icon = nullptr;
            if (color.bitmap != nullptr && color_bits != nullptr && mask.bitmap != nullptr && mask_bits != nullptr) {
                // the mask starts opaque, which the alpha channel then cuts per pixel (§5.1)
                std::memset(mask_bits, 0, ((static_cast<std::size_t>(width) + 31u) / 32u) * 4u * static_cast<std::size_t>(height));
                auto* target = static_cast<std::uint8_t*>(color_bits);
                // every premultiplied rgba pixel becomes one straight bgra icon pixel (§5.1)
                for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * static_cast<std::size_t>(height); pixel++) {
                    const std::uint8_t* rgba = source.data() + pixel * 4u;
                    const std::uint8_t alpha = rgba[3];
                    // the straight channels are what a win32 icon blends, not the premultiplied ones (§5.1)
                    target[pixel * 4u + 0u] = straight_channel(rgba[2], alpha);
                    target[pixel * 4u + 1u] = straight_channel(rgba[1], alpha);
                    target[pixel * 4u + 2u] = straight_channel(rgba[0], alpha);
                    target[pixel * 4u + 3u] = alpha;
                }
                // the icon copies both bitmaps, which the guards release afterwards (§5.1)
                ICONINFO info{};
                info.fIcon = TRUE;
                info.hbmColor = color.bitmap;
                info.hbmMask = mask.bitmap;
                icon = CreateIconIndirect(&info);
            }
            // the bitmap guards release the source bitmaps when the scope ends (§5.1)
            return icon;
        }

        // build the icon of one extent from the set, which the title bar and the switcher read (§5.1)
        HICON icon_for(const IconSet& icons, std::size_t extent) {
            // the closest size is what the title bar metric asks for, which the set resolves (§5.1)
            const std::shared_ptr<const ImageResource> image = icons.closest_to(extent);
            // a set with no usable image installs nothing (§5.1)
            if (!image)
                return nullptr;
            // the image becomes the icon the window owns (§5.1)
            return icon_from_image(*image);
        }

        // install the resolved window icon, which win32 keeps per window (§5.1)
        void apply_icons(Win32WindowState* state, const std::shared_ptr<const IconSet>& icons) {
            // a window without an icon keeps the class default, which is today's behavior (§5.1)
            if (!icons)
                return;
            // the big icon is the one the title bar and alt-tab show (§5.1)
            state->big_icon = icon_for(*icons, static_cast<std::size_t>(GetSystemMetrics(SM_CXICON)));
            // the small icon is the one a small title bar shows (§5.1)
            state->small_icon = icon_for(*icons, static_cast<std::size_t>(GetSystemMetrics(SM_CXSMICON)));
            // a converted icon is installed on the window, which replaces the class default (§5.1)
            if (state->big_icon != nullptr)
                SendMessageW(state->window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(state->big_icon));
            // the small icon follows the same per window rule (§5.1)
            if (state->small_icon != nullptr)
                SendMessageW(state->window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(state->small_icon));
        }

        // release the icons the window owns, which neither the class nor the system releases (§5.1)
        void destroy_icons(Win32WindowState* state) {
            // the big icon is released once the native window that showed it is gone (§5.1)
            if (state->big_icon != nullptr) {
                DestroyIcon(state->big_icon);
                state->big_icon = nullptr;
            }
            // the small icon is released the same way (§5.1)
            if (state->small_icon != nullptr) {
                DestroyIcon(state->small_icon);
                state->small_icon = nullptr;
            }
        }

        // apply the process identity the taskbar groups windows by, which win32 keeps for the process (§5.3)
        void apply_application_id(const std::string& id) {
            // an empty identity keeps the executable derived one, which is today's behavior (§5.3)
            if (id.empty())
                return;
            // the shell api reads utf16, which the platform encoding converts (§5.3)
            const std::wstring identity = wide_from_utf8(id);
            // the process adopts the id before the window is created, which grouping reads (§5.3)
            SetCurrentProcessExplicitAppUserModelID(identity.c_str());
        }

        // the window procedure that turns native messages into normalized events, which every window shares (§5.3)
        LRESULT CALLBACK window_proc(HWND window, UINT code, WPARAM wparam, LPARAM lparam) {
            // the create call carries the state through its creation struct, which is the only path to it (§5.3)
            if (code == WM_NCCREATE) {
                auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
                SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
                return DefWindowProcW(window, code, wparam, lparam);
            }
            // the state is the window's own, which the create message stored and every later message reads (§5.3)
            auto* state = reinterpret_cast<Win32WindowState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            // a window with no state is past the framework, so the default window handles it (§4.2)
            if (state == nullptr)
                return DefWindowProcW(window, code, wparam, lparam);
            // transient surfaces follow a moved owner before the listener gate, because placement is platform state (§5.1)
            if (code == WM_WINDOWPOSCHANGED) {
                // a moved owner moves its transient surfaces, which win32 does not do for an owned window (§5.1)
                if (!state->popup)
                    reposition_owned_popups(window);
                // the default handling is kept, because the system still owns the window position state (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            // a destroyed window drops its handle before the listener gate, because the handle outlives it (§4.2)
            if (code == WM_DESTROY) {
                // a child releases its owner on the destroy path, which covers an external close too (§5.1)
                detach_from_owner(window);
                // the handle is dropped first, because a destroy of a recycled handle would hit another window (§4.2)
                state->window = nullptr;
                // a window with no listener still closed natively, which the default handling leaves alone (§4.2)
                if (state->listener == nullptr)
                    return DefWindowProcW(window, code, wparam, lparam);
                // the native window reports that it closed, which is the closed notification of §5.2
                state->listener->on_platform_closed();
                return 0;
            }
            // a window with no listener is past the framework, so the default window handles it (§4.2)
            if (state->listener == nullptr)
                return DefWindowProcW(window, code, wparam, lparam);
            // the platform events are normalized below, one native message family at a time (§5.3, §8.3)
            switch (code) {
            case WM_SIZE: {
                // a minimized window reports a zero client area, which is not a metrics change to raise (§5.3)
                if (wparam == SIZE_MINIMIZED)
                    return 0;
                // the framework receives the metrics the platform now reports (§5.3)
                state->listener->on_platform_resize(metrics_of(window, state->popup));
                return 0;
            }
            case WM_DPICHANGED: {
                // the suggested rect is what the system sized the window for under the new dpi (AD-27)
                const auto* suggested = reinterpret_cast<const RECT*>(lparam);
                // the window is moved and resized in one call, because two of them would flash a frame (AD-27)
                SetWindowPos(window, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
                // the scale change is a metrics change, because the pixel size moved with it (AD-27)
                state->listener->on_platform_resize(metrics_of(window, state->popup));
                return 0;
            }
            case WM_CLOSE: {
                // the native close request asks the framework first, which may veto it (§5.2)
                if (state->listener->on_platform_close_request())
                    DestroyWindow(window);
                return 0;
            }
            case WM_MOUSEACTIVATE: {
                // a popup never takes activation from its owner, so the trigger stays focused (§5.1)
                if (state->popup)
                    return MA_NOACTIVATE;
                // every ordinary window keeps the system activation policy (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_LBUTTONDBLCLK:
            case WM_LBUTTONDOWN: {
                // a new press ends any release still owed the owner, because the gesture it completed is over (§5.2)
                state->forwarded_release = 0;
                // a press a shown popup receives dismisses it, which the click outside the frame is (§5.1)
                if (state->popup && state->visible && point_is_outside_card(state, window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam))) {
                    // the screen point is opened before the dismissal, which may tear the window down (§5.1)
                    POINT screen{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                    ClientToScreen(window, &screen);
                    // a click on the trigger belongs to the control, which toggles the popup itself (§5.1)
                    if (forward_anchor_press(state, window, screen, code, wparam))
                        return 0;
                    // the popups the click missed are dismissed, which is what every monitor of the reference takes (§5.1)
                    dismiss_registered_popups();
                    // the press is forwarded, because the click still reaches whatever the user actually clicked (§5.1)
                    forward_press(screen, code, wparam);
                    return 0;
                }
                // the capture keeps a drag alive outside the window, which a press started inside continues (§8.3)
                SetCapture(window);
                // a popup opened from this press must not steal the capture before the matching release (§5.1)
                state->mouse_down = true;
                Event message;
                message.kind = EventKind::PointerDown;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the primary button is the one that activates, which every control reads (§8.3)
                message.button = PointerButton::Left;
                // the native sequence counts multiple clicks, which a text selection reads (§8.3)
                message.click_count = click_count_for(*state, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_MBUTTONDBLCLK:
            case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN:
            case WM_RBUTTONDOWN: {
                // a new press ends any release still owed the owner, because the gesture it completed is over (§5.2)
                state->forwarded_release = 0;
                // a press in the margin belongs to the trigger when it covers one, whatever the button (§5.2)
                if (state->popup && state->visible && point_is_outside_card(state, window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam))) {
                    // the screen point is opened before the dismissal, which may tear the window down (§5.1)
                    POINT screen{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                    ClientToScreen(window, &screen);
                    // the trigger reclaims its own press, which the secondary button reaches the control with (§5.2)
                    if (forward_anchor_press(state, window, screen, code, wparam))
                        return 0;
                    // the popups the click missed are dismissed, which is what every monitor of the reference takes (§5.1)
                    dismiss_registered_popups();
                    // the press is forwarded, because the click still reaches whatever the user actually clicked (§5.1)
                    forward_press(screen, code, wparam);
                    return 0;
                }
                // a middle press drags like the primary one, while a secondary press only asks for the menu (§8.3)
                if (code == WM_MBUTTONDOWN || code == WM_MBUTTONDBLCLK) {
                    // the capture keeps a middle drag alive outside the window (§8.3)
                    SetCapture(window);
                    // the shared flag tells the popup handoff that a press is still held (§5.1)
                    state->mouse_down = true;
                }
                Event message;
                message.kind = EventKind::PointerDown;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the message names the button, which the controller turns into a press or a menu request (§8.3)
                message.button = (code == WM_MBUTTONDOWN || code == WM_MBUTTONDBLCLK) ? PointerButton::Middle : PointerButton::Right;
                // the native sequence counts multiple clicks, which every button reports the same way (§8.3)
                message.click_count = click_count_for(*state, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_LBUTTONUP: {
                // the press is over before the event runs, so a popup opened during it may take the capture next (§5.1)
                state->mouse_down = false;
                // the capture is released on the button that took it, because no drag is left to continue (§8.3)
                if (GetCapture() == window)
                    ReleaseCapture();
                Event message;
                message.kind = EventKind::PointerUp;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the primary button is the release every control reads as its own (§8.3)
                message.button = PointerButton::Left;
                state->listener->on_platform_event(message);
                // an owner that opened a popup on this press hands the capture to it after the release is delivered (§5.1)
                if (!state->popup)
                    arm_owned_popup_capture(window);
                return 0;
            }
            case WM_MBUTTONUP: {
                // the press is over before the event runs, which the shared flag reports (§5.1)
                state->mouse_down = false;
                // the capture belongs to the middle drag, so the release that ends it drops the capture (§8.3)
                if (GetCapture() == window)
                    ReleaseCapture();
                Event message;
                message.kind = EventKind::PointerUp;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the middle button ends the drag it started, which keeps a primary drag untouched (§8.3)
                message.button = PointerButton::Middle;
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_RBUTTONUP: {
                // a release that completes a press forwarded from the margin reaches the owner too (§5.2)
                if (state->forwarded_release == code) {
                    // the gesture ends with this release, which the owner receives even if it closed the popup (§5.2)
                    state->forwarded_release = 0;
                    forward_release_owner(state, window, code, wparam, lparam);
                    // the popup keeps the capture its outside press relies on, unless another surface took it (§5.1)
                    if (state->visible && GetCapture() == nullptr)
                        SetCapture(window);
                    return 0;
                }
                Event message;
                message.kind = EventKind::PointerUp;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the secondary release pairs with the press that asked for the menu (§8.3)
                message.button = PointerButton::Right;
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_XBUTTONDBLCLK:
            case WM_XBUTTONDOWN: {
                // a new press ends any release still owed the owner, because the gesture it completed is over (§5.2)
                state->forwarded_release = 0;
                // a press in the margin belongs to the trigger when it covers one, whatever the button (§5.2)
                if (state->popup && state->visible && point_is_outside_card(state, window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam))) {
                    // the screen point is opened before the dismissal, which may tear the window down (§5.1)
                    POINT screen{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                    ClientToScreen(window, &screen);
                    // the trigger reclaims its own press, which the extra button reaches the control with (§5.2)
                    if (forward_anchor_press(state, window, screen, code, wparam))
                        return 0;
                    // the popups the click missed are dismissed, which is what every monitor of the reference takes (§5.1)
                    dismiss_registered_popups();
                    // the press is forwarded, because the click still reaches whatever the user actually clicked (§5.1)
                    forward_press(screen, code, wparam);
                    return 0;
                }
                Event message;
                message.kind = EventKind::PointerDown;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // a button beyond the three named ones reaches the framework as another button (§8.3)
                message.button = PointerButton::Other;
                // the native sequence counts multiple clicks, which an extra button reports the same way (§8.3)
                message.click_count = click_count_for(*state, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                state->listener->on_platform_event(message);
                // the extra button is consumed, because the system would otherwise answer it with an app command (§8.3)
                return TRUE;
            }
            case WM_XBUTTONUP: {
                // a release that completes a press forwarded from the margin reaches the owner too (§5.2)
                if (state->forwarded_release == code) {
                    // the gesture ends with this release, which the owner receives even if it closed the popup (§5.2)
                    state->forwarded_release = 0;
                    forward_release_owner(state, window, code, wparam, lparam);
                    // the popup keeps the capture its outside press relies on, unless another surface took it (§5.1)
                    if (state->visible && GetCapture() == nullptr)
                        SetCapture(window);
                    return TRUE;
                }
                Event message;
                message.kind = EventKind::PointerUp;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the extra button release pairs with its press, which leaves every named button alone (§8.3)
                message.button = PointerButton::Other;
                state->listener->on_platform_event(message);
                // the release is consumed as well, so no app command follows the press (§8.3)
                return TRUE;
            }
            case WM_MOUSEMOVE: {
                Event message;
                message.kind = EventKind::PointerMove;
                message.position = logical_from_client(window, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
                // the held buttons travel with the move, which lets a drag name the gesture it belongs to (§8.3)
                message.button = (wparam & MK_MBUTTON) != 0 ? PointerButton::Middle : ((wparam & MK_RBUTTON) != 0 ? PointerButton::Right : PointerButton::Left);
                state->listener->on_platform_event(message);
                // the client area is tracked, because leaving it is a departure no further move reports (§8.3)
                if (!state->tracking_mouse) {
                    // the leave is asked for once per entry, which the flag and the message pair up (§8.3)
                    TRACKMOUSEEVENT track{};
                    track.cbSize = sizeof(TRACKMOUSEEVENT);
                    track.dwFlags = TME_LEAVE;
                    track.hwndTrack = window;
                    state->tracking_mouse = TrackMouseEvent(&track) != FALSE;
                }
                return 0;
            }
            case WM_MOUSELEAVE: {
                // the tracking is over, so the next move inside the client area arms it again (§8.3)
                state->tracking_mouse = false;
                // the pointer is over no node of this window, so every hover it held ends (§8.3)
                state->listener->on_platform_pointer_exited();
                return 0;
            }
            case WM_MOUSEWHEEL: {
                // the wheel arrives in screen coordinates, which are converted to the client area it names (§8.3)
                POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ScreenToClient(window, &point);
                // the delta counts multiples of a notch, where a smaller one is a precision wheel's points (§8.3)
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                Event message;
                message.kind = EventKind::Wheel;
                message.position = logical_from_client(window, point.x, point.y);
                // a whole notch count is lines and anything finer is points, which the unit travels as (§8.3)
                message.precision = delta % WHEEL_DELTA == 0 ? ScrollPrecision::Line : ScrollPrecision::Point;
                // the scroll is notches for a line wheel and raw points for a precision one (§8.3)
                message.scroll = message.precision == ScrollPrecision::Line ? static_cast<float>(delta / WHEEL_DELTA) : static_cast<float>(delta);
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                Event message;
                message.kind = EventKind::KeyDown;
                message.key = key_from_wparam(wparam);
                message.modifiers = modifiers_from_keyboard();
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_KEYUP:
            case WM_SYSKEYUP: {
                Event message;
                message.kind = EventKind::KeyUp;
                message.key = key_from_wparam(wparam);
                message.modifiers = modifiers_from_keyboard();
                state->listener->on_platform_event(message);
                return 0;
            }
            case WM_SETFOCUS: {
                // gaining keyboard focus restores the cue the window hid while it was inactive (§5.1, §8.3)
                state->listener->on_platform_focus_gained();
                // the activation flow needs no other answer, which the default procedure carries (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_ACTIVATE: {
                // losing activation ends a drag whose release the window will never receive (§5.1, §8.3)
                if (LOWORD(wparam) == WA_INACTIVE)
                    state->listener->on_platform_focus_lost();
                // the activation flow needs no other answer, which the default procedure carries (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_ACTIVATEAPP: {
                // losing activation is announced to the window that had it, and every popup dismisses on (§5.1, §8.4)
                if (wparam == FALSE)
                    dismiss_registered_popups();
                // the activation flow needs no other answer, which the default procedure carries (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_IME_SETCONTEXT: {
                // the system composition window is off, the framework paints its own mark, the candidate stays (§8.3)
                lparam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
                // the other input ui stays, which is what the anchor the framework pushed drives (§8.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_IME_STARTCOMPOSITION: {
                // the composition opens the mark the composing events carry, which the end message closes (§8.3)
                state->composing = true;
                return 0;
            }
            case WM_IME_COMPOSITION: {
                // the input method is reached through the window, which the composition strings are read from (§8.3)
                HIMC context = ImmGetContext(window);
                // a window with no input method shapes nothing, so a composition without one is dropped (§8.3)
                if (context == nullptr)
                    return 0;
                // the committed string is what a finalised mark became, which a commit replaces the mark by (§8.3)
                if ((lparam & GCS_RESULTSTR) != 0) {
                    Event message;
                    message.kind = EventKind::TextInput;
                    message.text = composition_string(context, GCS_RESULTSTR);
                    // the framework is told, which a field inserts at its own caret (§8.3)
                    state->listener->on_platform_event(message);
                }
                // the in flight string is what a mark holds, which is what the field paints as it is (§8.3)
                if ((lparam & GCS_COMPSTR) != 0) {
                    Event message;
                    message.kind = EventKind::Composing;
                    message.text = composition_string(context, GCS_COMPSTR);
                    // the framework is told, which a field paints the mark its own way (§8.3)
                    state->listener->on_platform_event(message);
                }
                // the context is released, because the window holds it only for this call (§8.3)
                ImmReleaseContext(window, context);
                return 0;
            }
            case WM_IME_ENDCOMPOSITION: {
                // a composition that ended without a commit renounces its mark, which is reported empty (§8.3)
                if (state->composing) {
                    Event message;
                    message.kind = EventKind::Composing;
                    message.text = std::string();
                    state->listener->on_platform_event(message);
                }
                // the composition is closed, because the mark it carried is gone either way (§8.3)
                state->composing = false;
                return 0;
            }
            case WM_DWMCOLORIZATIONCOLORCHANGED: {
                // the accent or the scheme changing is an appearance change, which the framework is told of (§8.4)
                state->listener->on_platform_appearance_changed(system_appearance_report());
                // the colour needs no acknowledgement, so the default procedure carries the flow (§8.4)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_SETTINGCHANGE: {
                // a theme change arrives as a settings change the immersive colour set names (§8.4)
                const auto* names = lparam != 0 ? reinterpret_cast<const wchar_t*>(lparam) : nullptr;
                // the framework is told only of a real theme change, because an appearance event is one (§8.4)
                if (names != nullptr && wcscmp(names, L"ImmersiveColorSet") == 0)
                    state->listener->on_platform_appearance_changed(system_appearance_report());
                // the settings need no acknowledgement, which the default procedure carries (§5.3)
                return DefWindowProcW(window, code, wparam, lparam);
            }
            case WM_SYSCHAR:
                // an alt chord names a menu or an accelerator, which commits no text (§8.3)
                return 0;
            case WM_CHAR: {
                // the utf16 unit arrives split when a character needs a surrogate pair, so the halves join here (§8.3)
                const wchar_t unit = static_cast<wchar_t>(wparam);
                // a high surrogate waits for its low half, because half a character is not text (§8.3)
                if (unit >= 0xD800 && unit <= 0xDBFF) {
                    state->pending_surrogate = unit;
                    return 0;
                }
                // only a low surrogate completes the pending high half, because any other unit makes it a lone one (§8.3)
                const bool pair = state->pending_surrogate != 0 && unit >= 0xDC00 && unit <= 0xDFFF;
                wchar_t units[2] = {pair ? state->pending_surrogate : unit, pair ? unit : L'\0'};
                const int count = pair ? 2 : 1;
                // the pending half is spent either way, because a low surrogate or a plain unit ends the wait (§8.3)
                state->pending_surrogate = 0;
                // a control unit names a key the tree already routes, so it commits no text (§8.3)
                if (!is_text_unit(unit))
                    return 0;
                Event message;
                message.kind = EventKind::TextInput;
                message.text = utf8_from_units(units, count);
                // units that convert to nothing carry no text, which is not an event a receiver can read (§8.3)
                if (message.text.empty())
                    return 0;
                state->listener->on_platform_event(message);
                return 0;
            }
            default:
                return DefWindowProcW(window, code, wparam, lparam);
            }
        }

        // register the window class once per process, because a second registration is refused (§5.3)
        bool register_window_class() {
            WNDCLASSEXW window_class{};
            window_class.cbSize = sizeof(window_class);
            // the class redraws on either axis resize, because every resize repaints the whole surface anyway (§5.3)
            window_class.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
            window_class.lpfnWndProc = &window_proc;
            // the arrow is the ordinary cursor, cast wide because this file builds without the unicode define (§5.3)
            window_class.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
            // the system window colour brushes the surface before a renderer presents over it (§5.3)
            window_class.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_WINDOW + 1));
            window_class.lpszClassName = WINDOW_CLASS;
            // a class that did not register leaves every window refused, which the factory reports as null (§5.3)
            if (RegisterClassExW(&window_class) != 0)
                return true;
            // a class already registered is the same one this process registered before, so it proceeds (§5.3)
            return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }

        // the window style the options describe, which mirrors the documented appkit mask one bit at a time (§5.1)
        DWORD style_for(const WindowOptions& options) {
            // a popup is a borderless transient surface, which win32 draws with no chrome at all (§5.1)
            if (options.role == WindowRole::Popup)
                return WS_OVERLAPPED | WS_POPUP;
            // the resolved chrome names the title bar actions the frame carries (§5.1)
            const WindowChrome chrome = options.chrome();
            // every albor window carries the caption and the system menu every frame action rides (§5.3)
            DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
            // a resizable frame adds the thick frame, which is the sizing border (§5.1)
            if (chrome.resizable)
                style |= WS_THICKFRAME;
            // a maximizable frame adds the maximize box, which validation ties to resize (§5.1)
            if (chrome.maximizable)
                style |= WS_MAXIMIZEBOX;
            // a minimizable frame adds the minimize box, which a fixed dialog omits (§5.1)
            if (chrome.minimizable)
                style |= WS_MINIMIZEBOX;
            return style;
        }

        // the dpi a window is created under, which the system screen reports before any window exists (AD-27)
        UINT initial_dpi() {
            // the system dpi is the best answer before a window exists, which the first scale change corrects (AD-27)
            const UINT dpi = GetDpiForSystem();
            return dpi == 0 ? 96 : dpi;
        }
    } // namespace

    namespace
    {
        // place a popup under its owner's anchor and keep it inside the monitor work area (§5.1)
        void position_popup(HWND popup, HWND owner, Rect anchor_rect, Size size, float content_inset) {
            // an owner that is gone cannot place a child, so the cascade position stands (§5.1)
            if (owner == nullptr)
                return;
            // the owner dpi turns the logical anchor and popup extent into the physical frame (§5.3, AD-27)
            const float scale = static_cast<float>(GetDpiForWindow(owner)) / 96.0f;
            // the card starts one inset inside the window, so the card hangs at the anchor (§5.2)
            const int inset = static_cast<int>(std::lround(static_cast<double>(content_inset) * scale));
            // the anchor is a client point, which the screen conversion needs before the popup is placed (§5.1)
            POINT anchor{static_cast<LONG>(std::lround(static_cast<double>(anchor_rect.x) * scale)), static_cast<LONG>(std::lround(static_cast<double>(anchor_rect.y) * scale))};
            // a failed conversion keeps the cascade position, which is a refused placement (§5.1)
            if (!ClientToScreen(owner, &anchor))
                return;
            // the popup extent follows the owner scale, because the options size is logical (§5.3, AD-27)
            const int width = static_cast<int>(std::lround(static_cast<double>(size.width) * scale));
            const int height = static_cast<int>(std::lround(static_cast<double>(size.height) * scale));
            // the monitor the owner occupies is the work area the popup must stay inside (§5.1)
            MONITORINFO monitor{};
            monitor.cbSize = sizeof monitor;
            if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor))
                return;
            // the popup hangs below the anchor first, which is the conventional dropdown position (§5.1)
            int x = static_cast<int>(anchor.x) - inset;
            int y = static_cast<int>(anchor.y) + static_cast<int>(std::lround(static_cast<double>(anchor_rect.height) * scale)) - inset;
            // the popup flips above the anchor when the work area has no room below (§5.1)
            if (y + height > monitor.rcWork.bottom)
                y = static_cast<int>(anchor.y) - height + inset;
            // the popup is clamped into the work area, so a trigger at an edge still shows the list (§5.1)
            x = std::clamp(x, static_cast<int>(monitor.rcWork.left), std::max(static_cast<int>(monitor.rcWork.left), static_cast<int>(monitor.rcWork.right) - width));
            y = std::clamp(y, static_cast<int>(monitor.rcWork.top), std::max(static_cast<int>(monitor.rcWork.top), static_cast<int>(monitor.rcWork.bottom) - height));
            // the frame is applied without activation, which keeps the owner focused (§5.1)
            SetWindowPos(popup, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
        }
    } // namespace

    std::unique_ptr<Win32PlatformWindow> Win32PlatformWindow::create(const WindowOptions& options) {
        // an option set the framework refuses is never handed to win32 (§5.1)
        if (!options.valid())
            return nullptr;
        // the window class is what every window is created from, and it exists once the first window is (§5.3)
        static const bool registered = register_window_class();
        if (!registered)
            return nullptr;
        // the initial size is logical pixels grown by the scale the screen reports (AD-27)
        const UINT dpi = initial_dpi();
        const float scale = static_cast<float>(dpi) / 96.0f;
        RECT frame{0, 0, static_cast<LONG>(std::lround(options.size.width * scale)), static_cast<LONG>(std::lround(options.size.height * scale))};
        // the frame is adjusted for the borders and title bar, because the options size the client area (§5.1)
        const DWORD style = style_for(options);
        AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
        // the state is shared with the window procedure, which reaches it through the window's own user data (§4.2)
        std::shared_ptr<Win32WindowState> state = std::make_shared<Win32WindowState>();
        // the creation style is kept, because a later resize has to adjust against the very frame this window has (§5.1)
        state->style = style;
        // the popup flag is kept, which is what the show path and the dismissal consult (§5.1)
        state->popup = options.role == WindowRole::Popup;
        // the owner and anchor are kept, because every dismissal needs to tell the trigger from the outside (§5.1)
        if (state->popup) {
            // the owner is the hwnd the options named, which is also passed as the create owner (§5.1)
            state->owner = options.native_parent.valid() ? static_cast<HWND>(const_cast<void*>(options.native_parent.object())) : nullptr;
            // the anchor is logical client space, which the dpi conversion reads on use (§5.1, AD-27)
            state->anchor = options.anchor;
            // the popup extent is logical too, because every placement scales it by the owner dpi (§5.3, AD-27)
            state->popup_size = options.size;
            // the cast inset is what places the card and tells an outside press from a content one (§5.2, §6.2)
            state->content_inset = options.content_inset;
        }
        // a popup joins the registered set, which the deactivation message is forwarded across (§5.1, §8.4)
        if (state->popup)
            popup_registry().push_back(state);
        // the extended styles name the popup layer, which the composition floats over the ordinary windows (§5.1)
        const DWORD ex_style = ex_style_for(options);
        // a popup is owned by its trigger window, while an ordinary window keeps the system cascade (§5.1)
        HWND owner = options.native_parent.valid() ? static_cast<HWND>(const_cast<void*>(options.native_parent.object())) : nullptr;
        // the process identity is applied before the window exists, because taskbar grouping reads it then (§5.3)
        apply_application_id(options.application_id);
        // the window is created at the system cascade, and a popup is placed against its anchor below (§5.3)
        HWND window = CreateWindowExW(ex_style, WINDOW_CLASS, wide_from_utf8(options.title).c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, frame.right - frame.left, frame.bottom - frame.top, owner, nullptr, GetModuleHandleW(nullptr), state.get());
        // a window win32 refused leaves the factory reporting no window, which is the quiet refusal of §5.1
        if (window == nullptr)
            return nullptr;
        // the state now names its window, which is what the metrics and the handle read (§5.3)
        state->window = window;
        // a frame that removes close keeps its system menu and drops only the close command (§5.1)
        if (!options.chrome().closable) {
            // the system menu hosts the close action, which a titled window always carries (§5.1)
            HMENU system_menu = GetSystemMenu(window, FALSE);
            if (system_menu != nullptr) {
                // the deleted command disables the title-bar close action, which the other actions survive (§5.1)
                DeleteMenu(system_menu, SC_CLOSE, MF_BYCOMMAND);
                // the title bar redraws the close state, which the deleted command leaves disabled (§5.1)
                DrawMenuBar(window);
            }
        }
        // a popup carries no title bar, so the icon is installed only on a window that shows one (§5.1)
        if (!state->popup)
            apply_icons(state.get(), options.icon);
        // a popup with an owner is placed under the anchor before it is ever shown (§5.1)
        if (state->popup && owner != nullptr)
            position_popup(window, owner, state->anchor, state->popup_size, state->content_inset);
        // the framework shows the window itself, because the registry binds the listener before it appears (§5.3)
        return std::unique_ptr<Win32PlatformWindow>(new Win32PlatformWindow(std::move(state)));
    }

    Win32PlatformWindow::~Win32PlatformWindow() {
        // the listener is detached first, because a teardown message would otherwise reach a half dead object (§4.2)
        m_state->listener = nullptr;
        // the capture a popup took at show is released, because the teardown of the window ends it (§5.1)
        if (m_state->window != nullptr && GetCapture() == m_state->window)
            ReleaseCapture();
        // a child releases its owner before it is destroyed, which is the win32 half of the appkit detach (§5.1)
        detach_from_owner(m_state->window);
        // the native window is destroyed last, so its window procedure never sees a dead framework window (§4.2)
        if (m_state->window != nullptr) {
            DestroyWindow(m_state->window);
            m_state->window = nullptr;
        }
        // the icons belong to the window, so they are released with it (§5.1)
        destroy_icons(m_state.get());
        m_state->frame_requested = false;
        m_state->visible = false;
    }

    void Win32PlatformWindow::set_listener(PlatformWindowListener* listener) {
        // the window procedure reads the listener through the state, which every message already shares (§5.3)
        m_state->listener = listener;
    }

    void Win32PlatformWindow::show() {
        // a window that was destroyed has nothing to show (§5.3)
        if (m_state->window == nullptr)
            return;
        // a popup is non activating, which is what the appkit show also avoids (§5.1)
        if (m_state->popup) {
            // the owner may have moved since the last show, so the anchor is placed again (§5.1)
            position_popup(m_state->window, m_state->owner, m_state->anchor, m_state->popup_size, m_state->content_inset);
            ShowWindow(m_state->window, SW_SHOWNOACTIVATE);
            // the owner state tells whether this show lands inside the press that opened the popup (§5.1)
            bool owner_pressed = false;
            if (m_state->owner != nullptr) {
                const auto* owner_state = reinterpret_cast<Win32WindowState*>(GetWindowLongPtrW(m_state->owner, GWLP_USERDATA));
                owner_pressed = owner_state != nullptr && owner_state->mouse_down;
            }
            // a popup opened by a press waits for the owner release, while a keyboard open takes the capture now (§5.1)
            if (!owner_pressed)
                SetCapture(m_state->window);
        }
        else {
            ShowWindow(m_state->window, SW_SHOW);
            // the window is brought forward and focused, which is the foreground activation the appkit show does (§5.3)
            SetForegroundWindow(m_state->window);
            SetFocus(m_state->window);
        }
        m_state->visible = true;
    }

    void Win32PlatformWindow::activate() {
        // a window that was destroyed has nothing to bring forward (§5.3)
        if (m_state->window == nullptr)
            return;
        // a popup never takes activation from its owner, because it is non activating (§5.1)
        if (m_state->popup)
            return;
        // the window is shown and focused, which is the key status a dialog needs (§5.1)
        ShowWindow(m_state->window, SW_SHOW);
        SetForegroundWindow(m_state->window);
        SetFocus(m_state->window);
        m_state->visible = true;
    }

    void Win32PlatformWindow::hide() {
        // a window that was destroyed was never on screen (§5.3)
        if (m_state->window == nullptr)
            return;
        // the capture a popup took at show is released, because the window taken off screen holds nothing (§5.1)
        if (GetCapture() == m_state->window)
            ReleaseCapture();
        ShowWindow(m_state->window, SW_HIDE);
        m_state->visible = false;
    }

    void Win32PlatformWindow::set_title(std::string_view title) {
        // a window that was destroyed has no title bar to write into (§5.3)
        if (m_state->window == nullptr)
            return;
        SetWindowTextW(m_state->window, wide_from_utf8(title).c_str());
    }

    void Win32PlatformWindow::set_size(Size size) {
        // a window that was destroyed cannot be resized (§5.3)
        if (m_state->window == nullptr)
            return;
        // the requested size is the client area in logical pixels, which the frame grows around (§5.1, AD-27)
        const UINT dpi = GetDpiForWindow(m_state->window);
        const float scale = dpi == 0 ? 1.0f : static_cast<float>(dpi) / 96.0f;
        RECT frame{0, 0, static_cast<LONG>(std::lround(size.width * scale)), static_cast<LONG>(std::lround(size.height * scale))};
        // the frame is adjusted against the creation style and the window dpi, because that is the frame it has (§5.1)
        AdjustWindowRectExForDpi(&frame, m_state->style, FALSE, 0, dpi);
        // the origin is kept and no other window moves, so the window grows from the corner the user placed it at (§7.4)
        SetWindowPos(m_state->window, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        // a popup that was resized remembers the new extent, because every show reapplies it (§5.1)
        if (m_state->popup)
            m_state->popup_size = size;
    }

    WindowMetrics Win32PlatformWindow::metrics() const {
        // a window that was destroyed has no metrics to report (§5.3)
        if (m_state->window == nullptr)
            return WindowMetrics{};
        return metrics_of(m_state->window, m_state->popup);
    }

    NativeWindowHandle Win32PlatformWindow::native_window_handle() const {
        // a window that was destroyed hands out the invalid handle, which a popup refuses (§5.1)
        if (m_state->window == nullptr)
            return NativeWindowHandle{};
        // the hwnd crosses as an opaque pointer, which no public header names (§3.5, AD-05)
        return NativeWindowHandle::from_object(reinterpret_cast<const void*>(m_state->window));
    }

    float Win32PlatformWindow::popup_shadow_inset() const {
        // the composition draws the popup alpha but no shadow, so the card reserves room for its cast (§5.2, §6.2)
        return POPUP_CONTENT_INSET;
    }

    bool Win32PlatformWindow::popup_presents_alpha() const {
        // the composition swap chain is premultiplied, so the popup presents the frame alpha (§5.2)
        return true;
    }

    void Win32PlatformWindow::dismiss_popup() {
        // the shared dismissal hides the surface and tells the framework, which is the outside press path (§5.1)
        albor::dismiss_popup(m_state.get());
    }

    void Win32PlatformWindow::set_content_inset(float inset) {
        // a margin that is not a positive finite number reserves nothing, which a refusal leaves behind (§5.2)
        m_state->content_inset = std::isfinite(inset) && inset > 0.0f ? inset : 0.0f;
        // a shown popup is placed again, because the card it hangs on moved with the margin (§5.2)
        if (m_state->popup && m_state->visible && m_state->window != nullptr)
            position_popup(m_state->window, m_state->owner, m_state->anchor, m_state->popup_size, m_state->content_inset);
    }

    NativeWindowHandle Win32PlatformWindow::native_handle() const {
        // a window that was destroyed hands out the invalid handle, which a backend refuses (§3.5)
        if (m_state->window == nullptr)
            return NativeWindowHandle{};
        // the window crosses into the framework as an opaque pointer, which no win32 type may name (§3.5, AD-05)
        return NativeWindowHandle::from_object(reinterpret_cast<const void*>(m_state->window));
    }

    SystemAppearance Win32PlatformWindow::system_appearance() const {
        // the appearance is a system value, so it is read fresh on every ask rather than cached (§5.3, §8.4)
        return system_appearance_report();
    }

    void Win32PlatformWindow::request_frame() {
        // the pacing source is owned by the event loop, so a window only records that it wants a frame (§4.3)
        m_state->frame_requested = true;
    }

    void Win32PlatformWindow::set_text_anchor(Rect anchor) {
        // a window that was destroyed has no input method to anchor (§8.3)
        if (m_state->window == nullptr)
            return;
        // the anchor is stored, which is what the exclusion is only handled through (§8.3)
        m_state->text_anchor = anchor;
        m_state->anchor_valid = true;
        // the input method is the one the window holds, which a session without one is the portable no-op under (§8.3)
        HIMC context = ImmGetContext(m_state->window);
        if (context == nullptr)
            return;
        // the anchor is in logical pixels, which the client area is measured in physical ones (AD-27)
        const float scale = scale_of(m_state->window);
        // the exclusion frame is the physical rect the composition window must not cover (§8.3)
        CANDIDATEFORM form{};
        form.dwIndex = 0;
        form.dwStyle = CFS_EXCLUDE;
        form.ptCurrentPos.x = static_cast<LONG>(anchor.x * scale);
        form.ptCurrentPos.y = static_cast<LONG>(anchor.y * scale);
        form.rcArea.left = form.ptCurrentPos.x;
        form.rcArea.top = form.ptCurrentPos.y;
        form.rcArea.right = form.rcArea.left + static_cast<LONG>(anchor.width * scale);
        form.rcArea.bottom = form.rcArea.top + static_cast<LONG>(anchor.height * scale);
        // the composition window is placed away from the caret rect, which is the anchor's whole meaning (§8.3)
        ImmSetCandidateWindow(context, &form);
        // the context is released, because the window owns it only for this call (§8.3)
        ImmReleaseContext(m_state->window, context);
    }

    void Win32PlatformWindow::set_text_selection(TextInputRange selection) {
        // a window that was destroyed has no input method to address a document through (§8.3)
        if (m_state->window == nullptr)
            return;
        // the selection is stored, which is what a reconversion re-checks before it replaces a span (§8.3)
        m_state->text_selection = selection;
    }

    bool Win32PlatformWindow::frame_requested() const {
        // the flag is what the next pacing tick consults to decide whether to draw (§4.3)
        return m_state->frame_requested;
    }

    bool Win32PlatformWindow::visible() const {
        // the flag is the framework's record of what it asked win32 to do (§5.1)
        return m_state->visible;
    }

    void Win32PlatformWindow::close() {
        // a window that was never created has nothing to close (§5.2)
        if (m_state->window == nullptr)
            return;
        // the listener is detached first, because closing raises messages the framework is already past (§4.2)
        m_state->listener = nullptr;
        // the capture a popup took at show is released, because the closing of the window ends it (§5.1)
        if (GetCapture() == m_state->window)
            ReleaseCapture();
        // a child releases its owner before it is destroyed, which is the win32 half of the appkit detach (§5.1)
        detach_from_owner(m_state->window);
        // the native window is destroyed without asking the framework, because the framework initiated this (§5.2)
        DestroyWindow(m_state->window);
        m_state->window = nullptr;
        // a closed window has nothing left to draw (§4.3)
        m_state->frame_requested = false;
        m_state->visible = false;
    }

    Win32PlatformWindow::Win32PlatformWindow(std::shared_ptr<Win32WindowState> state) :
        m_state(std::move(state)) {}
} // namespace albor
