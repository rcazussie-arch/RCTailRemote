import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { createInputHarness } from './input-harness.mjs';

const read = (path) => readFileSync(new URL('../windows/' + path, import.meta.url), 'utf8');
const script = read('panel/ViewerBridge.h').match(/LR"JS\(([\s\S]*)\)JS"/)[1];

function openPage(stage = { dispatchEvent() {}, focus() {} }) {
  const posted = [];
  const windowEvents = [];
  let deliver, tick;
  const elements = {
    viewer: { hidden: true },
    connection: { hidden: false },
    panel: { open: false },
    stage,
  };
  const window = {
    chrome: { webview: { postMessage: (m) => posted.push(m), addEventListener: (_, fn) => { deliver = fn; } } },
    dispatchEvent: (event) => windowEvents.push(event.type),
  };
  window.top = window;
  class KeyboardEvent {
    constructor(type, init) { Object.assign(this, init, { type }); }
    preventDefault() { this.defaultPrevented = true; }
    getModifierState() { return false; }
  }
  vm.runInNewContext(script, {
    window, KeyboardEvent, Event: class { constructor(type) { this.type = type; } },
    document: { getElementById: (id) => elements[id] ?? null, activeElement: stage, addEventListener() {} },
    setInterval: (fn) => { tick = fn; },
  });
  return { elements, posted, windowEvents, tick: () => tick(), send: (data) => deliver({ data }) };
}

test('the keyboard is taken only while the remote screen is in front', () => {
  const page = openPage();
  page.tick();
  page.elements.viewer.hidden = false;
  page.tick(); // still connecting, or the sign-in form is up
  page.elements.connection.hidden = true;
  page.tick();
  page.tick();
  page.elements.panel.open = true;
  page.tick();
  assert.deepEqual(page.posted, ['remote:0', 'remote:1', 'remote:0']);
});

test('taken keys reach the host through the real input code', () => {
  const harness = createInputHarness({ getHost: () => ({ platform: 'windows' }) });
  const { sent } = harness;
  const stage = { focus() {}, dispatchEvent: (event) => harness.dispatchStageKey(event.type, { ...event }) };
  const page = openPage(stage);
  const key = (code, down, mods) => page.send({ type: 'key', code, down, mods, repeat: false });
  key('MetaLeft', true, 8);
  key('KeyE', true, 8);
  key('KeyE', false, 8);
  key('MetaLeft', false, 0);
  key('Tab', true, 4);
  key('Tab', false, 4);
  assert.deepEqual(sent.filter((e) => e.type === 'key').map((e) => [e.action, e.code, e.modifiers]), [
    ['down', 'MetaLeft', 8], ['down', 'KeyE', 8], ['up', 'KeyE', 8], ['up', 'MetaLeft', 0],
    ['down', 'Tab', 4], ['up', 'Tab', 0],
  ]);
  page.send({ type: 'release' });
  assert.deepEqual(page.windowEvents, ['blur']);
});

test('the viewer closes for an update and is started with a checked address', () => {
  const viewer = read('panel/PanelViewer.cpp');
  const name = viewer.match(/kViewerClass\[\] = L"([^"]+)"/)[1];
  assert.ok(read('host/updater/UpdaterApply.cpp').includes(`L"${name}"`));
  assert.match(viewer, /v\.origin = viewer::originOf\(url\);\s+if \(v\.origin\.empty\(\)\) return 1;/);
});
