"""Open the real viewer window on this Windows desktop and check what it shows and sends.
Changes proxy, hosts file and trusted certificates for a moment: for throwaway CI machines only.

1. The host's own web page must reach the window (it shows a connection error: no host runs).
2. A plain test page checks the picture and that system shortcuts arrive as key events.
3. An HTTPS host opens although the PC's proxy setting leads nowhere.
"""
import ctypes
import functools
import http.server
import ssl
import winreg
import os
import pathlib
import subprocess
import sys
import threading
import time
from ctypes import wintypes
from urllib.parse import parse_qs, urlsplit

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOG = pathlib.Path(os.environ["LOCALAPPDATA"], "CokacRemote", "viewer.log")
user32, gdi32 = ctypes.WinDLL("user32"), ctypes.WinDLL("gdi32")
user32.SetProcessDPIAware()
user32.FindWindowW.restype = user32.GetForegroundWindow.restype = wintypes.HWND
user32.GetDC.restype = wintypes.HDC
user32.GetDC.argtypes = [wintypes.HWND]
gdi32.GetPixel.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int]
gdi32.GetPixel.restype = wintypes.DWORD
user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]

TEST_PAGE = b"""<!doctype html><title>viewer test</title>
<body style="margin:0;background:#00c800"><main id=viewer><div id=stage tabindex=0 style="height:100vh"></div></main>
<div id=connection hidden></div><script>
for (const type of ['keydown', 'keyup']) stage.addEventListener(type, (e) => {
  e.preventDefault(); fetch('/key?' + new URLSearchParams({type, code: e.code, meta: e.metaKey, alt: e.altKey, own: !e.isTrusted}));
}); stage.focus();
</script>"""


class Handler(http.server.SimpleHTTPRequestHandler):
    seen, keys = [], []

    def do_GET(self):
        url = urlsplit(self.path)
        self.seen.append(url.path)
        if url.path == "/key":
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            self.keys.append((q["type"], q["code"], q["meta"] == "true", q["alt"] == "true", q["own"] == "true"))
            self.send_response(204)
            self.end_headers()
        elif url.path == "/test":
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.end_headers()
            self.wfile.write(TEST_PAGE)
        else:
            super().do_GET()

    def log_message(self, *args):
        pass


def wait(check, seconds):
    end = time.time() + seconds
    while time.time() < end:
        value = check()
        if value:
            return value
        time.sleep(0.2)
    return None


def shot(path):
    script = (
        "Add-Type -AssemblyName System.Windows.Forms,System.Drawing;"
        "$b=[System.Windows.Forms.SystemInformation]::VirtualScreen;"
        "$i=New-Object System.Drawing.Bitmap $b.Width,$b.Height;"
        "[System.Drawing.Graphics]::FromImage($i).CopyFromScreen($b.Location,[System.Drawing.Point]::Empty,$b.Size);"
        f"$i.Save('{path}')"
    )
    subprocess.run(["powershell", "-NoProfile", "-Command", script], check=False, timeout=60)


def open_viewer(exe, url):
    LOG.unlink(missing_ok=True)
    process = subprocess.Popen([exe, "--viewer", url])
    window = wait(lambda: user32.FindWindowW("RCTailRemote.Viewer", None), 15)
    return process, window


def close(process, window):
    if window:
        user32.PostMessageW(window, 0x0010, 0, 0)
    try:
        process.wait(15)
    except subprocess.TimeoutExpired:
        process.kill()
        return False
    return True


def log():
    return LOG.read_text(errors="replace") if LOG.exists() else ""


PROXY_KEY = r"Software\Microsoft\Windows\CurrentVersion\Internet Settings"


def dead_proxy(on):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, PROXY_KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, "ProxyEnable", 0, winreg.REG_DWORD, int(on))
        winreg.SetValueEx(key, "ProxyServer", 0, winreg.REG_SZ, "10.255.255.1:3128" if on else "")


def https_server(out):
    name, pem, private = "viewer.test", out / "cert.pem", out / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", f"/CN={name}",
                    "-addext", f"subjectAltName=DNS:{name}", "-keyout", str(private), "-out", str(pem)],
                   check=True, capture_output=True)
    subprocess.run(["certutil", "-addstore", "Root", str(pem)], check=True, capture_output=True)
    with open(r"C:\Windows\System32\drivers\etc\hosts", "a") as hosts:
        hosts.write(f"\n127.0.0.1 {name}\n")
    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0), functools.partial(Handler, directory=str(ROOT / "web")))
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(pem, private)
    server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    private.unlink()
    return f"https://{name}:{server.server_port}"


def main():
    if os.environ.get("CI") != "true":
        sys.exit("This check changes system settings. Run it in CI only.")
    exe, out = str(pathlib.Path(sys.argv[1]).resolve()), pathlib.Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    server = http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0), functools.partial(Handler, directory=str(ROOT / "web")))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_port}"
    problems = []

    def expect(ok, text):
        print(("ok   " if ok else "FAIL ") + text, flush=True)
        if not ok:
            problems.append(text)

    process, window = open_viewer(exe, base + "/")
    expect(bool(window), "the window opens")
    expect(wait(lambda: "/app.js" in Handler.seen and "/api/status" in Handler.seen, 40), "the host page runs")
    time.sleep(3)
    shot(out / "host-page.png")
    print(log())
    expect(close(process, window), "the window closes")

    process, window = open_viewer(exe, base + "/test")
    expect(wait(lambda: "keyboard to remote" in log(), 40), "the page reports the remote screen")
    user32.ShowWindow(window, 3)
    time.sleep(2)
    rect = wintypes.RECT()
    user32.GetWindowRect(window, ctypes.byref(rect))
    x, y = (rect.left + rect.right) // 2, (rect.top + rect.bottom) // 2
    pixel = gdi32.GetPixel(user32.GetDC(None), x, y)
    shot(out / "test-page.png")
    expect(pixel == 0x00C800, f"the picture is on the screen (pixel {pixel:06x})")
    # A click in the window gives it the foreground the way a person would.
    user32.SetCursorPos(x, y)
    user32.mouse_event(2, 0, 0, 0, 0)
    user32.mouse_event(4, 0, 0, 0, 0)
    expect(wait(lambda: user32.GetForegroundWindow() == window, 5), "the window is in front")

    def press(*keys):
        for vk, extended in keys:
            user32.keybd_event(vk, user32.MapVirtualKeyW(vk, 0), extended, 0)
            time.sleep(0.05)
        for vk, extended in reversed(keys):
            user32.keybd_event(vk, user32.MapVirtualKeyW(vk, 0), extended | 2, 0)
            time.sleep(0.05)

    press((0x5B, 1), (0x45, 0))  # Win+E
    press((0x12, 0), (0x09, 0))  # Alt+Tab
    press((0x41, 0))  # A
    time.sleep(2)
    print(Handler.keys)
    expect(("keydown", "MetaLeft", True, False, True) in Handler.keys, "the Windows key is sent")
    expect(("keydown", "KeyE", True, False, True) in Handler.keys, "Win+E is sent")
    expect(("keydown", "Tab", False, True, True) in Handler.keys, "Alt+Tab is sent")
    expect(("keydown", "KeyA", False, False, False) in Handler.keys, "ordinary keys keep their normal path")
    expect(user32.GetForegroundWindow() == window, "Windows did not switch away")
    shot(out / "after-keys.png")
    print(log())
    expect(close(process, window), "the window closes again")

    secure = https_server(out)
    dead_proxy(True)
    try:
        process, window = open_viewer(exe, secure + "/test")
        expect(wait(lambda: "keyboard to remote" in log(), 18), "an HTTPS host opens past a dead proxy")
        shot(out / "dead-proxy.png")
        print(log())
        expect(close(process, window), "that window closes")
    finally:
        dead_proxy(False)
    if LOG.exists():
        (out / "viewer.log").write_text(log())
    sys.exit("; ".join(problems) or 0)


if __name__ == "__main__":
    main()
