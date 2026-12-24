import assert from 'node:assert/strict';
import test from 'node:test';
import { joinArchiveVolumes, orderArchiveVolumes } from '../packages/vfs/dist/archives/volumes.js';

const named = name => ({ name });

test('orders split chunks and spanning archives without changing the inputs', () => {
  for (const [kind, name, suffixes] of [
    ['split', 'Game.7z', ['7Z.001', '7z.002']],
    ['split', 'Game.zip', ['zip.001', 'zip.002']],
    ['split', 'Game.rar', ['rar.001', 'RAR.002']],
    ['zip', 'Game.zip', ['z01', 'Z02', 'ZIP']],
    ['rar', 'Game.rar', ['part01.rar', 'PART02.RAR']],
    ['rar', 'Game.rar', ['RAR', 'r00', 'R01']],
  ]) {
    const parts = suffixes.map(suffix => Object.freeze(named(`Game.${suffix}`)));
    const input = Object.freeze([...parts].reverse());
    const ordered = orderArchiveVolumes(input);
    assert.deepEqual(ordered, { parts, name, kind });
    parts.forEach((part, i) => assert.equal(ordered.parts[i], part));
  }
});

test('orders unpadded part numbers numerically up to the volume limit', () => {
  const parts = Array.from({ length: 256 }, (_, i) => named(`作品.v2.part${i + 1}.rar`));
  assert.deepEqual(orderArchiveVolumes([...parts].reverse()), { parts, name: '作品.v2.rar', kind: 'rar' });
  assert.throws(() => orderArchiveVolumes([...parts, named('作品.v2.part257.rar')]), /256/);
});

test('rejects incomplete, duplicate, mixed and unsupported volume sets', () => {
  for (const names of [
    [], ['g.zip'], ['g.7z.002', 'g.7z.003'], ['g.zip.001', 'g.zip.003'],
    ['g.rar.000', 'g.rar.001'], ['g.7z.001', 'g.7z.001'], ['g.7z.001', 'h.7z.002'],
    ['g.zip.001', 'g.rar.002'], ['g.bin.001', 'g.bin.002'], ['g.z01', 'g.z02'],
    ['g.z02', 'g.zip'], ['g.z01', 'g.zip', 'g.zip'], ['g.z01', 'g.zip.002'],
    ['g.part1.rar', 'g.part01.rar'], ['g.part1.rar', 'g.r00'], ['g.rar', 'g.part2.rar'],
    ['g.r00', 'g.r01'], ['g.rar', 'g.r01'], ['g.part1.rar', 'g.part9007199254740993.rar'],
  ]) assert.throws(() => orderArchiveVolumes(names.map(named)), /volume/, names.join(', '));
});

test('requires safe, nonempty leaf names', () => {
  for (const base of ['', '..', '../Game', 'a/Game', 'a\\Game', 'C:Game', 'a\0b', 'a\nb', 'NUL']) {
    assert.throws(() => orderArchiveVolumes([named(`${base}.z01`), named(`${base}.zip`)]), /unsafe/);
  }
});

test('pins sizes once and reads only intersecting slices, including at boundaries and EOF', async () => {
  const sizes = [];
  const reads = [];
  const { signal } = new AbortController();
  let lastSlice;
  const parts = [[0, 1, 2], [], [3, 4], [5, 6, 7]].map((values, i) => {
    const data = Uint8Array.from(values);
    return {
      async size() { sizes.push(i); return data.length; },
      async readRange(offset, length, readSignal) {
        assert.equal(readSignal, signal);
        reads.push([i, offset, length]);
        lastSlice = data.subarray(offset, offset + length);
        return lastSlice;
      },
    };
  });
  const joined = await joinArchiveVolumes(parts);
  assert.equal(await joined.size(), 8);
  assert.equal((await joined.readRange(8, 2)).length, 0);
  assert.equal((await joined.readRange(9, 2)).length, 0);
  assert.equal((await joined.readRange(1, 0)).length, 0);
  assert.deepEqual(reads, []);
  assert.equal(await joined.readRange(3, 2, signal), lastSlice);
  assert.deepEqual([...await joined.readRange(2, 4, signal)], [2, 3, 4, 5]);
  assert.deepEqual([...await joined.readRange(7, 2 ** 40, signal)], [7]);
  assert.deepEqual(reads, [[2, 0, 2], [0, 2, 1], [2, 0, 2], [3, 0, 1], [3, 2, 1]]);
  assert.deepEqual(sizes, [0, 1, 2, 3]);
});

const sized = size => ({ async size() { return size; }, async readRange() { assert.fail('unexpected read'); } });

test('rejects invalid sizes, overflowing totals and unsafe requests before reading', async () => {
  const max = Number.MAX_SAFE_INTEGER;
  for (const size of [-1, 0.5, NaN, Infinity, max + 1, max]) {
    await assert.rejects(joinArchiveVolumes([sized(1), sized(size)]), /size/);
  }
  await assert.rejects(joinArchiveVolumes(Array(257).fill(sized(1))), /256/);
  const joined = await joinArchiveVolumes([sized(max - 1), sized(1)]);
  assert.equal(await joined.size(), max);
  for (const [offset, length] of [[-1, 1], [0, -1], [0.5, 1], [1, NaN], [max, 1], [0, max]]) {
    await assert.rejects(joined.readRange(offset, length), RangeError);
  }
});

test('validates exact responses on both direct and spanning reads', async () => {
  for (const length of [0, 2]) {
    const bad = { ...sized(1), async readRange() { return new Uint8Array(length); } };
    const joined = await joinArchiveVolumes([bad, sized(1)]);
    await assert.rejects(joined.readRange(0, 1), /expected 1/);
    await assert.rejects(joined.readRange(0, 2), /expected 1/);
  }
});

test('honors cancellation before opening and between volume reads', async () => {
  const controller = new AbortController();
  const first = {
    ...sized(1),
    async readRange() { controller.abort(); return new Uint8Array(1); },
  };
  const parts = [first, sized(1)];
  await assert.rejects(joinArchiveVolumes(parts, AbortSignal.abort()), { name: 'AbortError' });
  const joined = await joinArchiveVolumes(parts);
  await assert.rejects(joined.readRange(0, 2, controller.signal), { name: 'AbortError' });
});
