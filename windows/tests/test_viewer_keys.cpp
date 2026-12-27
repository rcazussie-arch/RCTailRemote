#include "ViewerKeys.h"

#include <cstdio>
#include <cstdlib>
#include <string_view>

using namespace viewer;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

constexpr uint16_t kE = 0x12, kV = 0x2F, kShiftL = 0x2A, kL = 0x26;

static bool sent(const KeyOutcome &o, std::string_view code, uint8_t mods, bool repeat = false) {
    return o.action == KeyAction::Forward && o.code && code == o.code && o.mods == mods && o.repeat == repeat;
}
static bool is(const KeyOutcome &o, KeyAction a) { return o.action == a; }

static void testOrdinaryKeysStayNative() {
    KeyRouter r;
    for (uint8_t mods : {0, int(kCtrl), int(kShift), int(kAlt), kCtrl | kShift})
        for (uint16_t id : {kE, kV, uint16_t(0x1C), uint16_t(kExt | 0x4B)})
            for (bool down : {true, false}) CHECK(is(r.route(id, down, mods, true), KeyAction::Pass));
    CHECK(is(r.route(kScanTab, true, 0, true), KeyAction::Pass));
    CHECK(is(r.route(kScanTab, false, 0, true), KeyAction::Pass));
    CHECK(is(r.route(kScanEscape, true, kShift, true), KeyAction::Pass));
}

static void testWindowsKey() {
    KeyRouter r;
    CHECK(sent(r.route(kScanWinLeft, true, 0, true), "MetaLeft", kMeta));
    CHECK(sent(r.route(kScanWinLeft, true, 0, true), "MetaLeft", kMeta, true));
    CHECK(sent(r.route(kShiftL, true, 0, true), "ShiftLeft", kMeta | kShift));
    CHECK(sent(r.route(kE, true, 0, true), "KeyE", kMeta | kShift));
    CHECK(sent(r.route(kE, false, 0, true), "KeyE", kMeta | kShift));
    CHECK(sent(r.route(kScanWinLeft, false, 0, true), "MetaLeft", kShift));
    CHECK(sent(r.route(kShiftL, false, 0, true), "ShiftLeft", 0));
    CHECK(is(r.route(kE, true, 0, true), KeyAction::Pass)); // back to normal
    CHECK(sent(r.route(kScanWinRight, true, 0, true), "MetaRight", kMeta));
    CHECK(sent(r.route(kL, true, 0, true), "KeyL", kMeta));
}

static void testSwitchingAndClosing() {
    KeyRouter r;
    CHECK(sent(r.route(kScanTab, true, kAlt, true), "Tab", kAlt));
    CHECK(sent(r.route(kScanTab, false, kAlt, true), "Tab", kAlt));
    CHECK(sent(r.route(kScanTab, true, kAlt | kShift, true), "Tab", kAlt | kShift));
    CHECK(sent(r.route(kScanTab, false, 0, true), "Tab", 0)); // Alt came up first
    CHECK(sent(r.route(kScanF4, true, kAlt, true), "F4", kAlt));
    CHECK(sent(r.route(kScanSpace, true, kAlt, true), "Space", kAlt));
    CHECK(sent(r.route(kScanEscape, true, kCtrl | kShift, true), "Escape", kCtrl | kShift));
    CHECK(sent(r.route(kScanPrint, true, 0, true), "PrintScreen", 0));
    CHECK(sent(r.route(kScanAltPrint, true, kAlt, true), "PrintScreen", kAlt));
}

static void testOnlyWhileArmed() {
    KeyRouter r;
    CHECK(is(r.route(kScanWinLeft, true, 0, false), KeyAction::Pass));
    CHECK(is(r.route(kScanWinLeft, false, 0, true), KeyAction::Pass)); // Windows saw the press
    CHECK(is(r.route(kScanTab, true, kAlt, false), KeyAction::Pass));
}

static void testLosingTheWindow() {
    KeyRouter r;
    r.route(kScanWinLeft, true, 0, true);
    r.reset();
    CHECK(is(r.route(kE, true, 0, true), KeyAction::Pass)); // the Windows key is not stuck
    CHECK(is(r.route(kScanWinLeft, false, 0, false), KeyAction::Swallow));
    // Its release got lost, for example on the Ctrl+Alt+Del screen: the next press counts.
    r.route(kScanWinLeft, true, 0, true);
    r.reset();
    CHECK(sent(r.route(kScanWinLeft, true, 0, true), "MetaLeft", kMeta));
}

static void testReleaseChord() {
    KeyRouter r;
    r.route(kScanWinLeft, true, kCtrl | kAlt | kShift, true);
    CHECK(is(r.route(kScanEscape, true, kCtrl | kAlt | kShift, true), KeyAction::Release));
    CHECK(is(r.route(kScanEscape, false, 0, false), KeyAction::Swallow));
    CHECK(is(r.route(kScanWinLeft, false, 0, false), KeyAction::Swallow));
}

static void testUnknownKeysStayLocal() {
    KeyRouter r;
    r.route(kScanWinLeft, true, 0, true);
    CHECK(is(r.route(kExt | 0x30, true, 0, true), KeyAction::Pass)); // volume up
    CHECK(is(r.route(0x3FF, true, 0, true), KeyAction::Pass));
    CHECK(std::string_view(keyCodeName(0x57)) == "F11" && std::string_view(keyCodeName(0x58)) == "F12");
    CHECK(std::string_view(keyCodeName(0x56)) == "IntlBackslash" && std::string_view(keyCodeName(0x47)) == "Numpad7");
    CHECK(std::string_view(keyCodeName(0x39)) == "Space" && std::string_view(keyCodeName(0x53)) == "NumpadDecimal");
}

static void testOrigins() {
    CHECK(originOf(L"https://My-Mac.tail.ts.net:7443/display/1?x#y") == L"https://my-mac.tail.ts.net:7443");
    CHECK(originOf(L"https://a.b:443/") == L"https://a.b" && originOf(L"https://a.b?q") == L"https://a.b");
    CHECK(originOf(L"http://127.0.0.1:17581/") == L"http://127.0.0.1:17581");
    for (auto bad : {L"", L"https://", L"https://:7443", L"http://a.b/", L"file:///c:/x", L"javascript:1",
                     L"https://a.b@evil/", L"https://a.b\" --x", L"https:\\\\a.b", L"http://localhost.evil/"})
        CHECK(originOf(bad).empty());
}

static void testHostParts() {
    std::wstring name, port;
    splitOrigin(L"https://my-mac.ts.net:7443", name, port);
    CHECK(name == L"my-mac.ts.net" && port == L"7443");
    splitOrigin(L"https://a.b", name, port);
    CHECK(name == L"a.b" && port == L"443");
    splitOrigin(L"https://[fd7a::1]:7443", name, port);
    CHECK(name == L"[fd7a::1]" && port == L"7443");
    CHECK(folderName(L"[fd7a::1]") == L"_fd7a__1_" && folderName(L"a.b.") == L"a.b_");
    for (auto bad : {L"https://a,b/", L"https://a*b/", L"https://a%20b/", L"https://a;b/"}) CHECK(originOf(bad).empty());
}

static void testJsonText() {
    CHECK(jsonString(L"a\"b\\c\r\n\t한") == L"\"a\\\"b\\\\c\\u000d\\u000a\\u0009한\"");
    CHECK(jsonString(L"") == L"\"\"");
}

int main() {
    testOrdinaryKeysStayNative();
    testWindowsKey();
    testSwitchingAndClosing();
    testOnlyWhileArmed();
    testLosingTheWindow();
    testReleaseChord();
    testUnknownKeysStayLocal();
    testOrigins();
    testHostParts();
    testJsonText();
    std::puts("viewer keys OK");
}
