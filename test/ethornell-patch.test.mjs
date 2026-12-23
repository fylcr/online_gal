import assert from 'node:assert/strict';
import test from 'node:test';
import { validateEthornellPatch } from '../packages/engine/core/ethornell-web/dist/index.js';
import { mountEthornellPatch } from '../packages/engine/core/ethornell-web/dist/patch.js';

// Synthetic fixtures only. PackFile uses 16-byte names in 32-byte records;
// ARC20 uses 96-byte names in 128-byte records. Both offsets are payload-relative.
function archive(path, members, legacy = false) {
  const stride = legacy ? 32 : 128;
  const records = Object.entries(members);
  const header = Buffer.alloc(16 + stride * records.length);
  header.write(legacy ? 'PackFile    ' : 'BURIKO ARC20');
  header.writeUInt32LE(records.length, 12);
  let offset = 0;
  const parts = [header];
  for (const [i, [name, value]] of records.entries()) {
    const data = Buffer.from(value);
    const pos = 16 + i * stride;
    header.write(name, pos);
    const info = pos + (legacy ? 16 : 96);
    header.writeUInt32LE(offset, info);
    header.writeUInt32LE(data.length, info + 4);
    parts.push(data);
    offset += data.length;
  }
  return new File(parts, path);
}

const root = file => ({ path: file.name, file });

async function contents({ file }) {
  const bytes = Buffer.from(await file.arrayBuffer());
  assert.equal(bytes.toString('ascii', 0, 12), 'BURIKO ARC20');
  const count = bytes.readUInt32LE(12);
  const members = {};
  for (let i = 0; i < count; i++) {
    const pos = 16 + 128 * i;
    const name = bytes.toString('utf8', pos, bytes.indexOf(0, pos));
    const start = 16 + 128 * count + bytes.readUInt32LE(pos + 96);
    members[name] = bytes.toString('utf8', start, start + bytes.readUInt32LE(pos + 100));
  }
  return members;
}

test('no manual patch: do not inspect or replace a single game file', async () => {
  const base = [root(archive('system.arc', { boot: 'base' })), root(new File(['unknown'], 'game_cn.cpk'))];
  for (const { file } of base) file.slice = () => assert.fail('unexpected inspection');
  assert.equal(await mountEthornellPatch(base, []), base);
});

test('same archive: retain the original path and unrelated members, never change a different ipl._bp', async () => {
  const system = root(archive('SYSTEM.ARC', { 'ipl._bp': 'system', other: 'keep' }));
  const auto = root(archive('autoload.arc', { 'ipl._bp': 'auto' }));
  auto.file.slice = () => assert.fail('unrelated archive should not be scanned');
  const patch = archive('system.arc', { 'IPL._BP': 'replacement', extra: 'new' }, true);
  const mounted = await mountEthornellPatch([auto, system], [patch]);
  assert.equal(mounted.length, 2);
  assert.equal(mounted[0], auto);
  assert.equal(mounted[1].path, 'SYSTEM.ARC');
  assert.deepEqual(await contents(mounted[1]), { 'ipl._bp': 'replacement', other: 'keep', extra: 'new' });
  assert.deepEqual(await contents(system), { 'ipl._bp': 'system', other: 'keep' });
});

test('separate pack: override explicit lookups, keep new resources and respect chosen order', async () => {
  const base = [
    root(archive('data.arc', { 'Scene\\A': 'original', b: 'b' }, true)),
    root(archive('sub/data.arc', { 'Scene\\A': 'untouched' })),
    root(archive('audio.arc', { sound: 'same' })),
  ];
  const first = archive('01.arc', { 'scene/a': 'first', extra: '1' });
  const second = archive('02.arc', { 'scene/a': 'second', extra: '2' });
  const specific = archive('DATA.arc', { 'scene/a': 'local' });
  for (const [patches, expected] of [
    [[first, second, specific], 'local'],
    [[first, specific, second], 'second'],
  ]) {
    const result = await mountEthornellPatch(base, patches);
    assert.deepEqual(result.map(e => e.path), ['data.arc', 'sub/data.arc', 'audio.arc', '01.arc', '02.arc']);
    assert.deepEqual(await contents(result[0]), { 'Scene\\A': expected, b: 'b' });
    assert.equal(result[1], base[1]);
    assert.equal(result[2], base[2]);
    assert.deepEqual(await contents(result[3]), { 'scene/a': 'second', extra: '2' });
    assert.equal(result[4].file, second);
  }
});

test('an existing standalone pack needs explicit cross-archive scope and keeps its original path', async () => {
  const game = root(archive('data.arc', { scene: 'original' }));
  const pack = root(archive('Update.arc', { scene: 'translated' }));
  const base = [game, pack];
  const scoped = await mountEthornellPatch(base, [pack.file]);
  assert.equal(scoped[0], game);
  const shared = await mountEthornellPatch(base, [pack.file], ['UPDATE.ARC']);
  assert.deepEqual(shared.map(entry => entry.path), ['data.arc', 'Update.arc']);
  assert.deepEqual(await contents(shared[0]), { scene: 'translated' });
  assert.deepEqual(await contents(shared[1]), { scene: 'translated' });
  assert.deepEqual(await contents(game), { scene: 'original' });
});

test('mounting reads only the header and index, including for a replaced compressed member', async () => {
  const game = archive('data.arc', { a: 'DSC FORMAT 1.00\0original', b: 'original' });
  const patch = archive('fix.arc', { a: 'DSC FORMAT 1.00\0new' });
  for (const [file, endOfIndex] of [[game, 272], [patch, 144]]) {
    file.arrayBuffer = () => assert.fail('whole file read');
    const original = file.slice.bind(file);
    file.slice = (from, to) => {
      const part = original(from, to);
      if (to > endOfIndex) part.arrayBuffer = () => assert.fail('payload read');
      return part;
    };
  }
  await validateEthornellPatch([patch]);
  const [mounted] = await mountEthornellPatch([root(game)], [patch]);
  assert.deepEqual(await contents(mounted), { a: 'DSC FORMAT 1.00\0new', b: 'original' });
});

test('reject unsupported Windows components, malformed indexes and bad ranges before saving', async () => {
  for (const name of ['game_cn.exe', 'game_cn.dll', 'game_cn.cpk', '../bad.arc', 'a\\b.arc']) {
    await assert.rejects(validateEthornellPatch([archive(name, { a: 'data' })]), /仅支持 BGI/);
  }
  const one = archive('fix.arc', { a: 'valid' });
  await assert.rejects(validateEthornellPatch([one, archive('FIX.ARC', { a: 'x' })]), /同名/);
  await assert.rejects(validateEthornellPatch([archive('empty.arc', {})]), /为空/);
  await assert.rejects(validateEthornellPatch([new File(['unknown'], 'bad.arc')]), /不是 BURIKO/);
  const malformed = async (pos, value, message) => {
    const bytes = Buffer.from(await one.arrayBuffer());
    bytes.writeUInt32LE(value, pos);
    await assert.rejects(validateEthornellPatch([new File([bytes], 'bad.arc')]), message);
  };
  await malformed(12, 0xffffffff, /索引/);
  await malformed(16, 0, /条目/);
  await malformed(112, 0xffffffff, /超出/);
  await malformed(116, 0xffffffff, /超出/);
  await assert.rejects(mountEthornellPatch([root(new File(['unknown'], 'fix.arc'))], [one]), /无法合并/);
});
