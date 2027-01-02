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
  const waiting = new Map(); // Windows keys that are down but not sent yet
  const metaSent = new Set();
  const dropped = new Set(); // keys that are down and will not be sent
  const press = ({ code, down, repeat, mods }) => {
    const stage = byId('stage');
    if (!stage) return;
    if (code === 'MetaLeft' || code === 'MetaRight') metaSent[down ? 'add' : 'delete'](code);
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
  const sendWaiting = () => {
    for (const [code, key] of waiting) {
      dropped.delete(code);
      press(key);
    }
    waiting.clear();
  };
  port.addEventListener('message', ({ data }) => {
    if (data?.type === 'clipboard') {
      share(data.text);
      return;
    }
    if (data?.type === 'release') {
      for (const keys of [waiting, metaSent, dropped]) keys.clear();
      window.dispatchEvent(new Event('blur'));
      return;
    }
    if (data?.type !== 'key') return;
    // Windows key with plus or minus is Magnifier on a Windows host: it does nothing, here or
    // there, like the zoom gesture in the Mac viewer. Keys are sent as they were pressed or not
    // at all. So the Windows key waits for the next key: alone it would open Start. A Mac host
    // gets every key at once; there these zoom in the app in front.
    const { code, down } = data;
    if (code === 'MetaLeft' || code === 'MetaRight') {
      if (down && platform === 'windows' && !metaSent.has(code)) {
        if (!waiting.has(code)) waiting.set(code, data);
        return;
      }
      if (!down && dropped.delete(code)) {
        waiting.delete(code);
        return;
      }
      if (!down) sendWaiting();
    } else if (down ? waiting.size + metaSent.size && platform === 'windows' && zoomKeys.has(code) : dropped.has(code)) {
      if (!down) {
        dropped.delete(code);
      } else {
        dropped.add(code);
        for (const key of waiting.keys()) dropped.add(key);
      }
      return;
    } else if (down) {
      sendWaiting();
    }
    press(data);
  });
  setInterval(report, 200);
  document.addEventListener('DOMContentLoaded', report);
})();)JS";
} // namespace viewer
