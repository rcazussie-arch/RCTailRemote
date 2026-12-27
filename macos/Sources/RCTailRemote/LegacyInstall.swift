import AppKit
import Foundation

/// Versions up to 1.4.13 were `CokacRemote.app` with another bundle identifier, so macOS
/// treats this one as a different app. The first start takes over what the older one stored
/// and puts it in the Trash. Screen Recording and Accessibility cannot be taken over.
@MainActor
enum LegacyInstall {
    static let bundleID = "com.cokacdir.cokacremote"
    static let name = "CokacRemote"
    static let currentName = "RCTailRemote"

    /// Before anything reads settings. Only as an installed app: a build run from its folder
    /// must not take the settings away from the installed one.
    static func adopt() {
        let home = FileManager.default.homeDirectoryForCurrentUser
        let folders = [URL(fileURLWithPath: "/Applications"), home.appendingPathComponent("Applications")]
        let app = Bundle.main.bundleURL.resolvingSymlinksInPath()
        guard folders.contains(where: { $0.path == app.deletingLastPathComponent().path }) else { return }
        // Both use the same port, and the older one could write its settings again.
        guard quitRunning() else {
            NSLog("RCTailRemote: the older version is still running")
            return
        }
        let library = home.appendingPathComponent("Library")
        for folder in ["Application Support", "Logs"] {
            let parent = library.appendingPathComponent(folder)
            move(parent.appendingPathComponent(name), to: parent.appendingPathComponent(currentName))
        }
        if let old = UserDefaults.standard.persistentDomain(forName: bundleID) {
            copyDefaults(old, to: .standard)
            UserDefaults.standard.removePersistentDomain(forName: bundleID)
        }
        let links = ["/opt/homebrew/bin", "/usr/local/bin", home.path + "/.local/bin"]
        for link in links { replaceCommand(in: URL(fileURLWithPath: link), app: app) }
        for folder in folders { trash(folder.appendingPathComponent(name + ".app")) }
    }

    private static func quitRunning() -> Bool {
        let running = NSRunningApplication.runningApplications(withBundleIdentifier: bundleID)
        for (force, ticks) in [(false, 50), (true, 20)] {
            let left = running.filter { kill($0.processIdentifier, 0) == 0 }
            for app in left { _ = force ? app.forceTerminate() : app.terminate() }
            for _ in 0..<ticks {
                if !left.contains(where: { kill($0.processIdentifier, 0) == 0 }) { return true }
                usleep(100_000)
            }
        }
        return false
    }

    /// Never replaces anything in `to`; what cannot be moved stays where it is.
    static func move(_ from: URL, to: URL) {
        let files = FileManager.default
        guard isFolder(from) else { return }
        do {
            if !files.fileExists(atPath: to.path) {
                try files.moveItem(at: from, to: to)
                return
            }
            guard isFolder(to) else { return }
            for item in try files.contentsOfDirectory(atPath: from.path) {
                let target = to.appendingPathComponent(item)
                if !files.fileExists(atPath: target.path) {
                    try files.moveItem(at: from.appendingPathComponent(item), to: target)
                }
            }
            if try files.contentsOfDirectory(atPath: from.path).isEmpty { try files.removeItem(at: from) }
        } catch {
            NSLog("RCTailRemote: could not move %@: %@", from.path, error.localizedDescription)
        }
    }

    /// A folder itself, not a link to one.
    private static func isFolder(_ url: URL) -> Bool {
        let values = try? url.resourceValues(forKeys: [.isDirectoryKey, .isSymbolicLinkKey])
        return values?.isDirectory == true && values?.isSymbolicLink != true
    }

    /// Leaves out what was only true for the older app: that it asked for permissions, and
    /// that it registered itself to open at login.
    static func copyDefaults(_ old: [String: Any], to defaults: UserDefaults) {
        for (key, value) in old
        where key != "ConfiguredLoginItem" && !key.hasPrefix(name + ".") && defaults.object(forKey: key) == nil {
            defaults.set(value, forKey: key)
        }
    }

    /// `cokacremote` becomes `rctailremote`, where it is a link into the older app.
    static func replaceCommand(in folder: URL, app: URL) {
        let files = FileManager.default
        let old = folder.appendingPathComponent("cokacremote")
        guard let target = try? files.destinationOfSymbolicLink(atPath: old.path),
              target.hasSuffix("/\(name).app/Contents/MacOS/\(name)") else { return }
        let new = folder.appendingPathComponent("rctailremote")
        do {
            if (try? files.destinationOfSymbolicLink(atPath: new.path)) == nil, !files.fileExists(atPath: new.path) {
                try files.createSymbolicLink(at: new, withDestinationURL: app.appendingPathComponent("Contents/MacOS/\(currentName)"))
            }
            try files.removeItem(at: old)
        } catch {
            NSLog("RCTailRemote: could not replace the command in %@: %@", folder.path, error.localizedDescription)
        }
    }

    /// Otherwise it would open at login too. It can be put back from the Trash.
    private static func trash(_ app: URL) {
        guard isFolder(app), Bundle(url: app)?.bundleIdentifier == bundleID else { return }
        do {
            try FileManager.default.trashItem(at: app, resultingItemURL: nil)
        } catch {
            NSLog("RCTailRemote: could not put %@ in the Trash: %@", app.path, error.localizedDescription)
        }
    }
}
