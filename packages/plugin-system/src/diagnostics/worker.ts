import { DiagnosticRing, SourceRate, recordOf, validatedEvent } from './protocol.js';

// This dedicated worker only receives events through its single private port.
// Deny secondary network requests even if a browser ignores the entry's CSP.
const worker = globalThis as unknown as { onmessage: ((event: MessageEvent) => void) | null };
worker.onmessage = ({ data, ports }) => {
  const connection = recordOf(data);
  if (!connection || connection.type !== 'connect' || typeof connection.session !== 'string' ||
      !/^[0-9a-f-]{36}$/.test(connection.session) || ports.length !== 1) return;
  const session = connection.session;
  const port = ports[0]!;
  worker.onmessage = null;
  let epoch = 0;
  let ring = new DiagnosticRing();
  const rate = new SourceRate();
  port.onmessage = ({ data: message }) => {
    const input = recordOf(message);
    if (!input || input.session !== session) return;
    if (input.type === 'clear' && input.epoch === epoch + 1) {
      epoch++;
      ring = new DiagnosticRing();
    } else if (input.epoch !== epoch) return;
    else if (input.type === 'event') {
      const event = validatedEvent(input.event);
      if (event && rate.admit(event.source, event.at)) ring.add(event);
      else ring.drop();
      return;
    } else if (input.type === 'drop') {
      if (typeof input.count === 'number' && Number.isSafeInteger(input.count) && input.count > 0) ring.drop(input.count);
      return;
    } else if (input.type !== 'snapshot') return;
    if (typeof input.id === 'number' && Number.isSafeInteger(input.id)) {
      port.postMessage({ session, id: input.id, snapshot: ring.snapshot() });
    }
  };
  port.postMessage({ session, ready: true });
};
