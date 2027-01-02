import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import {
  mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import test from 'node:test';
import { inspectSources, SOURCE_ENTRIES, uploadProblem } from '../scripts/check-sources.mjs';

const CHECKER = fileURLToPath(new URL('../scripts/check-sources.mjs', import.meta.url));
const ARTEMIS_SOURCE = 'ports/artemis/source/';
const env = { ...process.env };
for (const key of ['GIT_DIR', 'GIT_WORK_TREE', 'GIT_INDEX_FILE', 'GIT_OBJECT_DIRECTORY',
  'GIT_ALTERNATE_OBJECT_DIRECTORIES', 'GIT_CONFIG_PARAMETERS', 'GIT_CONFIG_COUNT']) delete env[key];

function command(executable, args, { cwd, input } = {}) {
  const result = spawnSync(executable, args, {
    cwd, input, env, encoding: 'utf8', stdio: ['pipe', 'pipe', 'pipe'],
  });
  if (result.error) throw result.error;
  assert.equal(result.status, 0, `${executable} ${args.join(' ')}: ${result.stderr}`);
  return result.stdout;
}

function fixture(t) {
  const parent = realpathSync(tmpdir());
  const root = realpathSync(mkdtempSync(join(parent, 'online-gal-sources-')));
  t.after(() => {
    // Only remove the exact directory this fixture created, never a supplied path.
    assert.equal(dirname(root), parent);
    assert.match(basename(root), /^online-gal-sources-/);
    assert.equal(realpathSync(root), root);
    rmSync(root, { recursive: true, force: false });
  });
  const put = (file, content = 'fixture\n') => {
    const target = resolve(root, file);
    assert.ok(target.startsWith(root + '/'.replace('/', process.platform === 'win32' ? '\\' : '/')));
    mkdirSync(dirname(target), { recursive: true });
    writeFileSync(target, content);
  };
  const git = (...args) => command('git', args, { cwd: root });
  git('init', '--quiet');
  for (const file of SOURCE_ENTRIES) put(file);
  put(ARTEMIS_SOURCE + 'CMakeLists.txt', 'player(artemis)\n');
  put('.gitignore', '.ref/\n.test/\n.au3/\nnode_modules/\nout/\n');
  put('package.json', JSON.stringify({ scripts: {
    'check:sources': 'node scripts/check-sources.mjs',
    'test:sources': 'node --test test/check-sources.test.mjs',
  } }));
  for (const dir of ['engine/core/onscripter-yuri', 'engine/interpreter/onscripter', 'engine/core/kirikiroid2-web',
    'engine/interpreter/kirikiri-kag3', 'engine/core/artemis-compat']) {
    put(`packages/${dir}/package.json`, JSON.stringify({
      name: `@online-gal/${dir.replaceAll('/', '-')}`, private: true, license: 'GPL-3.0-or-later',
    }));
  }
  const pins = {
    emsdk: { version: '6.0.9' },
    engines: Object.fromEntries(['ons', 'krkr'].map((name) => [name, {
      repository: `https://github.com/example/${name}.git`, commit: 'a'.repeat(40),
      'build-script': `.github/scripts/build-${name}.sh`,
      workflow: `.github/workflows/build-wasm-${name}.yml`,
    }])),
  };
  put('.github/upstream-pins.json', JSON.stringify(pins));
  git('add', '--all');
  return { root, put, git, pins, check: (options) => inspectSources(root, options) };
}

const forbidden = [
  '.ref/engine/source.cpp', '.test/game/system.ini', 'node_modules/module/index.js',
  'dist/krkr/index.js', 'ports/ons/out/engine.js', 'ports/krkr/build-final/index.js',
  'ports/artemis/source/tools/__pycache__/audit.pyc', '.vcpkg-binary-cache/archive.txt',
  '.au3/note.md', '.audit2/report.md', '.audit_f3633/result.txt', '.work_f3785/part.cpp',
  '01,W01p', '02,W02p', '03,W03p',
  'ports/artemis/compat-web/build.sh', 'ports/artemis/reverse/build-bridge-route.sh',
  'ports/artemis/src/util/engine_context.h', 'ports/artemis/rewrite-names.tsv',
  '.github/scripts/build-artemis-compat.sh', '.github/scripts/build-artemis-bridge.sh',
  '.github/workflows/build-wasm-artemis-compat.yml', '.github/workflows/build-wasm-artemis-bridge.yml',
  'packages/engine/core/artemis-compat/src/compat/compat-worker.js',
  'packages/engine/core/artemis-compat/scripts/copy-compat-worker.mjs',
  'ports/artemis/vendor/artemis-sdk/WebAssembly/artemis.wasm',
  'ports/artemis/vendor/artemis-sdk/WebAssembly/asyncify/artemis.wasm',
  'ports/artemis/vendor/artemis-sdk/Android/arm64-v8a/libartemis.so',
  'ports/artemis/vendor/artemis-sdk/Android/armeabi-v7a/libartemis.so',
  'ports/artemis/source/vendor/artemis-sdk/README.md', 'ports/artemis/source/sdk/include/header.h',
  'ports/artemis/source/src/host/path-string.h', 'ports/artemis/source/web/artemis.js',
  'ports/artemis/source/web/artemis.wasm', 'ports/artemis/source/download/libogg.tar.xz',
  'ports/artemis/out/standalone/host.js', 'game/artemis.data', 'game/root.pfs', 'game/root.pfs.001',
  'game/data.XP3', 'game/arc.nsa', 'game/arc.ns2', 'game/arc.sar', 'game/data.rpa',
  'engine.wasm', 'engine.wat', 'engine.o', 'engine.obj', 'engine.so', 'engine.dll',
  'tool.exe', 'assets.zip', 'assets.7z', 'package.tgz', 'package.tar.gz', 'build.log',
  'project.tsbuildinfo',
];
for (const file of forbidden) {
  test(`upload policy rejects ${file}`, () => assert.ok(uploadProblem(file)));
}

const allowed = [
  'ports/ons/build/run-web-build-shimmed.sh', 'ports/krkr/kirikiroid2/overlay-ports/gettext/portfile.cmake',
  'ports/artemis/README.md', 'ports/artemis/build.mjs', 'ports/artemis/install.mjs', 'ports/artemis/release.mjs',
  'ports/artemis/source/CMakeLists.txt', 'ports/artemis/source/tools/dependencies.mjs',
  'ports/artemis/source/src/host/runtime.cpp', 'ports/artemis/source/web/host.js', 'ports/artemis/source/THIRD_PARTY.md',
  'test/check-sources.test.mjs', 'docs/source-layout.md',
  'packages/engine/core/onscripter-yuri/assets/onsyuri.wasm',
];
for (const file of allowed) {
  test(`upload policy preserves ${file}`, () => assert.equal(uploadProblem(file), null));
}
test('the ONS asset exception does not permit arbitrary binaries', () => {
  assert.ok(uploadProblem('packages/engine/core/onscripter-yuri/assets/extra.wasm'));
});

test('VFS vendor paths do not exempt modified WASM files', (t) => {
  const f = fixture(t);
  const file = 'packages/vfs/vendor/libarchive/rar.wasm';
  mkdirSync(dirname(join(f.root, file)), { recursive: true });
  writeFileSync(join(f.root, file), 'not the pinned decoder');
  f.git('add', '-f', '--', file);
  for (const staged of [false, true]) {
    assert.ok(inspectSources(f.root, { staged }).errors.some(error => error.startsWith(file + ':')));
  }
});

test('clean fixtures pass worktree and staged checks without changing the index', (t) => {
  const f = fixture(t);
  const index = readFileSync(join(f.root, '.git/index'));
  const status = f.git('status', '--porcelain');
  for (const staged of [false, true]) {
    const result = f.check({ staged });
    assert.deepEqual(result.errors, []);
    assert.equal(result.artemisFiles, SOURCE_ENTRIES.filter((file) => file.startsWith(ARTEMIS_SOURCE)).length);
    assert.deepEqual(result.pending, []);
    assert.ok(result.warnings.some((warning) => warning.includes('redistribution review')));
  }
  assert.deepEqual(readFileSync(join(f.root, '.git/index')), index);
  assert.equal(f.git('status', '--porcelain'), status);
});
test('untracked required navigation passes worktree with a warning but fails index mode', (t) => {
  const f = fixture(t);
  f.git('rm', '--cached', 'docs/source-layout.md');
  assert.deepEqual(f.check().errors, []);
  assert.ok(f.check().pending.includes('docs/source-layout.md'));
  assert.ok(f.check({ staged: true }).errors.some((error) => error.includes('docs/source-layout.md: missing')));
});
test('the index requires the Artemis recipes, native modules, standalone host and runtime sources', (t) => {
  const f = fixture(t);
  const inputs = [
    'ports/artemis/README.md', 'ports/artemis/build.mjs', 'ports/artemis/install.mjs', 'ports/artemis/release.mjs',
    ...['CMakeLists.txt', 'THIRD_PARTY.md', 'tools/dependencies.mjs', 'src/host/runtime.cpp',
      'src/resources/resources.cpp', 'src/script/script_runner.cpp', 'src/scene/scene.cpp',
      'src/script/script_frames.cpp', 'cmake/FontRaster.cmake', 'src/scene/font_raster.h',
      'src/media/media.cpp', 'src/emote/psb_container.cpp', 'web/index.html', 'web/files.js',
      'web/host.js', 'web/http.js'].map((file) => ARTEMIS_SOURCE + file),
    'packages/engine/core/artemis-compat/src/index.ts', 'packages/engine/core/artemis-compat/src/standalone/runtime.ts',
  ];
  f.git('rm', '--cached', '--', ...inputs);
  const worktree = f.check();
  assert.deepEqual(worktree.errors, []);
  assert.deepEqual(new Set(worktree.pending), new Set(inputs));
  const { errors } = f.check({ staged: true });
  for (const file of inputs) assert.ok(errors.includes(`${file}: missing from index`), file);
});
test('only the standalone Artemis target belongs in the selected CMake recipe', (t) => {
  const f = fixture(t);
  const file = ARTEMIS_SOURCE + 'CMakeLists.txt';
  f.put(file, '# player(artemis)\n');
  assert.ok(f.check().errors.some((error) => error.startsWith(`${file}:`)));
  f.put(file, 'player(artemis)\nplayer(artemis-wire)\n');
  f.git('add', file);
  f.put(file, 'player(artemis)\n# player(artemis-wire)\n');
  assert.deepEqual(f.check().errors, []);
  assert.ok(f.check({ staged: true }).errors.some((error) => error.startsWith(`${file}:`)));
});
test('additional Artemis sources are reported while untracked and checked once tracked', (t) => {
  const f = fixture(t);
  const file = ARTEMIS_SOURCE + 'src/scene/extra.cpp';
  f.put(file);
  assert.deepEqual(f.check().pending, [file]);
  f.git('add', file);
  rmSync(join(f.root, file));
  assert.ok(f.check().errors.includes(`${file}: missing from working tree`));
  assert.deepEqual(f.check({ staged: true }).errors, []);
});
test('ignored Artemis sources fail even when they were already tracked', (t) => {
  const f = fixture(t);
  const file = ARTEMIS_SOURCE + 'src/host/runtime.cpp';
  f.put('.gitignore', file + '\n');
  assert.ok(f.check().errors.includes(`${file}: Artemis source is ignored`));
  assert.deepEqual(f.check({ staged: true }).errors, []);
});
test('ignored game workbenches stay local, forced tracked ones fail', (t) => {
  const f = fixture(t);
  f.put('.test/game/system.ini');
  assert.deepEqual(f.check().errors, []);
  f.git('add', '--force', '.test/game/system.ini');
  assert.ok(f.check().errors.some((error) => error.startsWith('.test/game/system.ini:')));
  assert.ok(f.check({ staged: true }).errors.some((error) => error.startsWith('.test/game/system.ini:')));
});
test('visible new scratch and binary files are checked, not just tracked files', (t) => {
  const f = fixture(t);
  f.put('.audit2/report.md');
  f.put('game/data.xp3', '');
  const errors = f.check().errors;
  assert.ok(errors.some((error) => error.startsWith('.audit2/report.md:')));
  assert.ok(errors.some((error) => error.startsWith('game/data.xp3:')));
  assert.deepEqual(f.check({ staged: true }).errors, []);
});
test('staged package declarations are read from the index, not newer worktree bytes', (t) => {
  const f = fixture(t);
  f.put('packages/engine/core/artemis-compat/package.json', JSON.stringify({
    name: '@online-gal/engine-core-artemis-compat', private: false, license: 'MIT',
  }));
  assert.ok(f.check().errors.some((error) => error.includes('artemis-compat/package.json: runtime')));
  assert.deepEqual(f.check({ staged: true }).errors, []);
});
test('root manifest must include the real check and regression-test commands', (t) => {
  const f = fixture(t);
  f.put('package.json', JSON.stringify({ scripts: { 'check:sources': 'echo passed' } }));
  assert.ok(f.check().errors.some((error) => error.includes('missing source-check')));
});
test('upstream commits and recipe paths must be valid', (t) => {
  const f = fixture(t);
  f.pins.engines.ons.commit = 'main';
  f.pins.engines.krkr.workflow = 'missing.yml';
  f.put('.github/upstream-pins.json', JSON.stringify(f.pins));
  const errors = f.check().errors;
  assert.ok(errors.some((error) => error.includes('invalid ons pin')));
  assert.ok(errors.some((error) => error.includes('invalid krkr workflow')));
});
test('retired Artemis pins fail in the Git view that contains them', (t) => {
  const f = fixture(t);
  const file = '.github/upstream-pins.json';
  f.pins['artemis-bridge'] = {};
  f.pins.engines['artemis-compat'] = {};
  f.put(file, JSON.stringify(f.pins));
  const { errors } = f.check();
  for (const name of ['artemis-bridge', 'artemis-compat']) {
    assert.ok(errors.some((error) => error.includes(`retired ${name} build pin`)));
  }
  assert.deepEqual(f.check({ staged: true }).errors, []);
});
test('conflicted index is rejected before any ambiguous blob is read', (t) => {
  const f = fixture(t);
  const blob = f.git('hash-object', 'README.md').trim();
  command('git', ['update-index', '--index-info'], { cwd: f.root, input:
    `0 ${'0'.repeat(40)}\tREADME.md\n100644 ${blob} 1\tREADME.md\n100644 ${blob} 2\tREADME.md\n` });
  assert.ok(f.check({ staged: true }).errors.includes('Git index has unresolved conflicts'));
});
test('unknown CLI flags exit 2 rather than reporting a successful source check', () => {
  const result = spawnSync(process.execPath, [CHECKER, '--unknown'], { env, encoding: 'utf8' });
  if (result.error) throw result.error;
  assert.equal(result.status, 2);
  assert.match(result.stderr, /usage:/);
  assert.equal(result.stdout, '');
});
