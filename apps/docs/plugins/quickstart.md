# 开发第一个插件

这个示例制作一个名为 `demo.hello` 的独立网页。安装后，访问 `/__plugins/demo.hello/` 就能看到它。它不切换管理器，不需要游戏文件，也不依赖任何应用框架。

## 1. 准备页面与清单

使用本项目源码中的打包器。在仓库根目录执行以下命令，使用 Node.js 22.12 或更高版本和 pnpm 9.14.2。示例采用 Git Bash 语法；`.test/` 只是本地工作目录，不要提交到主项目。

```bash
pnpm install --frozen-lockfile
pnpm exec tsc -b packages/plugin-system
mkdir -p .test/hello/site
```

新建 `.test/hello/manifest.json`。这是**作者输入**，不要把它改名为 `plugin.json`。省略 `role` 表示这不是管理器。

```json
{
  "id": "demo.hello",
  "name": "你好，Online Gal",
  "version": "1.0.0",
  "apiVersion": 1,
  "provenance": "third-party",
  "description": "一个可单独打开的示例页面"
}
```

再新建 `.test/hello/site/index.html`：

```html
<!doctype html>
<html lang="zh-CN">
  <meta charset="utf-8">
  <title>你好，Online Gal</title>
  <h1>插件已打开</h1>
  <p id="message">未连接内核，当前仅预览页面。</p>
  <script type="module">
    if (navigator.serviceWorker?.controller) {
      const res = await fetch('/__kernel/api/state');
      const state = await res.json();
      if (state.ok) {
        const me = state.plugins.find(p => p.id === 'demo.hello');
        document.querySelector('#message').textContent =
          me ? `已安装 ${me.id} ${me.version}` : '未找到示例插件';
      }
    }
  </script>
</html>
```

其他图片、样式和脚本也放在 `site/` 中，使用 `./icon.svg` 这样的相对路径。`/icon.svg` 指向当前管理器根目录，而不是插件目录。

## 2. 打包并检查产物

```bash
node packages/plugin-system/scripts/pack-plugin.mjs .test/hello/site --manifest .test/hello/manifest.json
```

成功时终端打印 ID、版本、文件数、字节数和内容清单摘要。示例只列出 **1 个**载荷文件，打包器另写两份元数据：

```text
.test/hello/
├── manifest.json          作者输入，不发布
└── site/                  下面三个文件放到发布仓库根目录
    ├── index.html         实际页面
    ├── plugin.json        入口，指向 mf-manifest.json
    └── mf-manifest.json   插件声明和 index.html 的大小、摘要
```

打包器会按内核规则校验清单。修改任何页面、脚本或资源后，必须**重新打包**。如果 Git 会自动转换换行，请确保标签中的字节与打包时一致，例如在发布仓库里固定文本为 LF 后再打包。

## 3. 用公开标签安装

1. 在你自己的独立公开仓库中提交 `site/` **里面的文件**。标签根目录能直接读到 `plugin.json`，不能多套一层 `site/`。只发布准备公开的内容。
2. 为这个提交创建并推送 `release-001` 标签。不需要上传 ZIP 附件。建议用独立的测试站点或浏览器配置文件验证。
3. 在<a href="/__kernel/" target="_blank" rel="noopener">插件系统</a>填入 <code>github:你的用户名/仓库名<span>@</span>release-001</code>（用实际的 GitHub 用户名和仓库名替换中文），点击 **安装**。
4. 在同一站点打开 `/__plugins/demo.hello/`。预期显示「插件已打开」和 `已安装 demo.hello 1.0.0`。若页面能打开但显示预览提示，先确认当前页面受本站 Service Worker 控制。
5. 关闭示例页，回到控制页卸载 `demo.hello`，再次访问应返回 404。无需重置整个站点。

## 下一步

- 想让页面成为整个站点的入口？清单增加 `"role": "manager"`，准备完整根页面并在安装后手动激活。先阅读[信任边界](./index.md)和[保留路径](./package.md)。
- 想让管理器启动一个 Worker？查看[诊断插件的接入方式](./diagnostics.md)。
- 想在宿主中提供服务或接收事件？查看 [PluginHost 最小示例](./host.md)。**不需要**在上面的静态网页里额外调用 `boot`。
