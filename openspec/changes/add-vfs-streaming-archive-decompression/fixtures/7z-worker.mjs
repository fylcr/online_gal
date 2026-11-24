import SevenZip from '7z-wasm';
import wasmBase64 from '7z-wasm/7zz.wasm';

const wasmBinary = Uint8Array.from(atob(wasmBase64), (char) => char.charCodeAt(0)).buffer;
const fullTrace = false;
const memories = new Set();
const OriginalMemory = WebAssembly.Memory;
try {
  const TrackedMemory = function TrackedMemory(options) {
    const memory = new OriginalMemory(options);
    memories.add(memory);
    return memory;
  };
  TrackedMemory.prototype = OriginalMemory.prototype;
  Object.defineProperty(WebAssembly, 'Memory', {
    configurable: true,
    writable: true,
    value: TrackedMemory,
  });
} catch {
  // Chromium should allow the constructor wrapper. The probe still reports FS metrics if it does not.
}

const hex = (data) => Array.from(data, (value) => value.toString(16).padStart(2, '0')).join('');
const digest = async (data) => hex(new Uint8Array(await crypto.subtle.digest('SHA-256', data)));
const memoryBytes = () => Math.max(0, ...Array.from(memories, (memory) => memory.buffer.byteLength));

class RemoteRange {
  constructor(offset, size) {
    this.offset = offset;
    this.size = size;
  }
}

class RemoteFile {
  constructor(size) {
    this.size = size;
  }

  slice(start, end) {
    const offset = Math.max(0, start);
    const final = Math.min(this.size, end ?? this.size);
    return new RemoteRange(offset, Math.max(0, final - offset));
  }
}

const summarizeOperations = (operations, full) => {
  const byPath = new Map();
  for (const operation of operations) {
    const current = byPath.get(operation.path) ?? {
      path: operation.path,
      ops: 0,
      requested: 0,
      received: 0,
      maxRequest: 0,
    };
    current.ops++;
    current.requested += operation.requested;
    current.received += operation.received;
    current.maxRequest = Math.max(current.maxRequest, operation.requested);
    byPath.set(operation.path, current);
  }
  return {
    totalOps: operations.length,
    totalRequested: operations.reduce((sum, operation) => sum + operation.requested, 0),
    totalReceived: operations.reduce((sum, operation) => sum + operation.received, 0),
    maxRequest: Math.max(0, ...operations.map((operation) => operation.requested)),
    paths: Array.from(byPath.values()),
    trace: full ? operations : undefined,
    traceSample: full ? undefined : [...operations.slice(0, 6), ...(operations.length > 6 ? [operations.at(-1)] : [])],
  };
};

const serializeError = (error) => ({
  name: error?.name ?? 'Error',
  message: error?.message ?? String(error),
});

async function run(request) {
  const fsReads = [];
  const fsWrites = [];
  const printLines = [];
  const stdoutBytes = new Uint8Array(request.stdoutSize ?? 0);
  let stdoutCount = 0;
  let stdoutQueueBytes = 0;
  let stdoutQueuePeak = 0;
  let firstOutputMs = null;
  const start = performance.now();
  const recordOutput = () => {
    if (firstOutputMs === null) firstOutputMs = performance.now() - start;
  };
  const stdout = (charCode) => {
    recordOutput();
    if (stdoutCount < stdoutBytes.length) stdoutBytes[stdoutCount] = charCode;
    stdoutCount++;
    stdoutQueueBytes++;
    stdoutQueuePeak = Math.max(stdoutQueuePeak, stdoutQueueBytes);
  };
  const print = (line) => {
    if (printLines.length < 8) printLines.push(line);
  };
  const printErr = (line) => {
    if (printLines.length < 8) printLines.push(`stderr: ${line}`);
  };

  let module;
  let bridgeReads = 0;
  try {
    module = await SevenZip({
      noInitialRun: true,
      noExitRuntime: true,
      wasmBinary,
      locateFile: () => 'embedded:7zz.wasm',
      print,
      printErr,
      stdout,
      stderr: stdout,
    });
    const originalRead = module.FS.read.bind(module.FS);
    const originalWrite = module.FS.write.bind(module.FS);
    module.FS.read = (...args) => {
      const stream = args[0];
      const requested = args[3];
      const position = args.length >= 5 && args[4] !== undefined ? args[4] : stream.position;
      const received = originalRead(...args);
      fsReads.push({ path: stream.path, position, requested, received });
      return received;
    };
    module.FS.write = (...args) => {
      const stream = args[0];
      const requested = args[3];
      const position = args.length >= 5 && args[4] !== undefined ? args[4] : stream.position;
      const received = originalWrite(...args);
      fsWrites.push({ path: stream.path, position, requested, received });
      return received;
    };

    module.FS.mkdir('/vfs');
    module.FS.mkdir('/out');
    if (request.mode === 'remote-range') {
      module.WORKERFS.reader = {
        readAsArrayBuffer(chunk) {
          bridgeReads++;
          const buffer = new SharedArrayBuffer(8 + chunk.size);
          const status = new Int32Array(buffer, 0, 2);
          self.postMessage({
            type: 'range',
            url: request.url,
            offset: chunk.offset,
            length: chunk.size,
            buffer,
          });
          const waitResult = Atomics.wait(status, 0, 0, request.rangeTimeoutMs ?? 120000);
          if (waitResult === 'timed-out') throw new Error('remote range bridge timed out');
          if (Atomics.load(status, 0) !== 1) throw new Error('remote range bridge failed');
          return buffer.slice(8, 8 + Atomics.load(status, 1));
        },
      };
      module.FS.mount(module.WORKERFS, {
        blobs: [{ name: 'archive.7z', data: new RemoteFile(request.archiveSize) }],
      }, '/vfs');
    } else {
      module.FS.mount(module.WORKERFS, {
        blobs: [{ name: 'archive.7z', data: request.blob }],
      }, '/vfs');
    }

    const archivePath = '/vfs/archive.7z';
    const archiveStat = module.FS.stat(archivePath);
    if (archiveStat.size !== request.archiveSize) throw new Error('WORKERFS archive size mismatch');
    const beforeCallMemory = memoryBytes();
    self.postMessage({ type: 'aboutToCallMain' });
    const callStart = performance.now();
    if (request.action === 'stdout') {
      module.callMain(['x', archivePath, '-so', request.entry]);
    } else {
      module.callMain(['x', archivePath, '-o/out', request.entry]);
    }
    const callMs = performance.now() - callStart;
    const afterCallMemory = memoryBytes();
    let outputBytes = 0;
    let outputHash = null;
    if (request.action === 'stdout') {
      outputBytes = stdoutCount;
      stdoutQueueBytes = 0;
      outputHash = await digest(stdoutBytes.subarray(0, stdoutCount));
    } else {
      const outputPath = `/out/${request.entry}`;
      const output = module.FS.readFile(outputPath);
      outputBytes = output.byteLength;
      recordOutput();
      outputHash = await digest(output);
    }
    const endMemory = memoryBytes();
    self.postMessage({
      type: 'result',
      result: {
        status: 'ok',
        mode: request.mode,
        action: request.action,
        entry: request.entry,
        outputBytes,
        outputHash,
        firstOutputMs,
        callMs,
        bridgeReads,
        stdoutCallbacks: stdoutCount,
        stdoutQueuePeakBytes: stdoutQueuePeak,
        stdoutCapturedBytes: Math.min(stdoutCount, stdoutBytes.length),
        printLines,
        archiveStatSize: archiveStat.size,
        wasmMemoryStart: beforeCallMemory,
        wasmMemoryPeak: Math.max(beforeCallMemory, afterCallMemory, memoryBytes()),
        wasmMemoryEnd: endMemory,
        fsReads: summarizeOperations(fsReads, request.fullTrace ?? fullTrace),
        fsWrites: summarizeOperations(fsWrites, request.fullTrace ?? fullTrace),
      },
    });
  } catch (error) {
    self.postMessage({
      type: 'result',
      result: {
        status: 'error',
        mode: request.mode,
        action: request.action,
        error: serializeError(error),
        bridgeReads,
        printLines,
        fsReads: summarizeOperations(fsReads, request.fullTrace ?? fullTrace),
        fsWrites: summarizeOperations(fsWrites, request.fullTrace ?? fullTrace),
      },
    });
  }
}

self.onmessage = (event) => {
  if (event.data?.type === 'run') void run(event.data);
  if (event.data?.type === 'ping') self.postMessage({ type: 'pong', at: performance.now() });
};
