// Read only the v1 allowlist a second time before rendering or downloading a snapshot.
// The host/plugin validates at ingestion; do not copy unexpected fields even if an adapter changes.
export const diagnosticSources = ['manager', 'kernel', 'onscripter-wasm', 'krkr2-wasm'] as const;
export const diagnosticLevels = ['info', 'warn', 'error'] as const;
const codes = [
  'manager-ready', 'import-failed', 'launch-requested', 'launch-failed',
  'manager-install-failed', 'plugin-install-failed', 'worker-ready',
  'engine-started', 'engine-start-failed', 'engine-runtime-failed', 'engine-stopped',
] as const;
const phases = ['startup', 'library', 'install', 'launch', 'runtime', 'stop'] as const;
const eventKeys = new Set(['v', 'source', 'level', 'phase', 'at', 'version', 'code', 'count', 'durationMs']);
const maxEvents = 256;

export type DiagnosticViewSource = typeof diagnosticSources[number];
export type DiagnosticViewLevel = typeof diagnosticLevels[number];

export interface DiagnosticViewEvent {
  readonly v: 1;
  readonly source: DiagnosticViewSource;
  readonly level: DiagnosticViewLevel;
  readonly phase: typeof phases[number];
  readonly at: number;
  readonly version: '0.0.1-alpha';
  readonly code: typeof codes[number];
  readonly count?: number;
  readonly durationMs?: number;
}

export interface DiagnosticViewSnapshot {
  readonly events: readonly DiagnosticViewEvent[];
  readonly dropped: number;
}

function record(value: unknown): value is Record<string, unknown> {
  return !!value && typeof value === 'object' && !Array.isArray(value);
}

function oneOf<T extends string>(values: readonly T[], value: unknown): value is T {
  return typeof value === 'string' && (values as readonly string[]).includes(value);
}

function integer(value: unknown, max: number): value is number {
  return typeof value === 'number' && Number.isSafeInteger(value) && value >= 0 && value <= max;
}

function viewEvent(value: unknown): DiagnosticViewEvent | null {
  if (!record(value) || Object.keys(value).some((key) => !eventKeys.has(key))) return null;
  const { v, source, level, phase, at, version, code, count, durationMs } = value;
  if (v !== 1 || version !== '0.0.1-alpha' || !integer(at, 8_640_000_000_000_000) ||
      !oneOf(diagnosticSources, source) || !oneOf(diagnosticLevels, level) ||
      !oneOf(phases, phase) || !oneOf(codes, code) ||
      (count !== undefined && !integer(count, 1_000_000)) ||
      (durationMs !== undefined && !integer(durationMs, 3_600_000))) return null;
  return {
    v, source, level, phase, at, version, code,
    ...(count === undefined ? {} : { count }),
    ...(durationMs === undefined ? {} : { durationMs }),
  };
}

export function viewDiagnostics(value: unknown): DiagnosticViewSnapshot {
  if (!record(value) || !Array.isArray(value.events)) return { events: [], dropped: 0 };
  const events = value.events.slice(-maxEvents).map(viewEvent).filter((event) => event !== null);
  const dropped = integer(value.dropped, Number.MAX_SAFE_INTEGER) ? value.dropped : 0;
  return { events, dropped: Math.min(Number.MAX_SAFE_INTEGER, dropped + value.events.length - events.length) };
}
