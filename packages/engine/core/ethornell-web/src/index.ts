import {
  RuntimeError,
  evidence,
  type ProbeContext,
  type ProbeResult,
  type RuntimeProvider,
} from '@online-gal/engine-api';
import { EthornellRuntime } from './runtime.js';

export { validateEthornellPatch, type EthornellPatch } from './patch.js';

let engineBase: string | null = null;

/** Deployment configuration only; game files are never treated as executable code. */
export function configureEthornell(base: string | null): void {
  if (base !== null && !/^\/(?:[\w-][\w.-]*\/)+$/.test(base)) {
    throw new TypeError('Ethornell requires a same-origin directory path ending in /');
  }
  engineBase = base;
}

async function probe(game: ProbeContext): Promise<ProbeResult | null> {
  try {
    const entries = await game.list();
    const systemArc = entries.find((entry) => entry.toLowerCase() === 'system.arc');
    if (!systemArc) return null;

    const blob = await game.source.getBlob?.(systemArc);
    if (!blob) return null;

    // A direct Blob already provides bounded reads, even on sources whose
    // readRange implementation has to materialise a whole archive.
    const header = new Uint8Array(await blob.slice(0, 12).arrayBuffer());
    const magic = new TextDecoder('ascii').decode(header);
    if (magic !== 'BURIKO ARC20') return null;

    return {
      runtimeId: 'ethornell',
      displayName: 'Ethornell / BGI',
      score: 100,
      confidence: 'high',
      evidence: [evidence(systemArc, 'BURIKO ARC20 system archive', 100)],
    };
  } catch {
    return null;
  }
}

export const ethornellProvider: RuntimeProvider = {
  runtimeId: 'ethornell',
  displayName: 'Ethornell / BGI',
  priority: 90,
  description:
    'Runs BGI/Ethornell games with the upstream Ethornell WebAssembly engine.',
  accepts: ['system.arc (BURIKO ARC20)', 'data*.arc'],
  containers: ['.arc'],
  get availability() {
    return engineBase ? 'runnable' : 'unavailable';
  },
  probe,
  create(host, options) {
    if (!engineBase) {
      throw new RuntimeError(
        '当前构建未安装 Ethornell Web 核心。',
        'ethornell',
      );
    }
    return new EthornellRuntime(host, options, engineBase);
  },
};
