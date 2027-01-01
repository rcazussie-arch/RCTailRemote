import CoreGraphics
import Foundation

/// Which keys the viewer window takes from macOS and hands to the remote page.
///
/// Ordinary keys keep their normal path, so typing and ⌘V do not change. Only combinations
/// that macOS acts on before an app sees them are taken. Modifier keys are never taken: the
/// page sees them go down and up itself.
struct ViewerKeys {
    enum Outcome: Equatable {
        case pass
        case swallow
        /// Kept from macOS and sent to the page. `code` is the W3C KeyboardEvent.code.
        case forward(code: String, down: Bool, isRepeat: Bool, mods: Int)
        /// ⌃⌥⇧⌘Esc: the user wants the keyboard back.
        case release
    }

    private static let shift = 1, ctrl = 2, alt = 4, meta = 8
    private enum Held { case forwarded, stale }
    private var held: [Int64: Held] = [:]

    mutating func route(keyCode: Int64, down: Bool, isRepeat: Bool, flags: CGEventFlags, armed: Bool) -> Outcome {
        let mods = Self.mods(flags)
        if !down {
            switch held.removeValue(forKey: keyCode) {
            case .forwarded: return .forward(code: Self.codes[keyCode]!, down: false, isRepeat: false, mods: mods)
            case .stale: return .swallow
            case nil: return .pass
            }
        }
        if isRepeat, let was = held[keyCode] {
            return was == .stale ? .swallow : .forward(code: Self.codes[keyCode]!, down: true, isRepeat: true, mods: mods)
        }
        held[keyCode] = nil
        guard armed, let code = Self.codes[keyCode] else { return .pass }
        if code == "Escape", mods == Self.shift | Self.ctrl | Self.alt | Self.meta {
            reset()
            held[keyCode] = .stale
            return .release
        }
        guard Self.macOSActsOn(code, mods) else { return .pass }
        held[keyCode] = .forwarded
        return .forward(code: code, down: true, isRepeat: isRepeat, mods: mods)
    }

    /// The page has let go of every key. macOS never saw the taken ones go down, so it must
    /// not see them come up either.
    mutating func reset() {
        for key in held.keys { held[key] = .stale }
    }

    /// kCGSEventZoom: macOS turns a scroll with the zoom keys held into this private type.
    static let zoomEventType: UInt32 = 28
    private static let zoomKeys: CGEventFlags = [.maskShift, .maskControl, .maskAlternate, .maskCommand]

    /// Whether macOS would zoom this Mac's screen for a scroll event. Once it is zoomed in, the
    /// answer is no, so that the user can zoom back out.
    static func blocksZoom(type: UInt32, flags: CGEventFlags,
                           settings: UserDefaults? = UserDefaults(suiteName: "com.apple.universalaccess")) -> Bool {
        let held = flags.intersection(zoomKeys)
        // Settings are only read while a modifier is held.
        guard type == zoomEventType || (type == CGEventType.scrollWheel.rawValue && !held.isEmpty),
              let settings, settings.bool(forKey: "closeViewScrollWheelToggle"),
              settings.double(forKey: "closeViewZoomFactor") <= 1 else { return false }
        if type == zoomEventType { return true }
        // Missing until someone picks another key than Control.
        let saved = (settings.object(forKey: "closeViewScrollWheelModifiersInt") as? Int)
            .map { CGEventFlags(rawValue: UInt64(truncatingIfNeeded: $0)).intersection(zoomKeys) }
        return held == saved ?? .maskControl
    }

    private static func macOSActsOn(_ code: String, _ mods: Int) -> Bool {
        let command = mods & meta != 0, control = mods & ctrl != 0
        switch code {
        case "Tab", "Space", "Escape", "Backquote", "KeyQ": return command || control
        case "KeyD": return command && mods & alt != 0
        case "ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown": return control
        case _ where code.hasPrefix("Digit"): return control || (command && mods & shift != 0)
        default: return true // F1 to F12
        }
    }

    private static func mods(_ flags: CGEventFlags) -> Int {
        (flags.contains(.maskShift) ? shift : 0) | (flags.contains(.maskControl) ? ctrl : 0)
            | (flags.contains(.maskAlternate) ? alt : 0) | (flags.contains(.maskCommand) ? meta : 0)
    }

    private static let codes: [Int64: String] = [
        48: "Tab", 49: "Space", 53: "Escape", 50: "Backquote", 12: "KeyQ", 2: "KeyD",
        123: "ArrowLeft", 124: "ArrowRight", 125: "ArrowDown", 126: "ArrowUp",
        18: "Digit1", 19: "Digit2", 20: "Digit3", 21: "Digit4", 23: "Digit5",
        22: "Digit6", 26: "Digit7", 28: "Digit8", 25: "Digit9", 29: "Digit0",
        122: "F1", 120: "F2", 99: "F3", 118: "F4", 96: "F5", 97: "F6",
        98: "F7", 100: "F8", 101: "F9", 109: "F10", 103: "F11", 111: "F12"
    ]
}
