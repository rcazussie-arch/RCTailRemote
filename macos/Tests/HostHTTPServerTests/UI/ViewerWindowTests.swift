import AppKit
import JavaScriptCore
import XCTest
@testable import RCTailRemote

@MainActor
final class ViewerWindowTests: XCTestCase {
    private func press(_ keys: inout ViewerKeys, _ code: Int64, _ flags: CGEventFlags, down: Bool = true,
                       isRepeat: Bool = false, armed: Bool = true) -> ViewerKeys.Outcome {
        keys.route(keyCode: code, down: down, isRepeat: isRepeat, flags: flags, armed: armed)
    }

    func testSystemShortcutsGoToTheRemoteComputer() {
        var keys = ViewerKeys()
        XCTAssertEqual(press(&keys, 48, .maskCommand), .forward(code: "Tab", down: true, isRepeat: false, mods: 8))
        XCTAssertEqual(press(&keys, 48, .maskCommand, isRepeat: true), .forward(code: "Tab", down: true, isRepeat: true, mods: 8))
        // The release belongs to the press, also when Command came up first.
        XCTAssertEqual(press(&keys, 48, [], down: false), .forward(code: "Tab", down: false, isRepeat: false, mods: 0))
        XCTAssertEqual(press(&keys, 49, .maskCommand), .forward(code: "Space", down: true, isRepeat: false, mods: 8))
        XCTAssertEqual(press(&keys, 21, [.maskCommand, .maskShift]), .forward(code: "Digit4", down: true, isRepeat: false, mods: 9))
        XCTAssertEqual(press(&keys, 126, .maskControl), .forward(code: "ArrowUp", down: true, isRepeat: false, mods: 2))
    }

    func testOrdinaryKeysKeepTheirPath() {
        var keys = ViewerKeys()
        for (code, flags) in [(48, []), (49, []), (53, []), (12, []), (21, []), (126, []),
                              (9, .maskCommand), (8, .maskCommand), (28, [.maskCommand, .maskAlternate])] as [(Int64, CGEventFlags)] {
            XCTAssertEqual(press(&keys, code, flags), .pass)
            XCTAssertEqual(press(&keys, code, flags, down: false), .pass)
        }
        XCTAssertEqual(press(&keys, 48, .maskCommand, armed: false), .pass)
    }

    func testTheZoomGestureIsBlockedUntilThisMacIsZoomed() throws {
        let name = "ViewerZoomTests-\(UUID().uuidString)"
        let settings = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { settings.removePersistentDomain(forName: name) }
        let scroll = CGEventType.scrollWheel.rawValue
        func blocks(_ type: UInt32, _ flags: CGEventFlags) -> Bool {
            ViewerKeys.blocksZoom(type: type, flags: flags, settings: settings)
        }
        XCTAssertFalse(blocks(scroll, .maskControl)) // zooming is off
        settings.set(true, forKey: "closeViewScrollWheelToggle")
        XCTAssertTrue(blocks(scroll, .maskControl))
        XCTAssertTrue(blocks(scroll, [.maskControl, .maskAlphaShift]))
        XCTAssertTrue(blocks(ViewerKeys.zoomEventType, .maskControl))
        XCTAssertFalse(blocks(scroll, []))
        XCTAssertFalse(blocks(scroll, .maskCommand))
        XCTAssertFalse(blocks(scroll, [.maskControl, .maskShift]))
        settings.set(1.4, forKey: "closeViewZoomFactor")
        XCTAssertFalse(blocks(scroll, .maskControl))
        XCTAssertFalse(blocks(ViewerKeys.zoomEventType, .maskControl))
        settings.set(1, forKey: "closeViewZoomFactor")
        settings.set(Int(CGEventFlags.maskAlternate.rawValue), forKey: "closeViewScrollWheelModifiersInt")
        XCTAssertTrue(blocks(scroll, .maskAlternate))
        XCTAssertFalse(blocks(scroll, .maskControl))
    }

    func testLettingGoLeavesNoKeyDown() {
        var keys = ViewerKeys()
        _ = press(&keys, 48, .maskCommand)
        keys.reset()
        XCTAssertEqual(press(&keys, 48, .maskCommand, isRepeat: true), .swallow)
        XCTAssertEqual(press(&keys, 48, [], down: false), .swallow)
        XCTAssertEqual(press(&keys, 48, [], down: false), .pass)
        let all: CGEventFlags = [.maskCommand, .maskShift, .maskControl, .maskAlternate]
        XCTAssertEqual(press(&keys, 53, all), .release)
        XCTAssertEqual(press(&keys, 53, all, down: false), .swallow)
    }

    func testTheWindowKeepsToOneHost() {
        let host = URL(string: "https://mini.example.ts.net:7443/")
        XCTAssertTrue(ViewerWindow.sameOrigin(host, URL(string: "https://MINI.example.ts.net:7443/a?b=1")))
        XCTAssertTrue(ViewerWindow.sameOrigin(URL(string: "https://a.test"), URL(string: "https://a.test:443/")))
        for other in ["http://mini.example.ts.net:7443/", "https://mini.example.ts.net/", "https://other.example.ts.net:7443/", "about:blank"] {
            XCTAssertFalse(ViewerWindow.sameOrigin(host, URL(string: other)), other)
        }
    }

    func testPrivateClipboardTextStaysHere() {
        let board = NSPasteboard(name: NSPasteboard.Name("RCTailRemoteViewerTests"))
        defer { board.releaseGlobally() }
        board.clearContents()
        XCTAssertNil(ViewerWindow.sharedText(of: board))
        board.setString("a\r\nb", forType: .string)
        XCTAssertEqual(ViewerWindow.sharedText(of: board), "a\nb")
        board.setString("", forType: NSPasteboard.PasteboardType("org.nspasteboard.ConcealedType"))
        XCTAssertNil(ViewerWindow.sharedText(of: board))
    }

    func testVideoOffersDeclineThePlayoutDelayExtension() throws {
        let context = try XCTUnwrap(JSContext())
        context.evaluateScript("var window = globalThis; window.fetch = (url, options) => options.body;")
        context.evaluateScript(ViewerWindow.playoutScript)
        let result = context.evaluateScript(#"""
            const uri = 'http://www.webrtc.org/experiments/rtp-hdrext/playout-delay';
            const audio = 'v=0\r\nm=audio 9 X 111\r\na=extmap:5 ' + uri + '\r\n';
            const rest = 'a=extmap:3 ' + uri + '-other\r\na=rtpmap:104 H265/90000\r\n';
            const body = JSON.stringify({ codec: 'auto', sdp: audio + 'm=video 9 X 104\r\na=extmap:12/recvonly ' + uri + '\r\n' + rest });
            const wanted = JSON.stringify({ codec: 'auto', sdp: audio + 'm=video 9 X 104\r\n' + rest });
            const post = (url, method = 'POST', data = body) => fetch(url, { method, body: data });
            [post('/api/offer') === wanted, post('/api/sessions/s1/audio') === wanted,
             post('/api/sessions/s1/display') === body, post('https://other.example/api/offer') === body,
             post('/api/offer', 'PUT') === body, post('/api/offer', 'POST', 'not json') === 'not json'].join()
            """#)
        XCTAssertNil(context.exception)
        XCTAssertEqual(result?.toString(), "true,true,true,true,true,true")
    }
}
