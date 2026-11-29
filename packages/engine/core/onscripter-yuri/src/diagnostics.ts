/**
 * The ONScripter runtime's diagnostics emitter.
 *
 * Kept apart from `wasm-runtime.ts` so the rules that matter -- revoke once, saturate the
 * counters, never let the sink change engine behaviour -- are testable without a canvas, a
 * worker or the WebAssembly build. The runtime decides *when* to report; this decides how
 * the report is bounded and delivered.
 */
import type { DiagnosticInput } from '@online-gal/engine-api';

/** The caps the Alpha diagnostics contract sets for engine-supplied numbers. */
const MAX_COUNT = 1_000_000;
const MAX_DURATION_MS = 3_600_000;

/** What the runtime calls; `revoke()` mirrors the host's revocation on stop. */
export interface OnsDiagnostics {
  /** The engine is up and has painted its first frame. */
  started(durationMs: number): void;
  /** The engine never became usable; the runtime rethrows after this. */
  startFailed(durationMs: number): void;
  /** An engine error after the session started; reported as a saturating count. */
  runtimeFailed(): void;
  /** The session ended; `durationMs` is its length. Revokes the sink as a side effect. */
  stopped(durationMs: number): void;
  /** Drops the sink, so late events from a terminated worker go nowhere. */
  revoke(): void;
  /** How many runtime failures have been reported, after saturation. */
  readonly failureCount: number;
}

/** Clamps the numeric fields to the contract's ranges, keeping integers only. */
function bounded(value: number, max: number): number {
  if (!Number.isFinite(value)) return 0;
  const rounded = Math.round(value);
  if (rounded < 0) return 0;
  return rounded > max ? max : rounded;
}

/**
 * Binds one sink for one run.
 *
 * A missing sink is the normal case, not an error: the runtime works identically when
 * nothing listens, which is what keeps a disabled or uninstalled diagnostics command from
 * affecting whether a game starts.
 */
export function createOnsDiagnostics(
  sink: ((diagnostic: DiagnosticInput) => void) | undefined,
): OnsDiagnostics {
  let bound = sink;
  let failureCount = 0;

  const revoke = (): void => {
    bound = undefined;
  };

  const emit = (diagnostic: DiagnosticInput): void => {
    if (!bound) return;
    try {
      bound(diagnostic);
    } catch {
      // A sink that throws must not become an engine failure: the panel is an observer.
      // Errors here are dropped silently, which is the only behaviour that keeps a game
      // startable when the diagnostics command misbehaves.
    }
  };

  return {
    started(durationMs) {
      emit({ code: 'engine-started', durationMs: bounded(durationMs, MAX_DURATION_MS) });
    },
    startFailed(durationMs) {
      emit({ code: 'engine-start-failed', durationMs: bounded(durationMs, MAX_DURATION_MS) });
    },
    runtimeFailed() {
      if (failureCount < MAX_COUNT) failureCount += 1;
      // Counted even when nothing is bound, so a sink bound mid-session still knows the
      // total rather than counting from its own first fencepost.
      emit({ code: 'engine-runtime-failed', count: failureCount });
    },
    stopped(durationMs) {
      emit({ code: 'engine-stopped', durationMs: bounded(durationMs, MAX_DURATION_MS) });
      revoke();
    },
    revoke,
    get failureCount() {
      return failureCount;
    },
  };
}
