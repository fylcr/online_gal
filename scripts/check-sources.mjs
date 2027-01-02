/**
 * Read-only source-upload guard. Worktree mode includes visible new files;
 * --staged reads the index, not newer working copies. Neither mode stages files,
 * builds engines, checks game behaviour, or grants redistribution permission.
 */
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, statSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

// The four vendored VFS decoders are already part of the Alpha manifest. Allow
// only the exact tracked blobs, not arbitrary replacements at the same paths.
const vfsBlobs = new Map([
  ['packages/vfs/vendor/libarchive-7z/sevenzip.wasm', '27a269873b1197426d0460b9c2c04cd362c1fc42'],
  ['packages/vfs/vendor/libarchive/rar.wasm', '76d49064eccda4ab519e9fdaa8babd1f1cc3f2ae'],
  ['packages/vfs/vendor/protected-7z/7zz.wasm', '337cfa5ac2e9ed01d9dfc5b9aeb8f2742e025502'],
  ['packages/vfs/vendor/unrar/unrar.wasm', 'f6b47d69795e48ada97d21031da1494b48267592'],
]);

const ARTEMIS_SOURCE = 'ports/artemis/source/';
const ARTEMIS_PORT_FILES = [
  'ports/artemis/README.md', 'ports/artemis/build.mjs',
  'ports/artemis/install.mjs', 'ports/artemis/release.mjs',
];

export const SOURCE_ENTRIES = [
  'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'package.json', '.gitignore',
  'docs/source-layout.md', 'ports/README.md', 'ports/env.sh', 'ports/lib/ref.mjs',
  'ports/lib/engine-artifacts.json', '.github/upstream-pins.json',
  '.github/scripts/make-package.mjs', '.github/workflows/build-wasm-reusable.yml',
  '.github/scripts/build-ons.sh', '.github/workflows/build-wasm-ons.yml',
  'ports/ons/README.md', 'ports/ons/build/run-web-build-shimmed.sh',
  'ports/ons/build/ons_host_shim.h', 'ports/ons/build/ons_host_shim.cpp',
  '.github/scripts/build-krkr.sh', '.github/workflows/build-wasm-krkr.yml',
  'ports/krkr/krkrsdl3/patch-web.mjs', 'ports/krkr/krkrsdl3/file-io.inc',
  'ports/krkr/krkrsdl3/storage.js',
  'ports/krkr/README.md', 'ports/krkr/kirikiroid2/run-build.sh',
  'ports/krkr/kirikiroid2/patch-vlfs-host-source.mjs',
  'ports/krkr/kirikiroid2/overlay-ports/gettext/portfile.cmake',
  'ports/krkr/kirikiroid2/overlay-ports/libexif/portfile.cmake',
  // The standalone Artemis build needs the host sources, not generated JS/WASM.
  // Name an implementation from each module globbed by CMake, even in a fresh index.
  ...ARTEMIS_PORT_FILES,
  'ports/artemis/source/CMakeLists.txt', 'ports/artemis/source/THIRD_PARTY.md',
  'ports/artemis/source/cmake/Allocator.cmake', 'ports/artemis/source/cmake/Dependencies.cmake',
  'ports/artemis/source/tools/dependencies.mjs', 'ports/artemis/source/tools/archive.mjs',
  'ports/artemis/source/include/artemis/runtime.hpp', 'ports/artemis/source/src/host/runtime.cpp',
  'ports/artemis/source/src/resources/resources.cpp', 'ports/artemis/source/src/script/script_runner.cpp',
  'ports/artemis/source/src/scene/scene.cpp', 'ports/artemis/source/src/media/media.cpp',
  'ports/artemis/source/src/emote/psb_container.cpp', 'ports/artemis/source/src/script/script_frames.cpp',
  'ports/artemis/source/cmake/FontRaster.cmake', 'ports/artemis/source/src/scene/font_raster.h',
  'ports/artemis/source/web/index.html', 'ports/artemis/source/web/host.js',
  'ports/artemis/source/web/files.js', 'ports/artemis/source/web/http.js',
  'packages/engine/core/artemis-compat/src/index.ts', 'packages/engine/core/artemis-compat/src/runtime.ts',
  'packages/engine/core/artemis-compat/src/probe.ts', 'packages/engine/core/artemis-compat/src/pfs.ts',
  'packages/engine/core/artemis-compat/src/sha1.ts', 'packages/engine/core/artemis-compat/src/standalone/files.ts',
  'packages/engine/core/artemis-compat/src/standalone/runtime.ts',
  'packages/engine/core/onscripter-yuri/src/wasm-runtime.ts', 'packages/engine/core/kirikiroid2-web/src/wasm-runtime.ts',
  'packages/engine/core/kirikiroid2-web/src/wasm-config.ts', 'scripts/check-sources.mjs',
  'test/check-sources.test.mjs', 'test/artemis.test.mjs',
];

export function uploadProblem(file) {
  if (/(^|\/)(?:\.ref|\.test|node_modules|dist|out|build-final|__pycache__|\.vcpkg-binary-cache)(?:\/|$)/.test(file)) {
    return 'local checkout, test workbench, dependency or build output';
  }
  if (/^(?:\.au3|\.audit2|\.audit_f3633|\.work_[^/]*)(?:\/|$)/.test(file) ||
      /^(?:01,W01p|02,W02p|03,W03p)$/.test(file)) {
    return 'local rewrite or audit workspace';
  }
  if (file.startsWith('ports/artemis/') && !file.startsWith(ARTEMIS_SOURCE) && !ARTEMIS_PORT_FILES.includes(file)) {
    return 'only the Artemis source tree and its build, install and release entry points belong in the Artemis port';
  }
  if (/^\.github\/(?:scripts\/build-artemis-(?:compat|bridge)\.sh|workflows\/build-wasm-artemis-(?:compat|bridge)\.ya?ml)$/.test(file) ||
      file.startsWith('packages/engine/core/artemis-compat/src/compat/') ||
      file === 'packages/engine/core/artemis-compat/scripts/copy-compat-worker.mjs') {
    return 'retired Artemis build; use the Artemis port';
  }
  if (/(^|\/)(?:artemis-sdk\/|artemis\.data$)/i.test(file) ||
      (file.startsWith(ARTEMIS_SOURCE) && /\/(?:sdk\/|path-string\.h$|artemis\.js$)|\.tar(?:\.xz)?$/i.test(file))) {
    return 'Artemis SDK, game data or generated output is not an Artemis source input';
  }
  if (file === 'packages/engine/core/onscripter-yuri/assets/onsyuri.wasm') return null;
  if (/\.(?:wasm|wat|o|obj|so|dll|exe|zip|7z|tgz|pyc|pfs(?:\.\d+)?|xp3|nsa|ns2|sar|rpa)$/i.test(file) ||
      /\.(?:tar\.gz|log|tsbuildinfo)$/i.test(file)) {
    return 'game container, downloaded binary or generated output outside documented exceptions';
  }
  return null;
}

function runGit(root, args, { input, statuses = [0] } = {}) {
  const result = spawnSync('git', args, {
    cwd: root, input, encoding: 'utf8', maxBuffer: 32 * 1024 * 1024,
    stdio: ['pipe', 'pipe', 'pipe'],
  });
  if (result.error) throw result.error;
  if (!statuses.includes(result.status)) {
    throw new Error(`git ${args[0]} exited ${result.status}: ${(result.stderr ?? '').trim()}`);
  }
  return result.stdout;
}

export function inspectSources(root, { staged = false } = {}) {
  const git = (args, options) => runGit(root, args, options);
  const list = (args) => git(args).split('\0').filter(Boolean);
  const tracked = new Set(list(['ls-files', '--cached', '-z']));
  const candidates = staged ? [...tracked] : [...new Set([
    ...tracked, ...list(['ls-files', '--others', '--exclude-standard', '-z']),
  ])];
  const errors = [];
  const warnings = [];
  const pending = new Set();
  const hasFile = (file) => staged ? tracked.has(file) :
    existsSync(join(root, file)) && statSync(join(root, file)).isFile();
  const content = (file) => staged ? git(['show', `:${file}`]) :
    readFileSync(join(root, file), 'utf8');
  const requireFile = (file) => {
    if (!hasFile(file)) {
      errors.push(`${file}: missing from ${staged ? 'index' : 'working tree'}`);
      return false;
    }
    if (!tracked.has(file)) pending.add(file);
    return true;
  };

  // Include the rest of the Artemis subtree so newly added CMake inputs are not
  // silently left out of the upload. Only the selected Git view supplies paths.
  const required = new Set(SOURCE_ENTRIES);
  for (const file of candidates) {
    if (vfsBlobs.has(file) && tracked.has(file) && hasFile(file)) {
      const blob = staged ? git(['rev-parse', ':' + file]) : git(['hash-object', '--no-filters', '--', file]);
      if (blob.trim() === vfsBlobs.get(file)) continue;
    }
    const reason = uploadProblem(file);
    if (reason) errors.push(`${file}: ${reason}`);
    else if (file.startsWith(ARTEMIS_SOURCE)) required.add(file);
  }
  const artemisFiles = [];
  for (const file of required) {
    if (requireFile(file) && file.startsWith(ARTEMIS_SOURCE)) artemisFiles.push(file);
  }
  if (git(['ls-files', '--unmerged', '-z']).length) {
    return { errors: [...errors, 'Git index has unresolved conflicts'], warnings,
      artemisFiles: 0, pending: [...pending] };
  }

  if (!staged) {
    // check-ignore returns 1 when nothing matches: that is a successful clean check.
    const ignored = git(['check-ignore', '--no-index', '--stdin', '-z'], {
      input: [...artemisFiles, ...ARTEMIS_PORT_FILES].join('\0') + '\0', statuses: [0, 1],
    });
    for (const file of ignored.split('\0').filter(Boolean)) errors.push(`${file}: Artemis source is ignored`);
  }

  // The supplied CMake project can also link a separate original-loader image.
  // Check target declarations, not comments or generated files in the build tree.
  const cmake = ARTEMIS_SOURCE + 'CMakeLists.txt';
  if (hasFile(cmake)) {
    const source = content(cmake);
    if (!/^\s*(?:player|add_executable)\s*\(\s*artemis[\s)]/im.test(source) ||
        /^\s*(?:player|add_executable|add_custom_target)\s*\(\s*(?:artemis-wire|original-loader)[\s)]/im.test(source)) {
      errors.push(`${cmake}: expected the standalone artemis target without the original loader`);
    }
  }

  const manifestFile = 'package.json';
  if (hasFile(manifestFile)) {
    const scripts = JSON.parse(content(manifestFile)).scripts;
    if (scripts?.['check:sources'] !== 'node scripts/check-sources.mjs' ||
        scripts?.['test:sources'] !== 'node --test test/check-sources.test.mjs') {
      errors.push(`${manifestFile}: missing source-check or regression-test entry`);
    }
  }
  for (const dir of ['engine/core/onscripter-yuri', 'engine/interpreter/onscripter', 'engine/core/kirikiroid2-web',
    'engine/interpreter/kirikiri-kag3', 'engine/core/artemis-compat']) {
    const file = `packages/${dir}/package.json`;
    if (!requireFile(file)) continue;
    const pkg = JSON.parse(content(file));
    if (pkg.name !== `@online-gal/${dir.replaceAll('/', '-')}` || pkg.private !== true ||
        pkg.license !== 'GPL-3.0-or-later') {
      errors.push(`${file}: runtime name/private/GPL-3.0-or-later declaration changed`);
    }
  }

  const pinsFile = '.github/upstream-pins.json';
  if (hasFile(pinsFile)) {
    let pins = null;
    try {
      pins = JSON.parse(content(pinsFile));
    } catch (error) {
      errors.push(`${pinsFile}: not valid JSON (${error.message})`);
    }
    if (pins) {
      if (!pins.emsdk?.version) errors.push(`${pinsFile}: missing emsdk version`);
      for (const name of ['ons', 'krkr']) {
        const engine = pins.engines?.[name];
        if (!engine || !/^[a-f0-9]{40}$/.test(engine.commit ?? '') ||
            !engine.repository?.startsWith('https://github.com/')) {
          errors.push(`${pinsFile}: invalid ${name} pin`);
          continue;
        }
        for (const key of ['build-script', 'workflow']) {
          if (typeof engine[key] !== 'string' || !engine[key].startsWith('.github/')) {
            errors.push(`${pinsFile}: invalid ${name} ${key}`);
          } else requireFile(engine[key]);
        }
      }
      for (const key of ['artemis-compat', 'artemis-bridge']) {
        if (Object.hasOwn(pins, key) || Object.hasOwn(pins.engines ?? {}, key)) {
          errors.push(`${pinsFile}: retired ${key} build pin; Artemis is built from repository sources`);
        }
      }
    }
  }

  if (pending.size) warnings.push(`${pending.size} required files exist but are not in the index:\n` +
    [...pending].map((file) => `  ${file}`).join('\n'));
  warnings.push('Artemis requires separate redistribution review; ' +
    'this guard does not establish licensing or game/package acceptance.');
  return { errors, warnings, artemisFiles: artemisFiles.length, pending: [...pending] };
}

function main() {
  const args = process.argv.slice(2);
  if (args.some((arg) => arg !== '--staged')) {
    console.error('usage: node scripts/check-sources.mjs [--staged]');
    process.exitCode = 2;
    return;
  }
  const staged = args.includes('--staged');
  const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
  try {
    const result = inspectSources(root, { staged });
    for (const warning of result.warnings) console.warn(`source warning: ${warning}`);
    for (const error of result.errors) console.error(`source error: ${error}`);
    console.log(`sources ${result.errors.length ? 'FAILED' : 'ok'} (${staged ? 'index' : 'worktree'}): ` +
      `${result.artemisFiles} files in the Artemis source tree`);
    if (result.errors.length) process.exitCode = 1;
  } catch (error) {
    console.error(`source check failed: ${error.message}`);
    process.exitCode = 1;
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
