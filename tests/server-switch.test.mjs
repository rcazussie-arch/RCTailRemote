import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';

const root = new URL('../windows/', import.meta.url);
const read = (path) => readFileSync(new URL(path, root), 'utf8');

test('the server switch cannot be reached through the HTTP API', () => {
  const serverSide = readdirSync(new URL('host/', root)).filter((f) => /^Host.*\.(cpp|h)$|^TailHTTP/.test(f));
  assert.ok(serverSide.includes('HostRoutes.cpp') && serverSide.includes('HostSessionRoutes.cpp'));
  for (const file of serverSide) {
    assert.doesNotMatch(read(`host/${file}`), /ServerControl|switchServer|runServerSwitchHelper|server-o(n|ff)\b/, file);
  }
  assert.doesNotMatch(read('host/Preferences.cpp'), /ServerControl|ServerSwitchedOff|switchServer/);
});

test('every automatic service start checks the switch first', () => {
  const service = read('host/Service.cpp');
  const ensure = service.slice(service.indexOf('ServiceStartResult ensureServiceRunning('));
  const start = ensure.indexOf('StartServiceW(');
  const lastGate = ensure.lastIndexOf('isServiceSwitchedOff(svc)', start);
  const lastWait = ensure.lastIndexOf('waitWhileServiceState(', start);
  assert.ok(lastGate > lastWait && lastWait > 0, 'the check must follow the last wait');
  const helper = service.slice(service.indexOf('int startService() {'), service.indexOf('int requestStartService()'));
  assert.ok(helper.indexOf('isServiceSwitchedOff(svc)') > 0);
  assert.ok(helper.indexOf('isServiceSwitchedOff(svc)') < helper.indexOf('StartServiceW('));
});

test('panel and tray both ask before switching the server off', () => {
  for (const file of ['panel/PanelActions.cpp', 'host/Main.cpp']) {
    const text = read(file);
    const ask = text.indexOf('confirmServerOff(');
    assert.ok(ask > 0 && ask < text.indexOf('switchServer(on'), file);
  }
});
