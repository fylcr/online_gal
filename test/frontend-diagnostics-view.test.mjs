import assert from 'node:assert/strict';
import test from 'node:test';
import { viewDiagnostics } from '../apps/app/src/lib/diagnostics-view.ts';

const safe = Object.freeze({
  v: 1, source: 'manager', level: 'error', phase: 'launch', code: 'launch-failed',
  at: 1_700_000_000_000, version: '0.0.1-alpha', count: 0, durationMs: 120,
});
const forbidden = {
  token: 'fixture-private-token', url: 'https://example.invalid/callback?code=fixture-private',
  path: '/fixture/private/game/00.txt', stack: 'Error: fixture-private\n    at file:/fixture',
  save: ['fixture-private-save'],
};

test('only exact structured fields are projected into the view and download', () => {
  assert.deepEqual(viewDiagnostics({
    ...forbidden,
    events: [
      safe, ...Object.entries(forbidden).map(([key, value]) => ({ ...safe, [key]: value })),
      { ...safe, version: forbidden.url }, { ...safe, code: forbidden.stack },
      { ...safe, source: forbidden.path }, { ...safe, count: forbidden.save },
      { ...safe, durationMs: 3_600_001 }, { ...safe, at: 8_640_000_000_000_001 }, null,
    ],
    dropped: 4,
  }), { events: [safe], dropped: 16 });
});

test('retention and overflow are bounded even for an invalid adapter', () => {
  const events = Array.from({ length: 260 }, (_, at) => ({ ...safe, at }));
  const result = viewDiagnostics({ events, dropped: Number.MAX_SAFE_INTEGER });
  assert.equal(result.events.length, 256);
  assert.equal(result.events[0].at, 4);
  assert.equal(result.events.at(-1).at, 259);
  assert.equal(result.dropped, Number.MAX_SAFE_INTEGER);
  assert.deepEqual(viewDiagnostics({ events: 'fixture-private', dropped: -2 }), { events: [], dropped: 0 });
});
