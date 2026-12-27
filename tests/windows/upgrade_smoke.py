"""Updates a real 1.4.13 (program, service and folders named CokacRemote) to this build.

CI only: it installs and removes services, firewall rules and settings on this machine.
usage: upgrade_smoke.py <new setup.exe> <work folder>
"""
import ctypes
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import time
import urllib.request
import winreg
from ctypes import wintypes

if not os.environ.get("CI"):
    sys.exit("This check changes the machine it runs on; it is for CI only.")

OLD_URL = ("https://github.com/rcazussie-arch/RCTailRemote/releases/download/v1.4.13/"
           "RCTailRemote-1.4.13-windows-x64-local-test-setup.exe")
OLD_SHA256 = "25867fcd6a070391dcb1d50e31ca9ae17511d36148691341b1ab020e440a069c"
RUN = r"Software\Microsoft\Windows\CurrentVersion\Run"
APPROVED = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"
UNINSTALL = r"Software\Microsoft\Windows\CurrentVersion\Uninstall"
HKLM, HKCU = winreg.HKEY_LOCAL_MACHINE, winreg.HKEY_CURRENT_USER
PROGRAM_DATA = pathlib.Path(os.environ["PROGRAMDATA"])
LOCAL = pathlib.Path(os.environ["LOCALAPPDATA"])
APP = pathlib.Path(os.environ["PROGRAMFILES"], "RCTailRemote")
failures = []


def expect(ok, what):
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    if not ok:
        failures.append(what)


def wait(condition, seconds=20):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return True
        time.sleep(0.3)
    return bool(condition())


def value(root, key, name):
    try:
        with winreg.OpenKey(root, key, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as handle:
            return winreg.QueryValueEx(handle, name)[0]
    except OSError:
        return None


def has_key(root, key):
    try:
        winreg.OpenKey(root, key, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY).Close()
        return True
    except OSError:
        return False


def put(key, name, kind, data):
    with winreg.CreateKeyEx(HKCU, key, 0, winreg.KEY_WRITE) as handle:
        winreg.SetValueEx(handle, name, 0, kind, data)


def service(name):
    out = subprocess.run(["sc.exe", "query", name], capture_output=True, text=True).stdout
    for state in ("RUNNING", "STOPPED", "START_PENDING", "STOP_PENDING"):
        if state in out:
            return state
    return None


def rules():
    script = "(Get-NetFirewallRule | Where-Object DisplayName -Match 'CokacRemote|RCTailRemote').DisplayName"
    return subprocess.run(["powershell", "-NoProfile", "-Command", script],
                          capture_output=True, text=True).stdout.split("\n")


def setup(exe, *args):
    # The tray it starts must not hold this script's output open.
    code = subprocess.run([str(exe), "/VERYSILENT", *args], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL, timeout=240).returncode
    print(f"     {pathlib.Path(exe).name} {' '.join(args)} -> 0x{code & 0xFFFFFFFF:08x}", flush=True)
    return code


def processes(name):
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/NH"], capture_output=True, text=True).stdout
    return name.lower() in out.lower()


def settings(name):
    path = PROGRAM_DATA / name / "settings.json"
    return json.loads(path.read_text("utf-8")) if path.exists() else None


def seed(name, marker):
    """What a user of the older version has, added to what that version wrote itself."""
    folder = PROGRAM_DATA / name
    folder.mkdir(exist_ok=True)
    data = settings(name) or {}
    data.update(upgradeMarker=marker, capsLockSwitchesIme=True)
    (folder / "settings.json").write_text(json.dumps(data, ensure_ascii=False), "utf-8")
    return data


def old_names_left(folders=True):
    left = [str(p) for p in (PROGRAM_DATA / "CokacRemote", LOCAL / "CokacRemote", APP / "CokacRemote.exe",
                             APP / "cokacremote.com") if p.exists()]
    if not folders:  # logs of both versions: the older ones stay where they are
        left = [p for p in left if p.endswith((".exe", ".com"))]
        left += [str(p) for p in (PROGRAM_DATA / "CokacRemote" / "settings.json",) if p.exists()]
    left += ["service"] if service("CokacRemote") else []
    left += [k for r, k in ((HKLM, r"Software\CokacRemote"), (HKCU, r"Software\CokacRemote"),
                            (HKLM, UNINSTALL + r"\CokacRemote")) if has_key(r, k)]
    left += ["login entry"] if value(HKCU, RUN, "CokacRemote") else []
    left += [r for r in rules() if "Cokac" in r]
    return left


def remove(name):
    exe = APP / f"{name}.exe"
    subprocess.run([str(exe), "--setup", "--uninstall", "/VERYSILENT"], stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=120)
    if not wait(lambda: not APP.exists()):
        print("     left in the folder:", [p.name for p in APP.iterdir()], flush=True)
        script = ("Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -match 'RCTailRemote|TR_UNINSTALL' } |"
                  " ForEach-Object { \"$($_.ProcessId) $($_.ParentProcessId) $($_.CommandLine)\" }")
        print(subprocess.run(["powershell", "-NoProfile", "-Command", script], capture_output=True, text=True).stdout)
        try:
            exe.unlink()
            print("     the program could be deleted now", flush=True)
        except OSError as error:
            print("    ", error, flush=True)
    expect(not APP.exists(), "nothing is left in the program folder")


def main():
    new, work = pathlib.Path(sys.argv[1]).resolve(), pathlib.Path(sys.argv[2])
    work.mkdir(parents=True, exist_ok=True)
    old = work / "old-setup.exe"
    urllib.request.urlretrieve(OLD_URL, old)
    assert hashlib.sha256(old.read_bytes()).hexdigest() == OLD_SHA256

    print("== with the unlock service", flush=True)
    expect(setup(old, "--remote-unlock") == 0, "1.4.13 installs")
    expect(wait(lambda: service("CokacRemote") == "RUNNING"), "its service runs")
    subprocess.run(["taskkill", "/F", "/IM", "CokacRemote.exe", "/FI", "SESSION ne 0"], capture_output=True)
    subprocess.run(["sc.exe", "stop", "CokacRemote"], capture_output=True)
    wait(lambda: service("CokacRemote") == "STOPPED")
    before = seed("CokacRemote", "한글 \"1\"")
    logs = PROGRAM_DATA / "CokacRemote" / "Logs"
    logs.mkdir(exist_ok=True)
    (logs / "access.log.old").write_text("kept", "utf-8")
    subprocess.run(["cmd", "/c", "rmdir", "/s", "/q", str(LOCAL / "RCTailRemote")], capture_output=True)
    (LOCAL / "CokacRemote" / "WebView2" / "host").mkdir(parents=True, exist_ok=True)
    (LOCAL / "CokacRemote" / "WebView2" / "host" / "kept").write_text("kept", "utf-8")
    put(r"Software\CokacRemote", "ViewerClipboardOff", winreg.REG_DWORD, 1)
    put(r"Software\CokacRemote", "ConfiguredLoginItem", winreg.REG_DWORD, 1)
    put(r"Software\CokacRemote\TemporaryDisplayModes", "monitor", winreg.REG_BINARY, b"\x01\x02")
    put(RUN, "CokacRemote", winreg.REG_SZ, f'"{APP}\\CokacRemote.exe" --tray')
    put(APPROVED, "CokacRemote", winreg.REG_BINARY, b"\x03" + b"\0" * 11)
    subprocess.run(["sc.exe", "start", "CokacRemote"], capture_output=True)
    expect(wait(lambda: service("CokacRemote") == "RUNNING"), "its service runs with the settings")

    print("== an update that cannot create its service goes back", flush=True)
    advapi = ctypes.WinDLL("advapi32", use_last_error=True)
    advapi.OpenSCManagerW.restype = advapi.OpenServiceW.restype = wintypes.HANDLE
    advapi.OpenServiceW.argtypes = [wintypes.HANDLE, wintypes.LPCWSTR, wintypes.DWORD]
    advapi.CloseServiceHandle.argtypes = [wintypes.HANDLE]
    subprocess.run(["sc.exe", "create", "RCTailRemote", "binPath=", r"C:\none.exe"], capture_output=True)
    held = advapi.OpenServiceW(advapi.OpenSCManagerW(None, None, 1), "RCTailRemote", 4)
    assert held
    subprocess.run(["sc.exe", "delete", "RCTailRemote"], capture_output=True)  # stays until `held` is closed
    expect(setup(new) != 0, "the update reports an error")
    expect(wait(lambda: service("CokacRemote") == "RUNNING"), "the older service runs again")
    expect((APP / "CokacRemote.exe").exists(), "the older program is still there")
    expect(settings("CokacRemote") == before, "the older settings are untouched")
    expect(settings("RCTailRemote") is None, "no second copy of the settings is left")
    expect(value(HKCU, RUN, "CokacRemote") is not None, "the older login entry is still there")
    expect((logs / "access.log.old").exists(), "the older logs are still there")
    expect(any("CokacRemote (UDP)" in r for r in rules()), "the older firewall rule is still there")
    advapi.CloseServiceHandle(held)
    wait(lambda: service("RCTailRemote") is None)

    print("== the update", flush=True)
    expect(setup(new) == 0, "the update installs")
    expect(wait(lambda: service("RCTailRemote") == "RUNNING"), "the new service runs")
    after = settings("RCTailRemote") or {}
    expect({k: after.get(k) for k in before} == before, "every setting came over")
    expect((PROGRAM_DATA / "RCTailRemote" / "Logs" / "access.log.old").exists(), "the access logs came over")
    expect((LOCAL / "RCTailRemote" / "WebView2" / "host" / "kept").exists(), "the viewer's data came over")
    expect(value(HKCU, r"Software\RCTailRemote", "ViewerClipboardOff") == 1, "the viewer's choice came over")
    expect(value(HKCU, r"Software\RCTailRemote\TemporaryDisplayModes", "monitor") == b"\x01\x02",
           "saved display modes came over")
    expect(value(HKCU, RUN, "RCTailRemote") == f'"{APP}\\RCTailRemote.exe" --tray', "it starts at login")
    expect(value(HKCU, APPROVED, "RCTailRemote") == b"\x03" + b"\0" * 11, "Task Manager's choice came over")
    expect(any("RCTailRemote (UDP)" in r for r in rules()), "the firewall rule has the new name")
    expect((APP / "rctailremote.com").exists(), "the command has the new name")
    expect(wait(lambda: processes("RCTailRemote.exe")), "the program runs")
    left = old_names_left()
    expect(not left, f"nothing keeps the old name {left}")
    key = PROGRAM_DATA / "RCTailRemote" / "local.key"
    expect(wait(key.exists), "the service's host uses the new folder")
    expect(setup(new) == 0 and wait(lambda: service("RCTailRemote") == "RUNNING"), "installing again works")
    again = settings("RCTailRemote") or {}
    expect({k: again.get(k) for k in before} == before, "and keeps the settings")
    remove("RCTailRemote")
    expect(service("RCTailRemote") is None and not has_key(HKLM, UNINSTALL + r"\RCTailRemote"), "it uninstalls")

    print("== without the service, server switched off", flush=True)
    # Someone went back to 1.4.13: what they set there counts, not the copy from before.
    expect(setup(old, "--no-remote-unlock") == 0, "1.4.13 installs")
    wait(lambda: processes("CokacRemote.exe"))
    before = seed("CokacRemote", "used again")
    put(r"Software\CokacRemote", "ServerSwitchedOff", winreg.REG_DWORD, 1)
    expect(setup(new) == 0, "the update installs")
    expect(service("RCTailRemote") is None, "no service appears")
    expect(value(HKCU, r"Software\RCTailRemote", "ServerSwitchedOff") == 1, "the server stays off")
    after = settings("RCTailRemote") or {}
    expect({k: after.get(k) for k in before} == before, "every setting came over")
    left = old_names_left(folders=False)
    expect(not left, f"nothing keeps the old name {left}")
    remove("RCTailRemote")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


sys.exit(main())
