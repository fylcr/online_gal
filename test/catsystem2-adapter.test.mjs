import assert from "node:assert/strict";
import test from "node:test";

import { openGame } from "../packages/engine/core/catsystem2-web/dist/game-files.js";
import {
  saveCheckpoint,
  readCheckpoint,
} from "../packages/engine/core/catsystem2-web/dist/saves.js";
import { bindWindowTitle } from "../packages/engine/core/catsystem2-web/dist/upstream.js";
import { CatSystem2Runtime } from "../packages/engine/core/catsystem2-web/dist/runtime.js";
import { createHash } from "node:crypto";

const bytes = new Map([
  ["config.int", new Uint8Array([1, 2, 3, 4])],
  ["kcs/main.kcs", new Uint8Array([5, 6, 7])],
  ["setup.fwp", new Uint8Array([8, 9])],
]);

// Mirrors the pinned v0.11.0 identity algorithm for a fixed fixture. The
// expected value was captured from upstream GameFiles.fingerprint().
async function upstreamFingerprint(files) {
  const lines = [];
  for (const [path, file] of [...files].sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))) {
    const chunks = [];
    for (let offset = 0; offset < file.size; offset += 4 * 1024 * 1024) {
      const length = Math.min(4 * 1024 * 1024, file.size - offset);
      const chunk = await file.read(offset, length);
      chunks.push(createHash("sha256").update(chunk).digest("hex"));
    }
    const chunkDigest = createHash("sha256")
      .update(new TextEncoder().encode(chunks.join("")))
      .digest("hex");
    lines.push(JSON.stringify([path, file.size, chunkDigest]));
  }
  return createHash("sha256")
    .update(new TextEncoder().encode(lines.join("\n")))
    .digest("hex");
}

function sourceFixture() {
  const reads = [];
  return {
    reads,
    source: {
      capabilities: { randomAccess: true },
      supportsBoundedRangeRead: () => true,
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

function inMemoryIndexedDb(initialRecords) {
  const records = new Map(initialRecords.map((record) => [record.key, record]));
  const database = {
    objectStoreNames: { contains: () => true },
    transaction() {
      const transaction = {};
      transaction.objectStore = () => ({
        getAll() {
          const request = {};
          queueMicrotask(() => {
            request.result = [...records.values()];
            request.onsuccess?.();
            queueMicrotask(() => transaction.oncomplete?.());
          });
          return request;
        },
        put(record) {
          records.set(record.key, record);
        },
      });
      return transaction;
    },
    close() {},
  };
  return {
    records,
    open() {
      const request = {};
      queueMicrotask(() => {
        request.result = database;
        request.onsuccess?.();
      });
      return request;
    },
  };
}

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
      supportsBoundedRangeRead: () => true,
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

test("CatSystem2 mount identity has a fixed digest including unopened loose headers", async () => {
  const files = new Map([
    ["config.int", new Uint8Array(512)],
    ["kcs/main.kcs", new Uint8Array(1024)],
    ["loose.bin", new Uint8Array(300)],
  ]);
  files.get("config.int")[0] = 1;
  files.get("config.int")[3] = 4;
  files.get("kcs/main.kcs")[0] = 5;
  files.get("kcs/main.kcs")[255] = 6;
  files.get("loose.bin")[1] = 7;
  files.get("loose.bin")[200] = 8;
  const reads = [];
  const source = {
    capabilities: { randomAccess: true },
    supportsBoundedRangeRead: () => true,
    async list(dir) {
      return dir === "" ? ["loose.bin", "kcs/", "config.int"] : ["main.kcs"];
    },
    async size(path) {
      return files.get(path)?.byteLength ?? -1;
    },
    async readFile() {
      assert.fail("unexpected whole-file read");
    },
    async readRange(path, offset, count) {
      reads.push([path, offset, count]);
      return files.get(path).subarray(offset, offset + count);
    },
  };
  const game = await openGame(source, fileModule, new AbortController().signal);
  assert.equal(
    game.identity,
    "5e14100cc8ab1403bb864ef0779befe5371da1c98f6cb1624e295bbaf3aed6e1",
  );
  assert.deepEqual(
    reads.sort((left, right) => left[0].localeCompare(right[0])),
    [
      ["config.int", 0, 256],
      ["kcs/main.kcs", 0, 256],
      ["loose.bin", 0, 256],
    ],
  );
});

test("CatSystem2 sequential identity captures the full header from a normal read", async () => {
  async function mount(changed) {
    const data = new Uint8Array(512);
    data[100] = changed;
    let fileReads = 0;
    const source = {
      capabilities: { randomAccess: false },
      supportsBoundedRangeRead: () => false,
      async list() {
        return ["config.int"];
      },
      async size() {
        return data.byteLength;
      },
      async readFile() {
        fileReads++;
        return data;
      },
    };
    class SequentialMount extends FakeGameFiles {
      async open() {
        await this.files.get("config.int").read(8, 8);
      }
    }
    const game = await openGame(
      source,
      { ...fileModule, GameFiles: SequentialMount },
      new AbortController().signal,
    );
    return { identity: game.identity, fileReads };
  }

  const first = await mount(1);
  const second = await mount(2);
  assert.equal(first.fileReads, 1);
  assert.equal(second.fileReads, 1);
  assert.notEqual(first.identity, second.identity);
});

test("CatSystem2 does not pre-read archive files whose range path loads the whole entry", async () => {
  const data = new Uint8Array(1024 * 1024);
  let wholeReads = 0;
  let rangeReads = 0;
  const source = {
    capabilities: { randomAccess: true },
    supportsBoundedRangeRead: () => false,
    async list() {
      return ["config.int"];
    },
    async size() {
      return data.byteLength;
    },
    async readFile() {
      wholeReads++;
      return data;
    },
    async readRange(_path, offset, count) {
      rangeReads++;
      return data.subarray(offset, offset + count);
    },
  };
  class ArchiveMount extends FakeGameFiles {
    async open() {
      await this.files.get("config.int").read(0, 8);
    }
  }
  const game = await openGame(
    source,
    { ...fileModule, GameFiles: ArchiveMount },
    new AbortController().signal,
  );
  assert.equal(wholeReads, 1);
  assert.equal(rangeReads, 0);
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

test("legacy v1 fixture matches the pinned CatSystem2 fingerprint implementation", async () => {
  const data = new Map([
    ["config.int", new Uint8Array([1, 2, 3, 4])],
    ["kcs/main.kcs", new Uint8Array([5, 6, 7])],
  ]);
  const files = new Map(
    [...data].map(([path, fileBytes]) => [
      path,
      {
        size: fileBytes.byteLength,
        async read(offset, count) {
          return fileBytes.subarray(offset, offset + count);
        },
      },
    ]),
  );
  assert.equal(
    await upstreamFingerprint(files),
    "4b7b006dd40f36b9e6d6ff9816dc4d6139be18d0d25c8afc036754bb640b9023",
  );
});

test("CatSystem2 keeps the startup title independent of GBK dialogue", () => {
  let tabTitle;
  // A translated game can use GBK for dialogue but Shift_JIS in startup.xml.
  const titleBytes = Uint8Array.of(0x83, 0x65, 0x83, 0x58, 0x83, 0x67);
  const startupTitle = new TextDecoder("shift_jis").decode(titleBytes);
  const misreadTitle = new TextDecoder("gbk").decode(titleBytes);
  const activeWorld = {};
  const engine = {
    host: {
      nativeTitleChanged(title, world) {
        if (world === activeWorld) tabTitle = title;
      },
    },
    startup: {
      value(...path) {
        assert.deepEqual(path, ["APP", "title"]);
        return startupTitle;
      },
    },
    game: { title: startupTitle },
  };
  const controller = new AbortController();
  const windowTitle = bindWindowTitle(engine, controller.signal);
  engine.narrowEncoding = "gbk";
  engine.game = { title: misreadTitle };
  engine.host.nativeTitleChanged(misreadTitle, activeWorld);
  assert.equal(tabTitle, "テスト");
  assert.equal(windowTitle(), tabTitle);
  assert.equal(engine.game.title, misreadTitle);
  assert.equal(engine.narrowEncoding, "gbk");

  engine.host.nativeTitleChanged("本地化标题", activeWorld);
  engine.host.nativeTitleChanged(misreadTitle, {});
  assert.equal(tabTitle, "本地化标题");
  engine.host.nativeTitleChanged(misreadTitle, activeWorld);
  assert.equal(tabTitle, startupTitle);
  engine.startup.value = () => "Different startup.xml";
  engine.game.title = "中文标题";
  engine.host.nativeTitleChanged(engine.game.title, activeWorld);
  assert.equal(tabTitle, "中文标题");
  controller.abort();
  engine.host.nativeTitleChanged("stale", activeWorld);
  assert.equal(tabTitle, "中文标题");
});

test("CatSystem2 serializes async frames and disposes work after host close", async (t) => {
  const oldAudio = Object.getOwnPropertyDescriptor(globalThis, "AudioContext");
  const oldDocument = Object.getOwnPropertyDescriptor(globalThis, "document");
  const oldIndexedDB = Object.getOwnPropertyDescriptor(globalThis, "indexedDB");
  const oldLocalStorage = Object.getOwnPropertyDescriptor(globalThis, "localStorage");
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
    if (oldIndexedDB)
      Object.defineProperty(globalThis, "indexedDB", oldIndexedDB);
    else delete globalThis.indexedDB;
    if (oldLocalStorage)
      Object.defineProperty(globalThis, "localStorage", oldLocalStorage);
    else delete globalThis.localStorage;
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
  const legacyId =
    "4b7b006dd40f36b9e6d6ff9816dc4d6139be18d0d25c8afc036754bb640b9023";
  const legacy = { format: "catsystem2-web", sourceIdentity: legacyId };
  const storageNamespace = "online-gal:catsystem2:game-1";
  const currentSave = {
    key: `${storageNamespace}:2`,
    namespace: storageNamespace,
    slot: 2,
    date: 99,
    data: "current save",
  };
  const engine = {
    host: { nativeTitleChanged() {} },
    saves: { namespace: storageNamespace, records: new Map([[2, currentSave]]) },
    nativeStorage: {
      store: { namespace: `${storageNamespace}:native-files`, records: new Map() },
      platformStore: {
        namespace: `${storageNamespace}:native-platform`,
        records: new Map(),
      },
    },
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
      constructor({ game, storageNamespace: actualStorageNamespace }) {
        assert.equal(game.title, "Synthetic CatSystem2");
        assert.equal(actualStorageNamespace, storageNamespace);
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
    "game-1",
    async () => modules,
  );
  await runtime.load();
  assert.equal(renderCount, 1);
  assert.deepEqual(hostEvents, [{ type: "title", title: "Synthetic CatSystem2" }]);
  const state = await runtime.save();
  await runtime.restore(state);
  assert.equal(restoreCount, 1);
  assert.equal(renderCount, 2);
  assert.equal(legacyScans, 0);
  const old = { version: 1, data: { ...state.data, checkpoint: btoa("old") } };
  const legacyRecords = [
    {
      key: `${legacyId}:1`,
      namespace: legacyId,
      slot: 1,
      date: 1,
      data: "legacy upstream save",
    },
    currentSave,
    {
      key: `${legacyId}:native-files:save1.dat`,
      namespace: `${legacyId}:native-files`,
      slot: "save1.dat",
      date: 1,
      data: "legacy native file",
    },
    {
      key: `${legacyId}:native-platform:cp932`,
      namespace: `${legacyId}:native-platform`,
      slot: "cp932",
      date: 1,
      data: "legacy platform file",
    },
  ];
  const fakeDatabase = inMemoryIndexedDb(legacyRecords);
  const settings = new Map([
    [`catsystem2:${legacyId}:settings`, '{"volume":0.6}'],
  ]);
  Object.defineProperty(globalThis, "localStorage", {
    configurable: true,
    value: {
      getItem: (key) => settings.get(key) ?? null,
      setItem: (key, value) => settings.set(key, String(value)),
    },
  });
  Object.defineProperty(globalThis, "indexedDB", {
    configurable: true,
    value: fakeDatabase,
  });
  await runtime.restore(old);
  assert.equal(restoreCount, 2);
  assert.equal(engine.saves.records.get(1).data, "legacy upstream save");
  assert.equal(engine.saves.records.get(2).data, "current save");
  assert.equal(
    engine.nativeStorage.store.records.get("save1.dat").data,
    "legacy native file",
  );
  assert.equal(
    engine.nativeStorage.platformStore.records.get("cp932").data,
    "legacy platform file",
  );
  assert.equal(
    fakeDatabase.records.has(`${storageNamespace}:native-files:save1.dat`),
    true,
  );
  assert.equal(
    settings.get(`catsystem2:${storageNamespace}:settings`),
    '{"volume":0.6}',
  );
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

test("CatSystem2 does not render after disposal interrupts restore", async (t) => {
  const oldAudio = Object.getOwnPropertyDescriptor(globalThis, "AudioContext");
  const oldDocument = Object.getOwnPropertyDescriptor(globalThis, "document");
  let audio;
  class FakeAudioContext {
    state = "running";
    async resume() {}
    async close() {
      this.state = "closed";
    }
    constructor() {
      audio = this;
    }
  }
  const layer = {
    style: {},
    append() {},
    querySelectorAll() {
      return [];
    },
    remove() {},
  };
  const video = {
    tagName: "video",
    hidden: true,
    playsInline: true,
    style: {},
    pause() {},
    async play() {},
  };
  Object.defineProperty(globalThis, "AudioContext", {
    configurable: true,
    value: FakeAudioContext,
  });
  Object.defineProperty(globalThis, "document", {
    configurable: true,
    value: { createElement: (tag) => (tag === "div" ? layer : video) },
  });
  t.after(() => {
    if (oldAudio) Object.defineProperty(globalThis, "AudioContext", oldAudio);
    else delete globalThis.AudioContext;
    if (oldDocument) Object.defineProperty(globalThis, "document", oldDocument);
    else delete globalThis.document;
  });

  let releaseRestore;
  let markRestoreStarted;
  const restoreGate = new Promise((resolve) => {
    releaseRestore = resolve;
  });
  const restoreStarted = new Promise((resolve) => {
    markRestoreStarted = resolve;
  });
  let renderCount = 0;
  let beginWaitCount = 0;
  let disposeCount = 0;
  const engine = {
    host: { nativeTitleChanged() {} },
    onError() {},
    checkpointLimit: 64,
    inputBindings: { keyboard() {}, wheel() {}, releaseAll() {} },
    async initialize() {},
    beginFrameWait() {
      beginWaitCount++;
      return {};
    },
    frameWaitTime: () => null,
    suspendFramePacing() {},
    async step() {},
    async render() {
      renderCount++;
    },
    hover() {},
    pointerButton() {},
    async snapshot() {
      return { saved: true };
    },
    async restore() {
      markRestoreStarted();
      await restoreGate;
    },
    cancelHostModal() {},
    async dispose() {
      disposeCount++;
    },
  };
  const modules = {
    ...fileModule,
    CatSystem2: class {
      constructor({ game }) {
        engine.game = game;
        engine.identity = game.identity;
        return engine;
      }
    },
    async serializeCheckpoint() {
      return new Uint8Array([1]);
    },
    async deserializeCheckpoint() {
      return { sourceIdentity: engine.identity };
    },
  };
  const host = {
    source: sourceFixture().source,
    canvas: { after() {} },
    now: () => 0,
    notify() {},
    log() {},
  };
  const runtime = new CatSystem2Runtime(
    host,
    "/engines/catsystem2/v0.11.0/",
    "game-restore",
    async () => modules,
  );
  await runtime.load();
  const state = await runtime.save();
  const pendingRestore = runtime.restore(state);
  const restoreResult = assert.rejects(
    pendingRestore,
    (error) => error?.name === "AbortError",
  );
  await restoreStarted;
  const disposing = runtime.dispose();
  releaseRestore();
  await restoreResult;
  await disposing;
  assert.equal(renderCount, 1);
  assert.equal(beginWaitCount, 1);
  assert.equal(disposeCount, 1);
  assert.equal(audio.state, "closed");
});
