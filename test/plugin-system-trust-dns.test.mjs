import assert from 'node:assert/strict';
import test from 'node:test';
import { DOH_RESOLVERS, fetchTrustRecord } from '../packages/plugin-system/dist/trust-dns.js';

const domain = 'release-test.invalid';
const salt = 'dns-test';
const hash = 'a'.repeat(64);
const txt = `v=1; salt=${salt}; hashes=${hash}`;
const quoted = (value) => JSON.stringify(value);

function resolver(cloudflare, google, authenticated = true) {
  return async (url) => {
    const isGoogle = url.startsWith(DOH_RESOLVERS[1]);
    return Response.json({
      Status: 0, AD: authenticated, TC: false, CD: false,
      Answer: [{ name: `_trust.${domain}${isGoogle ? '.' : ''}`, type: 16, TTL: isGoogle ? 300 : 120,
        data: isGoogle ? google : cloudflare }],
    });
  };
}

test('DoH accepts Cloudflare quoted TXT and Google concatenated TXT consistently', async () => {
  for (const google of [quoted(txt), txt]) {
    let observations;
    const policy = await fetchTrustRecord(domain, {
      fetch: resolver(quoted(txt), google), now: () => 1_000,
      observe: (value) => { observations = value; },
    });
    assert.equal(policy.salt, salt);
    assert.deepEqual(policy.hashes, [hash]);
    assert.equal(policy.ttl, 120);
    assert.equal(policy.expiresAt, 121_000);
    assert.deepEqual(observations.map(({ txt: value, ad, cors }) => ({ txt: value, ad, cors })),
      DOH_RESOLVERS.map(() => ({ txt, ad: true, cors: 'readable' })));
  }
});

test('segmented TXT and Google flattened values agree even beyond one DNS segment', async () => {
  const text = `v=1; salt=${salt}; hashes=${Array(5).fill(hash).join(',')}`;
  const segmented = quoted(text.slice(0, 200)) + ' ' + quoted(text.slice(200));
  const policy = await fetchTrustRecord(domain, { fetch: resolver(segmented, text) });
  assert.deepEqual(policy.hashes, Array(5).fill(hash));
  const escaped = quoted(txt).replace('v=1', 'v=\\049');
  assert.equal((await fetchTrustRecord(domain, { fetch: resolver(escaped, txt) })).salt, salt);
});

test('malformed TXT still fails closed when the other resolver returns valid authenticated data', async () => {
  const malformed = ['', txt + '"', txt + '\\', txt + '\n', '"' + txt,
    quoted(txt) + ' trailing', quoted('x'.repeat(256))];
  for (const value of malformed) {
    await assert.rejects(fetchTrustRecord(domain, { fetch: resolver(quoted(txt), value) }),
      { code: 'attestation-invalid' });
  }
});

test('Google TXT normalization preserves DNSSEC and resolver agreement checks', async () => {
  await assert.rejects(fetchTrustRecord(domain, { fetch: resolver(quoted(txt), txt, false) }),
    { code: 'attestation-invalid' });
  const different = `v=1; salt=${salt}; hashes=${'b'.repeat(64)}`;
  await assert.rejects(fetchTrustRecord(domain, { fetch: resolver(quoted(txt), different) }),
    { code: 'attestation-invalid' });
});
