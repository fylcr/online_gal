import {
  RuntimeError,
  type InputEvent,
  type RuntimeHost,
  type RuntimeInstance,
  type RuntimeOptions,
  type SaveState,
} from '@online-gal/engine-api';

const CHANNEL = 'online-gal:ethornell';

type WebEntry = { path: string; file: Blob };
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
  private resolveStart: (() => void) | null = null;
  private rejectStart: ((error: Error) => void) | null = null;

  constructor(
    private readonly host: RuntimeHost,
    private readonly options: RuntimeOptions,
    private readonly base: string,
  ) {}

  private readonly onMessage = (event: MessageEvent<unknown>): void => {
    const frame = this.frame;
    if (
      !frame ||
      event.source !== frame.contentWindow ||
      event.origin !== window.location.origin
    ) {
      return;
    }
    const message = event.data as Partial<BridgeMessage> | null;
    if (!message || message.channel !== CHANNEL) return;

    switch (message.type) {
      case 'started':
        this.started = true;
        this.resolveStart?.();
        this.resolveStart = null;
        this.rejectStart = null;
        break;
      case 'font-required':
        this.host.log(
          'info',
          'Ethornell needs a Japanese font. Choose one in the engine frame to continue.',
        );
        break;
      case 'title':
        if (message.title) this.host.notify({ type: 'title', title: message.title });
        break;
      case 'closed':
        this.host.notify({ type: 'session-end' });
        break;
      case 'error': {
        const error = new RuntimeError(
          message.message ?? 'Ethornell Web stopped unexpectedly.',
          this.runtimeId,
        );
        this.rejectStart?.(error);
        this.rejectStart = null;
        this.host.log('error', error.message);
        if (this.started) this.host.notify({ type: 'fatal', message: error.message });
        break;
      }
    }
  };

  async load(): Promise<void> {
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

    const entries = await listFiles(this.host.source);
    if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
    if (!entries.some((entry) => entry.path.toLowerCase() === 'system.arc')) {
      throw new RuntimeError('The selected folder has no system.arc at its root.', this.runtimeId);
    }

    const frame = document.createElement('iframe');
    frame.title = 'Ethornell / BGI';
    frame.src = `${this.base}index.html?online-gal=1`;
    frame.setAttribute('allow', 'autoplay; local-fonts');
    frame.style.cssText =
      // Keep the font picker clickable above the host's loading overlay.
      'position:absolute;inset:0;z-index:1;width:100%;height:100%;border:0;background:#000';

    const loaded = new Promise<void>((resolve, reject) => {
      const timer = window.setTimeout(
        () => reject(new RuntimeError('Ethornell page did not load in time.', this.runtimeId)),
        30_000,
      );
      frame.addEventListener(
        'load',
        () => {
          window.clearTimeout(timer);
          resolve();
        },
        { once: true },
      );
      frame.addEventListener(
        'error',
        () => {
          window.clearTimeout(timer);
          reject(new RuntimeError('Ethornell page could not be loaded.', this.runtimeId));
        },
        { once: true },
      );
    });

    this.frame = frame;
    window.addEventListener('message', this.onMessage);
    this.host.canvas.after(frame);

    try {
      await loaded;
      if (this.disposed) throw new RuntimeError('Ethornell session closed.', this.runtimeId);
      const gameId = String(this.options.gameId ?? this.host.source.name);
      const configured = this.options.gameConfig?.gbk;
      const gbk = typeof configured === 'boolean'
        ? configured
        : this.host.setting('ethornell.gbk', false);
      const hidpiText = this.host.setting('ethornell.hidpiText', false);
      const silent = this.host.setting('ethornell.silent', false);
      const started = new Promise<void>((resolve, reject) => {
        this.resolveStart = resolve;
        this.rejectStart = reject;
      });
      frame.contentWindow?.postMessage(
        {
          channel: CHANNEL,
          type: 'start',
          gameId,
          entries,
          options: { gbk, hidpiText, silent },
        },
        window.location.origin,
      );
      let startTimer = 0;
      try {
        await Promise.race([
          started,
          new Promise<never>((_, reject) =>
            startTimer = window.setTimeout(
              () => reject(new RuntimeError('Ethornell did not start.', this.runtimeId)),
              300_000,
            ),
          ),
        ]);
      } finally {
        window.clearTimeout(startTimer);
      }
    } catch (error) {
      await this.dispose();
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
    this.rejectStart?.(new RuntimeError('Ethornell session closed.', this.runtimeId));
    this.resolveStart = null;
    this.rejectStart = null;
    window.removeEventListener('message', this.onMessage);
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
