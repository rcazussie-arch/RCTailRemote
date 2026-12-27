"""Installs the package, installs it again over itself and uninstalls it.

CI only: it changes services, firewall rules and settings on this machine.
usage: install_smoke.py <setup.exe>
"""
import json
import os
import pathlib
import subprocess
import sys
import time
import winreg

if not os.environ.get("CI"):
    sys.exit("This check changes the machine it runs on; it is for CI only.")

NAME = "RCTailRemote"
SETUP = str(pathlib.Path(sys.argv[1]).resolve())
APP = pathlib.Path(os.environ["PROGRAMFILES"], NAME)
SETTINGS = pathlib.Path(os.environ["PROGRAMDATA"], NAME, "settings.json")
UNINSTALL = "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + NAME
failures = 0


def expect(ok, what):
    global failures
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    failures += not ok


def wait(condition, seconds=20):
    end = time.time() + seconds
    while not condition() and time.time() < end:
        time.sleep(0.3)
    return bool(condition())


def run(*args):
    # The tray that setup starts must not hold this script's output open.
    return subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL, timeout=240).returncode


def output(*args):
    return subprocess.run(args, capture_output=True, text=True).stdout


def service():
    return "RUNNING" in output("sc.exe", "query", NAME)


def registered():
    try:
        winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, UNINSTALL, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY).Close()
        return True
    except OSError:
        return False


def rules():
    return output("powershell", "-NoProfile", "-Command",
                  f"(Get-NetFirewallRule | Where-Object DisplayName -Match '{NAME}').DisplayName")


def tray():
    return f"{NAME}.exe" in output("tasklist", "/FI", f"IMAGENAME eq {NAME}.exe", "/NH")


def uninstall():
    run(str(APP / f"{NAME}.exe"), "--setup", "--uninstall", "/VERYSILENT")
    expect(wait(lambda: not APP.exists()), "nothing is left in the program folder")
    expect(not service() and not registered() and NAME not in rules(), "service, entry and firewall rules are gone")


print("== with the unlock service", flush=True)
expect(run(SETUP, "/VERYSILENT", "--remote-unlock") == 0, "it installs")
expect(wait(service), "the service runs")
expect(wait(tray), "the program runs")
expect(f"{NAME} (UDP)" in rules(), "the firewall rule is there")
expect((APP / "rctailremote.com").exists(), "the command is there")
expect(wait(lambda: (SETTINGS.parent / "local.key").exists()), "the host uses its folder")
SETTINGS.write_text(json.dumps({"marker": "한글"}, ensure_ascii=False), "utf-8")
expect(run(SETUP, "/VERYSILENT") == 0 and wait(service), "installing again works")
expect(json.loads(SETTINGS.read_text("utf-8")).get("marker") == "한글", "and keeps the settings")
uninstall()

print("== without it", flush=True)
expect(run(SETUP, "/VERYSILENT", "--no-remote-unlock") == 0, "it installs")
expect(wait(tray), "the program runs")
expect(not service(), "no service appears")
uninstall()

print(f"{failures} failure(s)")
sys.exit(bool(failures))
