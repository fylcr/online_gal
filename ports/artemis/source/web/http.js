// Length-aware transport used when the script supplies request headers.
// Share the SDK's handle table so emscripten_async_wget2_abort cancels either
// kind of request. Legacy builds import the corresponding loader function.
addToLibrary({
  artemis_emscripten_async_wget2_data__deps: ['$wget', '$stringToUTF8OnStack', '$stackSave', '$stackRestore', 'malloc', 'free'],
  artemis_emscripten_async_wget2_data: (url, method, headers, bytes, length, ticket, release, success, failure, progress) => {
    const xhr = new XMLHttpRequest();
    const handle = wget.getNextWgetRequestHandle();
    const retire = () => { delete wget.wgetRequests[handle]; };
    const fail = () => {
      retire();
      if (!failure) return;
      const frame = stackSave();
      try {
        const text = xhr.statusText ? stringToUTF8OnStack(xhr.statusText) : 0;
        {{{ makeDynCall('vipip', 'failure') }}}(handle, ticket, xhr.status, text);
      } finally {
        stackRestore(frame);
      }
    };
    xhr.onerror = xhr.ontimeout = fail;
    xhr.onabort = retire;
    xhr.onload = () => {
      if (xhr.status && (xhr.status < 200 || xhr.status >= 300)) return fail();
      const data = new Uint8Array(xhr.response);
      const address = data.length ? _malloc(data.length) : 0;
      if (data.length && !address) return fail();
      retire();
      try {
        if (data.length) HEAPU8.set(data, address >>> 0);
        if (success) {{{ makeDynCall('vippi', 'success') }}}(handle, ticket, address, data.length);
      } finally {
        if (release && address) _free(address);
      }
    };
    if (progress) xhr.onprogress = e => {
      {{{ makeDynCall('viiii', 'progress') }}}(handle, ticket, e.loaded, e.lengthComputable ? e.total : 0);
    };

    try {
      const verb = UTF8ToString(method);
      xhr.open(verb, UTF8ToString(url), true);
      xhr.responseType = 'arraybuffer';
      for (const line of UTF8ToString(headers).split('\n')) {
        if (!line) continue;
        const colon = line.indexOf(':');
        xhr.setRequestHeader(line.slice(0, colon), line.slice(colon + 1).trim());
      }
      // The original host appends this field even after explicit POST headers.
      if (verb === 'POST') xhr.setRequestHeader('Content-type', 'application/x-www-form-urlencoded');
      wget.wgetRequests[handle] = xhr;
      // send() takes a snapshot. No heap view survives a suspension or grow.
      xhr.send(verb === 'POST' ? HEAPU8.subarray(bytes >>> 0, (bytes >>> 0) + length) : null);
      return handle;
    } catch (error) {
      retire();
      return -1;
    }
  },
});
