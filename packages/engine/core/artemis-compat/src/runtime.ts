import type { RuntimeProvider } from '@online-gal/engine-api';
import { artemisProbeResult } from './probe.js';
import { B294Runtime } from './b294/runtime.js';

let enabled = false;

/** Enable only in deployments that serve the verified standalone files. */
export function configureArtemisB294(available: boolean): void {
  enabled = available;
}

export const artemisProvider: RuntimeProvider = {
  runtimeId: 'artemis',
  displayName: 'Artemis B294',
  priority: 85,
  description: 'Artemis B294：独立 WebAssembly 宿主，按需读取游戏文件，仅支持游戏内存档。',
  accepts: ['root.pfs', 'artemis.data', 'system.ini', 'system/first.iet', '.pfs'],
  containers: ['pfs'],
  optionKeys: [],
  get availability() {
    return enabled && typeof document !== 'undefined' && typeof WebAssembly === 'object' &&
      typeof WebGL2RenderingContext === 'function' ? 'runnable' : 'unavailable';
  },
  async probe(game) {
    if (await game.has('artemis.data').catch(() => false) && !await game.has('root.pfs').catch(() => false)) {
      return { runtimeId: 'artemis', displayName: this.displayName, score: 70, confidence: 'medium',
        evidence: [{ path: 'artemis.data', weight: 70, detail: 'Artemis B294 package' }] };
    }
    return artemisProbeResult(game);
  },
  create(host) {
    if (!enabled) throw new Error('此构建未包含 Artemis B294。');
    return new B294Runtime(host);
  },
};
