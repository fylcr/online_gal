import type { RuntimeHost, RuntimeInstance, SaveState } from '@online-gal/engine-api';
import { b294SaveBridge, mountB294 } from './files.js';

const PAGE = '/engines/artemis-b294/index.html';
const NO_SLOTS = 'Artemis B294 只支持游戏内存档，不支持平台快照。';

type Player = Window & typeof globalThis & {
  Module: {
    arguments: string[];
    canvas: HTMLCanvasElement;
    artemisFiles: Awaited<ReturnType<typeof mountB294>>['files'];
    artemisHost: { mode: string; recordRead(count: number): void; recordError(error: unknown): void };
    preRun: (() => void)[];
    onArtemisState(state: string): void;
  };
  IDBStore: ReturnType<typeof b294SaveBridge>;
  MainLoop: { preMainLoop: (() => boolean)[] };
  AL?: { currentCtx?: { audioCtx: AudioContext } };
  loadArtemis(): void;
};

/** One same-origin realm per game. The pinned standalone owns its canvas, input and frame loop. */
export class B294Runtime implements RuntimeInstance {
  readonly runtimeId = 'artemis';
  private frame?: HTMLIFrameElement;
  private readonly controller = new AbortController();
  private running = false;
  private paused = false;

  constructor(private readonly host: RuntimeHost) {}

  async load(): Promise<void> {
    const { signal } = this.controller;
    signal.throwIfAborted();
    if (this.frame) throw new Error('Artemis B294 already started');
    const frame = this.frame = this.host.canvas.ownerDocument.createElement('iframe');
    frame.title = 'Artemis B294';
    frame.allow = 'autoplay';
    frame.style.cssText = 'position:absolute;inset:0;width:100%;height:100%;border:0;background:black;visibility:hidden';
    frame.src = PAGE;
    const timeout = setTimeout(() => this.controller.abort(new Error('Artemis B294 启动超时')), 90_000);
    try {
      await new Promise<void>((resolve, reject) => {
        const fail = (cause: unknown) => {
          if (signal.aborted) return;
          const error = cause instanceof Error ? cause : new Error(String(cause));
          if (!this.running) return reject(error);
          this.dispose();
          this.host.log('error', error.message);
          this.host.notify({ type: 'fatal', message: error.message });
          this.host.notify({ type: 'session-end', reason: error.message });
        };
        signal.addEventListener('abort', () => reject(signal.reason), { once: true });
        frame.onerror = () => fail('Artemis B294 宿主页加载失败');
        frame.onload = () => {
          frame.onload = null;
          void this.boot(frame.contentWindow as Player, state => {
            if (signal.aborted) return;
            if (state === 'running') {
              this.running = true;
              frame.style.visibility = 'visible';
              resolve();
            } else if (state === 'stopped') {
              if (!this.running) return fail('Artemis B294 在首帧前停止');
              this.dispose();
              this.host.notify({ type: 'session-end' });
            }
          }, fail).catch(fail);
        };
        this.host.canvas.after(frame);
      });
    } catch (error) {
      this.dispose();
      throw error;
    } finally {
      clearTimeout(timeout);
    }
  }

  private async boot(player: Player, onState: (state: string) => void, fail: (reason: unknown) => void) {
    const { signal } = this.controller;
    if (!player?.Module?.artemisHost || typeof player.loadArtemis !== 'function') {
      throw new Error('Artemis B294 宿主页不可用');
    }
    const mod = player.Module;
    const diag = mod.artemisHost;
    const { files, args } = await mountB294(this.host.source, signal, player.Uint8Array, n => diag.recordRead(n));
    signal.throwIfAborted();
    // Keep the original five files paired. host.js installs MEMFS placeholders in preRun.
    const style = player.document.createElement('style');
    style.textContent = `body{overflow:hidden;background:#000} #app{padding:0;max-width:none}
      #app>:not(#stage){display:none} #stage{position:fixed;inset:0;border:none;border-radius:0;align-items:center}
      #canvas{width:min(100vw,calc(var(--game-aspect,1) * 100vh));height:auto;max-width:none;aspect-ratio:auto}`;
    player.document.head.append(style);
    player.addEventListener('error', e => fail(e.message || 'Artemis B294 资源加载失败'), { capture: true, signal });
    player.addEventListener('unhandledrejection', e => fail(e.reason), { signal });
    diag.mode = 'local';
    const originalError = diag.recordError.bind(diag);
    diag.recordError = error => { originalError(error); fail(error); };
    const originalState = mod.onArtemisState.bind(mod);
    mod.onArtemisState = state => {
      // Keep the element's hit box the same size as the rendered game, without letterbox padding.
      if (state === 'running') mod.canvas.style.setProperty('--game-aspect', String(mod.canvas.width / mod.canvas.height));
      onState(state);
      if (!signal.aborted) originalState(state);
    };
    mod.artemisFiles = files;
    mod.arguments = args;
    mod.preRun.push(() => {
      Object.assign(player.IDBStore, b294SaveBridge(this.host.store));
      // Asyncify itself pauses and resumes MainLoop while a range read is pending.
      player.MainLoop.preMainLoop.push(() => !this.paused);
    });
    player.loadArtemis();
  }

  tick(): void {}
  render(): void {}
  sendInput(): void {}
  pause(): void {
    this.paused = true;
    void this.audio()?.suspend().catch(error => this.host.log('warn', String(error)));
  }
  resume(): void {
    this.paused = false;
    void this.audio()?.resume().catch(error => this.host.log('warn', String(error)));
  }
  private audio() {
    return (this.frame?.contentWindow as Player | null)?.AL?.currentCtx?.audioCtx;
  }
  save(): SaveState { throw new Error(NO_SLOTS); }
  async restore(): Promise<void> { throw new Error(NO_SLOTS); }
  dispose(): void {
    this.controller.abort();
    this.running = false;
    if (!this.frame) return;
    this.frame.onload = this.frame.onerror = null;
    void this.audio()?.close().catch(error => this.host.log('warn', String(error)));
    this.frame.remove();
    this.frame = undefined;
  }
}
