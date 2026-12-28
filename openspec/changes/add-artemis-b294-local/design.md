## Context

只在本机开发时使用这套独立构建。B294 研发资料的使用和再分发受原始许可约束；能从私有仓库取回不等于获得公开发布许可。B294 不使用原版加载器、历史流式胶水或 compat RPC worker。

## Decisions

1. 在仓库根目录按 [README](../../../README.md) 启动。环境变量 `ONLINE_GAL_ARTEMIS_B294_ZIP` 接受绝对路径或相对仓库根的路径。只有受信任的本机开发环境可以使用。不要经反向代理对外提供开发服务器，也不要将输入放进 `public/`。
2. 在 Vite 开发配置阶段通过 VFS 读取 ZIP 的 `Artemis-B294/dist/standalone/`。由项目固定 `index.html`、`host.js`、`files.js`、`artemis.js` 和 `artemis.wasm` 的大小及 SHA-256。任一失败就不启用。仅在回环地址提供这五个文件，不解压到项目，不提供整包下载、工具或其他版本的 WASM。
3. 复用现有 `artemis` provider，原有显式 legacy 配置优先。B294 额外识别根目录下的 `artemis.data`；已识别为 Artemis 但曾不可用的库记录按当前 provider 判断。关闭实验后恢复既有规则。
4. 每个会话以同源 iframe 隔离 Emscripten 全局变量，画布、输入、帧循环归独立宿主。VFS 枚举目录和大小，读取时按请求返回对应区间。优先挂载 `root.pfs`，按编号追加 `root.pfs.NNN`，不叠加其他备选包。无主包时可使用单包或松散文件。要求来源可列目录并随机读取。
5. 存档写入当前游戏的 WritableStore，以 `artemis-b294/` 区分其他运行时。暂停控制主循环与音频，启动失败、超时或结束时取消读取并移除宿主页。没有平台快照，也不保证与其他 Artemis 存档互通。

## Archive and rollback

独立私有归档中的 6,401 个原始文件已和输入 ZIP 逐字节比对，包括 `openspec/` 下 98 个脚本、图谱、分析记录、源码、依赖和两套构建。若仅有归档仓库的授权检出，可从其归档提交重新打包（输出到新路径，勿覆盖原包）：

```bash
git archive --format=zip --prefix=Artemis-B294/ -o ../Artemis-B294.zip 32a44c7a589ba2b1686ee03568c248c34d68ab1a
```

将环境变量指向新 ZIP 即可；重新打包不要求 ZIP 容器字节一致。取消环境变量并重启开发服务器即可回退，不依赖临时解包目录。

## Risks / Trade-offs

- 独立宿主依赖固定 JS 与 WASM 的配套接口。升级要重新核验全部五个文件和浏览器行为，不能只改一个散列。
- 合成启动和桥接读写只验证接线，不证明真实游戏兼容性、完整媒体播放或存档可用。由用户按项目规则做真实游戏验收。
