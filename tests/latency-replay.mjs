// Run from the repository root with node tests/latency-replay.mjs.
// Uses synthetic input, a simulated channel drain and synthetic RTC stats.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { inputSender } from '../web/input-sender.js';
import { createJitterBufferController } from '../web/codec.js';

function revisionModule(revision, path) {
  const source = execFileSync('git', ['show', `${revision}:${path}`]);
  return import(`data:text/javascript;base64,${source.toString('base64')}`);
}

async function withClock(run) {
  const saved = { setTimeout, clearTimeout, performance };
  let now = 0;
  let sequence = 0;
  const timers = new Map();
  globalThis.performance = { now: () => now };
  globalThis.setTimeout = (fn, delay) => {
    timers.set(++sequence, { fn, due: now + Math.max(1, delay) });
    return sequence;
  };
  globalThis.clearTimeout = (id) => timers.delete(id);
  try {
    return await run({
      now: () => now,
      async advance(until) {
        while (timers.size) {
          const [id, next] = [...timers].reduce((a, b) => a[1].due <= b[1].due ? a : b);
          if (next.due > until) break;
          timers.delete(id);
          now = next.due;
          await next.fn();
        }
        now = until;
      },
    });
  } finally {
    Object.assign(globalThis, saved);
  }
}

async function replayDrag(makeSender, hz, drainMs) {
  return withClock(async (clock) => {
    const gaps = [];
    const tails = [];
    const period = 1000 / hz;
    for (let trial = 0; trial < 64; trial++) {
      const moves = [];
      const channel = {
        readyState: 'open',
        bufferedAmount: 0,
        send(data) {
          if (new Uint8Array(data)[0] === 1) {
            assert.equal(this.bufferedAmount, 0);
            moves.push({ time: clock.now(), x: new DataView(data).getUint16(2, true) });
          }
          this.bufferedAmount += data.byteLength;
          setTimeout(() => {
            this.bufferedAmount -= data.byteLength;
            if (!this.bufferedAmount) this.onbufferedamountlow?.();
          }, drainMs);
        },
      };
      const send = makeSender(channel);
      const start = clock.now() + 10;
      const pointer = (action, x) => send({
        type: 'pointer', action, button: 0, buttons: action === 'up' ? 0 : 1,
        x, y: 0.5, modifiers: 0,
      });
      await clock.advance(start);
      pointer('down', 0);
      const eventCount = Math.round(hz / 3) + trial;
      for (let i = 1; i <= eventCount; i++) {
        await clock.advance(start + i * period);
        pointer('move', i / eventCount);
      }
      const lastInput = clock.now();
      await clock.advance(lastInput + 100);
      assert.equal(moves.at(-1)?.x, 65535, 'latest drag position should arrive');
      tails.push(moves.at(-1).time - lastInput);
      for (let i = 1; i < moves.length; i++) {
        if (moves[i - 1].time >= start + 200) gaps.push(moves[i].time - moves[i - 1].time);
      }
      pointer('up', 1);
      send.cancelPending();
      await clock.advance(clock.now() + drainMs + 1);
    }
    const p95 = (values) => values.sort((a, b) => a - b)[Math.ceil(values.length * .95) - 1].toFixed(2);
    return { hz, drainMs, gapP95: p95(gaps), finalMoveWaitP95: p95(tails) };
  });
}

async function replayVideo(makeController, rttMs, motion = false) {
  return withClock(async (clock) => {
    const changes = [];
    const receiver = {
      set jitterBufferTarget(ms) { changes.push({ atMs: clock.now(), targetMs: ms }); },
    };
    const pc = {
      connectionState: 'connected',
      async getStats() {
        const elapsed = clock.now();
        const packetsReceived = Math.floor(elapsed * .6);
        const framesDropped = elapsed >= (motion ? 6000 : 1900) ? 1 : 0;
        const frames = Math.floor(elapsed * .03);
        const playback = motion ? {
          jitterBufferEmittedCount: frames, jitterBufferDelay: frames * .018,
          jitterBufferMinimumDelay: frames * .002, freezeCount: 0,
        } : {};
        return new Map([
          ['pair', { id: 'pair', type: 'candidate-pair', nominated: true, state: 'succeeded', currentRoundTripTime: rttMs / 1000 }],
          ['video', { id: 'video', type: 'inbound-rtp', kind: 'video', packetsReceived,
            packetsLost: framesDropped, framesDropped, jitter: .002, ...playback }],
        ]);
      },
    };
    const controller = makeController(pc, () => true);
    controller.setReceiver(receiver);
    controller.start();
    await clock.advance(motion ? 9000 : 5000);
    controller.stop();
    return { rttMs, changes };
  });
}

const [baseline, firstExperiment] = await Promise.all(['5798812', '40a1aee'].map(async (rev) => ({
  rev,
  ...(await revisionModule(rev, 'web/input-sender.js')),
  ...(await revisionModule(rev, 'web/codec.js')),
})));
const revisions = [baseline, firstExperiment];
if (process.argv.includes('--compare-v2')) {
  const web = '../.build/nvidia-latency-2/build-x64/Release/Web/';
  revisions.push({ rev: 'latency.2', ...await import(web + 'input-sender.js'), ...await import(web + 'codec.js') });
}
if (process.argv.includes('--compare-v3')) {
  const rev = '60dfce5';
  revisions.push({ rev, ...await revisionModule(rev, 'web/input-sender.js'), ...await revisionModule(rev, 'web/codec.js') });
}
revisions.push({ rev: 'worktree', inputSender, createJitterBufferController });
for (const revision of revisions) {
  const input = [];
  for (const [hz, drainMs] of [[60, 1], [240, 1], [500, 1], [240, 4], [240, 6], [60, 12], [240, 12], [240, 20], [240, 32], [240, 40]]) {
    input.push(await replayDrag(revision.inputSender, hz, drainMs));
  }
  const video = [];
  for (const rttMs of [2, 42, 90]) {
    video.push(await replayVideo(revision.createJitterBufferController, rttMs));
  }
  const motion = [];
  for (const rttMs of [2, 42, 90]) {
    motion.push(await replayVideo(revision.createJitterBufferController, rttMs, true));
  }
  console.log(JSON.stringify({ revision: revision.rev, input, video, motion }));
}
