#pragma once
// Runs in the host's own page inside the viewer window. It says when the remote screen is
// in front and turns the keys the window took from Windows into key events for that screen.
// It needs nothing from the host, so hosts of earlier versions work too.
namespace viewer {
inline constexpr wchar_t kBridgeScript[] = LR"JS((() => {
  const port = window.chrome && window.chrome.webview;
  if (window !== window.top || !port) return;
  const byId = (id) => document.getElementById(id);
  const shown = (id) => Boolean(byId(id)) && !byId(id).hidden;
  const hostApi = async (...args) => {
    // The page's own module instance holds the sign-in.
    const { api } = await import(new URL('/api.js', location.origin).href);
    return api(...args);
  };
  let platform = null;
  let last = null;
  const report = () => {
    // The sign-in form, a lost connection and the settings panel keep the keyboard local.
    const remote = shown('viewer') && !shown('connection') && !byId('panel')?.open;
    if (remote === last) return;
    last = remote;
    port.postMessage(remote ? 'remote:1' : 'remote:0');
    if (remote && !platform) hostApi('/api/status').then((host) => { platform = host.platform; }).catch(() => {});
  };

  // Clipboard: the window passes on what this PC copies, so no paste key is needed. Text the
  // two sides already share is not sent back, which would only cost it its formatting.
  const plain = (text) => String(text).replace(/\r\n?/g, '\n');
  const clipboard = navigator.clipboard;
  const write = clipboard?.writeText?.bind(clipboard);
  let fromRemote = null;
  let echo = null;
  let sending = Promise.resolve();
  if (write) {
    clipboard.writeText = (text) => {
      if (echo && echo.text === plain(text) && Date.now() < echo.until) {
        echo = null;
        return Promise.resolve();
      }
      fromRemote = plain(text);
      return write(text);
    };
  }
  const share = (raw) => {
    const text = plain(raw); // Windows line ends would paste as two on a Mac
    if (text === fromRemote) return;
    fromRemote = null;
    sending = sending.then(async () => {
      echo = { text, until: Date.now() + 5000 };
      await hostApi('/api/clipboard', 'POST', { text });
    }).catch(() => { port.postMessage('clipboard-failed'); });
  };
  const zoomKeys = new Set(['Equal', 'Minus', 'NumpadAdd', 'NumpadSubtract']);
  const zoomHeld = new Set();
  const press = ({ code, down, repeat, mods }) => {
    const stage = byId('stage');
    if (!stage) return;
    if (down && document.activeElement !== stage) stage.focus({ preventScroll: true });
    stage.dispatchEvent(new KeyboardEvent(down ? 'keydown' : 'keyup', {
      code,
      key: '',
      repeat,
      shiftKey: Boolean(mods & 1),
      ctrlKey: Boolean(mods & 2),
      altKey: Boolean(mods & 4),
      metaKey: Boolean(mods & 8),
      bubbles: true,
      cancelable: true,
    }));
  };
  port.addEventListener('message', ({ data }) => {
    if (data?.type === 'clipboard') {
      share(data.text);
      return;
    }
    if (data?.type === 'release') {
      zoomHeld.clear();
      window.dispatchEvent(new Event('blur'));
      return;
    }
    if (data?.type !== 'key') return;
    // Windows key with plus or minus is Magnifier on a Windows host: it does nothing, here or
    // there, like the zoom gesture in the Mac viewer. On a Mac host it zooms in the app in front.
    if (data.down ? platform === 'windows' && (data.mods & 8) && zoomKeys.has(data.code) : zoomHeld.has(data.code)) {
      if (!data.down) {
        zoomHeld.delete(data.code);
      } else if (!zoomHeld.has(data.code)) {
        zoomHeld.add(data.code);
        // The host saw the Windows key go down alone and would open Start when it comes up.
        if (!(data.mods & 2)) {
          press({ ...data, code: 'ControlLeft', mods: data.mods | 2 });
          press({ ...data, code: 'ControlLeft', down: false });
        }
      }
      return;
    }
    press(data);
  });
  setInterval(report, 200);
  document.addEventListener('DOMContentLoaded', report);
})();)JS";
} // namespace viewer
