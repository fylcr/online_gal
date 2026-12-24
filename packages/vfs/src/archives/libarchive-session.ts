import { checkRange, type ByteSource } from './byte-source.js';
import { ARCHIVE_INPUT_CHUNK, type LibarchiveBlock, type LibarchiveCommand, type LibarchiveFormat,
  type LibarchiveHeader, type LibarchiveResponse, type Lzma2Packet } from './libarchive-messages.js';

type Result = Extract<LibarchiveResponse, { type: 'result' }>['value'];
const COMMAND_TIMEOUT = 30_000;
const ACTIVE_WORKERS = 2;
const WAITING_WORKERS = 8;
let activeWorkers = 0;
const waiting: (() => void)[] = [];

export async function acquireLibarchiveWorker(signal: AbortSignal): Promise<() => void> {
  signal.throwIfAborted();
  if (activeWorkers < ACTIVE_WORKERS) {
    activeWorkers++;
  } else {
    if (waiting.length >= WAITING_WORKERS) throw new Error('archive pending decoder budget exceeded');
    await new Promise<void>((resolve, reject) => {
      const grant = () => { signal.removeEventListener('abort', abort); resolve(); };
      const abort = () => {
        waiting.splice(waiting.indexOf(grant), 1);
        reject(signal.reason);
      };
      waiting.push(grant);
      signal.addEventListener('abort', abort, { once: true });
    });
  }
  return () => {
    const grant = waiting.shift();
    if (grant) grant();
    else activeWorkers--;
  };
}

/** One pull-driven decoder. Terminating it releases its entire WASM heap. */
export class LibarchiveSession {
  private readonly worker = new Worker(new URL('./libarchive-worker.js', import.meta.url), { type: 'module' });
  private readonly controller = new AbortController();
  private readonly signal: AbortSignal;
  private remaining: number;
  private closed = false;
  private pending?: {
    resolve(value: Result): void;
    reject(error: unknown): void;
    timer: ReturnType<typeof setTimeout>;
  };

  constructor(private readonly source: ByteSource, private readonly size: number,
    private readonly owner: AbortSignal, inputBudget: number) {
    this.signal = AbortSignal.any([owner, this.controller.signal]);
    this.remaining = inputBudget;
    this.worker.onmessage = ({ data }: MessageEvent<LibarchiveResponse>) => { void this.receive(data); };
    this.worker.onerror = (error) => this.close(new Error(error.message || 'archive decoder worker failed to load'));
    this.worker.onmessageerror = () => this.close(new Error('archive decoder message could not be read'));
    owner.addEventListener('abort', this.abort, { once: true });
    if (owner.aborted) this.abort();
  }

  async open(format: LibarchiveFormat): Promise<void> { await this.command({ op: 'open', format, size: this.size }); }
  async index(): Promise<LibarchiveHeader[]> { return await this.command({ op: 'index' }) as LibarchiveHeader[]; }
  async select(ordinal: number): Promise<LibarchiveHeader> {
    return await this.command({ op: 'select', ordinal }) as LibarchiveHeader;
  }
  async seek(offset: number): Promise<boolean> { return await this.command({ op: 'seek', offset }) as boolean; }
  async block(): Promise<LibarchiveBlock | null> { return await this.command({ op: 'block' }) as LibarchiveBlock | null; }
  async packets(input: Uint8Array, packets: Lzma2Packet[], property?: number): Promise<Uint8Array> {
    const result = await this.command({ op: 'packets', input, packets, property });
    return (result as LibarchiveBlock).bytes;
  }

  close(reason: unknown = new Error('archive decoder closed')): void {
    if (this.closed) return;
    this.closed = true;
    this.controller.abort(reason);
    this.owner.removeEventListener('abort', this.abort);
    this.worker.terminate();
    this.finish()?.reject(reason);
  }

  private readonly abort = () => this.close(this.owner.reason);

  private command(command: LibarchiveCommand): Promise<Result> {
    this.signal.throwIfAborted();
    if (this.pending) throw new Error('archive decoder already has an active command');
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => this.close(new Error('archive decoder command time budget exceeded')), COMMAND_TIMEOUT);
      this.pending = { resolve, reject, timer };
      try { this.worker.postMessage(command, command.op === 'packets' ? [command.input.buffer] : []); }
      catch (error) { this.close(error); }
    });
  }

  private finish() {
    const pending = this.pending;
    if (pending) clearTimeout(pending.timer);
    this.pending = undefined;
    return pending;
  }

  private async receive(message: LibarchiveResponse): Promise<void> {
    const pending = this.pending;
    if (!pending) return;
    if (message.type === 'result') {
      this.finish()?.resolve(message.value);
    } else if (message.type === 'error') {
      this.close(new Error(message.message));
    } else {
      try {
        const { offset, length } = message;
        checkRange(offset, length);
        if (length === 0 || length > ARCHIVE_INPUT_CHUNK || offset + length > this.size) {
          throw new Error('archive decoder requested an invalid input range');
        }
        if (length > this.remaining) throw new Error('archive decoder input byte budget exceeded');
        this.remaining -= length;
        const bytes = Uint8Array.from(await this.source.readRange(offset, length, this.signal));
        this.signal.throwIfAborted();
        if (bytes.length !== length) throw new Error('archive source returned a short range');
        if (this.pending === pending) this.worker.postMessage({ op: 'range', bytes }, [bytes.buffer]);
      } catch (error) {
        this.close(error);
      }
    }
  }
}
