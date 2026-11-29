import assert from 'node:assert/strict';
import vm from 'node:vm';
import test from 'node:test';
import { DIAGNOSTICS_LIMITS, DiagnosticRing, SourceRate, eventFrom, validatedEvent } from '../packages/plugin-system/dist/diagnostics/protocol.js';
import { buildDiagnosticsArtifact, inspectDiagnosticsArtifact } from '../packages/plugin-system/scripts/diagnostics-artifact.mjs';
import { createArchive } from '../packages/plugin-system/scripts/manager-artifact.mjs';

const safe = (at = Date.now()) => eventFrom('manager', { code: 'manager-ready' }, at);

test('the protocol rejects unknown fields and never reads supplied getters', () => {
  const secrets = { token: "mock-redaction-fixture-token", url: 'https://example.invalid/game?q=hidden', path: '/game/private', stack: 'private-stack', save: [1, 2] };
  for (const [key, value] of Object.entries(secrets)) {
    assert.equal(eventFrom('manager', { code: 'manager-ready', [key]: value }, 100), undefined);
    assert.equal(validatedEvent({ ...safe(), [key]: value }), undefined);
  }
  let reads = 0;
  assert.equal(eventFrom('manager', { get code() { reads++; } }, 100), undefined);
  assert.equal(validatedEvent({ ...safe(), get at() { reads++; } }), undefined);
  assert.equal(reads, 0);
  assert.equal(eventFrom('manager', { code: 'engine-stopped' }, 100), undefined);
  assert.equal(eventFrom('manager', { code: 'manager-ready', count: Infinity }, 100), undefined);
  assert.equal(eventFrom('manager', { code: 'manager-ready', durationMs: DIAGNOSTICS_LIMITS.durationMs + 1 }, 100), undefined);
  assert.deepEqual(validatedEvent(safe(100)), safe(100));
});

test('count, byte and rate limits preserve recent events and count evictions', () => {
  const ring = new DiagnosticRing();
  for (let i = 0; i < 300; i++) ring.add(safe(i));
  const snapshot = ring.snapshot();
  assert.equal(snapshot.events.length, DIAGNOSTICS_LIMITS.events);
  assert.equal(snapshot.events.at(-1).at, 299);
  assert.equal(snapshot.dropped, 300 - DIAGNOSTICS_LIMITS.events);
  const longRing = new DiagnosticRing();
  const event = eventFrom('onscripter-wasm', { code: 'engine-runtime-failed', count: 1_000_000, durationMs: 3_600_000 }, Date.now());
  for (let i = 0; i < 300; i++) longRing.add(event);
  assert(Buffer.byteLength(JSON.stringify(longRing.snapshot().events)) <= DIAGNOSTICS_LIMITS.bytes);
  assert.equal(longRing.snapshot().events.length, DIAGNOSTICS_LIMITS.events);
  const rate = new SourceRate();
  for (let i = 0; i < DIAGNOSTICS_LIMITS.rate; i++) assert(rate.admit('manager', 1));
  assert.equal(rate.admit('manager', 5000), false);
  assert.equal(rate.admit('kernel', 5000), true);
  assert.equal(rate.admit('manager', 5001), true);
});

test('the deterministic format 2 worker uses one port and expires old sessions and clear epochs', async () => {
  const artifact = await buildDiagnosticsArtifact();
  assert.equal((await buildDiagnosticsArtifact()).archiveSha256, artifact.archiveSha256);
  const entries = new Map(artifact.entries);
  entries.set('diagnostics-worker.js', Buffer.from('changed'));
  assert.throws(() => inspectDiagnosticsArtifact(createArchive(entries)), /does not describe the official worker/);
  const sandbox = vm.createContext({});
  vm.runInContext(artifact.entries.get('diagnostics-worker.js').toString(), sandbox);
  const session = '12345678-1234-1234-1234-123456789abc';
  const connect = vm.runInContext(`(reply, session) => {
    const port = { postMessage: (data) => reply(JSON.stringify(data)) };
    globalThis.onmessage({ data: { type: 'connect', session }, ports: [port] });
    return (message) => port.onmessage({ data: JSON.parse(message) });
  }`, sandbox);
  const messages = [];
  const receive = connect((message) => messages.push(JSON.parse(message)), session);
  assert.deepEqual(messages.shift(), { session, ready: true });
  assert.equal(sandbox.onmessage, null);
  const send = (message) => receive(JSON.stringify({ session, ...message }));
  const request = (message) => {
    send({ ...message, id: 1 });
    const reply = messages.shift();
    assert.equal(reply.session, session);
    assert.equal(reply.id, 1);
    return reply.snapshot;
  };
  const event = safe();
  send({ type: 'event', epoch: 0, session: 'wrong', event });
  send({ type: 'event', epoch: 0, event });
  send({ type: 'event', epoch: 0, event: { ...event, token: 'private' } });
  assert.deepEqual(request({ type: 'snapshot', epoch: 0 }), { events: [event], dropped: 1 });
  assert.deepEqual(request({ type: 'clear', epoch: 1 }), { events: [], dropped: 0 });
  send({ type: 'event', epoch: 0, event });
  assert.deepEqual(request({ type: 'snapshot', epoch: 1 }), { events: [], dropped: 0 });
  send({ type: 'event', epoch: 1, event });
  assert.deepEqual(request({ type: 'snapshot', epoch: 1 }), { events: [event], dropped: 0 });
});
