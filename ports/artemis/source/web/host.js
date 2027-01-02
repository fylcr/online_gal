'use strict';

var Module = window.Module = (function () {
  var canvas = document.getElementById('canvas');
  var diag = {
    host: 'artemis-cpp',
    version: '1.0.0',
    mode: 'idle',
    state: 'idle',
    files: [],
    readCount: 0,
    bytesRead: 0,
    errors: [],
    lastError: null,
    log: [],
    recordRead: function (n) {
      this.readCount++;
      this.bytesRead += Number(n) || 0;
    },
    recordError: function (e) {
      var msg = String(e && e.message ? e.message : e);
      this.lastError = msg;
      this.errors.push(msg);
      if (this.errors.length > 50) this.errors.shift();
      if (typeof window.__artemisShowError === 'function') window.__artemisShowError(msg);
    },
    note: function (msg) {
      var text = String(msg);
      this.log.push(text);
      if (this.log.length > 200) this.log.shift();
    }
  };
  window.artemisHost = diag;
  return {
    canvas: canvas,
    arguments: [],
    artemisFiles: new Map(),
    artemisHost: diag,
    locateFile: function (path) { return path; },
    preRun: [],
    print: function (text) { diag.note(text); if (window.console) console.log(text); },
    printErr: function (text) {
      if (String(text).startsWith('Artemis: ')) {
        diag.state = 'failed';
        setStatus('引擎已停止');
        diag.recordError(text);
      } else {
        diag.note('ERR: ' + text);
        console.error(text);
      }
    },
    onRuntimeInitialized: function () {
      diag.state = 'initializing';
      setStatus('运行环境已就绪，正在初始化引擎…');
      refreshDiag();
    },
    onArtemisState: function (state) {
      diag.state = state;
      if (state === 'running') { setStatus('运行中'); canvas.focus({ preventScroll: true }); }
      if (state === 'stopped') setStatus('引擎已停止');
      refreshDiag();
    },
    onAbort: function (what) {
      diag.state = 'failed';
      diag.recordError('引擎中止：' + what);
      setStatus('引擎中止');
    }
  };
})();

var statusEl = document.getElementById('status');
var errorEl = document.getElementById('error');
var diagEl = document.getElementById('diag');
var startRemoteBtn = document.getElementById('start-remote');
var startLocalBtn = document.getElementById('start-local');
var localDirInput = document.getElementById('local-dir');
var fullscreenBtn = document.getElementById('fullscreen');
var busy = false;

function setStatus(text) {
  if (statusEl) statusEl.textContent = text;
}

function refreshDiag() {
  if (!diagEl || diagEl.hidden) return;
  diagEl.textContent = JSON.stringify({
    host: Module.artemisHost.host,
    version: Module.artemisHost.version,
    mode: Module.artemisHost.mode,
    state: Module.artemisHost.state,
    fileCount: Module.artemisFiles.size,
    files: Module.artemisHost.files.slice(0, 10),
    readCount: Module.artemisHost.readCount,
    bytesRead: Module.artemisHost.bytesRead,
    lastError: Module.artemisHost.lastError,
    errors: Module.artemisHost.errors.slice(-5),
    log: Module.artemisHost.log.slice(-10)
  }, null, 2);
}

function showError(message) {
  var msg = String(message);
  if (errorEl) {
    errorEl.hidden = false;
    errorEl.textContent = msg;
  }
  if (window.console) console.error(msg);
  refreshDiag();
}
window.__artemisShowError = showError;

function hideError() {
  if (errorEl) {
    errorEl.hidden = true;
    errorEl.textContent = '';
  }
}

// Resume the actual OpenAL context. A separate AudioContext cannot unlock it.
function unlockAudio() {
  if (typeof AL === 'undefined' || !AL.currentCtx) return;
  var ctx = AL.currentCtx.audioCtx;
  if (ctx && ctx.state === 'suspended') {
    ctx.resume().catch(function (e) { Module.artemisHost.note('音频解锁失败：' + e); });
  }
}

function setBusy(value) {
  busy = value;
  if (startRemoteBtn) startRemoteBtn.disabled = value;
  if (startLocalBtn) startLocalBtn.disabled = value || !localDirInput || !localDirInput.files.length;
  if (localDirInput) localDirInput.disabled = value;
}

function loadArtemis() {
  if (window.__artemisGlueLoaded) return;
  window.__artemisGlueLoaded = true;
  var script = document.createElement('script');
  script.src = 'artemis.js';
  script.async = false;
  script.onerror = function () {
    window.__artemisGlueLoaded = false;
    setBusy(false);
    setStatus('加载失败');
    showError('无法加载 artemis.js，请确认它与 index.html 位于同一目录');
  };
  document.head.appendChild(script);
}

async function startRemote() {
  if (busy) return;
  unlockAudio();
  hideError();
  setBusy(true);
  setStatus('正在准备 /artemis.data …');
  Module.artemisHost.mode = 'server';
  Module.artemisHost.state = 'loading';
  Module.artemisHost.files = [];
  try {
    var entry = await ArtemisFiles.setupServer('/artemis.data', Module.artemisHost);
    var files = new Map();
    files.set('/root.pfs', entry);
    Module.artemisFiles = files;
    Module.arguments = ['/root.pfs'];
    Module.artemisHost.files = [{ path: '/root.pfs', size: entry.size, source: 'server', range: entry.range }];
    Module.artemisHost.note('服务器资源就绪，大小 ' + entry.size + ' B，Range=' + entry.range);
    setStatus('正在加载引擎…');
    refreshDiag();
    loadArtemis();
  } catch (e) {
    setBusy(false);
    setStatus('启动失败');
    Module.artemisHost.recordError(e);
  }
}

async function startLocal() {
  if (busy) return;
  if (!localDirInput || !localDirInput.files.length) {
    showError('请先选择一个本地目录');
    return;
  }
  unlockAudio();
  hideError();
  setBusy(true);
  setStatus('正在登记本地文件…');
  Module.artemisHost.mode = 'local';
  Module.artemisHost.state = 'loading';
  Module.artemisHost.files = [];
  try {
    var result = await ArtemisFiles.setupLocal(localDirInput.files, Module.artemisHost);
    if (!result.files.size) throw new Error('所选目录中没有可读取的文件');
    Module.artemisFiles = result.files;
    Module.arguments = ['--local', '/local'].concat(result.packages);
    Module.artemisHost.files = Array.from(result.files.entries()).slice(0, 10).map(function (kv) {
      return { path: kv[0], size: kv[1].size, source: 'local' };
    });
    Module.artemisHost.note('本地文件 ' + result.files.size + ' 个，包 ' + result.packages.length + ' 个');
    setStatus('正在加载引擎…');
    refreshDiag();
    loadArtemis();
  } catch (e) {
    setBusy(false);
    setStatus('启动失败');
    Module.artemisHost.recordError(e);
  }
}

Module.preRun.push(function () {
  ArtemisFiles.installPlaceholders(Module.FS, Module.artemisFiles, Module.artemisHost);
});

if (startRemoteBtn) startRemoteBtn.addEventListener('click', startRemote);
if (startLocalBtn) startLocalBtn.addEventListener('click', startLocal);
if (localDirInput) {
  localDirInput.addEventListener('change', function () {
    var n = localDirInput.files ? localDirInput.files.length : 0;
    if (startLocalBtn) startLocalBtn.disabled = busy || n === 0;
    setStatus(n ? '已选择 ' + n + ' 个本地文件，点击开始' : '请选择资源后点击开始');
  });
}
if (fullscreenBtn) {
  fullscreenBtn.addEventListener('click', function () {
    var target = document.getElementById('stage') || Module.canvas;
    try {
      if (document.fullscreenElement) document.exitFullscreen();
      else if (target && target.requestFullscreen) target.requestFullscreen();
    } catch (e) {
      showError('无法进入全屏：' + e);
    }
  });
}
document.addEventListener('pointerdown', unlockAudio, { passive: true });
document.addEventListener('keydown', unlockAudio, { passive: true });

window.addEventListener('error', function (ev) {
  if (ev && ev.message) showError('页面错误：' + ev.message);
});
window.addEventListener('unhandledrejection', function (ev) {
  var reason = ev && ev.reason;
  showError('未处理异常：' + (reason && reason.message ? reason.message : reason));
});
if (new URLSearchParams(location.search).get('diag') === '1' && diagEl) {
  diagEl.hidden = false;
  refreshDiag();
  setInterval(refreshDiag, 1000);
}
