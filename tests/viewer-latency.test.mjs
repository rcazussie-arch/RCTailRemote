import test from 'node:test';
import assert from 'node:assert/strict';
import { createJitterBufferController } from '../web/codec.js';
import * as codec from '../web/codec.js';

function harness(t, rtt = 42) {
  let next, pairId = 'pair';
  t.mock.method(globalThis, 'setTimeout', fn => { next = fn; return 1; });
  t.mock.method(globalThis, 'clearTimeout', () => { next = null; });
  let inbound = { id: 'v', type: 'inbound-rtp', kind: 'video', jitter: .002,
    packetsReceived: 100, packetsLost: 0, framesDropped: 0, transportId: 't' };
  const pc = {
    connectionState: 'connected',
    getStats: async () => new Map([
      [pairId, { id: pairId, type: 'candidate-pair', nominated: true, state: 'succeeded',
        currentRoundTripTime: rtt / 1000 }],
      ['t', { type: 'transport', selectedCandidatePairId: pairId }],
      ['v', inbound],
    ]),
  };
  const controller = createJitterBufferController(pc, () => true);
  const receiver = { jitterBufferTarget: null, playoutDelayHint: null };
  controller.setReceiver(receiver);
  controller.start();
  t.after(controller.stop);
  return {
    controller, receiver,
    async tick(patch = {}, pair = pairId) {
      pairId = pair;
      inbound = { ...inbound, packetsReceived: inbound.packetsReceived + 40, ...patch };
      await next();
    },
  };
}

test('stable video cuts receiver delay only after two clean intervals and restores it on loss', async t => {
  const { receiver, tick } = harness(t);
  await tick();
  await tick();
  assert.equal(receiver.jitterBufferTarget, 30);
  await tick();
  assert.equal(receiver.jitterBufferTarget, 8);
  assert.equal(receiver.playoutDelayHint, .008);
  await tick({ packetsLost: 1 });
  assert.equal(receiver.jitterBufferTarget, 30);
  await tick();
  assert.equal(receiver.jitterBufferTarget, 30);
  await tick();
  assert.equal(receiver.jitterBufferTarget, 8);
  await tick({ jitter: .018 });
  assert.equal(receiver.jitterBufferTarget, 30);
});

test('unknown jitter, stalled counters and receiver changes cannot reuse a low target', async t => {
  const { controller, receiver, tick } = harness(t, 90);
  await tick(); await tick(); await tick();
  assert.equal(receiver.jitterBufferTarget, 15);
  await tick({ packetsReceived: 220 });
  assert.equal(receiver.jitterBufferTarget, 50);
  await tick({ jitter: undefined }); await tick(); await tick();
  assert.equal(receiver.jitterBufferTarget, 50);
  const replacement = { jitterBufferTarget: null, playoutDelayHint: null };
  controller.setReceiver(replacement);
  await tick({ jitter: .001 });
  assert.equal(replacement.jitterBufferTarget, 50);
});

test('a clean local stream requests minimal buffering and a frame drop restores browser control', async t => {
  const { receiver, tick } = harness(t, 2);
  await tick();
  assert.equal(receiver.jitterBufferTarget, null);
  await tick(); await tick();
  assert.equal(receiver.jitterBufferTarget, 0);
  await tick({ framesDropped: 1 });
  assert.equal(receiver.jitterBufferTarget, null);
  await tick(); await tick();
  assert.equal(receiver.jitterBufferTarget, 0);
});

test('buffer readout uses the most recent emitted frames and ignores counter resets', () => {
  const prev = { id: 'v', jitterBufferDelay: 4, jitterBufferEmittedCount: 100 };
  const curr = { id: 'v', jitterBufferDelay: 4.2, jitterBufferEmittedCount: 120 };
  assert.equal(Math.round(codec.videoBufferMs(curr, prev)), 10);
  assert.equal(codec.videoBufferMs(prev, curr), null);
  assert.equal(codec.videoBufferMs(curr, curr), null);
  assert.equal(codec.videoBufferMs(curr, { ...prev, id: 'other' }), null);
  assert.equal(codec.videoBufferMs({}, prev), null);
  assert.equal(codec.videoBufferMs({ ...curr, jitterBufferEmittedCount: Infinity }, prev), null);
  assert.equal(codec.videoBufferMs(curr, prev, 'jitterBufferMinimumDelay'), null);
  assert.equal(Math.round(codec.videoBufferMs(
    { ...curr, jitterBufferMinimumDelay: 2.1 },
    { ...prev, jitterBufferMinimumDelay: 2 },
    'jitterBufferMinimumDelay',
  )), 5);
});

function videoStats(i, minimum = 2, delay = 10) {
  return {
    jitter: .001,
    jitterBufferEmittedCount: 30 * i,
    jitterBufferMinimumDelay: minimum * 30 * i / 1000,
    jitterBufferDelay: delay * 30 * i / 1000,
    freezeCount: 0,
  };
}

test('steady playback with measured headroom lowers the target and keeps it after the delay falls', async t => {
  const { tick, receiver } = harness(t);
  for (let i = 0; i < 5; i++) await tick(videoStats(i));
  assert.equal(receiver.jitterBufferTarget, 8);
  await tick(videoStats(5));
  assert.equal(receiver.jitterBufferTarget, 4);
  assert.equal(receiver.playoutDelayHint, .004);
  await tick({ ...videoStats(6), jitterBufferDelay: 1.62 });
  assert.equal(receiver.jitterBufferTarget, 4);
  await tick({ ...videoStats(7), freezeCount: 1 });
  assert.equal(receiver.jitterBufferTarget, 30);
});

test('a steady long path keeps a larger safety margin and backs off on loss', async t => {
  const { tick, receiver } = harness(t, 90);
  for (let i = 0; i <= 5; i++) await tick(videoStats(i, 6, 18));
  assert.equal(receiver.jitterBufferTarget, 8);
  await tick({ ...videoStats(6, 6, 18), packetsLost: 1 });
  assert.equal(receiver.jitterBufferTarget, 50);
  await tick(videoStats(7, 6, 18));
  await tick(videoStats(8, 6, 18));
  assert.equal(receiver.jitterBufferTarget, 15);
});

test('missing statistics, high minimum, low frame count or no measurable delay skip the extra reduction', async t => {
  const { tick, receiver } = harness(t);
  for (let i = 0; i <= 6; i++) await tick(videoStats(i, 6));
  assert.equal(receiver.jitterBufferTarget, 8);
  for (let i = 7; i <= 12; i++) await tick({ ...videoStats(i), jitterBufferMinimumDelay: undefined });
  assert.equal(receiver.jitterBufferTarget, 8);
  for (let i = 13; i <= 18; i++) await tick(videoStats(i, 1, 3));
  assert.equal(receiver.jitterBufferTarget, 8);
  for (let i = 19; i <= 26; i++) await tick({ ...videoStats(i), jitterBufferEmittedCount: 540 + (i - 18) * 4 });
  assert.equal(receiver.jitterBufferTarget, 8);
});

test('a receiver restart immediately clears the old fast request', async t => {
  const { tick, controller, receiver } = harness(t);
  await tick(); await tick(); await tick();
  assert.equal(receiver.jitterBufferTarget, 8);
  controller.start();
  assert.equal(receiver.jitterBufferTarget, null);
  await tick();
  assert.equal(receiver.jitterBufferTarget, 30);
});

test('a path change or a rising buffer minimum discards measured headroom', async t => {
  const { tick, receiver } = harness(t);
  for (let i = 0; i <= 5; i++) await tick(videoStats(i));
  assert.equal(receiver.jitterBufferTarget, 4);
  await tick({ ...videoStats(6), jitterBufferMinimumDelay: .51 });
  assert.equal(receiver.jitterBufferTarget, 8);
  for (let i = 7; i <= 10; i++) await tick(videoStats(i));
  assert.equal(receiver.jitterBufferTarget, 4);
  await tick(videoStats(11), 'other');
  assert.equal(receiver.jitterBufferTarget, 30);
});
