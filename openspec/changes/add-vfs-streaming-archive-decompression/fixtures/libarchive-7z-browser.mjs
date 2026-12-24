import { sha256 } from '@noble/hashes/sha2.js';

// Each pull transfers one decoder block. The consumer owns the stream until EOF or cancellation.
export async function withProbe(input, consume) {
  const worker = new Worker('/libarchive-7z-worker.mjs', { type: 'module' });
  function call(op, request) {
    return new Promise((resolve, reject) => {
      worker.onerror = ({ message }) => reject(new Error(message));
      worker.onmessage = ({ data }) => {
        if (data.error) reject(new Error(data.error));
        else resolve(data);
      };
      worker.postMessage({ op, input: request });
    });
  }

  let timer;
  try {
    return await Promise.race([
      new Promise((_, reject) => { timer = setTimeout(() => reject(new Error('7z probe timed out')), 45_000); }),
      (async () => {
        const { entries, entry, report: indexReport } = await call('open', input);
        if (indexReport) return { entries, ...indexReport };
        let report;
        let pending;
        let cancelled = false;
        const stream = new ReadableStream({
          async pull(controller) {
            pending = call('pull');
            try {
              const result = await pending;
              if (result.report) {
                report = result.report;
                if (!cancelled) controller.close();
              } else if (!cancelled) {
                controller.enqueue(result.chunk);
              }
            } finally {
              pending = undefined;
            }
          },
          async cancel() {
            cancelled = true;
            await pending;
            if (!report) ({ report } = await call('cancel'));
          },
        }, { highWaterMark: 0 });
        const output = await consume(stream, entry);
        if (!report) throw new Error('7z consumer must reach EOF or cancel the stream');
        return { ...report, entry, ...output };
      })(),
    ]);
  } finally {
    clearTimeout(timer);
    worker.terminate();
  }
}

export function runProbe(input, limit) {
  return withProbe(input, async (stream) => {
    const reader = stream.getReader();
    const hash = sha256.create();
    let consumedBytes = 0;
    let firstChunkMs;
    const started = performance.now();
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      firstChunkMs ??= performance.now() - started;
      const length = limit === undefined ? value.length : Math.min(value.length, limit - consumedBytes);
      hash.update(value.subarray(0, length));
      consumedBytes += length;
      if (consumedBytes === limit) {
        await reader.cancel();
        break;
      }
    }
    const digest = Array.from(hash.digest(), (byte) => byte.toString(16).padStart(2, '0')).join('');
    return { consumedBytes, sha256: digest, firstChunkMs };
  });
}
