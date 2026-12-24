import { ARCHIVE_ENTRIES, ARCHIVE_INDEX_BYTES, ARCHIVE_INPUT_CHUNK, ARCHIVE_OUTPUT_CHUNK } from './libarchive-messages.js';
import type { LibarchiveBlock, LibarchiveCommand, LibarchiveFormat, LibarchiveHeader,
  LibarchiveRequest, LibarchiveResponse } from './libarchive-messages.js';

const worker = self as unknown as {
  onmessage: ((message: MessageEvent<LibarchiveRequest>) => void) | null;
  postMessage(response: LibarchiveResponse, transfer?: Transferable[]): void;
};
const ARCHIVE_OK = 0;
const ARCHIVE_EOF = 1;
let supplyRange: ((bytes: Uint8Array) => void) | undefined;
let decoder: Awaited<ReturnType<typeof openDecoder>>;
let label: string;

function requestRange(offset: number, length: number): Promise<Uint8Array> {
  if (length <= 0 || length > ARCHIVE_INPUT_CHUNK || supplyRange) throw new Error('invalid decoder input request');
  return new Promise((resolve) => {
    supplyRange = resolve;
    worker.postMessage({ type: 'range', offset, length });
  });
}

async function loadSevenZip() {
  const { default: createModule } = await import('../../vendor/libarchive-7z/sevenzip.mjs');
  const wasmUrl = new URL('../../vendor/libarchive-7z/sevenzip.wasm', import.meta.url).href;
  const module = await createModule({
    locateFile: () => wasmUrl,
    async readRange(offset, length, destination) {
      const bytes = await requestRange(offset, length);
      if (bytes.byteLength !== length) return -1;
      module.HEAPU8.set(bytes, destination);
      return bytes.length;
    },
  });
  return module;
}

let raw: Awaited<ReturnType<typeof loadSevenZip>> | undefined;
let packetPointer = 0;

async function openDecoder(format: LibarchiveFormat, size: number) {
  if (format === '7z') {
    const module = await loadSevenZip();
    const reader = module._sevenzip_new(size);
    if (!reader) throw new Error('7z decoder allocation failed');
    const call = (name: 'sevenzip_open' | 'sevenzip_next' | 'sevenzip_block') =>
      module.ccall(name, 'number', ['number'], [reader], { async: true });
    return {
      status: await call('sevenzip_open'),
      next: () => call('sevenzip_next'),
      block: () => call('sevenzip_block'),
      path: () => module._sevenzip_path(reader),
      type: () => module._sevenzip_type(reader),
      link: () => module._sevenzip_link(reader),
      encrypted: () => module._sevenzip_encrypted(reader),
      size: () => module._sevenzip_size(reader),
      workBefore: () => module._sevenzip_work_before(reader),
      lzma2() {
        const pointer = module._sevenzip_lzma2(reader);
        if (!pointer) return undefined;
        const layout = new Float64Array(module.HEAPU8.buffer, pointer, 4);
        return { offset: layout[0]!, packed: layout[1]!, unpacked: layout[2]!, property: layout[3]! };
      },
      error: () => module._sevenzip_error(reader),
      blockSize: () => module._sevenzip_block_size(reader),
      blockOffset: () => module._sevenzip_block_offset(reader),
      blockPointer: () => module._sevenzip_block_pointer(reader),
      get heap() { return module.HEAPU8; },
      string: (pointer: number) => module.UTF8ToString(pointer),
    };
  }
  const { default: createModule } = await import('../../vendor/libarchive/rar.mjs');
  const wasmUrl = new URL('../../vendor/libarchive/rar.wasm', import.meta.url).href;
  const module = await createModule({
    locateFile: () => wasmUrl,
    async readRange(offset, length, destination) {
      const bytes = await requestRange(offset, length);
      if (bytes.byteLength !== length) return -1;
      module.HEAPU8.set(bytes, destination);
      return bytes.length;
    },
  });
  const reader = module._rar_new(size);
  if (!reader) throw new Error('RAR decoder allocation failed');
  const call = (name: 'rar_open' | 'rar_next' | 'rar_block' | 'rar_seek', arg?: number) =>
    module.ccall(name, 'number', arg === undefined ? ['number'] : ['number', 'number'],
      arg === undefined ? [reader] : [reader, arg], { async: true });
  return {
    status: await call('rar_open', format === 'rar4' ? 4 : 5),
    next: () => call('rar_next'),
    block: () => call('rar_block'),
    seek: (offset: number) => call('rar_seek', offset),
    path: () => module._rar_path(reader),
    type: () => module._rar_type(reader),
    link: () => module._rar_link(reader),
    encrypted: () => module._rar_encrypted(reader),
    size: () => module._rar_size(reader),
    error: () => module._rar_error(reader),
    blockSize: () => module._rar_block_size(reader),
    blockOffset: () => module._rar_block_offset(reader),
    blockPointer: () => module._rar_block_pointer(reader),
    get heap() { return module.HEAPU8; },
    string: (pointer: number) => module.UTF8ToString(pointer),
  };
}

function diagnostic(): string | undefined {
  const pointer = decoder.error();
  return pointer ? decoder.string(pointer) : undefined;
}

function failure(stage: string, status: number): never {
  throw new Error(`${label} ${stage}: ${diagnostic() ?? `libarchive status ${status}`}`);
}

async function next(ordinal: number): Promise<LibarchiveHeader | null> {
  const status = await decoder.next();
  if (status === ARCHIVE_EOF) return null;
  if (status !== ARCHIVE_OK) failure('header', status);
  const pointer = decoder.path();
  if (!pointer) throw new Error(`${label} member has no UTF-8 path`);
  const path = decoder.string(pointer);
  const type = decoder.type();
  const size = decoder.size();
  const isDirectory = type === 0o040000;
  if ((!isDirectory && type !== 0o100000) || decoder.link()) {
    throw new Error(`unsupported ${label} link or special file: ${path}`);
  }
  if (decoder.encrypted()) throw new Error(`encrypted ${label} member is unsupported: ${path}`);
  if (!Number.isSafeInteger(size) || size < 0) throw new Error(`invalid ${label} member size: ${path}`);
  return { path, size, isDirectory, ordinal, workBefore: decoder.workBefore?.(), lzma2: decoder.lzma2?.() };
}

async function handle(command: LibarchiveCommand): Promise<Extract<LibarchiveResponse, { type: 'result' }>['value']> {
  switch (command.op) {
    case 'packets': {
      const { input, packets, property } = command;
      raw ??= await loadSevenZip();
      if (property !== undefined) packetPointer = raw._sevenzip_begin(property);
      const size = packets.reduce((n, p) => n + (p.emit ? p.expected : 0), 0);
      if (!packetPointer || size > 2 ** 21) throw new Error('invalid 7z LZMA2 batch or dictionary');
      const bytes = new Uint8Array(size);
      let at = 0, written = 0;
      for (const { length, expected, emit } of packets) {
        if (length > 65542 || at + length > input.length) throw new Error('invalid 7z LZMA2 packet length');
        raw.HEAPU8.set(input.subarray(at, at + length), packetPointer);
        at += length;
        const output = raw._sevenzip_packet(length, expected);
        if (!output) throw new Error('7z LZMA2 packet decode failed');
        if (emit) {
          bytes.set(raw.HEAPU8.subarray(output, output + expected), written);
          written += expected;
        }
      }
      if (at !== input.length) throw new Error('invalid 7z LZMA2 batch length');
      return { offset: 0, bytes };
    }
    case 'open': {
      label = command.format === '7z' ? '7z' : 'RAR';
      decoder = await openDecoder(command.format, command.size);
      if (decoder.status !== ARCHIVE_OK) failure('open', decoder.status);
      return undefined;
    }
    case 'index': {
      const entries: LibarchiveHeader[] = [];
      let pathBytes = 0;
      for (;;) {
        const entry = await next(entries.length);
        if (!entry) return entries;
        pathBytes += entry.path.length * 2;
        if (entries.length >= ARCHIVE_ENTRIES || pathBytes > ARCHIVE_INDEX_BYTES) {
          throw new Error(`${label} index metadata budget exceeded`);
        }
        entries.push(entry);
      }
    }
    case 'select': {
      for (let ordinal = 0; ordinal <= command.ordinal; ordinal += 1) {
        const entry = await next(ordinal);
        if (!entry) throw new Error(`${label} member missing at indexed position`);
        if (ordinal === command.ordinal) return entry;
      }
      throw new Error(`invalid ${label} member ordinal`);
    }
    case 'seek': {
      if (!decoder.seek) return false;
      const result = await decoder.seek(command.offset);
      if (result === command.offset) return true;
      if (diagnostic()?.includes('Seeking of compressed RAR files is unsupported')) return false;
      return failure('seek', result);
    }
    case 'block': {
      for (let empty = 0; empty < 1024; empty++) {
        const status = await decoder.block();
        if (status === ARCHIVE_EOF) return null;
        if (status !== ARCHIVE_OK) failure('decode', status);
        const length = decoder.blockSize();
        // RAR5 may consume input or run a filter before producing output.
        if (length === 0) continue;
        const offset = decoder.blockOffset();
        const pointer = decoder.blockPointer();
        if (length > ARCHIVE_OUTPUT_CHUNK) throw new Error(`${label} decoder output block budget exceeded`);
        if (!Number.isSafeInteger(offset) || offset < 0 || !pointer || pointer + length > decoder.heap.length) {
          throw new Error(`${label} decoder returned an invalid output block`);
        }
        return { offset, bytes: decoder.heap.slice(pointer, pointer + length) } satisfies LibarchiveBlock;
      }
      throw new Error(`${label} decoder made no output progress`);
    }
  }
}

worker.onmessage = ({ data }) => {
  if (data.op === 'range') {
    const resolve = supplyRange;
    supplyRange = undefined;
    resolve?.(data.bytes);
    return;
  }
  void handle(data).then((value) => {
    const transfer = value && typeof value === 'object' && 'bytes' in value ? [value.bytes.buffer] : [];
    worker.postMessage({ type: 'result', value }, transfer);
  }, (error: unknown) => worker.postMessage({ type: 'error', message: error instanceof Error ? error.message : String(error) }));
};
