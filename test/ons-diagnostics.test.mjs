/**
 * The ONScripter runtime's diagnostics emitter.
 *
 * This is the portable half of the Alpha diagnostics contract: it needs no canvas, no
 * worker, no WebAssembly build and no game data, so it runs in a fresh clone. The rules it
 * pins are the ones a panel depends on -- exactly the four legal engine codes, numbers
 * inside the contract's ranges, one report per transition, silence after revocation, and a
 * sink that cannot change whether a game starts.
 */
import assert from 'node:assert/strict';
import test from 'node:test';
import { createOnsDiagnostics } from '../packages/engine/core/onscripter-yuri/src/diagnostics.ts';

/** Collects what the emitter sends. */
function recorder() {
  const events = [];
  return { events, sink: (diagnostic) => events.push(diagnostic) };
}

test('a started session reports the duration the engine measured', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  assert.deepEqual(events, [], 'nothing is reported before the engine is up');
  diagnostics.started(1234.4);
  assert.deepEqual(events, [{ code: 'engine-started', durationMs: 1234 }]);
});

test('a failed start is one report, distinct from a started one', () => {
  const { events, sink } = recorder();
  createOnsDiagnostics(sink).startFailed(60000);
  assert.deepEqual(events, [{ code: 'engine-start-failed', durationMs: 60000 }]);
});

test('runtime failures arrive as a saturating count, not as free text', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  diagnostics.runtimeFailed();
  diagnostics.runtimeFailed();
  diagnostics.runtimeFailed();

  assert.deepEqual(events, [
    { code: 'engine-runtime-failed', count: 1 },
    { code: 'engine-runtime-failed', count: 2 },
    { code: 'engine-runtime-failed', count: 3 },
  ]);
  assert.equal(diagnostics.failureCount, 3);
  for (const event of events) {
    assert.deepEqual(
      Object.keys(event).sort(),
      ['code', 'count'],
      'an engine event carries codes and numbers only',
    );
  }
});

test('the count saturates at the contract maximum instead of growing', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  for (let i = 0; i < 1_000_002; i += 1) diagnostics.runtimeFailed();

  assert.equal(diagnostics.failureCount, 1_000_000);
  assert.equal(events.at(-1).count, 1_000_000);
});

test('durations are clamped into the contract range', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  diagnostics.started(-5);
  diagnostics.started(Number.NaN);
  diagnostics.started(3_600_001);
  diagnostics.started(Number.POSITIVE_INFINITY);

  assert.deepEqual(
    events.map((event) => event.durationMs),
    [0, 0, 3_600_000, 0],
  );
});

test('stopping reports the session length and then goes silent', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  diagnostics.started(10);
  diagnostics.stopped(2500);
  diagnostics.started(99);
  diagnostics.runtimeFailed();

  assert.deepEqual(events, [
    { code: 'engine-started', durationMs: 10 },
    { code: 'engine-stopped', durationMs: 2500 },
  ]);
});

test('revocation drops late events from a terminated worker', () => {
  const { events, sink } = recorder();
  const diagnostics = createOnsDiagnostics(sink);

  diagnostics.revoke();
  diagnostics.started(1);
  diagnostics.startFailed(2);
  diagnostics.runtimeFailed();
  diagnostics.stopped(3);

  assert.deepEqual(events, []);
  assert.equal(diagnostics.failureCount, 1, 'counting continues even with nothing bound');
});

test('a sink that throws cannot fail the engine', () => {
  const diagnostics = createOnsDiagnostics(() => {
    throw new Error('the panel exploded');
  });

  assert.doesNotThrow(() => diagnostics.started(5));
  assert.doesNotThrow(() => diagnostics.startFailed(6));
  assert.doesNotThrow(() => diagnostics.runtimeFailed());
  assert.doesNotThrow(() => diagnostics.stopped(7));
  assert.equal(diagnostics.failureCount, 1);
});

test('no sink is the normal case: every call is a silent no-op', () => {
  const diagnostics = createOnsDiagnostics(undefined);

  assert.doesNotThrow(() => diagnostics.started(1));
  assert.doesNotThrow(() => diagnostics.startFailed(2));
  assert.doesNotThrow(() => diagnostics.runtimeFailed());
  assert.doesNotThrow(() => diagnostics.stopped(3));
  assert.equal(diagnostics.failureCount, 1);
});
