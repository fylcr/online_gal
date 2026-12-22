// Appended to the pinned upstream main.js so it can close over its worker,
// font chooser and UI state without changing the upstream worker ABI.
const onlineGalChannel = 'online-gal:ethornell';
let onlineGalPendingStart = null;

function onlineGalPost(type, detail = {}) {
  if (window.parent !== window) {
    window.parent.postMessage(
      { channel: onlineGalChannel, type, ...detail },
      window.location.origin,
    );
  }
}

async function onlineGalStart(message) {
  const entries = Array.isArray(message.entries) ? message.entries : [];
  const gameId = String(message.gameId || 'Ethornell game');
  if (!entries.some(({ path }) => path.toLowerCase() === 'system.arc')) {
    throw new Error('The selected game folder has no system.arc at its root.');
  }

  await restoreHidpiText;
  await showFont();
  const options = message.options || {};
  if (typeof options.gbk === 'boolean') $('gbk').checked = options.gbk;
  if (typeof options.hidpiText === 'boolean') $('hidpi-text').checked = options.hidpiText;
  if (typeof options.silent === 'boolean') $('silent').checked = options.silent;

  const font = await chooseFont(entries);
  if (font) {
    await start(gameId, entries, font);
    return;
  }

  onlineGalPendingStart = { gameId, entries };
  const folder = $('folder').closest('label');
  if (folder) folder.hidden = true;
  status('请选择支持日文的字体文件以启动游戏。');
  onlineGalPost('font-required');
}

$('font').addEventListener('change', async (event) => {
  const pending = onlineGalPendingStart;
  const file = event.target.files && event.target.files[0];
  if (!pending || !file) return;
  onlineGalPendingStart = null;
  try {
    await start(pending.gameId, pending.entries, {
      name: file.name,
      bytes: await file.arrayBuffer(),
    });
  } catch (error) {
    onlineGalPost('error', { message: String(error) });
  }
});

const onlineGalOriginalMessageHandler = onWorkerMessage;
onWorkerMessage = (event) => {
  const message = event.data || {};
  if (message.type === 'started') onlineGalPost('started');
  else if (message.type === 'title') onlineGalPost('title', { title: message.text || '' });
  else if (message.type === 'error') onlineGalPost('error', { message: message.message });
  else if (message.type === 'closed') onlineGalPost('closed');
  onlineGalOriginalMessageHandler(event);
};

window.addEventListener('message', (event) => {
  if (event.source !== window.parent || event.origin !== window.location.origin) return;
  const message = event.data;
  if (!message || message.channel !== onlineGalChannel) return;
  if (message.type === 'start') {
    onlineGalStart(message).catch((error) =>
      onlineGalPost('error', { message: error instanceof Error ? error.message : String(error) }),
    );
  } else if (message.type === 'pause' && worker) {
    worker.postMessage({ type: 'pause', mask: message.mask ? 1 : 0 });
  } else if (message.type === 'close' && worker) {
    worker.postMessage({ type: 'close' });
  }
});

// The worker page is created outside a user gesture. Resume its audio context
// after the first actual interaction inside the game frame.
const onlineGalResumeAudio = () => {
  if (audio && audio.context.state === 'suspended') {
    void audio.context.resume().catch(() => {});
  }
};
window.addEventListener('pointerdown', onlineGalResumeAudio);
window.addEventListener('keydown', onlineGalResumeAudio);
