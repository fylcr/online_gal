import {
  DIAGNOSTICS_ID, DIAGNOSTICS_LIMITS, DiagnosticsError, SourceRate, addDropped, eventFrom, recordOf, validatedEvent,
  type DiagnosticEvent, type DiagnosticInput, type DiagnosticSource, type DiagnosticsSnapshot, type EngineDiagnosticSource,
} from './protocol.js';

export type { DiagnosticCode, DiagnosticEvent, DiagnosticInput, DiagnosticLevel, DiagnosticSource, DiagnosticsSnapshot } from './protocol.js';
export { DiagnosticsError } from './protocol.js';

export interface DiagnosticsPanel {
  snapshot(): Promise<DiagnosticsSnapshot>;
  clear(): Promise<void>;
  close(): void;
}

const source = `official:${DIAGNOSTICS_ID}`;
const disabledKey = `${DIAGNOSTICS_ID}.disabled`;
let disabled = false;
let collecting = true;
let opening = false;
let controller: AbortController | undefined;
let active: DiagnosticsPanel | undefined;
let send: ((input: Record<string, unknown>) => void) | undefined;
let engine: symbol | undefined;
const buffers = new Map<DiagnosticSource, DiagnosticEvent[]>();
let dropped = 0;
let rate = new SourceRate();

function isDisabled(): boolean {
  try { return disabled || localStorage.getItem(disabledKey) === '1'; } catch { return disabled; }
}

function drop(): void { dropped = addDropped(dropped); }

function record(component: DiagnosticSource, input: unknown): void {
  if (!collecting || isDisabled()) return;
  const event = eventFrom(component, input, Date.now());
  if (!event || !rate.admit(component, performance.now())) {
    drop();
    return;
  }
  if (send) {
    send({ type: 'event', event });
    return;
  }
  const buffer = buffers.get(component) ?? [];
  if (buffer.length === DIAGNOSTICS_LIMITS.prebufferPerSource) {
    buffer.shift();
    drop();
  }
  buffer.push(event);
  buffers.set(component, buffer);
}

export function recordManagerDiagnostic(input: DiagnosticInput): void { record('manager', input); }

/** Bound to one already-authorized engine instance by the manager composition root. */
export function beginEngineDiagnostics(component: EngineDiagnosticSource): {
  onDiagnostic(input: DiagnosticInput): void;
  end(): void;
} {
  const identity = Symbol();
  engine = identity;
  return {
    onDiagnostic(input) {
      if (engine === identity) record(component, input);
    },
    end() {
      if (engine === identity) engine = undefined;
    },
  };
}

export function setDiagnosticsEnabled(enabled: boolean): void {
  disabled = !enabled;
  try {
    if (enabled) localStorage.removeItem(disabledKey);
    else localStorage.setItem(disabledKey, '1');
  } catch { /* use the in-memory preference */ }
  if (!enabled) stopDiagnostics();
}

function discard(): void {
  buffers.clear();
  dropped = 0;
  // Adapters without a producer epoch may still hold an in-flight event.
  engine = undefined;
}

export function stopDiagnostics(): void {
  collecting = false;
  discard();
  rate = new SourceRate();
  controller?.abort();
  active?.close();
}

async function kernelRequest(method: 'GET' | 'POST', route: string, signal: AbortSignal, body?: object) {
  const response = await fetch(`/__kernel/api/${route}`, {
    method, signal, cache: 'no-store', redirect: 'error',
    ...(body === undefined ? {} : { headers: { 'content-type': 'application/json' }, body: JSON.stringify(body) }),
  });
  if (!response.ok) throw new DiagnosticsError('diagnostics-unavailable');
  const data = recordOf(await response.json());
  if (data?.ok !== true) throw new DiagnosticsError('diagnostics-unavailable');
  return data;
}

async function controlled(signal: AbortSignal): Promise<ServiceWorker> {
  const service = navigator.serviceWorker;
  if (!service) throw new DiagnosticsError('diagnostics-unavailable');
  if (service.controller) return service.controller;
  await new Promise<void>((resolve, reject) => {
    const cleanup = () => {
      service.removeEventListener('controllerchange', changed);
      signal.removeEventListener('abort', aborted);
    };
    const changed = () => { cleanup(); resolve(); };
    const aborted = () => { cleanup(); reject(new DiagnosticsError('diagnostics-expired')); };
    service.addEventListener('controllerchange', changed, { once: true });
    signal.addEventListener('abort', aborted, { once: true });
    if (signal.aborted) aborted();
    else if (service.controller) changed();
  });
  if (!service.controller) throw new DiagnosticsError('diagnostics-unavailable');
  return service.controller;
}

export async function openDiagnostics(options: { signal?: AbortSignal; install?: boolean } = {}): Promise<DiagnosticsPanel> {
  if (isDisabled()) throw new DiagnosticsError('diagnostics-disabled');
  if (active) return active;
  if (opening) throw new DiagnosticsError('diagnostics-unavailable');
  opening = true;
  collecting = true;
  const cancel = new AbortController();
  controller = cancel;
  const signal = cancel.signal;
  const abort = () => cancel.abort();
  options.signal?.addEventListener('abort', abort, { once: true });
  if (options.signal?.aborted) abort();
  const timeout = setTimeout(abort, 8000);
  let cleanup: () => void = () => {};
  try {
    const hadControl = Boolean(navigator.serviceWorker?.controller);
    const controlling = await controlled(signal);
    if (!hadControl) record('kernel', { code: 'worker-ready' });
    const changed = () => abort();
    navigator.serviceWorker.addEventListener('controllerchange', changed);
    const removed = ({ source: sender, data }: MessageEvent) => {
      if (sender !== controlling) return;
      const notice = recordOf(data);
      if (notice?.source === 'online-gal-kernel' &&
          (notice.type === 'manager-changed' || (notice.type === 'plugin-removed' && notice.id === DIAGNOSTICS_ID))) abort();
    };
    navigator.serviceWorker.addEventListener('message', removed);
    const preference = (event: StorageEvent) => {
      if (event.key === disabledKey && isDisabled()) stopDiagnostics();
    };
    addEventListener('storage', preference);
    cleanup = () => {
      navigator.serviceWorker.removeEventListener('controllerchange', changed);
      navigator.serviceWorker.removeEventListener('message', removed);
      removeEventListener('storage', preference);
    };

    const state = await kernelRequest('GET', 'state', signal);
    // Activation follows the default manager install attempt. Use the existing
    // public state instead of forwarding the install error or adding a notice.
    if (state.activeManager === null) record('kernel', { code: 'manager-install-failed' });
    const find = (value: unknown) => {
      const installed = recordOf(value);
      return installed?.id === DIAGNOSTICS_ID && installed.source === source &&
        installed.attestation !== 'revoked' && installed.attestation !== 'unverified';
    };
    if (!Array.isArray(state.plugins) || !state.plugins.some(find)) {
      // Explicit user installation is the only path back after uninstall.
      if (options.install !== true) throw new DiagnosticsError('diagnostics-unavailable');
      try {
        const installed = await kernelRequest('POST', 'install', signal, { source });
        if (!find(installed.plugin)) throw new DiagnosticsError('diagnostics-unavailable');
      } catch (error) {
        if (!signal.aborted) recordManagerDiagnostic({ code: 'plugin-install-failed' });
        throw error;
      }
    }
    if (signal.aborted || navigator.serviceWorker.controller !== controlling) throw new DiagnosticsError('diagnostics-expired');

    const worker = new Worker(`/__plugins/${DIAGNOSTICS_ID}/diagnostics-worker.js`);
    const { port1, port2 } = new MessageChannel();
    const session = crypto.randomUUID();
    const detach = cleanup;
    const pending = new Map<number, { resolve(value: DiagnosticsSnapshot): void; reject(error: Error): void }>();
    let token = 0;
    let workerEpoch = 0;
    let ready: (() => void) | undefined;
    let starting: ((error: Error) => void) | undefined;
    const expired = new DiagnosticsError('diagnostics-expired');
    cleanup = () => {
      detach();
      worker.terminate();
      port1.close();
      starting?.(expired);
      for (const request of pending.values()) request.reject(expired);
      pending.clear();
    };
    const post = (message: Record<string, unknown>) => port1.postMessage({ ...message, session, epoch: workerEpoch });
    port1.onmessage = ({ data }) => {
      const reply = recordOf(data);
      if (reply?.session !== session) return;
      if (reply.ready === true) { ready?.(); return; }
      if (typeof reply.id !== 'number') return;
      const request = pending.get(reply.id);
      if (!request) return;
      pending.delete(reply.id);
      const snapshot = recordOf(reply.snapshot);
      const events: DiagnosticEvent[] = [];
      if (!snapshot || !Array.isArray(snapshot.events) || snapshot.events.length > DIAGNOSTICS_LIMITS.events ||
          typeof snapshot.dropped !== 'number' || !Number.isSafeInteger(snapshot.dropped) || snapshot.dropped < 0) {
        request.reject(new DiagnosticsError('diagnostics-invalid'));
        return;
      }
      for (const value of snapshot.events) {
        const event = validatedEvent(value);
        if (!event) { request.reject(new DiagnosticsError('diagnostics-invalid')); return; }
        events.push(event);
      }
      request.resolve({ events, dropped: snapshot.dropped });
    };
    worker.onerror = abort;
    const handshake = new Promise<void>((resolve, reject) => { ready = resolve; starting = reject; });
    const failHandshake = () => starting?.(expired);
    signal.addEventListener('abort', failHandshake, { once: true });
    worker.postMessage({ type: 'connect', session }, [port2]);
    await handshake;
    ready = starting = undefined;
    signal.removeEventListener('abort', failHandshake);
    if (signal.aborted) throw expired;
    const queued = Array.from(buffers.values()).flat().sort((a, b) => a.at - b.at);
    for (const event of queued) post({ type: 'event', event });
    if (dropped) post({ type: 'drop', count: dropped });
    buffers.clear();
    dropped = 0;
    send = post;
    const request = (type: 'snapshot' | 'clear') => new Promise<DiagnosticsSnapshot>((resolve, reject) => {
      if (signal.aborted) { reject(expired); return; }
      if (type === 'snapshot' && dropped) {
        post({ type: 'drop', count: dropped });
        dropped = 0;
      }
      const id = ++token;
      pending.set(id, { resolve, reject });
      post({ type, id });
    });
    const panel: DiagnosticsPanel = {
      snapshot: () => request('snapshot'),
      async clear() {
        for (const waiting of pending.values()) waiting.reject(expired);
        pending.clear();
        discard();
        workerEpoch++;
        await request('clear');
      },
      close() { abort(); },
    };
    active = panel;
    signal.addEventListener('abort', () => {
      cleanup();
      active = controller = send = undefined;
      collecting = false;
      discard();
      rate = new SourceRate();
      options.signal?.removeEventListener('abort', abort);
    }, { once: true });
    return panel;
  } catch (error) {
    cleanup();
    controller = undefined;
    options.signal?.removeEventListener('abort', abort);
    if (options.signal?.aborted) stopDiagnostics();
    throw error instanceof DiagnosticsError ? error : new DiagnosticsError('diagnostics-unavailable');
  } finally {
    clearTimeout(timeout);
    opening = false;
  }
}

/** The manager calls this when mounted. Reading control does not register or fetch the worker. */
export function recordManagerReady(): void {
  recordManagerDiagnostic({ code: 'manager-ready' });
  if (navigator.serviceWorker?.controller) record('kernel', { code: 'worker-ready' });
}
