// Appended to the pinned upstream ES module. The library owns file selection,
// permission recovery and loading UI; only the game stage and dialogs are shown.
const onlineGalChannel = 'online-gal:ethornell';
let onlineGalStarting = false;

function onlineGalPost(type, detail = {}) {
  window.parent.postMessage({ channel: onlineGalChannel, type, ...detail }, window.location.origin);
}

async function onlineGalFont(entries) {
  // Keep an existing user preference, but never call queryLocalFonts: loading
  // a saved record is not a user gesture and cannot request that permission.
  await showFont();
  if (storedFont?.bytes?.byteLength) return storedFont;
  const own = entries.find(({ path }) => !path.includes('/') && /\.(ttf|otf|ttc)$/i.test(path));
  if (own) {
    const bytes = await own.file.arrayBuffer().catch(() => null);
    if (bytes?.byteLength) return { name: own.path, bytes };
  }
  const response = await fetch(new URL('NotoSansJP-Variable.ttf', document.baseURI));
  if (!response.ok) throw new Error(`无法加载内置日文字体（HTTP ${response.status}）`);
  const bytes = await response.arrayBuffer();
  if (!bytes.byteLength) throw new Error('内置日文字体为空');
  return { name: 'Noto Sans JP', bytes };
}

async function onlineGalStart({ gameId, entries, options }) {
  await restoreHidpiText;
  $('gbk').checked = options.gbk;
  $('hidpi-text').checked = options.hidpiText;
  $('silent').checked = options.silent;
  await start(gameId, entries, await onlineGalFont(entries));
}

// Upstream fail() reopens the standalone launcher, and 'closed' reloads it.
// Neither belongs in a hosted session. Also catch worker.onerror, which does
// not go through onWorkerMessage (e.g. a missing worker module).
function onlineGalStop(type, message) {
  worker?.terminate();
  if (audio) void audio.context.close().catch(() => {});
  $('stage').hidden = true;
  const notice = $('host-notice');
  notice.textContent = message;
  notice.hidden = false;
  onlineGalPost(type, { message });
}

fail = (message) => onlineGalStop('error', message || 'Ethornell 运行失败');
const onlineGalOriginalMessageHandler = onWorkerMessage;
onWorkerMessage = (event) => {
  const message = event.data;
  if (message.type === 'closed') return onlineGalStop('closed', '游戏已退出');
  if (message.type === 'started') onlineGalPost('started');
  if (message.type === 'title') onlineGalPost('title', { title: message.text });
  onlineGalOriginalMessageHandler(event);
};

window.addEventListener('message', (event) => {
  if (event.source !== window.parent || event.origin !== window.location.origin) return;
  const message = event.data;
  if (message?.channel !== onlineGalChannel) return;
  if (message.type === 'start' && !onlineGalStarting) {
    onlineGalStarting = true;
    onlineGalStart(message).catch((error) => fail(error instanceof Error ? error.message : String(error)));
  } else if (message.type === 'pause' && worker) {
    worker.postMessage({ type: 'pause', mask: message.mask ? 1 : 0 });
  }
});

// AudioContext may be suspended until the first interaction in the game.
const onlineGalResumeAudio = () => {
  if (audio?.context.state === 'suspended') void audio.context.resume().catch(() => {});
};
window.addEventListener('pointerdown', onlineGalResumeAudio);
window.addEventListener('keydown', onlineGalResumeAudio);
if (window.parent !== window) onlineGalPost('ready');
