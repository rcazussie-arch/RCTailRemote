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

// This build uses the buffer control of TailRemote v2.3.1: it follows the round trip only.
for (const [rtt, target] of [[2, 0], [7, null], [42, 30], [90, 50]]) {
  test(`a ${rtt} ms round trip asks for a buffer of ${target}, whatever the frame counters say`, async t => {
    const { receiver, tick } = harness(t, rtt);
    await tick();
    assert.equal(receiver.jitterBufferTarget, target);
    for (let i = 1; i <= 6; i++) {
      await tick({ framesDropped: i, freezeCount: i, packetsLost: i, jitter: .018 });
      assert.equal(receiver.jitterBufferTarget, target);
    }
  });
}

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
