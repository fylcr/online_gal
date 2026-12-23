import {
  RuntimeError,
  type InputEvent,
  type RuntimeHost,
  type RuntimeInstance,
  type RuntimeOptions,
  type SaveState,
} from '@online-gal/engine-api';

import { mountEthornellPatch, type EthornellPatch, type WebEntry } from './patch.js';

const CHANNEL = 'online-gal:ethornell';

type BridgeMessage = {
  channel: typeof CHANNEL;
  type: string;
  message?: string;
  title?: string;
};

async function listFiles(source: RuntimeHost['source']): Promise<WebEntry[]> {
  if (!source.getBlob) {
    throw new RuntimeError(
      'Ethornell needs direct file access; re-import this game as a folder.',
      'ethornell',
    );
  }

  const files: WebEntry[] = [];
  const queue = [''];
  const seen = new Set<string>();
  while (queue.length > 0) {
    const dir = queue.shift()!;
    if (seen.has(dir)) continue;
    seen.add(dir);
    for (const entry of await source.list(dir)) {
      const relative = dir ? `${dir}/${entry}` : entry;
      if (entry.endsWith('/')) {
        queue.push(relative.slice(0, -1));
        continue;
      }
      const file = await source.getBlob(relative);
      if (!file) {
        throw new RuntimeError(
          `Ethornell cannot access ${relative} as a browser file. Re-import the game folder.`,
          'ethornell',
        );
      }
      files.push({ path: relative, file });
    }
  }
  return files;
}

export class EthornellRuntime implements RuntimeInstance {
  readonly runtimeId = 'ethornell';
  private frame: HTMLIFrameElement | null = null;
  private started = false;
  private disposed = false;
  private pending: {
    expected: 'ready' | 'started';
    resolve: () => void;
    reject: (error: Error) => void;
  } | null = null;

  constructor(
    private readonly host: RuntimeHost,
    private readonly options: RuntimeOptions,
    private readonly base: string,
  ) {}

  private readonly onMessage = (event: MessageEvent<unknown>): void => {
    const frame = this.frame;
    if (!frame || event.source !== frame.contentWindow || event.origin !== window.location.origin) {
      return;
    }
    const message = event.data as Partial<BridgeMessage> | null;
    if (!message || message.channel !== CHANNEL) return;

    switch (message.type) {
      case 'ready':
      case 'started':
        if (message.type === this.pending?.expected) {
          this.started = message.type === 'started';
          this.pending.resolve();
        }
        break;
      case 'title':
        if (message.title) this.host.notify({ type: 'title', title: message.title });
        break;
      case 'closed':
        if (this.started) this.host.notify({ type: 'session-end' });
        else this.pending?.reject(new RuntimeError('Ethornell closed during startup.', this.runtimeId));
        break;
      case 'error': {
        const error = new RuntimeError(
          message.message || 'Ethornell Web stopped unexpectedly.',
          this.runtimeId,
        );
        this.pending?.reject(error);
        this.host.log('error', error.message);
        if (this.started) this.host.notify({ type: 'fatal', message: error.message });
        break;
      }
    }
  };

  // An iframe load event also fires on a 404. Wait for the installed bridge to
  // acknowledge readiness before sending any game files to the frame.
  private async waitFor(expected: 'ready' | 'started', send: () => void): Promise<void> {
    const ready = expected === 'ready';
    let timer: number | undefined;
    try {
      await new Promise<void>((resolve, reject) => {
        this.pending = { expected, resolve, reject };
        timer = window.setTimeout(() => {
          const reason = ready ? 'Ethornell page did not load in time.' : 'Ethornell did not start.';
          reject(new RuntimeError(reason, this.runtimeId));
        }, ready ? 30_000 : 300_000);
        send();
      });
    } finally {
      window.clearTimeout(timer);
      this.pending = null;
    }
  }

  async load(): Promise<void> {
    if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
    if (this.frame) throw new RuntimeError('Ethornell already started', this.runtimeId);
    if (typeof window === 'undefined') {
      throw new RuntimeError('Ethornell Web requires a browser.', this.runtimeId);
    }
    if (!('transferControlToOffscreen' in HTMLCanvasElement.prototype)) {
      throw new RuntimeError(
        'Ethornell requires a browser with OffscreenCanvas support.',
        this.runtimeId,
      );
    }

    const base = await listFiles(this.host.source);
    if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
    if (!base.some((entry) => entry.path.toLowerCase() === 'system.arc')) {
      throw new RuntimeError('The selected folder has no system.arc at its root.', this.runtimeId);
    }

    const patch = this.host.setting<EthornellPatch | null>('ethornell.patch', null);
    let entries = base;
    if (patch) {
      try {
        entries = await mountEthornellPatch(base, patch.files, patch.crossArchive);
      } catch (error) {
        throw new RuntimeError(
          `补丁加载失败，请在游戏库重新选择或移除补丁：${error instanceof Error ? error.message : String(error)}`,
          this.runtimeId,
        );
      }
      if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
    }

    const frame = document.createElement('iframe');
    frame.title = 'Ethornell / BGI';
    frame.src = `${this.base}index.html?online-gal=1`;
    frame.setAttribute('allow', 'autoplay');
    frame.style.cssText = 'position:absolute;inset:0;width:100%;height:100%;border:0;background:#000';
    this.frame = frame;
    window.addEventListener('message', this.onMessage);
    try {
      await this.waitFor('ready', () => this.host.canvas.after(frame));
      if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
      const gameId = String(this.options.gameId ?? this.host.source.name);
      const configured = patch?.gbk ?? this.options.gameConfig?.gbk;
      const gbk = typeof configured === 'boolean'
        ? configured
        : this.host.setting('ethornell.gbk', false);
      const hidpiText = this.host.setting('ethornell.hidpiText', false);
      const silent = this.host.setting('mute', false) || this.host.setting('ethornell.silent', false);
      await this.waitFor('started', () => this.sendBridge({
        type: 'start', gameId, entries, options: { gbk, hidpiText, silent },
      }));
    } catch (error) {
      this.dispose();
      throw error;
    }
  }

  tick(_deltaMs: number): void {}

  render(): void {}

  sendInput(_event: InputEvent): void {}

  pause(): void {
    this.sendBridge({ type: 'pause', mask: 1 });
  }

  resume(): void {
    this.sendBridge({ type: 'pause', mask: 0 });
  }

  save(): SaveState {
    throw new RuntimeError(
      'Ethornell stores in-game saves automatically; platform save slots are not supported.',
      this.runtimeId,
    );
  }

  async restore(_state: SaveState): Promise<void> {
    throw new RuntimeError(
      'Ethornell stores in-game saves automatically; platform save slots are not supported.',
      this.runtimeId,
    );
  }

  dispose(): void {
    if (this.disposed) return;
    this.disposed = true;
    this.pending?.reject(new RuntimeError('Ethornell session closed.', this.runtimeId));
    if (this.frame) window.removeEventListener('message', this.onMessage);
    this.frame?.remove();
    this.frame = null;
  }

  private sendBridge(message: Record<string, unknown>): void {
    this.frame?.contentWindow?.postMessage(
      { channel: CHANNEL, ...message },
      window.location.origin,
    );
  }
}
