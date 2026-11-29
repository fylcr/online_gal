import type { DiagnosticInput } from './diagnostics';

let adapter: Promise<typeof import('./diagnostics')> | undefined;

/** A best-effort manager event must not delay or change the original operation. */
export function emitManagerDiagnostic(input: DiagnosticInput): void {
  if (typeof window === 'undefined') return;
  // Share the import promise so events admitted while it resolves stay in call order.
  const pending = adapter ??= import('./diagnostics');
  void pending.then(({ recordManagerDiagnostic }) => {
    recordManagerDiagnostic(input);
  }, () => {
    if (adapter === pending) adapter = undefined;
  }).catch(() => { /* The manager continues without diagnostics. */ });
}
