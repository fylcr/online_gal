import assert from 'node:assert/strict';
import test from 'node:test';
import { DefaultProbeContext, MemoryStore, OverlayGameSource } from '../packages/engine-api/dist/index.js';
import { CompositeGameSource, FileListSource } from '../packages/vfs/dist/index.js';
import { configureEthornell, ethornellProvider } from '../packages/engine/core/ethornell-web/dist/index.js';

test('BGI probe reads only the signature and preserves the original Blob through VFS layers', async () => {
  const file = new Blob(['BURIKO ARC20', 'not needed to detect the game']);
  file.arrayBuffer = () => assert.fail('full read');
  const loose = new FileListSource('game', [{ path: 'SYSTEM.ARC', file }]);
  const source = new OverlayGameSource(new CompositeGameSource('game', [loose]), new MemoryStore());
  assert.equal(await source.getBlob('SYSTEM.ARC'), file);
  const probe = () => ethornellProvider.probe(new DefaultProbeContext(source));
  assert.equal((await probe()).runtimeId, 'ethornell');
  await source.writeGameFile('SYSTEM.ARC', new Uint8Array(12));
  assert.equal(await probe(), null, 'a wrong signature in the overlay must take precedence');
});

test('BGI provider requires an installed same-origin runtime', () => {
  assert.equal(ethornellProvider.availability, 'unavailable');
  assert.throws(() => configureEthornell('//example.com/'), TypeError);
  configureEthornell('/engines/ethornell/pre-release/');
  try {
    assert.equal(ethornellProvider.availability, 'runnable');
  } finally {
    configureEthornell(null);
  }
});
