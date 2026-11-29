export const DIAGNOSTICS_ID = 'online-gal.diagnostics';
export const DIAGNOSTICS_VERSION = '0.0.1-alpha';
export const DIAGNOSTICS_LIMITS = Object.freeze({
  prebufferPerSource: 24,
  events: 256,
  bytes: 48 * 1024,
  fieldLength: 32,
  count: 1_000_000,
  durationMs: 3_600_000,
  rate: 16,
  intervalMs: 5000,
});

const sourceCodes = {
  manager: ['manager-ready', 'import-failed', 'launch-requested', 'launch-failed', 'plugin-install-failed'],
  kernel: ['manager-install-failed', 'worker-ready'],
  'onscripter-wasm': ['engine-started', 'engine-start-failed', 'engine-runtime-failed', 'engine-stopped'],
  'krkr2-wasm': ['engine-started', 'engine-start-failed', 'engine-runtime-failed', 'engine-stopped'],
} as const;

export type DiagnosticSource = keyof typeof sourceCodes;
export type EngineDiagnosticSource = 'onscripter-wasm' | 'krkr2-wasm';
export type DiagnosticCode = (typeof sourceCodes)[DiagnosticSource][number];
export type DiagnosticLevel = 'info' | 'warn' | 'error';
export type DiagnosticInput = { code: DiagnosticCode; count?: number; durationMs?: number };
const metadata = {
  'manager-ready': ['startup', 'info'],
  'import-failed': ['library', 'error'],
  'launch-requested': ['launch', 'info'],
  'launch-failed': ['launch', 'error'],
  'plugin-install-failed': ['install', 'error'],
  'manager-install-failed': ['install', 'error'],
  'worker-ready': ['startup', 'info'],
  'engine-started': ['launch', 'info'],
  'engine-start-failed': ['launch', 'error'],
  'engine-runtime-failed': ['runtime', 'error'],
  'engine-stopped': ['stop', 'info'],
} as const satisfies Record<DiagnosticCode, readonly [string, DiagnosticLevel]>;

export type DiagnosticEvent = Readonly<DiagnosticInput & {
  v: 1;
  source: DiagnosticSource;
  level: DiagnosticLevel;
  phase: (typeof metadata)[DiagnosticCode][0];
  at: number;
  version: typeof DIAGNOSTICS_VERSION;
}>;
export type DiagnosticsSnapshot = { readonly events: readonly DiagnosticEvent[]; readonly dropped: number };
export type DiagnosticsErrorCode = 'diagnostics-unavailable' | 'diagnostics-disabled' | 'diagnostics-invalid' |
  'diagnostics-expired' | 'diagnostics-rate-limited';
export class DiagnosticsError extends Error {
  constructor(readonly code: DiagnosticsErrorCode) {
    super(code);
    this.name = 'DiagnosticsError';
  }
}

export function recordOf(value: unknown): Record<string, unknown> | undefined {
  if (value === null || typeof value !== 'object') return;
  if (Object.getPrototypeOf(value) !== Object.prototype && Object.getPrototypeOf(value) !== null) return;
  return value as Record<string, unknown>;
}

function integer(value: unknown, max: number): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0 && value <= max;
}

export function eventFrom(source: DiagnosticSource, input: unknown, at: number): DiagnosticEvent | undefined {
  try {
    const record = recordOf(input);
    if (!record || Reflect.ownKeys(record).some((key) => key !== 'code' && key !== 'count' && key !== 'durationMs')) return;
    // Read data descriptors only. A caller-provided getter must never run in the collector.
    const fields = Object.getOwnPropertyDescriptors(record);
    if (Object.values(fields).some((field) => !('value' in field))) return;
    const code: unknown = fields.code?.value;
    const count: unknown = fields.count?.value;
    const durationMs: unknown = fields.durationMs?.value;
    if (typeof code !== 'string' || code.length > DIAGNOSTICS_LIMITS.fieldLength ||
        !(sourceCodes[source] as readonly string[]).includes(code) ||
        !integer(at, 8_640_000_000_000_000)) return;
    if (fields.count && !integer(count, DIAGNOSTICS_LIMITS.count)) return;
    if (fields.durationMs && !integer(durationMs, DIAGNOSTICS_LIMITS.durationMs)) return;
    const allowed = code as DiagnosticCode;
    const [phase, level] = metadata[allowed];
    return { v: 1, source, code: allowed, phase, level, at, version: DIAGNOSTICS_VERSION,
      ...(typeof count === 'number' ? { count } : {}),
      ...(typeof durationMs === 'number' ? { durationMs } : {}) };
  } catch {
    return;
  }
}

export function validatedEvent(value: unknown): DiagnosticEvent | undefined {
  try {
    const event = recordOf(value);
    if (!event) return;
    const fields = Object.getOwnPropertyDescriptors(event);
    const source: unknown = fields.source?.value;
    if (typeof source !== 'string' || !Object.hasOwn(sourceCodes, source)) return;
    const expected = eventFrom(source as DiagnosticSource, {
      code: fields.code?.value,
      ...(fields.count ? { count: fields.count.value } : {}),
      ...(fields.durationMs ? { durationMs: fields.durationMs.value } : {}),
    }, typeof fields.at?.value === 'number' ? fields.at.value : -1);
    if (!expected || Reflect.ownKeys(expected).length !== Reflect.ownKeys(fields).length) return;
    for (const [key, field] of Object.entries(expected)) {
      const descriptor = fields[key];
      if (!descriptor || !('value' in descriptor) || descriptor.value !== field) return;
    }
    return expected;
  } catch {
    return;
  }
}

export function addDropped(previous: number, amount = 1): number {
  return Math.min(Number.MAX_SAFE_INTEGER, previous + amount);
}

export class SourceRate {
  readonly #accepted = new Map<DiagnosticSource, number[]>();

  admit(source: DiagnosticSource, now: number): boolean {
    const previous = this.#accepted.get(source) ?? [];
    while (previous.length && now - previous[0]! >= DIAGNOSTICS_LIMITS.intervalMs) previous.shift();
    if (previous.length >= DIAGNOSTICS_LIMITS.rate) return false;
    previous.push(now);
    this.#accepted.set(source, previous);
    return true;
  }
}

export class DiagnosticRing {
  readonly #events: Array<{ event: DiagnosticEvent; bytes: number }> = [];
  #bytes = 2;
  #dropped = 0;

  add(event: DiagnosticEvent): void {
    // All valid strings are fixed ASCII enums. Count array separators as well.
    const bytes = JSON.stringify(event).length;
    this.#bytes += bytes + Number(this.#events.length !== 0);
    this.#events.push({ event, bytes });
    while (this.#events.length > DIAGNOSTICS_LIMITS.events || this.#bytes > DIAGNOSTICS_LIMITS.bytes) {
      const oldest = this.#events.shift()!;
      this.#bytes -= oldest.bytes + Number(this.#events.length !== 0);
      this.drop();
    }
  }

  drop(amount = 1): void { this.#dropped = addDropped(this.#dropped, amount); }

  snapshot(): DiagnosticsSnapshot {
    return { events: this.#events.map(({ event }) => event), dropped: this.#dropped };
  }
}
