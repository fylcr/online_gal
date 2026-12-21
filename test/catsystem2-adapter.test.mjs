import assert from "node:assert/strict";
import test from "node:test";

import { openGame } from "../packages/engine/core/catsystem2-web/dist/game-files.js";
import {
  saveCheckpoint,
  readCheckpoint,
} from "../packages/engine/core/catsystem2-web/dist/saves.js";
import { CatSystem2Runtime } from "../packages/engine/core/catsystem2-web/dist/runtime.js";

const bytes = new Map([
  ["config.int", new Uint8Array([1, 2, 3, 4])],
  ["kcs/main.kcs", new Uint8Array([5, 6, 7])],
  ["setup.fwp", new Uint8Array([8, 9])],
]);

function sourceFixture() {
  const reads = [];
  return {
    reads,
    source: {
      capabilities: { randomAccess: true },
      async list(path) {
        if (path === "") return ["config.int", "kcs/", "setup.fwp"];
        if (path === "kcs") return ["main.kcs"];
        return [];
      },
      async size(path) {
        return bytes.get(path)?.length ?? -1;
      },
      async readRange(path, offset, count, signal) {
        reads.push({ path, offset, count, signal });
        return bytes.get(path).subarray(offset, offset + count);
      },
      async readFile(path) {
        return bytes.get(path);
      },
    },
  };
}

class FakeRangeFile {
  constructor(size, readAt) {
    this.size = size;
    this.readAt = readAt;
  }
  read(offset, count) {
    return this.readAt(offset, count);
  }
}

class FakeGameFiles {
  constructor(files) {
    this.files = files;
    this.title = "Synthetic CatSystem2";
  }
  async open() {}
}

const fileModule = { RangeFile: FakeRangeFile, GameFiles: FakeGameFiles };

test("CatSystem2 maps local files by range and omits installers", async () => {
  const { source, reads } = sourceFixture();
  const controller = new AbortController();
  const game = await openGame(source, fileModule, controller.signal);
  assert.deepEqual([...game.files.keys()].sort(), [
    "config.int",
    "kcs/main.kcs",
  ]);
  const result = await game.files.get("config.int").read(1, 2);
  assert.deepEqual([...result], [2, 3]);
  assert.deepEqual(
    reads.map(({ path, offset, count }) => ({ path, offset, count })),
    [
      { path: "config.int", offset: 0, count: 4 },
      { path: "kcs/main.kcs", offset: 0, count: 3 },
    ],
  );
});

test("CatSystem2 hashes sorted metadata and every file header only", async () => {
  async function mount({
    reverse = false,
    size = 8e9,
    changed = -1,
    cut = 8,
    loose = "extra",
  } = {}) {
    const directories = ["config.int", loose, "setup.FWP", ".RetroM/"];
    const reads = [];
    const source = {
      capabilities: { randomAccess: true },
      async list(dir) {
        assert.equal(dir, "");
        return reverse ? directories.reverse() : directories;
      },
      async size(path) {
        assert.ok(path === "config.int" || path === loose);
        return path === "config.int" ? size : 500;
      },
      async readFile() {
        assert.fail("unexpected whole-file read");
      },
      async readRange(path, offset, count) {
        assert.ok(path === "config.int" || path === loose);
        assert.ok(offset + count <= 512);
        reads.push([path, offset, count]);
        const data = new Uint8Array(count);
        if (
          path === "config.int" &&
          changed >= offset &&
          changed < offset + count
        )
          data[changed - offset] = 1;
        return data;
      },
    };
    class Mount extends FakeGameFiles {
      async open() {
        const file = this.files.get("config.int");
        (await file.read(0, cut)).fill(77); // a decoder owns the returned copy
        await file.read(cut, 512 - cut);
      }
    }
    const game = await openGame(
      source,
      { ...fileModule, GameFiles: Mount },
      new AbortController().signal,
    );
    assert.deepEqual(
      reads.slice(0, 2).sort(),
      [
        ["config.int", 0, 256],
        [loose, 0, 256],
      ].sort(),
    );
    assert.deepEqual(reads.at(-1), ["config.int", cut, 512 - cut]);
    assert.match(game.identity, /^[0-9a-f]{64}$/);
    return game.identity;
  }

  const id = await mount();
  assert.equal(await mount({ reverse: true, cut: 32 }), id);
  assert.equal(
    await mount({ changed: 256 }),
    id,
    "payload bytes do not affect the mount identity",
  );
  assert.notEqual(await mount({ changed: 0 }), id);
  assert.notEqual(await mount({ changed: 255 }), id);
  assert.notEqual(await mount({ loose: "renamed" }), id);
  assert.notEqual(await mount({ size: 8e9 + 1 }), id);
});

test("CatSystem2 does not read sequential files just for the mount identity", async () => {
  const { source } = sourceFixture();
  source.capabilities.randomAccess = false;
  source.readFile = source.readRange = () =>
    assert.fail("unexpected identity read");
  const game = await openGame(source, fileModule, new AbortController().signal);
  assert.match(game.identity, /^[0-9a-f]{64}$/);
});

test("CatSystem2 checkpoints stay opaque and validate the host save envelope", async () => {
  let serialized;
  const engine = {
    async snapshot() {
      return { synthetic: true };
    },
    checkpointLimit: 64,
  };
  const modules = {
    async serializeCheckpoint(snapshot, limit) {
      assert.deepEqual(snapshot, { synthetic: true });
      assert.equal(limit, 64);
      return new Uint8Array([0, 1, 127, 255]);
    },
    async deserializeCheckpoint(data, limit) {
      serialized = [...data];
      assert.equal(limit, 64);
      return { restored: true };
    },
  };
  const state = await saveCheckpoint(engine, modules);
  assert.equal(state.version, 2);
  assert.equal(state.data.format, "catsystem2-web");
  assert.deepEqual(await readCheckpoint(state, modules, 64), {
    restored: true,
  });
  assert.deepEqual(serialized, [0, 1, 127, 255]);
  await assert.rejects(
    readCheckpoint({ version: 3, data: state.data }, modules, 64),
    /无效或过大的 CatSystem2 存档/,
  );
});

test("CatSystem2 serializes async frames and disposes work after host close", async (t) => {
  const oldAudio = Object.getOwnPropertyDescriptor(globalThis, "AudioContext");
  const oldDocument = Object.getOwnPropertyDescriptor(globalThis, "document");
  let audio;
  class FakeAudioContext {
    state = "running";
    async resume() {
      this.state = "running";
    }
    async suspend() {
      this.state = "suspended";
    }
    async close() {
      this.state = "closed";
    }
    constructor() {
      audio = this;
    }
  }
  const layer = {
    style: {},
    children: [],
    append(child) {
      this.children.push(child);
    },
    querySelectorAll() {
      return this.children.filter((child) => child.tagName === "video");
    },
    remove() {
      this.removed = true;
    },
  };
  const video = {
    tagName: "video",
    hidden: false,
    playsInline: false,
    style: {},
    paused: true,
    isConnected: true,
    pause() {
      this.paused = true;
    },
    async play() {
      this.paused = false;
    },
  };
  Object.defineProperty(globalThis, "AudioContext", {
    configurable: true,
    value: FakeAudioContext,
  });
  Object.defineProperty(globalThis, "document", {
    configurable: true,
    value: {
      createElement(tag) {
        return tag === "div" ? layer : video;
      },
    },
  });
  t.after(() => {
    if (oldAudio) Object.defineProperty(globalThis, "AudioContext", oldAudio);
    else delete globalThis.AudioContext;
    if (oldDocument) Object.defineProperty(globalThis, "document", oldDocument);
    else delete globalThis.document;
  });

  let releaseStep;
  let markStepStarted;
  const stepGate = new Promise((resolve) => {
    releaseStep = resolve;
  });
  const stepStarted = new Promise((resolve) => {
    markStepStarted = resolve;
  });
  let renderCount = 0;
  let disposeCount = 0;
  let restoreCount = 0;
  let legacyScans = 0;
  const legacyId = "f".repeat(64);
  const legacy = { format: "catsystem2-web", sourceIdentity: legacyId };
  const engine = {
    onError: () => {},
    checkpointLimit: 64,
    inputBindings: { keyboard() {}, wheel() {}, releaseAll() {} },
    async initialize() {},
    beginFrameWait() {
      return {};
    },
    frameWaitTime() {
      return null;
    },
    suspendFramePacing() {},
    async step() {
      markStepStarted();
      await stepGate;
    },
    async render() {
      renderCount++;
    },
    hover() {},
    pointerButton() {},
    async snapshot() {
      return { n: 1 };
    },
    async restore(checkpoint) {
      assert.equal(checkpoint.sourceIdentity, this.identity);
      restoreCount++;
    },
    cancelHostModal() {},
    async dispose() {
      disposeCount++;
    },
  };
  const modules = {
    ...fileModule,
    GameFiles: class extends FakeGameFiles {
      constructor(files) {
        super(files);
        this.input = files;
      }
      async fingerprint() {
        assert.equal(this.input, engine.game.input);
        legacyScans++;
        return legacyId;
      }
    },
    CatSystem2: class {
      constructor({ game }) {
        assert.equal(game.title, "Synthetic CatSystem2");
        engine.game = game;
        engine.identity = game.identity;
        return engine;
      }
    },
    async serializeCheckpoint() {
      return new Uint8Array([7]);
    },
    async deserializeCheckpoint(data) {
      return data[0] === 7 ? { sourceIdentity: engine.identity } : legacy;
    },
  };
  const hostEvents = [];
  const host = {
    source: sourceFixture().source,
    canvas: {
      after(node) {
        this.layer = node;
      },
    },
    now: () => 100,
    notify(event) {
      hostEvents.push(event);
    },
    log() {},
  };
  const runtime = new CatSystem2Runtime(
    host,
    "/engines/catsystem2/v0.11.0/",
    async () => modules,
  );
  await runtime.load();
  assert.equal(renderCount, 1);
  assert(hostEvents.some((event) => event.type === "title"));
  const state = await runtime.save();
  await runtime.restore(state);
  assert.equal(restoreCount, 1);
  assert.equal(renderCount, 2);
  assert.equal(legacyScans, 0);
  const old = { version: 1, data: { ...state.data, checkpoint: btoa("old") } };
  await runtime.restore(old);
  assert.equal(restoreCount, 2);
  assert.equal(
    legacy.sourceIdentity,
    legacyId,
    "migration must not mutate old saves",
  );
  legacy.sourceIdentity = "0".repeat(64);
  await assert.rejects(runtime.restore(old), /存档与当前游戏不匹配/);
  assert.equal(legacyScans, 1, "legacy scan is lazy and cached per mount");
  assert.equal(restoreCount, 2);

  runtime.tick(16);
  runtime.render();
  runtime.render();
  await stepStarted;
  const disposing = runtime.dispose();
  releaseStep();
  await disposing;
  assert.equal(
    renderCount,
    3,
    "a frame must not render after the host session closes",
  );
  assert.equal(disposeCount, 1);
  assert.equal(audio.state, "closed");
  assert.equal(layer.removed, true);
});
