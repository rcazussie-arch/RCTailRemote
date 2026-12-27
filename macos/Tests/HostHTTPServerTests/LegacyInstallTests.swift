import Foundation
import XCTest
@testable import RCTailRemote

@MainActor
final class LegacyInstallTests: XCTestCase {
    private var root: URL!
    private let files = FileManager.default

    override func setUp() async throws {
        root = files.temporaryDirectory.appendingPathComponent("LegacyInstall-\(UUID().uuidString)")
        try files.createDirectory(at: root, withIntermediateDirectories: true)
    }

    override func tearDown() async throws { try? files.removeItem(at: root) }

    private func write(_ text: String, _ path: String) throws {
        let url = root.appendingPathComponent(path)
        try files.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try text.write(to: url, atomically: true, encoding: .utf8)
    }

    private func read(_ path: String) -> String? {
        try? String(contentsOf: root.appendingPathComponent(path), encoding: .utf8)
    }

    private func move() {
        LegacyInstall.move(root.appendingPathComponent("old"), to: root.appendingPathComponent("new"))
    }

    func testMovesTheWholeFolderAndKeepsItPrivate() throws {
        try write("password", "old/settings.json")
        try files.setAttributes([.posixPermissions: 0o700], ofItemAtPath: root.appendingPathComponent("old").path)
        move()
        XCTAssertEqual(read("new/settings.json"), "password")
        XCTAssertFalse(files.fileExists(atPath: root.appendingPathComponent("old").path))
        let mode = try files.attributesOfItem(atPath: root.appendingPathComponent("new").path)[.posixPermissions] as? Int
        XCTAssertEqual(mode, 0o700)
        move()
        XCTAssertEqual(read("new/settings.json"), "password")
    }

    func testNeverReplacesNewerSettings() throws {
        try write("old", "old/settings.json")
        try write("log", "old/access.log")
        try write("new", "new/settings.json")
        move()
        XCTAssertEqual(read("new/settings.json"), "new")
        XCTAssertEqual(read("new/access.log"), "log")
        XCTAssertEqual(read("old/settings.json"), "old")
    }

    func testDefaultsLeaveOutWhatBelongedToTheOlderApp() throws {
        let suite = "LegacyInstallTests-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        defaults.set("tailscale", forKey: "ShareTab")
        LegacyInstall.copyDefaults(["ShareTab": "direct", "RecentDesktopNames": ["a": "b"], "ConfiguredLoginItem": true,
                                    "CokacRemote.screenPermissionPrompted": true], to: defaults)
        XCTAssertEqual(defaults.string(forKey: "ShareTab"), "tailscale")
        XCTAssertEqual(defaults.dictionary(forKey: "RecentDesktopNames") as? [String: String], ["a": "b"])
        XCTAssertNil(defaults.object(forKey: "ConfiguredLoginItem"))
        XCTAssertNil(defaults.object(forKey: "CokacRemote.screenPermissionPrompted"))
    }

    func testReplacesOnlyItsOwnCommand() throws {
        let app = URL(fileURLWithPath: "/Applications/RCTailRemote.app")
        let old = root.appendingPathComponent("cokacremote").path
        try files.createSymbolicLink(atPath: old, withDestinationPath: "/somewhere/else")
        LegacyInstall.replaceCommand(in: root, app: app)
        XCTAssertEqual(try files.destinationOfSymbolicLink(atPath: old), "/somewhere/else")
        try files.removeItem(atPath: old)
        try files.createSymbolicLink(atPath: old, withDestinationPath: "/Applications/CokacRemote.app/Contents/MacOS/CokacRemote")
        LegacyInstall.replaceCommand(in: root, app: app)
        XCTAssertThrowsError(try files.destinationOfSymbolicLink(atPath: old))
        XCTAssertEqual(try files.destinationOfSymbolicLink(atPath: root.appendingPathComponent("rctailremote").path),
                       "/Applications/RCTailRemote.app/Contents/MacOS/RCTailRemote")
    }
}
