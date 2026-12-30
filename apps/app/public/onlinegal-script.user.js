// ==UserScript==
// @name         onlinegal-script
// @namespace    https://onlinegal.de5.net/
// @version      1.2.0
// @description  Online Gal 站点脚本，支持 VFS 直连你选择的 S3 对象。
// @license      GPL-3.0-or-later
// @match        https://onlinegal.de5.net/*
// @match        https://online-gal.pages.dev/*
// @match        http://localhost/*
// @match        http://127.0.0.1/*
// @noframes
// @run-at       document-start
// @inject-into  content
// @sandbox      DOM
// @grant        GM_xmlhttpRequest
// @connect      *
// ==/UserScript==

(() => {
  'use strict';

  const host = document.defaultView;
  const official = location.origin === 'https://onlinegal.de5.net' || location.origin === 'https://online-gal.pages.dev';
  const local = location.protocol === 'http:' && (location.hostname === 'localhost' || location.hostname === '127.0.0.1');
  if (!host || host !== host.top || !(official || local)) return;

  if (typeof GM_xmlhttpRequest === 'function') installVfs(host);
})();

function installVfs(host) {
  'use strict';
  // Protocol peer: @online-gal/vfs/fuckcors. Never accept a URL, headers or credentials from the page.
  const channel = 'onlinegal-script:vfs:1';
  const chunkSize = 1024 * 1024;
  const timeout = 30_000;
  const rangeError = '对象未返回正确的字节区间，请检查 Range 支持和链接。';
  const changed = '对象已变化，请重新连接。';
  const networkError = 'S3 请求失败，请检查域名授权、网络和最终对象地址。';
  let active = false;

  function header(response, name) {
    const lines = (response.responseHeaders || '').split(/\r?\n/);
    const matches = lines.filter(line => line.toLowerCase().startsWith(name + ':'));
    return matches.length === 1 ? matches[0].slice(name.length + 1).trim() : '';
  }

  function connect(port, url) {
    let size;
    let etag;
    let fileId;
    let pending;
    let closed = false;
    active = true;

    function close(error) {
      if (closed) return;
      closed = true;
      active = false;
      url = '';
      host.removeEventListener('pagehide', leave);
      if (error) port.postMessage({ error });
      port.close();
      clearTimeout(pending?.timer);
      pending?.handle?.abort();
      pending = undefined;
    }
    const leave = () => close();
    host.addEventListener('pagehide', leave);
    port.onmessageerror = leave;
    port.onmessage = ({ data }) => {
      if (data?.op === 'close') return close();
      const { offset, length } = data ?? {};
      if (pending || data?.op !== 'read' || !Number.isSafeInteger(offset) || offset < 0 ||
          !Number.isSafeInteger(length) || length < 1 || length > chunkSize || length > size - offset) {
        return close('无效的区间请求。');
      }
      read(offset, length);
    };

    function read(start, length) {
      const probe = size === undefined;
      const end = start + length - 1;
      const headers = { Range: `bytes=${start}-${end}` };
      if (!probe && etag) headers['If-Match'] = etag;

      // Some managers use fetch for anonymous requests and ignore the native timeout.
      const current = {};
      pending = current;
      const fail = error => {
        if (pending === current) close(error);
      };
      const expire = () => fail('S3 请求超时，请重新连接。');
      current.timer = setTimeout(expire, timeout);

      function inspect(response) {
        const { status, finalUrl } = response;
        if (finalUrl && finalUrl !== url) return fail('请直接使用对象的最终地址，不支持跳转。');
        if (status === 401 || status === 403) return fail('无读取权限或签名已过期，请更换链接。');
        if (status === 412) return fail(changed);
        if (probe && status === 416) return;
        if ((status && status !== 206) || response.loaded > length || response.total > length) fail(rangeError);
      }

      function loaded(response) {
        inspect(response);
        if (closed || pending !== current) return;
        const range = header(response, 'content-range');
        if (probe && response.status === 416 && /^bytes \*\/0$/i.test(range)) {
          size = 0;
        } else {
          const match = /^bytes (\d+)-(\d+)\/(\d+)$/i.exec(range);
          const total = Number(match?.[3]);
          const tag = header(response, 'etag');
          if (response.status !== 206 || !match || Number(match[1]) !== start || Number(match[2]) !== end ||
              !Number.isSafeInteger(total) || total <= end || !(response.response instanceof ArrayBuffer) ||
              response.response.byteLength !== length) return fail(rangeError);
          // Native B2 downloads identify an immutable version without supporting If-Match.
          const id = tag ? '' : header(response, 'x-bz-file-id');
          if (!probe && (total !== size || tag !== etag || id !== fileId)) return fail(changed);
          if (!(tag ? /^"[!#-~]+"$/.test(tag) : /^[a-zA-Z0-9_-]{16,256}$/.test(id))) {
            return fail('对象缺少有效的强 ETag 或 B2 文件 ID，无法安全分段读取。');
          }
          fileId = id;
          size = total;
          etag = tag;
        }
        clearTimeout(current.timer);
        pending = undefined;
        if (probe) port.postMessage({ size });
        else port.postMessage(response.response, [response.response]);
      }

      try {
        current.handle = GM_xmlhttpRequest({
          method: 'GET', url, headers, anonymous: true, redirect: 'error', responseType: 'arraybuffer', timeout,
          onreadystatechange: inspect, onprogress: inspect, onload: loaded, ontimeout: expire,
          onerror: () => fail(networkError), onabort: () => fail('请求已中止。'),
        });
      } catch {
        fail(networkError);
      }
    }

    // GET signatures generally cannot be reused for HEAD.
    read(0, 1);
  }

  host.addEventListener('message', event => {
    const { data, ports } = event;
    if (!event.isTrusted || event.source !== host || event.origin !== location.origin ||
        data?.channel !== channel || ports.length !== 1) return;
    const [port] = ports;
    const reply = message => {
      port.postMessage(message);
      port.close();
    };
    if (data.op === 'detect') return reply({ ready: true });
    if (data.op !== 'open' || Object.keys(data).length !== 2 || !navigator.userActivation?.isActive) {
      return reply({ error: '请点击连接按钮选择对象。' });
    }
    if (active) return reply({ error: '请先关闭已有连接。' });
    const input = host.prompt(`onlinegal-script · 允许 ${location.origin} 读取此对象的全部内容。\n仅在信任此网站时粘贴 HTTPS 对象地址或预签名 GET 链接（不要输入密钥）：`)?.trim();
    if (!input) return reply({ cancelled: true });
    let url;
    try {
      url = new URL(input);
      if (url.protocol !== 'https:' || url.username || url.password || input.includes('#') || /[\s\\]/.test(input)) throw Error();
    } catch {
      return reply({ error: '需要不含账号、密码或片段的 HTTPS 对象地址。' });
    }
    // Never rebuild searchParams: query encoding and ordering may be signed.
    connect(port, url.href);
  });
}
