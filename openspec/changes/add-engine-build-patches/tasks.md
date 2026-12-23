## 1. Shared design reference

- [x] 1.1 Define engine-wide static build patch class A and eligibility-gated engine hook class B for a recognizable game class; both are scoped to a specific engine.
- [x] 1.2 Specify pristine upstream inputs, semantic guards, exact match counts, fail-closed behavior, and provenance.
- [x] 1.3 Keep the first implementation scoped to Ren'Py; other ports can adopt the spec independently.

## 2. Ren'Py performance hook

- [x] 2.1 Confirmed from Ren'Py 8.6.2 Python runtime: `cache/bytecode-312.rpyb` is current; `CompileCache.load()` reads it before compilation and `save()` writes it only when dirty. The hook treats its pickle payload as untrusted opaque data and relies on Ren'Py's own cache-key validation; host identity alone cannot prove all source revisions without reading large RPA contents.
- [x] 2.2 Treat desktop Ren'Py bytecode reuse as class A (the user classified this slowdown as an engine-wide issue). It applies to supported desktop Ren'Py games, requires a host game ID for persistence, is scoped by engine/input metadata, and otherwise falls back to ordinary compilation.
- [x] 2.3 Add focused tests for cache identity, cold/warm persistence, storage failure, path/size rejection, and unchanged source games. Node coverage checks deterministic metadata identity, bundled-cache reuse with IndexedDB unavailable, oversized identity fallback, and write-path/size rejection. A visible Edge run on the target game generated and persisted 5,355,720 bytes on cold launch, then reused them on restart; script load fell from 41,034 ms to 10,296 ms. The imported game directory was not modified.
- [x] 2.4 Profile the target game in a visible foreground Edge tab before and after the hook; report script startup separately from scene transitions. Script load: 41.03 s cold → 10.30 s warm. This hook does not alter scene-transition code; transition costs were not included in this startup comparison and remain separately unprofiled.
- [x] 2.5 Implement class A compiled-bytecode reuse for desktop Ren'Py. Scene-transition costs remain separately measured; this cache does not claim to fix RPA paging or image decode.
