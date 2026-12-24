// Ren'Py 8.6.2 WebAudio expects URL sources for movie channels. Intercept the
// resolved file before WebAudio copies the whole stream into a Python list.
// Let Ren'Py handle filename callbacks, translations and archive precedence.
const movieHook = String.raw`init 999 python hide:
    import renpy as rp
    import renpy.audio.audio as audio
    import emscripten
    import json

    extensions = (".webm", ".mp4", ".m4v", ".ogv")
    if (rp.version_tuple[:3] == (8, 6, 2) and rp.config.webaudio
            and any(name.lower().endswith(extensions) for _, name in rp.loader.listdirfiles(common=False))):
        def wrap_movie(original, audio=audio, formats=extensions, encode=json.dumps, js=emscripten.run_script_string):
            def play(channel, file, name, *args, **kwargs):
                if (isinstance(name, str) and name.lower().endswith(formats)
                        and any(c._number == channel and c.movie != audio.renpysound.NO_VIDEO for c in audio.all_channels)):
                    stream = getattr(file, "raw", file)
                    path = getattr(stream, "path", None)
                    if isinstance(path, str):
                        data = [name, path, getattr(stream, "base", None), getattr(stream, "length", None)]
                        url = js("window.onlineGalMovie.apply(null," + encode(data) + ")")
                        if url:
                            file = "url:" + url
                return original(channel, file, name, *args, **kwargs)
            return play

        def mount_movies(sound=audio.renpysound, wrap=wrap_movie):
            if not getattr(sound, "is_webaudio", False) or getattr(sound, "_online_gal_movies", False):
                return
            sound.play, sound.queue = wrap(sound.play), wrap(sound.queue)
            sound._online_gal_movies = True

        # WebAudio installs its own proxies during display initialization.
        rp.config.display_start_callbacks.append(mount_movies)
`;

// Only the sandbox sees these URLs. Slices share the original backing file, are
// reused across loops and are released by the browser when the frame goes away.
export const movieSource = String.raw`
function mountMovies(fs, files) {
  const hook = 'renpy/common/00online_gal_movies.rpy';
  if (!files.has('renpy/audio/audio.py') || !files.has('renpy/audio/webaudio.py') ||
      !files.has('renpy/common/_audio.js') || files.has(hook) || files.has(hook + 'c')) return;
  // RPA contents are known only after the engine has indexed the archives.
  if (![...files.keys()].some(key => /^game\/.*\.(rpa|webm|mp4|m4v|ogv)$/i.test(key))) return;
  const urls = new Map();
  window.onlineGalMovie = (name, path, start, length) => {
    const key = path.replace(/^\/+/, '');
    const file = files.get(key);
    if (!file || !key.startsWith('game/')) return '';
    if (!/\.(webm|mp4|m4v|ogv)$/i.test(name)) return '';
    const ext = name.split('.').pop().toLowerCase();
    const type = ext === 'webm' ? 'video/webm' : ext === 'ogv' ? 'video/ogg' : 'video/mp4';
    if (/\.rpa$/i.test(key)) {
      if (!Number.isSafeInteger(start) || !Number.isSafeInteger(length) ||
          start < 0 || length <= 0 || length > file.size - start) return '';
    } else {
      if (!/\.(webm|mp4|m4v|ogv)$/i.test(key)) return '';
      start = 0;
      length = file.size;
    }
    const id = [start, length, type, key].join(':');
    if (!urls.has(id)) urls.set(id, URL.createObjectURL(file.slice(start, start + length, type)));
    return urls.get(id);
  };
  fs.writeFile('/' + hook, ${JSON.stringify(movieHook)});
}
`;
