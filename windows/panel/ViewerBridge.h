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
  let last = null;
  const report = () => {
    // The sign-in form, a lost connection and the settings panel keep the keyboard local.
    const remote = shown('viewer') && !shown('connection') && !byId('panel')?.open;
    if (remote === last) return;
    last = remote;
    port.postMessage(remote ? 'remote:1' : 'remote:0');
  };
  port.addEventListener('message', ({ data }) => {
    if (data?.type === 'release') {
      window.dispatchEvent(new Event('blur'));
      return;
    }
    const stage = byId('stage');
    if (data?.type !== 'key' || !stage) return;
    if (data.down && document.activeElement !== stage) stage.focus({ preventScroll: true });
    stage.dispatchEvent(new KeyboardEvent(data.down ? 'keydown' : 'keyup', {
      code: data.code,
      key: '',
      repeat: data.repeat,
      shiftKey: Boolean(data.mods & 1),
      ctrlKey: Boolean(data.mods & 2),
      altKey: Boolean(data.mods & 4),
      metaKey: Boolean(data.mods & 8),
      bubbles: true,
      cancelable: true,
    }));
  });
  setInterval(report, 200);
  document.addEventListener('DOMContentLoaded', report);
})();)JS";
} // namespace viewer
