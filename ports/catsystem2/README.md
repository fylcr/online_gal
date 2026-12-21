# CatSystem2 Web

online_gal `v0.0.2alpha` ships CatSystem2 as an optional browser runtime from [retrom-project/catsystem2-web v0.11.0](https://github.com/retrom-project/catsystem2-web/tree/e7e02a95a630cb47a3ff76e79060b3304b88a004). The site uses SemVer `0.0.2-alpha`; the separately versioned engine aggregate is `0.1.16`.

## Install and run

From the repository root, build the Alpha app and its verified runtime assets:

```sh
npm run build:alpha
```

The installer checks the archive size and SHA-256, extracts only into `ports/catsystem2/out/`, then checks the SHA-256-pinned file manifest. In the Alpha game library choose **添加游戏 → 本地文件夹**, select the complete installed game directory (including the game executable and `.int` archives), then open the detected game card. Assets stay on the local device. The runtime checks the upstream engine's native profile and media support; identification alone does not guarantee that a specific game is compatible.

`npm run fetch:catsystem2 -- path/to/catsystem2-web.tar.gz` optionally preinstalls the exact pinned archive. Only `build:alpha` mounts it and enables the provider. Ordinary development and ONS/KiriKiri Beta builds do not enable CatSystem2.

## Source and notices

`release.mjs` pins release `v0.11.0`, its source commit, archive SHA-256, and `build.json` SHA-256. The installed distribution retains upstream `LICENSE`, `NOTICE.md`, component license files, source modules and the provided vendor source bundles. The app serves those files unchanged under `/engines/catsystem2/v0.11.0/`. See the [repository third-party notices](../../THIRD_PARTY_NOTICES.md) for upstream and component details.

The adapter is in [`packages/engine/core/catsystem2-web`](../../packages/engine/core/catsystem2-web/). It keeps the upstream module tree intact, mounts game files read-only with range reads where available, forwards host input and frame pacing, and encodes upstream checkpoints into the platform save slot. The library and player use the host's normal import and session flow, not the upstream standalone UI or its development-only `/game.json` endpoint.

This adapter does not provide or authorize game files. Real-game compatibility and public redistribution of the runtime remain separate acceptance decisions; see [`openspec/changes/add-catsystem2-web/tasks.md`](../../openspec/changes/add-catsystem2-web/tasks.md).
