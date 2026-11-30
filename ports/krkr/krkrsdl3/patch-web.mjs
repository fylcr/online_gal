import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, resolve } from 'node:path';

const upstream = resolve(process.argv[2] ?? '.ref/krkrsdl3-build');
const fileIo = 'cpp/environ/wasm/wasm_file.cpp';
const shell = 'emscripten/wasm_shell.html';
const cmake = 'cmake/cmake_main.txt';

// Read original bytes from the pinned checkout, even when rerunning over a
// patched tree. Fail on a changed anchor so a pin bump cannot skip the adapter.
function original(file) {
  const parent = file.startsWith('cpp/') ? resolve(upstream, 'cpp') : upstream;
  const relative = file.startsWith('cpp/') ? file.slice(4) : file;
  return execFileSync('git', ['-C', parent, 'show', `HEAD:${relative}`], { encoding: 'utf8' })
    .replaceAll('\r\n', '\n');
}

function replaceOnce(input, anchor, replacement) {
  const start = input.indexOf(anchor);
  if (start === -1 || input.indexOf(anchor, start + anchor.length) !== -1) {
    throw new Error(`KRKRSDL3 patch anchor did not match exactly once: ${anchor}`);
  }
  return input.slice(0, start) + replacement + input.slice(start + anchor.length);
}

function write(file, data) {
  const path = resolve(upstream, file);
  if (!existsSync(path) || readFileSync(path, 'utf8') !== data) writeFileSync(path, data);
}

function adapter(file) {
  return readFileSync(new URL(file, import.meta.url), 'utf8');
}

// On a Linux host, CMake can define LINUX before project() selects the
// Emscripten target. Do not let the native triplet shadow the browser triplet.
const topLevelCmake = 'CMakeLists.txt';
write(topLevelCmake, replaceOnce(original(topLevelCmake), `elseif(LINUX)
    set(VCPKG_TARGET_TRIPLET "x64-linux-release")
elseif(EMSCRIPTEN)
    set(VCPKG_TARGET_TRIPLET "wasm32-emscripten")`, `elseif(EMSCRIPTEN)
    set(VCPKG_TARGET_TRIPLET "wasm32-emscripten")
elseif(LINUX)
    set(VCPKG_TARGET_TRIPLET "x64-linux-release")`));

const bridge = adapter('./file-io.inc');
const native = original(fileIo);
const bridgeStart = native.indexOf('EM_ASYNC_JS(uint32_t, wasmFileGetSize');
const bridgeEnd = native.indexOf('// ========================================================================\n// Path helpers');
if (bridgeStart < 0 || bridgeEnd <= bridgeStart) throw new Error('KRKRSDL3 file I/O bridge moved');
write(fileIo, native.slice(0, bridgeStart) + bridge + '\n' + native.slice(bridgeEnd));

// A PSB table with an entry width of zero encodes only zeroes. This is
// used for empty tables and for offsets shared by every entry.
const psb = 'cpp/plugins/psbfile/PSBData.cpp';
let psbData = original(psb);
psbData = replaceOnce(psbData, '    if (entryLength < 1 || entryLength > 8)', `    if (entryLength == 0)
    {
        target->insert(target->end(), static_cast<size_t>(count), 0);
        return true;
    }
    if (entryLength > 8)`);
write(psb, psbData);

const app = 'cpp/environ/sdl3/sdl3_app.cpp';
let appSource = replaceOnce(original(app), '    Uint64 flags = SDL_WINDOW_RESIZABLE;',`#if defined(_KRKRSDL3_EMSCRIPTEN)
    // CSS fits the canvas to the stage. Keep the game resolution independent of CSS pixels.
    Uint64 flags = 0;
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_EMSCRIPTEN_KEYBOARD_ELEMENT_STRING, "#canvas");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#else
    Uint64 flags = SDL_WINDOW_RESIZABLE;
#endif`);
appSource = replaceOnce(appSource, `            krkrsdl3::KRKR_Trig_MouseScroll(event->wheel.x, event->wheel.y, event->wheel.x,
                                                event->wheel.y);`, `            krkrsdl3::KRKR_Trig_MouseScroll(event->wheel.x, event->wheel.y,
                                                event->wheel.mouse_x, event->wheel.mouse_y);`);
appSource = replaceOnce(appSource, '    SDL_SetWindowFullscreen(tvp_window, isFullscreen);', `#if defined(_KRKRSDL3_EMSCRIPTEN)
    // Game startup scripts can restore a desktop fullscreen preference.
    // Browser fullscreen is only initiated by the player's fullscreen button.
    (void)isFullscreen;
#else
    SDL_SetWindowFullscreen(tvp_window, isFullscreen);
#endif`);
appSource = replaceOnce(appSource, `    SDL_AppIterate(NULL);

    return SDL_APP_CONTINUE;
}`, `    SDL_AppIterate(NULL);
#if defined(_KRKRSDL3_EMSCRIPTEN)
    MAIN_THREAD_EM_ASM({ Module.onlineGalEngineStarted(); });
#endif

    return SDL_APP_CONTINUE;
}`);
appSource = replaceOnce(appSource, `void SDL_AppQuit(void* appstate, SDL_AppResult result)
{`, `void SDL_AppQuit(void* appstate, SDL_AppResult result)
{
#if defined(_KRKRSDL3_EMSCRIPTEN)
    MAIN_THREAD_EM_ASM({ Module.onlineGalEngineExited($0 !== 0); }, result == SDL_APP_FAILURE);
#endif`);
write(app, appSource);

const dialogHeader = 'cpp/environ/sdl3/onlinegal_web_dialog.inc';
write(dialogHeader, adapter('./dialog.inc'));
const dialog = 'cpp/environ/sdl3/sdl3_dialog.cpp';
let dialogSource = replaceOnce(original(dialog), '#include <SDL3/SDL_dialog.h>', `#include <SDL3/SDL_dialog.h>
#if defined(_KRKRSDL3_EMSCRIPTEN)
#include "onlinegal_web_dialog.inc"
#endif`);
dialogSource = replaceOnce(dialogSource, '    std::vector<std::string> sdlButtonTexts;', `#if defined(_KRKRSDL3_EMSCRIPTEN)
    std::vector<std::string> labels;
    labels.reserve(vecButtons.size());
    for (const auto& label : vecButtons) labels.push_back(label.AsStdString());
    std::vector<const char*> buttonText;
    buttonText.reserve(labels.size());
    for (const auto& label : labels) buttonText.push_back(label.c_str());
    return onlineGalShowChoice(caption.AsStdString().c_str(), text.AsStdString().c_str(),
                               buttonText.data(), static_cast<int>(buttonText.size()));
#else
    std::vector<std::string> sdlButtonTexts;`);
dialogSource = replaceOnce(dialogSource, '    return buttonid;\n}', '    return buttonid;\n#endif\n}');
write(dialog, dialogSource);

const input = 'cpp/environ/sdl3/sdl3_input.cpp';
let inputSource = replaceOnce(original(input), '#include <SDL3_ttf/SDL_ttf.h>', `#include <SDL3_ttf/SDL_ttf.h>
#if defined(_KRKRSDL3_EMSCRIPTEN)
#include <cstdlib>
extern "C" char* onlineGalShowPrompt(const char*, const char*, const char*);
#endif`);
inputSource = replaceOnce(inputSource, '    const int WIDTH = 400;', `#if defined(_KRKRSDL3_EMSCRIPTEN)
    char* response = onlineGalShowPrompt(title.c_str(), prompt.c_str(), value.c_str());
    if (!response) return false;
    value.assign(response);
    std::free(response);
    return true;
#else
    const int WIDTH = 400;`);
inputSource = replaceOnce(inputSource, '    return result;\n}', '    return result;\n#endif\n}');
write(input, inputSource);

// Keep upstream ZIP handling and the Emscripten bootstrap behind OnlineGal's player UI.
const requireFromApp = createRequire(new URL('../../../apps/app/package.json', import.meta.url));
const daisy = dirname(requireFromApp.resolve('daisyui/package.json'));
const daisyLicense = `/*!\n${readFileSync(resolve(daisy, 'LICENSE'), 'utf8')}*/`;
const daisyCss = [daisyLicense, ...[
  'base/properties.css', 'base/rootcolor.css', 'theme/dark.css',
  ...['alert', 'button', 'input', 'loading', 'modal', 'progress'].map(name => `components/${name}.css`),
].map(file => readFileSync(resolve(daisy, file), 'utf8'))].join('\n');
const upstreamHtml = original(shell);
const zipMarker = '        function initZipTools() {';
const zipStart = upstreamHtml.indexOf(zipMarker);
if (zipStart === -1) throw new Error('KRKRSDL3 ZIP tools moved');
let html = replaceOnce(adapter('./player.html'), '/* DAISYUI */', daisyCss);
html = replaceOnce(html, '/* PLAYER_SCRIPT */', adapter('./player.js') + upstreamHtml.slice(zipStart));
html = replaceOnce(html, '        var gameArgs = buildArguments();', `        var storage = createKrkrStorage(urlParams);
        var gameArgs = buildArguments();
        if (storage.project) gameArgs[0] = storage.project;
        window.__onlineGalKrkrRangeStats = storage.stats;`);
html = replaceOnce(html, `        if (preload) {
            // 全量加载模式`, `        if (storage.project) {
            preRunCallbacks.push(function() {
                var dep = 'onlinegal-project';
                Module.addRunDependency(dep);
                storage.prepare(Module.FS).then(function() {
                    var savePath = storage.project === '/data.xp3' ? '/savedata' : storage.project + '/savedata';
                    Module.FS.mkdirTree(savePath);
                    Module.FS.mount(Module.FS.filesystems.IDBFS, {}, savePath);
                    return new Promise(function(resolve) {
                        Module.FS.syncfs(true, function(err) {
                            if (err) appendLog('error', ['IDBFS sync load failed:', err]);
                            resolve();
                        });
                    });
                }).then(function() {
                    Module.removeRunDependency(dep);
                }).catch(function(error) {
                    showError('Preparing the game failed. See the engine log for details.');
                    appendLog('error', [String(error)]);
                });
            });
        } else if (preload) {
            // 全量加载模式`);
html = replaceOnce(html, '            canvas: canvasEl,', `            canvas: canvasEl,
            onlineGalEngineStarted: function() { reportEngineLifecycle('started'); },
            onlineGalEngineExited: function(failed) { reportEngineLifecycle(failed ? 'failed' : 'stopped'); },
            onlineGalFileIO: function(path, offset, length, buffer) {
                return storage.request(Module, path, offset, length, buffer);
            },`);
const oldAudioStart = html.indexOf('        // ── 浏览器音频解锁');
const oldAudioEnd = html.indexOf('        // ── 拦截全局未捕获异常', oldAudioStart);
if (oldAudioStart === -1 || oldAudioEnd === -1) throw new Error('KRKRSDL3 audio handlers moved');
html = html.slice(0, oldAudioStart) + html.slice(oldAudioEnd);
const oldStatusStart = html.indexOf("        var statusEl = document.getElementById('status-text');", html.indexOf(zipMarker));
const oldStatusEnd = html.indexOf('        // Handle WebGL context loss', oldStatusStart);
if (oldStatusStart === -1 || oldStatusEnd === -1) throw new Error('KRKRSDL3 status handlers moved');
html = html.slice(0, oldStatusStart) + '        initZipTools();\n\n' + html.slice(oldStatusEnd);
html = replaceOnce(html, "loadingEl.classList.add('hidden')", 'loadingEl.hidden = true');
const timeoutStart = html.indexOf('        // ── 加载超时保护');
if (timeoutStart === -1) throw new Error('KRKRSDL3 loading timeout moved');
html = html.slice(0, timeoutStart) + `        setTimeout(function() {
            if (!loadingEl.hidden) showError('Loading timed out. See the engine log for details.');
        }, 120000);
    </script>
    {{{ SCRIPT }}}
</body>
</html>
`;
const globalErrorStart = html.indexOf("            if (detail.indexOf('eTJS')");
const globalErrorEnd = html.indexOf("        window.addEventListener('unhandledrejection'", globalErrorStart);
if (globalErrorStart === -1 || globalErrorEnd === -1) throw new Error('KRKRSDL3 error handler moved');
html = html.slice(0, globalErrorStart) + `            showError('Uncaught error: ' + detail);
        });
` + html.slice(globalErrorEnd);
write(shell, html);

let options = original(cmake);
options = replaceOnce(options, 'getValue,setValue,stringToUTF8,lengthBytesUTF8"',
  'getValue,setValue,stringToUTF8,stringToNewUTF8,lengthBytesUTF8,addRunDependency,removeRunDependency"');
options = replaceOnce(options, '    target_compile_options(${PROJECT_NAME} PRIVATE "-fexceptions" "-pthread")', `    set_property(TARGET \${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
        "\${CMAKE_SOURCE_DIR}/emscripten/wasm_shell.html")
    target_compile_options(\${PROJECT_NAME} PRIVATE "-fexceptions" "-pthread")`);
// Emscripten 6.0.9's HTML minifier cannot parse daisyUI's nested CSS layers.
options = replaceOnce(options, '        "SHELL:-s USE_WEBGL2=1"', `        "SHELL:-s MINIFY_HTML=0"
        "SHELL:-s USE_WEBGL2=1"`);
write(cmake, options);
console.log('KRKRSDL3 OnlineGal player and storage adapters applied');
