import type { SaveState } from "@online-gal/engine-api";
import type { Engine, Modules } from "./upstream.js";

// Platform backups are JSON. Only encode the compressed .cs2save bytes, never
// JSON-stringify the upstream object graph (Maps, buffers and cycles).
export async function saveCheckpoint(
  engine: Engine,
  modules: Modules,
): Promise<SaveState> {
  const bytes = await modules.serializeCheckpoint(
    await engine.snapshot(),
    engine.checkpointLimit,
  );
  const chunks: string[] = [];
  const stride = 3 * 8192; // no base64 padding between chunks
  for (let i = 0; i < bytes.length; i += stride) {
    chunks.push(btoa(String.fromCharCode(...bytes.subarray(i, i + stride))));
  }
  return {
    // v1 used upstream's full-content identity; v2 uses the mount identity.
    version: 2,
    data: { format: "catsystem2-web", checkpoint: chunks.join("") },
  };
}

export async function readCheckpoint(
  state: SaveState,
  modules: Modules,
  limit: number,
) {
  const data = state.data as { format?: unknown; checkpoint?: unknown } | null;
  if (
    (state.version !== 1 && state.version !== 2) ||
    data?.format !== "catsystem2-web" ||
    typeof data.checkpoint !== "string" ||
    !data.checkpoint ||
    data.checkpoint.length > 4 * Math.ceil(limit / 3)
  ) {
    throw new Error("无效或过大的 CatSystem2 存档。");
  }
  const binary = atob(data.checkpoint);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
  return modules.deserializeCheckpoint(bytes, limit);
}
