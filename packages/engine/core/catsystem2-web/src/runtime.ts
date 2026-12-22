import {
  RuntimeError,
  type InputEvent,
  type RuntimeHost,
  type RuntimeInstance,
  type SaveState,
} from "@online-gal/engine-api";
import { openGame } from "./game-files.js";
import { readCheckpoint, saveCheckpoint } from "./saves.js";
import { migrateLegacyStorageNamespace } from "./storage.js";
import { bindWindowTitle, loadModules, type Engine, type Modules } from "./upstream.js";

export class CatSystem2Runtime implements RuntimeInstance {
  readonly runtimeId = "catsystem2";
  private readonly controller = new AbortController();
  private tail = Promise.resolve();
  private started = false;
  private paused = false;
  private framePending = false;
  private elapsed = 0;
  private wait: object | null = null;
  private engine?: Engine;
  private legacyIdentity?: string;
  private modules?: Modules;
  private audio?: AudioContext;
  private movies?: HTMLDivElement;
  private playing: HTMLVideoElement[] = [];

  constructor(
    private readonly host: RuntimeHost,
    private readonly base: string,
    private readonly gameId: string = host.source.name,
    private readonly moduleLoader: (
      base: string,
    ) => Promise<Modules> = loadModules,
  ) {}

  private get storageNamespace(): string {
    return `online-gal:catsystem2:${this.gameId}`;
  }

  // Calls from the synchronous host must never enter a half-updated World.
  // In particular, step + render form one dispatch, even if pause arrives midway.
  private enqueue<T>(work: () => T | Promise<T>): Promise<T> {
    const result = this.tail.then(() => {
      this.controller.signal.throwIfAborted();
      return work();
    });
    // A rejected checkpoint belongs to its caller; it must not poison the queue.
    this.tail = result.then(
      () => {},
      () => {},
    );
    return result;
  }

  private fail = (error: unknown) => {
    if (this.controller.signal.aborted) return;
    const message = error instanceof Error ? error.message : String(error);
    void this.dispose();
    this.host.log("error", message);
    this.host.notify({ type: "fatal", message });
    this.host.notify({ type: "session-end", reason: message });
  };

  private unlockAudio(): void {
    // resume() may remain pending until a user gesture. Never block loading on it.
    if (this.audio?.state === "suspended") {
      void this.audio.resume().catch((error) => {
        if (!this.controller.signal.aborted)
          this.host.log("warn", `CatSystem2 audio: ${error}`);
      });
    }
  }

  async load(): Promise<void> {
    if (this.started)
      throw new RuntimeError("CatSystem2 already started", this.runtimeId);
    this.started = true;
    const { signal } = this.controller;
    signal.throwIfAborted();
    try {
      const audio = (this.audio = new AudioContext());
      this.unlockAudio();
      await this.enqueue(async () => {
        const modules = (this.modules = await this.moduleLoader(this.base));
        const game = await openGame(this.host.source, modules, signal);
        const canvas = this.host.canvas;
        // Native movie windows are appended next to the supplied video. Keep
        // them in a session-owned layer so pause/cleanup never touches site media.
        const layer = (this.movies = document.createElement("div"));
        layer.style.cssText =
          "position:absolute;inset:0;pointer-events:none;overflow:hidden";
        const video = document.createElement("video");
        video.hidden = true;
        video.playsInline = true;
        video.style.cssText = "width:100%;height:100%;object-fit:contain";
        layer.append(video);
        canvas.after(layer);
        const engine = (this.engine = new modules.CatSystem2({
          game,
          canvas,
          video,
          audioContext: audio,
          frameSource: { now: () => this.host.now() },
          storageNamespace: this.storageNamespace,
          onClosed: () => {
            if (signal.aborted) return;
            void this.dispose();
            this.host.notify({ type: "session-end" });
          },
        }));
        engine.onError = this.fail;
        const windowTitle = bindWindowTitle(engine, signal);
        await engine.initialize({ signal });
        signal.throwIfAborted();
        await engine.render();
        signal.throwIfAborted();
        this.wait = engine.beginFrameWait();
        const title = windowTitle();
        if (title)
          this.host.notify({
            type: "title",
            title: title.replace(/^\$[^$]+\$/, ""),
          });
      });
    } catch (error) {
      await this.dispose();
      throw error;
    }
  }

  tick(deltaMs: number): void {
    if (!this.paused) this.elapsed = Math.min(100, this.elapsed + deltaMs);
  }

  render(): void {
    if (
      !this.engine ||
      !this.elapsed ||
      this.paused ||
      this.framePending ||
      this.controller.signal.aborted
    )
      return;
    // Backpressure: a slow decode drops host draws, never queues extra waits.
    this.framePending = true;
    void this.enqueue(async () => {
      const engine = this.engine!;
      const wait = this.wait;
      const timer = wait ? engine.frameWaitTime(wait) : null;
      const count = Math.floor(this.elapsed * 0.06);
      this.elapsed -= count / 0.06;
      if (wait || count) await engine.step(count, wait, timer);
      if (this.controller.signal.aborted) return;
      await engine.render();
      if (!this.controller.signal.aborted) this.wait = engine.beginFrameWait();
    })
      .catch(this.fail)
      .finally(() => {
        this.framePending = false;
      });
  }

  sendInput(event: InputEvent): void {
    if (this.paused || this.controller.signal.aborted) return;
    if (event.type === "pointer-down" || event.type === "key-down")
      this.unlockAudio();
    if (!this.engine) return;
    void this.enqueue(() => {
      const engine = this.engine!;
      switch (event.type) {
        case "key-up":
        case "key-down":
          engine.inputBindings.keyboard(event, event.type === "key-down");
          break;
        case "pointer-up":
        case "pointer-down":
          if (event.button >= 0 && event.button < 5) {
            engine.pointerButton(
              event.x,
              event.y,
              event.button,
              event.type === "pointer-down",
            );
          }
          break;
        case "pointer-move":
          engine.hover(event.x, event.y);
          break;
        case "pointer-wheel":
          engine.inputBindings.wheel(event.deltaY < 0);
          break;
        case "blur":
          engine.inputBindings.releaseAll();
          break;
      }
    }).catch(this.fail);
  }

  pause(): void {
    if (this.paused || this.controller.signal.aborted) return;
    this.paused = true;
    void this.enqueue(async () => {
      this.engine?.inputBindings.releaseAll();
      this.engine?.suspendFramePacing();
      this.wait = null;
      this.elapsed = 0;
      this.playing = Array.from(
        this.movies?.querySelectorAll("video") ?? [],
      ).filter((v) => !v.paused);
      for (const movie of this.playing) movie.pause();
      if (this.audio?.state === "running") await this.audio.suspend();
    }).catch(this.fail);
  }

  resume(): void {
    if (!this.paused || this.controller.signal.aborted) return;
    this.paused = false;
    void this.enqueue(() => {
      this.unlockAudio();
      for (const movie of this.playing) {
        if (movie.isConnected)
          void movie
            .play()
            .catch((error) => this.host.log("warn", String(error)));
      }
      this.playing = [];
      this.wait ??= this.engine?.beginFrameWait() ?? null;
    }).catch(this.fail);
  }

  save(): Promise<SaveState> {
    return this.enqueue(() => {
      if (!this.engine || !this.modules)
        throw new RuntimeError("CatSystem2 not loaded", this.runtimeId);
      return saveCheckpoint(this.engine, this.modules);
    });
  }

  restore(state: SaveState): Promise<void> {
    return this.enqueue(async () => {
      const { engine, modules } = this;
      if (!engine || !modules)
        throw new RuntimeError("CatSystem2 not loaded", this.runtimeId);
      let checkpoint = await readCheckpoint(
        state,
        modules,
        engine.checkpointLimit,
      );
      if (state.version === 1) {
        // Only an explicit restore of a pre-migration slot needs the old
        // full digest. Never change the live mount or trust a foreign slot.
        const old = checkpoint as {
          format?: unknown;
          sourceIdentity?: unknown;
        } | null;
        if (
          old?.format !== "catsystem2-web" ||
          typeof old.sourceIdentity !== "string" ||
          !/^[0-9a-f]{64}$/.test(old.sourceIdentity)
        )
          throw new Error("无效的旧版 CatSystem2 存档。");
        this.legacyIdentity ??= await new modules.GameFiles(
          engine.game.input,
        ).fingerprint();
        if (old.sourceIdentity !== this.legacyIdentity)
          throw new Error("旧版 CatSystem2 存档与当前游戏不匹配。");
        await migrateLegacyStorageNamespace(
          engine,
          old.sourceIdentity,
          this.storageNamespace,
        );
        checkpoint = { ...old, sourceIdentity: engine.identity };
      }
      this.controller.signal.throwIfAborted();
      await engine.restore(checkpoint, { preserveInput: false });
      this.controller.signal.throwIfAborted();
      // Old wait tokens belong to the previous World, not to its replacement.
      engine.suspendFramePacing();
      this.elapsed = 0;
      await engine.render();
      this.controller.signal.throwIfAborted();
      this.wait = this.paused ? null : engine.beginFrameWait();
    });
  }

  dispose(): Promise<void> {
    if (this.controller.signal.aborted) return this.tail;
    this.controller.abort();
    // A native dialog can itself be blocking the current step.
    this.engine?.cancelHostModal();
    this.tail = this.tail
      .then(async () => {
        try {
          await this.engine?.dispose();
        } finally {
          this.movies?.remove();
          this.playing = [];
          if (this.audio && this.audio.state !== "closed")
            await this.audio.close();
        }
      })
      .catch((error) => this.host.log("warn", `CatSystem2 cleanup: ${error}`));
    return this.tail;
  }
}
