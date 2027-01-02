import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { createInputHarness } from './input-harness.mjs';

const read = (path) => readFileSync(new URL('../windows/' + path, import.meta.url), 'utf8');
const script = read('panel/ViewerBridge.h').match(/LR"JS\(([\s\S]*)\)JS"/)[1];

const settle = () => new Promise((resolve) => setTimeout(resolve, 20));

function openPage(stage = { dispatchEvent() {}, focus() {} }, platform = 'windows') {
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
  const written = [];
  const navigator = { clipboard: { writeText: async (text) => { written.push(text); } } };
  const posts = [];
  // vm has no import(): stand in for the page's module loader.
  assert.equal(script.split('await import(').length, 2);
  const load = async (url) => {
    assert.equal(url, 'https://host.test/api.js');
    return { api: async (...args) => {
      if (args[0] === '/api/status') return { platform };
      posts.push(JSON.parse(JSON.stringify(args)));
    } };
  };
  vm.runInNewContext(script.replace('await import(', 'await load('), {
    load, window, KeyboardEvent, navigator, URL, Date, location: { origin: 'https://host.test' }, Event: class { constructor(type) { this.type = type; } },
    document: { getElementById: (id) => elements[id] ?? null, activeElement: stage, addEventListener() {} },
    setInterval: (fn) => { tick = fn; },
  });
  return { elements, posted, navigator, written, posts, windowEvents, tick: () => tick(), send: (data) => deliver({ data }) };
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

for (const platform of ['windows', 'macos']) {
  test(`Windows key with plus or minus on a ${platform} host`, async () => {
    const harness = createInputHarness({ getHost: () => ({ platform }) });
    const stage = { focus() {}, dispatchEvent: (event) => harness.dispatchStageKey(event.type, { ...event }) };
    const page = openPage(stage, platform);
    page.elements.viewer.hidden = false;
    page.elements.connection.hidden = true;
    page.tick();
    await settle();
    const key = (code, down, mods, repeat = false) => page.send({ type: 'key', code, down, mods, repeat });
    for (const code of ['Equal', 'Minus', 'NumpadAdd', 'NumpadSubtract']) {
      harness.sent.length = 0;
      key('MetaLeft', true, 8);
      key(code, true, 8);
      key(code, true, 8, true);
      key('MetaLeft', false, 0); // the Windows key may come up first
      key(code, false, 0);
      const sent = harness.sent.filter((e) => e.type === 'key').map((e) => e.action + ' ' + e.code);
      // Nothing at all on Windows, the keys as they were pressed on a Mac.
      if (platform === 'windows') assert.deepEqual(sent, []);
      else assert.deepEqual([...new Set(sent)].sort(), ['down ' + code, 'down MetaLeft', 'up ' + code, 'up MetaLeft'].sort());
    }
    const order = (...presses) => {
      harness.sent.length = 0;
      for (const [code, down, mods] of presses) key(code, down, mods);
      return harness.sent.filter((e) => e.type === 'key').map((e) => e.action + ' ' + e.code);
    };
    // The Windows key alone, with another key, and with another key after plus.
    assert.deepEqual(order(['MetaLeft', true, 8], ['MetaLeft', false, 0]), ['down MetaLeft', 'up MetaLeft']);
    assert.deepEqual(order(['MetaLeft', true, 8], ['KeyE', true, 8], ['KeyE', false, 8], ['MetaLeft', false, 0]),
      ['down MetaLeft', 'down KeyE', 'up KeyE', 'up MetaLeft']);
    if (platform === 'windows') {
      assert.deepEqual(order(['MetaLeft', true, 8], ['Equal', true, 8], ['Equal', false, 8], ['KeyE', true, 8],
        ['KeyE', false, 8], ['Minus', true, 8], ['Minus', false, 8], ['MetaLeft', false, 0]),
      ['down MetaLeft', 'down KeyE', 'up KeyE', 'up MetaLeft']);
    }
    harness.sent.length = 0;
    key('Equal', true, 2); // Control and plus zooms in the app in front
    key('Equal', false, 2);
    assert.deepEqual(harness.sent.filter((e) => e.type === 'key').map((e) => e.code), ['Equal', 'Equal']);
  });
}

test('the host says which system it runs under the address the viewer asks', () => {
  const routes = read('host/HostRoutes.cpp');
  assert.match(routes, /"\/api\/status"/);
  assert.match(routes, /set\("platform", "windows"\)/);
  assert.ok(script.includes("hostApi('/api/status')"));
});

test('the viewer closes for an update and is started with a checked address', () => {
  const viewer = read('panel/PanelViewer.cpp');
  const name = viewer.match(/kViewerClass\[\] = L"([^"]+)"/)[1];
  assert.ok(read('host/updater/UpdaterApply.cpp').includes(`L"${name}"`));
  assert.match(viewer, /v\.origin = viewer::originOf\(url\);\s+if \(v\.origin\.empty\(\)\) return 1;/);
});

test('what this PC copies reaches the host without a paste key', async () => {
  const page = openPage();
  page.send({ type: 'clipboard', text: 'one\r\n한글' });
  page.send({ type: 'clipboard', text: 'two' });
  await settle();
  assert.deepEqual(page.posts, [
    ['/api/clipboard', 'POST', { text: 'one\n한글' }],
    ['/api/clipboard', 'POST', { text: 'two' }],
  ]);
  await page.navigator.clipboard.writeText('two'); // the host reports it back
  assert.deepEqual(page.written, []);
  await page.navigator.clipboard.writeText('two'); // copied there for real
  assert.deepEqual(page.written, ['two']);
});

test('what the host copied is not sent back to it', async () => {
  const page = openPage();
  await page.navigator.clipboard.writeText('from\nhost');
  page.send({ type: 'clipboard', text: 'from\r\nhost' });
  await settle();
  assert.deepEqual(page.posts, []);
  page.send({ type: 'clipboard', text: 'mine' });
  page.send({ type: 'clipboard', text: 'from\nhost' });
  await settle();
  assert.deepEqual(page.posts.map((p) => p[2].text), ['mine', 'from\nhost']);
});

test('the Mac viewer window hands keys to the host through the real input code', () => {
  const source = readFileSync(new URL('../macos/Sources/RCTailRemote/UI/ViewerWindow.swift', import.meta.url), 'utf8');
  const macScript = source.match(/static let bridge = """\n([\s\S]*?)\n    """/)[1];
  const harness = createInputHarness({ getHost: () => ({ platform: 'macos' }) });
  const posted = [];
  const windowEvents = [];
  let tick;
  const stage = { focus() {}, dispatchEvent: (event) => harness.dispatchStageKey(event.type, { ...event }) };
  const elements = { viewer: { hidden: false }, connection: { hidden: false }, panel: { open: false }, stage };
  const context = {
    window: {
      webkit: { messageHandlers: { viewer: { postMessage: (m) => posted.push(m) } } },
      dispatchEvent: (event) => windowEvents.push(event.type),
    },
    document: { getElementById: (id) => elements[id] ?? null, activeElement: stage },
    KeyboardEvent: class {
      constructor(type, init) { Object.assign(this, init, { type }); }
      preventDefault() {}
      getModifierState() { return false; }
    },
    Event: class { constructor(type) { this.type = type; } },
    setInterval: (fn) => { tick = fn; },
  };
  vm.runInNewContext(macScript, context);
  tick();
  elements.connection.hidden = true;
  tick();
  tick();
  assert.deepEqual(posted, [false, true]);
  context.rcViewer.key('Tab', true, false, 8);
  context.rcViewer.key('Tab', false, false, 8);
  assert.deepEqual(harness.sent.filter((e) => e.type === 'key').map((e) => [e.action, e.code]), [
    ['down', 'Tab'], ['up', 'Tab'],
  ]);
  context.rcViewer.release();
  assert.deepEqual(windowEvents, ['blur']);
});
