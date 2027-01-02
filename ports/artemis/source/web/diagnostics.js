// Diagnostic companion only. No exported wasm probes or calls into the engine.
(() => {
  const forward = Module['printErr'] || console.error.bind(console);
  const capacity = 4096;
  const ring = new Array(capacity);
  const decoder = new TextDecoder();
  const decode = hex => {
    const bytes = new Uint8Array(hex.length / 2);
    for (let i = 0; i < bytes.length; i++) bytes[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    return decoder.decode(bytes);
  };
  let count = 0, previous = 0, lost = 0;
  // Keep one bounded, module-filtered interval independent of global ring
  // wrap. An async resume can emit thousands of unrelated script events.
  let interval;
  Module['printErr'] = line => {
    if (typeof line !== 'string' || !line.startsWith('@art|')) return forward(line);
    const f = line.split('|');
    if (f.length !== 10 || !f.slice(1, 7).every(x => /^-?\d+$/.test(x)) ||
        !f.slice(7).every(x => /^(?:[0-9a-f]{2})*$/.test(x))) return forward(line);
    const seq = Number(f[1]);
    if (seq > previous + 1) lost += seq - previous - 1;
    previous = seq;
    const entry = Object.freeze({
      seq, frame: Number(f[2]), request: Number(f[3]), parent: Number(f[4]),
      value: f[5], truncated: f[6] !== '0', module: decode(f[7]),
      operation: decode(f[8]), detail: decode(f[9])
    });
    ring[count++ % capacity] = entry;
    if (interval && entry.module === interval.module) {
      if (interval.entries.length < capacity) interval.entries.push(entry);
      else interval.overflow = true;
    }
  };
  Module['artemisDiagnostics'] = Object.freeze({
    beginInterval(module) {
      if (interval || typeof module !== 'string' || !module) throw new Error('invalid diagnostic interval');
      const active = interval = {module, after: previous, entries: [], overflow: false};
      return () => {
        if (interval !== active) throw new Error('closed diagnostic interval');
        interval = undefined;
        return {...active, last: previous, lost, capacity};
      };
    },
    snapshot({module, frame, request, after = 0} = {}) {
      const entries = [];
      const first = Math.max(0, count - capacity);
      for (let i = first; i < count; i++) {
        const item = ring[i % capacity];
        if (item.seq > after && (module === undefined || module === item.module) &&
            (frame === undefined || frame === item.frame) &&
            (request === undefined || request === item.request)) entries.push(item);
      }
      return {capacity, overwritten: first, lost, last: previous, entries};
    },
    // Follow both synchronous parents and the exact post that led to a
    // cross-frame event. A missing ancestor is reported, never guessed.
    lineage(seq) {
      if (!Number.isSafeInteger(seq) || seq < 1) throw new RangeError('expected a positive sequence number');
      const snapshot = Module['artemisDiagnostics'].snapshot();
      const bySeq = new Map(snapshot.entries.map(item => [item.seq, item]));
      const visited = new Set(), missing = [], pending = [seq];
      while (pending.length) {
        const id = pending.pop();
        if (!id || visited.has(id)) continue;
        visited.add(id);
        const item = bySeq.get(id);
        if (!item) { missing.push(id); continue; }
        pending.push(item.parent, item.request);
        if (item.module === 'events' && (item.operation === 'deliver' || item.operation === 'handle'))
          pending.push(Number(item.value));
      }
      snapshot.entries = snapshot.entries.filter(item => visited.has(item.seq));
      return {...snapshot, missing};
    }
  });
})();
