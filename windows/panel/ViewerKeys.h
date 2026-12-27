#pragma once
// Which keys the viewer window takes from Windows and hands to the remote page.
// Free of Windows headers so the unit test also builds elsewhere.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace viewer {

enum Mods : uint8_t { kShift = 1, kCtrl = 2, kAlt = 4, kMeta = 8 };

// Set 1 scan codes, extended keys at +0x100, as WH_KEYBOARD_LL reports them.
constexpr uint16_t kExt = 0x100;
constexpr uint16_t kScanEscape = 0x01, kScanTab = 0x0F, kScanSpace = 0x39, kScanF4 = 0x3E;
constexpr uint16_t kScanPrint = kExt | 0x37, kScanAltPrint = 0x54;
constexpr uint16_t kScanWinLeft = kExt | 0x5B, kScanWinRight = kExt | 0x5C;

// W3C KeyboardEvent.code for a physical key, or nullptr for keys that stay local
// (volume, brightness, Hangul/Hanja and other keys the IME needs).
constexpr const char *keyCodeName(uint16_t id) {
    constexpr const char *kPlain[] = {
        nullptr, "Escape", "Digit1", "Digit2", "Digit3", "Digit4", "Digit5", "Digit6",
        "Digit7", "Digit8", "Digit9", "Digit0", "Minus", "Equal", "Backspace", "Tab",
        "KeyQ", "KeyW", "KeyE", "KeyR", "KeyT", "KeyY", "KeyU", "KeyI",
        "KeyO", "KeyP", "BracketLeft", "BracketRight", "Enter", "ControlLeft", "KeyA", "KeyS",
        "KeyD", "KeyF", "KeyG", "KeyH", "KeyJ", "KeyK", "KeyL", "Semicolon",
        "Quote", "Backquote", "ShiftLeft", "Backslash", "KeyZ", "KeyX", "KeyC", "KeyV",
        "KeyB", "KeyN", "KeyM", "Comma", "Period", "Slash", "ShiftRight", "NumpadMultiply",
        "AltLeft", "Space", "CapsLock", "F1", "F2", "F3", "F4", "F5",
        "F6", "F7", "F8", "F9", "F10", "Pause", "ScrollLock", "Numpad7",
        "Numpad8", "Numpad9", "NumpadSubtract", "Numpad4", "Numpad5", "Numpad6", "NumpadAdd", "Numpad1",
        "Numpad2", "Numpad3", "Numpad0", "NumpadDecimal", "PrintScreen", nullptr, "IntlBackslash", "F11",
        "F12",
    };
    if (id < sizeof(kPlain) / sizeof(kPlain[0])) return kPlain[id];
    switch (id) {
    case kExt | 0x1C: return "NumpadEnter";
    case kExt | 0x1D: return "ControlRight";
    case kExt | 0x35: return "NumpadDivide";
    case kExt | 0x36: return "ShiftRight"; // the hook flags the right Shift as extended
    case kExt | 0x37: return "PrintScreen";
    case kExt | 0x38: return "AltRight";
    case kExt | 0x45: return "NumLock";
    case kExt | 0x47: return "Home";
    case kExt | 0x48: return "ArrowUp";
    case kExt | 0x49: return "PageUp";
    case kExt | 0x4B: return "ArrowLeft";
    case kExt | 0x4D: return "ArrowRight";
    case kExt | 0x4F: return "End";
    case kExt | 0x50: return "ArrowDown";
    case kExt | 0x51: return "PageDown";
    case kExt | 0x52: return "Insert";
    case kExt | 0x53: return "Delete";
    case kExt | 0x5B: return "MetaLeft";
    case kExt | 0x5C: return "MetaRight";
    case kExt | 0x5D: return "ContextMenu";
    default: return nullptr;
    }
}

enum class KeyAction {
    Pass,    // Windows and the page handle it as usual
    Swallow, // nobody gets it
    Forward, // kept from Windows, sent to the page
    Release, // the user asked for the keyboard back
};

struct KeyOutcome {
    KeyAction action = KeyAction::Pass;
    const char *code = nullptr;
    bool repeat = false;
    uint8_t mods = 0;
};

// Ordinary keys keep their normal path, so typing, the IME and paste do not change. Only
// the combinations that Windows acts on itself are taken: everything with the Windows key,
// Alt+Tab, Alt+Esc, Alt+Space, Alt+F4, Ctrl+Esc, Ctrl+Shift+Esc and Print Screen.
class KeyRouter {
  public:
    // `nativeMods`: Shift, Ctrl and Alt as Windows sees them.
    KeyOutcome route(uint16_t id, bool down, uint8_t nativeMods, bool armed) {
        if (id >= held_.size()) return {};
        Held &held = held_[id];
        const char *code = keyCodeName(id);
        if (!down) {
            const Held was = held;
            held = Held::No;
            if (was == Held::Forwarded) return {KeyAction::Forward, code, false, mods(nativeMods)};
            return {was == Held::Stale ? KeyAction::Swallow : KeyAction::Pass};
        }
        if (held == Held::Forwarded) return {KeyAction::Forward, code, true, mods(nativeMods)};
        held = Held::No;
        if (!armed || !code) return {};

        const uint8_t m = mods(nativeMods);
        if (id == kScanEscape && m == (kShift | kCtrl | kAlt | kMeta)) {
            reset();
            held = Held::Stale;
            return {KeyAction::Release};
        }
        const bool win = id == kScanWinLeft || id == kScanWinRight;
        const bool altKey = id == kScanTab || id == kScanEscape || id == kScanSpace || id == kScanF4;
        const bool take = win || (m & kMeta) || id == kScanPrint || id == kScanAltPrint ||
                          ((m & kAlt) && altKey) || ((m & kCtrl) && id == kScanEscape);
        if (!take) return {};
        held = Held::Forwarded;
        return {KeyAction::Forward, code, false, mods(nativeMods)};
    }

    // The window lost the keyboard: the page has let go of every key. Windows never saw
    // the taken keys go down, so it must not see them come up either.
    void reset() {
        for (auto &h : held_)
            if (h == Held::Forwarded) h = Held::Stale;
    }

  private:
    enum class Held : uint8_t { No, Forwarded, Stale };
    std::array<Held, 0x200> held_{};

    bool on(uint16_t id) const { return held_[id] == Held::Forwarded; }
    uint8_t mods(uint8_t native) const {
        uint8_t m = native & (kShift | kCtrl | kAlt);
        if (on(0x2A) || on(0x36) || on(kExt | 0x36)) m |= kShift;
        if (on(0x1D) || on(kExt | 0x1D)) m |= kCtrl;
        if (on(0x38) || on(kExt | 0x38)) m |= kAlt;
        if (on(kScanWinLeft) || on(kScanWinRight)) m |= kMeta;
        return m;
    }
};

// "https://host:port" in lower case, or empty if the viewer must not open the address.
// Plain http is accepted for this PC only.
inline std::wstring originOf(std::wstring_view url) {
    std::wstring s;
    for (wchar_t c : url) {
        if (c <= L' ' || c == L'"' || c == L'\\') return {};
        s.push_back(c >= L'A' && c <= L'Z' ? wchar_t(c - L'A' + L'a') : c);
    }
    const bool https = s.rfind(L"https://", 0) == 0;
    if (!https && s.rfind(L"http://", 0) != 0) return {};
    const size_t start = https ? 8 : 7;
    s.resize(std::min(s.find_first_of(L"/?#", start), s.size()));
    const std::wstring host = s.substr(start);
    if (host.empty() || host[0] == L':' || host.find(L'@') != std::wstring::npos) return {};
    for (wchar_t c : host)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'.' || c == L':' ||
              c == L'[' || c == L']'))
            return {};
    const std::wstring standard = https ? L":443" : L":80";
    if (s.size() > start + standard.size() && s.compare(s.size() - standard.size(), standard.size(), standard) == 0)
        s.resize(s.size() - standard.size());
    if (!https) {
        const std::wstring name = host.substr(0, host.find(L':'));
        if (name != L"127.0.0.1" && name != L"localhost") return {};
    }
    return s;
}

inline std::wstring jsonString(std::wstring_view text) {
    std::wstring out = L"\"";
    for (wchar_t c : text) {
        if (c == L'"' || c == L'\\') {
            out.push_back(L'\\');
            out.push_back(c);
        } else if (c < 0x20) {
            constexpr wchar_t kHex[] = L"0123456789abcdef";
            out += L"\\u00";
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 15]);
        } else {
            out.push_back(c);
        }
    }
    out.push_back(L'"');
    return out;
}

// Splits what originOf returned. An IPv6 literal keeps its brackets.
inline void splitOrigin(const std::wstring &origin, std::wstring &name, std::wstring &port) {
    const bool https = origin.rfind(L"https://", 0) == 0;
    const std::wstring host = origin.substr(https ? 8 : 7);
    const size_t colon = host.find(L':', host[0] == L'[' ? host.find(L']') : 0);
    name = host.substr(0, colon);
    port = colon == std::wstring::npos ? (https ? L"443" : L"80") : host.substr(colon + 1);
}

// A folder name for a host: letters, digits, dots and dashes only.
inline std::wstring folderName(std::wstring_view name) {
    std::wstring out;
    for (wchar_t c : name) {
        const bool plain = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'.';
        out.push_back(plain ? c : L'_');
    }
    while (!out.empty() && out.back() == L'.') out.back() = L'_'; // Windows drops trailing dots
    return out;
}

} // namespace viewer
