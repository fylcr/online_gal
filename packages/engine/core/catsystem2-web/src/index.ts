import {
  RuntimeError,
  type ProbeContext,
  type ProbeResult,
  type RuntimeProvider,
} from "@online-gal/engine-api";
import { CatSystem2Runtime } from "./runtime.js";

let engineBase: string | null = null;

/** Deployment configuration only. Never resolve executable code from a game directory. */
export function configureCatSystem2(base: string | null): void {
  if (base !== null && !/^\/(?:[\w-][\w.-]*\/)+$/.test(base)) {
    throw new TypeError(
      "CatSystem2 requires a same-origin directory path ending in /",
    );
  }
  engineBase = base;
}

function match(path: string, detail: string, score: number): ProbeResult {
  return {
    runtimeId: "catsystem2",
    displayName: "CatSystem2",
    score,
    confidence: score >= 90 ? "high" : "medium",
    evidence: [{ path, detail, weight: score }],
  };
}

const typicalArchive = /^(?:config|kcs|scene)\.int$/i;

async function probe(game: ProbeContext): Promise<ProbeResult | null> {
  const { source } = game;
  let entries = await game.list();
  let prefix = "";
  // Some folder drops and archive imports keep an enclosing game directory.
  for (
    let depth = 0;
    depth < 2 && entries.length === 1 && entries[0]!.endsWith("/");
    depth++
  ) {
    prefix += entries[0];
    entries = await game.list(prefix.slice(0, -1));
  }
  const candidates = entries.filter((name) =>
    /^(?:main\.kcs|.+\.int)$/i.test(name),
  );
  for (const dir of entries.filter((name) => /^(?:kcs|patch)\/$/i.test(name))) {
    const children = await game.list(prefix + dir.slice(0, -1));
    for (const name of children) {
      if (/^main\.kcs$/i.test(name) || typicalArchive.test(name))
        candidates.push(dir + name);
    }
  }
  candidates.sort(
    (a, b) => Number(typicalArchive.test(b)) - Number(typicalArchive.test(a)),
  );
  let unverified: string | undefined;
  for (const name of candidates.slice(0, 8)) {
    const path = prefix + name;
    const magic = /\.int$/i.test(name) ? "KIF\0" : "KCS\0";
    try {
      const size = await source.size(path);
      if (size !== -1 && size < 4) continue;
      let bytes: Uint8Array;
      if (source.capabilities.randomAccess && source.readRange) {
        bytes = await source.readRange(path, 0, 4);
      } else if (size >= 0 && size <= 64 * 1024) {
        bytes = await source.readFile(path);
      } else {
        // No multi-megabyte reads at import time for sequential sources.
        if (typicalArchive.test(name) || /main\.kcs$/i.test(name))
          unverified = path;
        continue;
      }
      if (String.fromCharCode(...bytes.subarray(0, 4)) === magic) {
        return match(path, `CatSystem2 ${magic.slice(0, 3)} signature`, 95);
      }
    } catch {
      // An unreadable archive does not prevent probing the next candidate.
    }
  }
  if (
    unverified &&
    (entries.some((name) => /^startup\.xml$/i.test(name)) ||
      entries.filter((name) => typicalArchive.test(name)).length >= 2)
  ) {
    return match(
      unverified,
      "CatSystem2 archive/script layout (sequential source)",
      70,
    );
  }
  return null;
}

export const catsystem2Provider: RuntimeProvider = {
  runtimeId: "catsystem2",
  displayName: "CatSystem2",
  priority: 85,
  description:
    "CatSystem2 Web · 读取完整的已安装游戏目录，具体版本兼容性取决于上游核心。",
  accepts: ["*.int (KIF)", "main.kcs", "kcs/main.kcs"],
  containers: [".int"],
  get availability() {
    return engineBase ? "runnable" : "unavailable";
  },
  probe,
  create(host, options) {
    if (!engineBase)
      throw new RuntimeError(
        "当前构建未安装 CatSystem2 Web 核心。",
        "catsystem2",
      );
    return new CatSystem2Runtime(
      host,
      engineBase,
      options.gameId ?? host.source.name,
    );
  },
};
