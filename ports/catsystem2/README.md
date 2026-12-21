# CatSystem2 Web

online_gal `v0.0.2alpha` ships CatSystem2 as an optional browser runtime from [retrom-project/catsystem2-web v0.11.0](https://github.com/retrom-project/catsystem2-web/tree/e7e02a95a630cb47a3ff76e79060b3304b88a004). The site uses SemVer `0.0.2-alpha`; the separately versioned engine aggregate is `0.1.16`.

## Install and run

From the repository root, fetch the pinned standalone release once:

```sh
npm run fetch:catsystem2
```

The installer checks the archive size and SHA-256, extracts only into `ports/catsystem2/out/`, then checks the SHA-256-pinned file manifest. Start or rebuild the app, open the game library, choose **打开 CatSystem2 游戏**, and select the complete installed game directory. Assets stay on the local device. The runtime checks the upstream engine's native profile and media support; identification alone does not guarantee that a specific game is compatible.

An ordinary development build does not fetch the core. `npm run build:alpha` first runs the pinned installer (a manual `npm run fetch:catsystem2` is optional), and both paths verify the installed release before the app serves it. Without a verified release, the development provider can still identify likely CatSystem2 files but reports itself unavailable. The ONS/KiriKiri Beta build excludes the CatSystem2 launch link and engine bytes.

## Source and notices

`release.mjs` pins release `v0.11.0`, its source commit, archive SHA-256, and `build.json` SHA-256. The installed distribution retains upstream `LICENSE`, `NOTICE.md`, component license files, source modules and the provided vendor source bundles. The app serves those files unchanged under `/engines/catsystem2/v0.11.0/`. See the [repository third-party notices](../../THIRD_PARTY_NOTICES.md) for upstream and component details.

The adapter is in [`packages/engine/core/catsystem2-web`](../../packages/engine/core/catsystem2-web/). It keeps the upstream module tree intact, mounts game files read-only with range reads where available, forwards host input and frame pacing, and encodes upstream checkpoints into the platform save slot. The independent launcher reuses upstream UI and adds a local-directory picker; upstream's development-only `/game.json` path is disabled.

This adapter does not provide or authorize game files. Real-game compatibility and public redistribution of the runtime remain separate acceptance decisions; see [`openspec/changes/add-catsystem2-web/tasks.md`](../../openspec/changes/add-catsystem2-web/tasks.md).
