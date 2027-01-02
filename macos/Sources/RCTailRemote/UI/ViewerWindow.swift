import AppKit
import WebKit

/// The viewer window: the host's web page, plus the system shortcuts that a browser window
/// never sees because macOS acts on them first. It needs nothing from the host, so hosts of
/// earlier versions work too.
@MainActor
final class ViewerWindow: NSObject, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate,
    WKScriptMessageHandler, WKScriptMessageHandlerWithReply {
    private static var open: [ViewerWindow] = []

    private let url: URL
    private let openInBrowser: () -> Void
    private let window: NSWindow
    private let webView: WKWebView
    private var titleObservation: NSKeyValueObservation?
    private var keys = ViewerKeys()
    private var tap: CFMachPort?
    private var tapSource: CFRunLoopSource?
    private var remoteShown = false
    private var loaded = false
    private var clipboardTimer: Timer?
    private var sharedClipboard = -1 // the clipboard state the remote computer already has
    private static var sendsShortcuts = true
    static var pasteboard = NSPasteboard.general // tests use one of their own
    private static let clipboardOffKey = "ViewerClipboardOff"
    private static var askedForPermission = false

    /// Shows the window for a computer, making one if there is none.
    /// Returns whether it was already open.
    static func show(url: URL, name: String, openInBrowser: @escaping () -> Void) -> Bool {
        let existing = open.first { sameOrigin($0.url, url) }
        let viewer = existing ?? ViewerWindow(url: url, name: name, openInBrowser: openInBrowser)
        if existing == nil { open.append(viewer) }
        installMenus()
        NSApp.setActivationPolicy(.regular)
        viewer.window.deminiaturize(nil)
        viewer.window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        return existing != nil
    }

    private init(url: URL, name: String, openInBrowser: @escaping () -> Void) {
        self.url = url
        self.openInBrowser = openInBrowser
        let config = WKWebViewConfiguration()
        config.mediaTypesRequiringUserActionForPlayback = []
        config.userContentController.addUserScript(WKUserScript(
            source: Self.bridge, injectionTime: .atDocumentStart, forMainFrameOnly: true, in: .defaultClient))
        config.userContentController.addUserScript(WKUserScript(
            source: Self.pageScript, injectionTime: .atDocumentStart, forMainFrameOnly: true, in: .page))
        config.userContentController.addUserScript(WKUserScript(
            source: Self.playoutScript, injectionTime: .atDocumentStart, forMainFrameOnly: true, in: .page))
        webView = WKWebView(frame: .zero, configuration: config)
        let area = NSScreen.main?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1280, height: 800)
        window = NSWindow(
            contentRect: area.insetBy(dx: area.width / 10, dy: area.height / 10),
            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        super.init()
        config.userContentController.add(self, contentWorld: .defaultClient, name: "viewer")
        config.userContentController.addScriptMessageHandler(self, contentWorld: .page, name: "viewerPage")
        webView.navigationDelegate = self
        webView.uiDelegate = self
        window.title = name
        window.backgroundColor = .black
        window.isReleasedWhenClosed = false
        window.collectionBehavior.insert(.fullScreenPrimary)
        window.contentView = webView
        window.initialFirstResponder = webView
        window.delegate = self
        titleObservation = webView.observe(\.title) { [weak self] web, _ in
            MainActor.assumeIsolated {
                if let title = web.title, !title.isEmpty { self?.window.title = title }
            }
        }
        webView.load(URLRequest(url: url))
    }

    // MARK: Shortcuts

    private var armed: Bool { Self.sendsShortcuts && remoteShown && window.isKeyWindow }

    /// The tap exists only while the remote screen has the keyboard.
    private func updateTap() {
        guard armed else { return stopTap() }
        guard tap == nil else { return }
        let mask = CGEventMask(1 << CGEventType.keyDown.rawValue | 1 << CGEventType.keyUp.rawValue
            | 1 << CGEventType.scrollWheel.rawValue | 1 << ViewerKeys.zoomEventType)
        tap = CGEvent.tapCreate(
            tap: .cgSessionEventTap, place: .headInsertEventTap, options: .defaultTap, eventsOfInterest: mask,
            callback: { _, type, event, context in
                let viewer = Unmanaged<ViewerWindow>.fromOpaque(context!).takeUnretainedValue()
                return MainActor.assumeIsolated { viewer.handle(type, event) } ? nil : Unmanaged.passUnretained(event)
            },
            userInfo: Unmanaged.passUnretained(self).toOpaque())
        guard let tap else {
            NSLog("RCTailRemote viewer: no permission to take system shortcuts")
            if !Self.askedForPermission {
                Self.askedForPermission = true
                _ = PlatformPermissions.request("control")
            }
            return
        }
        tapSource = CFMachPortCreateRunLoopSource(nil, tap, 0)
        CFRunLoopAddSource(CFRunLoopGetMain(), tapSource, .commonModes)
    }

    private func stopTap() {
        if let tapSource { CFRunLoopRemoveSource(CFRunLoopGetMain(), tapSource, .commonModes) }
        if let tap { CFMachPortInvalidate(tap) }
        tap = nil
        tapSource = nil
        keys = ViewerKeys()
    }

    /// Returns whether the event is kept from macOS.
    private func handle(_ type: CGEventType, _ event: CGEvent) -> Bool {
        if type == .scrollWheel || type.rawValue == ViewerKeys.zoomEventType {
            // Zooming this Mac's screen can leave the remote picture standing still, so over that
            // picture the gesture does nothing, here or on the remote computer.
            return armed && ViewerKeys.blocksZoom(type: type.rawValue, flags: event.flags)
                && webView.bounds.contains(webView.convert(window.mouseLocationOutsideOfEventStream, from: nil))
        }
        guard type == .keyDown || type == .keyUp else {
            // macOS turned the tap off; key releases may have been missed.
            letGo()
            if let tap { CGEvent.tapEnable(tap: tap, enable: true) }
            return false
        }
        let outcome = keys.route(
            keyCode: event.getIntegerValueField(.keyboardEventKeycode), down: type == .keyDown,
            isRepeat: event.getIntegerValueField(.keyboardEventAutorepeat) != 0, flags: event.flags, armed: armed)
        switch outcome {
        case .pass:
            return false
        case .swallow:
            break
        case .release:
            letGo()
            window.miniaturize(nil)
        case let .forward(code, down, isRepeat, mods):
            run("rcViewer.key('\(code)', \(down), \(isRepeat), \(mods))")
        }
        return true
    }

    private func letGo() {
        keys.reset()
        run("rcViewer.release()")
    }

    private func run(_ script: String) {
        webView.evaluateJavaScript(script, in: nil, in: .defaultClient, completionHandler: nil)
    }

    /// Runs next to the host's page, in a script world of its own. It says when the remote
    /// screen is in front and turns the taken keys into key events for that screen.
    static let bridge = """
    globalThis.rcViewer = (() => {
      const byId = (id) => document.getElementById(id);
      const shown = (id) => Boolean(byId(id)) && !byId(id).hidden;
      let last = null;
      const report = () => {
        // The sign-in form, a lost connection and the settings panel keep the keyboard local.
        const remote = shown('viewer') && !shown('connection') && !byId('panel')?.open;
        if (remote === last) return;
        last = remote;
        window.webkit.messageHandlers.viewer.postMessage(remote);
      };
      setInterval(report, 200);
      return {
        key(code, down, repeat, mods) {
          const stage = byId('stage');
          if (!stage) return;
          if (down && document.activeElement !== stage) stage.focus({ preventScroll: true });
          stage.dispatchEvent(new KeyboardEvent(down ? 'keydown' : 'keyup', {
            code, key: '', repeat,
            shiftKey: Boolean(mods & 1), ctrlKey: Boolean(mods & 2),
            altKey: Boolean(mods & 4), metaKey: Boolean(mods & 8),
            bubbles: true, cancelable: true,
          }));
        },
        release() { window.dispatchEvent(new Event('blur')); },
      };
    })();
    """

    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage) {
        guard message.frameInfo.isMainFrame, let shown = message.body as? Bool else { return }
        if remoteShown && !shown { letGo() }
        remoteShown = shown
        updateTap()
        updateClipboard()
    }

    // MARK: Clipboard and full screen

    /// Runs in the page itself. The page may use the clipboard only right after a click, and its
    /// own full screen would move the remote screen to another window, away from the shortcuts.
    /// This window does both instead.
    static let pageScript = """
    (() => {
      const ask = (message) => window.webkit.messageHandlers.viewerPage.postMessage(message);
      const define = (object, name, value) => Object.defineProperty(object, name, { configurable: true, ...value });
      if (navigator.clipboard) {
        define(navigator.clipboard, 'read', { value: undefined });
        define(navigator.clipboard, 'readText', { value: () => ask({ type: 'read' }) });
        define(navigator.clipboard, 'writeText', { value: (text) => ask({ type: 'write', text: String(text) }) });
      }
      let full = false;
      define(document, 'fullscreenEnabled', { get: () => true });
      define(document, 'fullscreenElement', { get: () => (full ? document.getElementById('viewer') : null) });
      define(document, 'exitFullscreen', { value: () => ask({ type: 'fullscreen', on: false }) });
      define(Element.prototype, 'requestFullscreen', { value: () => ask({ type: 'fullscreen', on: true }) });
      document.addEventListener('rcviewer-fullscreen', ({ detail }) => {
        if (detail === full) return;
        full = detail;
        document.dispatchEvent(new Event('fullscreenchange'));
      });
    })();
    """

    // MARK: Video

    /// Declines the optional RTP playout-delay extension in the offers sent to the host. With it,
    /// WebKit can go on decoding but show no new picture once the page sets the receiver's buffer
    /// target back to automatic. Codecs, audio and the page's own description stay as they are.
    /// Taken from CokacRemote Viewer (github.com/kstost/cokactail-viewer, StreamMonitor.swift).
    static let playoutScript = #"""
    (() => {
      const delayLine = /^a=extmap:\d+(?:\/[a-z]+)?[ \t]+http:\/\/www\.webrtc\.org\/experiments\/rtp-hdrext\/playout-delay(?:[ \t][^\r\n]*)?(?:\r?\n|$)/im;
      const withoutVideoDelay = (sdp) => sdp.split(/(?=^m=)/m)
        .map((section) => (section.startsWith('m=video ') ? section.replace(delayLine, '') : section)).join('');
      const fetch = window.fetch;
      window.fetch = function (url, options) {
        const isOffer = typeof url === 'string' && (url === '/api/offer' ||
          /^\/api\/sessions\/[^/]+\/audio$/.test(url));
        if (isOffer && options?.method === 'POST' && typeof options.body === 'string') {
          try {
            const offer = JSON.parse(options.body);
            const sdp = withoutVideoDelay(offer.sdp);
            if (sdp !== offer.sdp) options = { ...options, body: JSON.stringify({ ...offer, sdp }) };
          } catch {} // not an offer this can read: send it unchanged
        }
        return fetch.call(window, url, options);
      };
    })();
    """#

    func userContentController(_ controller: WKUserContentController, didReceive message: WKScriptMessage,
                               replyHandler: @escaping (Any?, String?) -> Void) {
        guard message.frameInfo.isMainFrame, Self.sameOrigin(message.frameInfo.request.url, url),
              let body = message.body as? [String: Any] else { return replyHandler(nil, "refused") }
        switch body["type"] as? String {
        case "write":
            guard window.isKeyWindow, let text = body["text"] as? String else { return replyHandler(nil, "refused") }
            let board = Self.pasteboard
            // Text both sides already have is left alone: writing it would only cost it its formatting.
            if board.string(forType: .string).map(Self.plain) != Self.plain(text) {
                board.clearContents()
                board.setString(text, forType: .string)
            }
            sharedClipboard = board.changeCount
            replyHandler(nil, nil)
        case "read":
            guard window.isKeyWindow, Self.sharesClipboard else { return replyHandler(nil, "refused") }
            replyHandler(Self.sharedText(of: Self.pasteboard) ?? "", nil)
        case "fullscreen":
            if let on = body["on"] as? Bool, on != window.styleMask.contains(.fullScreen) { window.toggleFullScreen(nil) }
            replyHandler(nil, nil)
        default:
            replyHandler(nil, "refused")
        }
    }

    private static var sharesClipboard: Bool { !UserDefaults.standard.bool(forKey: clipboardOffKey) }

    private static func plain(_ text: String) -> String {
        text.replacingOccurrences(of: "\r\n", with: "\n").replacingOccurrences(of: "\r", with: "\n")
    }

    /// What may leave this Mac without a paste key: text that no password manager marked as private.
    static func sharedText(of board: NSPasteboard) -> String? {
        let hidden = ["org.nspasteboard.ConcealedType", "org.nspasteboard.TransientType"]
        guard !(board.types ?? []).contains(where: { hidden.contains($0.rawValue) }),
              let text = board.string(forType: .string), !text.isEmpty, text.utf16.count <= 1 << 20 else { return nil }
        return plain(text)
    }

    /// Watches the clipboard while the remote screen is in front. What is copied while another
    /// window is in front waits until the user comes back.
    private func updateClipboard() {
        clipboardTimer?.invalidate()
        clipboardTimer = nil
        guard Self.sharesClipboard, remoteShown, window.isKeyWindow else { return }
        sendClipboard()
        clipboardTimer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.sendClipboard() }
        }
    }

    private func sendClipboard() {
        let board = Self.pasteboard
        guard board.changeCount != sharedClipboard else { return }
        sharedClipboard = board.changeCount
        guard let text = Self.sharedText(of: board) else { return }
        // The page's own module instance holds the sign-in.
        webView.callAsyncJavaScript(
            "const { api } = await import(new URL('/api.js', location.origin).href); await api('/api/clipboard', 'POST', { text });",
            arguments: ["text": text], in: nil, in: .page
        ) { result in
            if case .failure(let error) = result {
                NSLog("RCTailRemote viewer: clipboard not sent (%ld)", (error as NSError).code)
            }
        }
    }

    private func reportFullscreen(_ on: Bool) {
        webView.evaluateJavaScript("document.dispatchEvent(new CustomEvent('rcviewer-fullscreen', { detail: \(on) }))",
                                   in: nil, in: .page, completionHandler: nil)
    }

    func windowDidEnterFullScreen(_ notification: Notification) { reportFullscreen(true) }
    func windowDidExitFullScreen(_ notification: Notification) { reportFullscreen(false) }

    func webView(_ webView: WKWebView, didFinish navigation: WKNavigation!) {
        reportFullscreen(window.styleMask.contains(.fullScreen)) // after a reload
    }

    // MARK: Window

    func windowDidBecomeKey(_ notification: Notification) {
        updateTap()
        updateClipboard()
    }

    func windowDidResignKey(_ notification: Notification) {
        letGo()
        stopTap()
        updateClipboard()
    }

    func windowWillClose(_ notification: Notification) {
        Self.open.removeAll { $0 === self }
        remoteShown = false
        stopTap()
        updateClipboard()
        titleObservation = nil
        webView.navigationDelegate = nil
        webView.uiDelegate = nil
        webView.configuration.userContentController.removeAllScriptMessageHandlers()
        // Leaving the page ends the session; the view must live until that has happened.
        webView.load(URLRequest(url: URL(string: "about:blank")!))
        let closing = window
        DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [self] in
            _ = self
            let otherWindow = NSApp.windows.contains {
                $0 !== closing && ($0.isVisible || $0.isMiniaturized) && $0.canBecomeMain && !($0 is NSPanel)
            }
            if !otherWindow { NSApp.setActivationPolicy(.accessory) }
        }
    }

    // MARK: Page

    static func sameOrigin(_ a: URL?, _ b: URL?) -> Bool {
        guard let a, let b, let scheme = a.scheme?.lowercased(), let host = a.host?.lowercased() else { return false }
        let standard = scheme == "https" ? 443 : 80
        return scheme == b.scheme?.lowercased() && host == b.host?.lowercased()
            && (a.port ?? standard) == (b.port ?? standard)
    }

    private func openExternally(_ url: URL?) {
        // Web addresses only: the page must not start other apps through their URL schemes.
        guard let url, ["http", "https"].contains(url.scheme?.lowercased()) else { return }
        NSWorkspace.shared.open(url)
    }

    func webView(_ webView: WKWebView, decidePolicyFor action: WKNavigationAction,
                 decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard action.targetFrame?.isMainFrame ?? false else { return decisionHandler(.allow) }
        guard Self.sameOrigin(action.request.url, url) else { // this window shows one host only
            openExternally(action.request.url)
            return decisionHandler(.cancel)
        }
        decisionHandler(.allow)
    }

    func webView(_ webView: WKWebView, createWebViewWith configuration: WKWebViewConfiguration,
                 for action: WKNavigationAction, windowFeatures: WKWindowFeatures) -> WKWebView? {
        openExternally(action.request.url)
        return nil
    }

    func webView(_ webView: WKWebView, didCommit navigation: WKNavigation!) {
        loaded = true
        remoteShown = false
        sharedClipboard = -1
        stopTap()
        updateClipboard()
    }

    func webView(_ webView: WKWebView, didFailProvisionalNavigation navigation: WKNavigation!, withError error: Error) {
        NSLog("RCTailRemote viewer: page failed (%ld)", (error as NSError).code)
        if !loaded && (error as NSError).code != NSURLErrorCancelled { switchToBrowser() } // connect the way earlier versions did
    }

    func webViewWebContentProcessDidTerminate(_ webView: WKWebView) {
        remoteShown = false
        stopTap()
        updateClipboard()
        webView.reload()
    }

    // MARK: Menus

    private static var menusInstalled = false

    private static func installMenus() {
        guard !menusInstalled, let main = NSApp.mainMenu else { return }
        menusInstalled = true
        let ko = AppLanguage.shared.resolvedCode == "ko"
        // The page gets every key first; these serve its text fields and its paste handling.
        let edit = NSMenu(title: ko ? "편집" : "Edit")
        edit.addItem(withTitle: ko ? "오려두기" : "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        edit.addItem(withTitle: ko ? "복사하기" : "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: ko ? "붙여넣기" : "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: ko ? "전체 선택" : "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        // No target: the window in front answers through its delegate, or the item is off.
        let view = NSMenu(title: ko ? "원격 화면" : "Remote Screen")
        view.addItem(withTitle: ko ? "시스템 단축키를 원격으로 보내기" : "Send System Shortcuts to the Remote Computer",
                     action: #selector(toggleShortcuts(_:)), keyEquivalent: "")
        view.addItem(withTitle: ko ? "이 Mac의 클립보드를 자동으로 공유" : "Share This Mac's Clipboard Automatically",
                     action: #selector(toggleClipboard(_:)), keyEquivalent: "")
        view.addItem(withTitle: ko ? "전체 화면" : "Full Screen", action: #selector(NSWindow.toggleFullScreen(_:)), keyEquivalent: "")
        view.addItem(withTitle: ko ? "새로 고침" : "Reload", action: #selector(reloadPage(_:)), keyEquivalent: "")
        view.addItem(withTitle: ko ? "브라우저로 열기" : "Open in Browser", action: #selector(openBrowser(_:)), keyEquivalent: "")
        for menu in [edit, view] {
            let item = NSMenuItem()
            item.submenu = menu
            main.addItem(item)
        }
    }

    @objc private func toggleShortcuts(_ sender: Any?) {
        Self.sendsShortcuts.toggle()
        if !Self.sendsShortcuts { letGo() }
        updateTap()
    }

    @objc private func toggleClipboard(_ sender: Any?) {
        UserDefaults.standard.set(Self.sharesClipboard, forKey: Self.clipboardOffKey)
        updateClipboard()
    }

    @objc private func reloadPage(_ sender: Any?) { webView.reload() }
    @objc private func openBrowser(_ sender: Any?) { switchToBrowser() }

    private func switchToBrowser() {
        window.close()
        openInBrowser()
    }
}

extension ViewerWindow: NSMenuItemValidation {
    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(toggleShortcuts(_:)) { item.state = Self.sendsShortcuts ? .on : .off }
        if item.action == #selector(toggleClipboard(_:)) { item.state = Self.sharesClipboard ? .on : .off }
        return true
    }
}
