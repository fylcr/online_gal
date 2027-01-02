# 发布与验证

写独立工具页的开发者只需要第一节。**第三方发布不需要修改本站注册表、构建站点或申请官方签名。** 后续章节供维护管理器、站点或验收工具的开发者使用。

## 用 GitHub 标签发布第三方包

先完成[示例打包](./quickstart.md)。在独立的发布仓库中，把 `plugin.json`、`mf-manifest.json` 和清单列出的所有文件放到正确的相对路径。检查 Git 的换行转换、构建后处理和忽略规则，确保检出的内容与打包时一致。以首次发布为例，在已配置远端的**示例发布仓库**执行：

```bash
git add -- index.html plugin.json mf-manifest.json
git commit -m "Release demo.hello 1.0.0"
git push origin HEAD
git tag release-001
git push origin refs/tags/release-001
```

用实际的所有者和仓库名替换 `owner/repo`，确认不登录也能读取：

```text
https://raw.githubusercontent.com/owner/repo/refs/tags/release-001/plugin.json
```

给用户的安装来源是 **<code>github:owner/repo<span>@</span>release-001</code>**。内核访问这个标签下的原始文件，不读取分支、Release 附件、子目录或 npm 包。标签只用 ASCII 字母、数字和 `._+-`，长度 1–128，不允许单独的 `.`、`..` 或含 `/` 的标签。GitHub 本身也必须接受该名称。

升级时保留 `id`、仓库和旧标签，修改 `manifest.version`，重建清单并推送新标签。清单的 `version` 与标签是两个字段；建议保持一一对应。**不要移动旧标签**，否则已安装版本可能在首次请求延迟文件时读到不同的字节。用户手动安装新来源后，在[控制页](./usage.md)核对版本，分别打开入口和至少一个延迟文件。回退则重新安装原标签。

## 官方包如何进入站点

这里有三个不同的发布结果：**源码已推送、官方制品已发布、线上注册表已切换**。只有第三步完成，新用户才能从该站点装到新包。以当前 Alpha 管理器为例：

1. **构建管理器。** `apps/app` 在构建前生成 `apps/docs` 的静态页面，文档随 `online-gal.manager` 一起分发。`.github/workflows/build-manager-plugin.yml` 在 `task/alpha-plugin-*` 分支做预检，与当前 Alpha 版本匹配的 `manager-v…-alpha-r…` 标签触发正式制品构建，同时生成 `online-gal.diagnostics`。管理器包版本包括文件列表摘要的前 12 位，站点显示版本不必随每次修订变化。
2. **核对制品。** 对单个归档执行 `node packages/plugin-system/scripts/manager-artifact.mjs --verify <管理器归档>`。对照 Release 资产及同名 `.json`，核对 `releaseTag`、`sourceSha`、`asset`、`archiveSha256`、`manifestSha256`、版本和引擎清单。归档摘要校验下载的压缩包；清单摘要校验 `mf-manifest.json` 原始字节，二者不同。
3. **固定引用。** `packages/plugin-system/alpha-channel.lock.json` 记录本次管理器、诊断插件及各引擎的发布输入。只改源码或推送标签不会改变这个锁。保持同一批制品通过频道检查，再合入站点部署分支。
4. **装配、签名、分发。** 已初始化的 Pages 项目执行 `npm run build:pages`，按配置的频道锁下载并核对归档，在 `dist/site` 中生成内核、注册表与签名包。未初始化的站点会走初始化页，不能把它当成正式装配结果。不要直接编辑部署目录里的 HTML 或清单。

注册表位于 `/registry/index.json`。正式条目在 `plugins[id]`，预览条目在 `channels.alpha.plugins[id]` 或 `channels.beta.plugins[id]`。`path` 是相对 `/registry/` 的目录，形如 `p/<id>/<16 位目录标识>/`，由入口、内容清单和证明的字节共同确定。请读注册表，不要用包版本或清单摘要自己拼目录。频道选择、手动固定和更新行为见[内核 API](./api.md)。

## 来源证明与完整性

- **文件完整性**：内核按 `files` 中的字节数和 SHA-256 校验文件。打包后再压缩代码、改换行、重写路径，都可能使校验失败。普通文件在安装时校验，延迟文件在首次读取时校验。
- **官方身份**：内核核对注册表摘要、插件 ID、版本和来源。正式签名包使用 [format 2](./package.md) 入口，指向 `mf-manifest.json` 和 `plugin.bundle.json`。当前证明验证实现为 micro-CA，核对签发身份、有效期、透明日志记录及清单签名。GitHub 标签包不因此获得官方身份。
- **站点信任**：启用验签的内核通过 DNS over HTTPS 查询 `_trust.<站点域名>`。有效响应必须一致，至少一个经 DNSSEC 认证。已收到的无效或冲突记录不是普通断网，不能通过重复安装或改写声明解决。
- **网络异常**：没有可用信任缓存且解析服务均不可达时，受限模式只允许安装本站正式包，标记为 `unverified`。此时不能新装第三方包或生产预览包。`attestation` 缺失不等于 `verified`；已安装项目也不等于每次打开都重新验签。

## 发布验收接口

仓库内工具可从 `@online-gal/plugin-system/release-check` 导入以下接口。`ReleaseTrust` 是站点预先确认的公开信任信息 `{ host, salt, hash }`，`host` 只写主机名。不要从待验包推断并信任它自己的身份。

| 方法 | 用途 |
| --- | --- |
| `verifyOfficialRelease(candidate)` | 在候选主域的 HTTPS 站点按预期策略验证所有官方包，成功返回 `VerifiedOfficialPackage[]`。不核对现场 DNS。 |
| `verifyOfficialReleaseAt(candidate, origin)` | 对明确的 HTTPS 部署地址做同样的包校验，用于切换前预检。不能替代主域验收。 |
| `verifyReleaseInServiceWorker(candidate)` | 在候选 HTTPS 主域注册或更新根 SW，发送 `online-gal:verify-release`。要求新读取的 DNS 信任记录与候选匹配，然后验证官方包，返回 `ReleaseAcceptance`。 |
| `checkReleaseFromWorker(candidate, origin, fetcher)` | SW 内部实现，供内核和测试注入请求函数。普通页面使用上一项。 |

```ts
import { verifyReleaseInServiceWorker, type ReleaseTrust } from '@online-gal/plugin-system/release-check'

async function checkSite(expected: ReleaseTrust) {
  const result = await verifyReleaseInServiceWorker(expected)
  if (!result.ok) throw new Error(`${result.error?.stage}: ${result.error?.message}`)
  return result.packages.map(({ id, version, channel, digest }) =>
    ({ id, version, channel: channel ?? 'stable', digest }))
}
```

`error.stage` 为 `doh` 时查域名和 DNS 信任记录，`packages` 时查注册表、入口、清单和证明。注册、超时等失败可能直接抛错。验签成功不表示所有延迟文件都已下载，也不代表游戏经过实测。

## 上线检查与回退

1. 比对 `/.well-known/online-gal-deployment.json` 的 `commit` 与目标部署提交。它通常**不同于**管理器制品的 `sourceSha`。核对主域注册表的版本、频道和 `digest` 与锁文件一致。
2. 从全新浏览器环境验证首访、`/__kernel/`、管理器首页和一个深链接。用 `GET /__kernel/api/state` 确认实际启用的版本与证明状态。再用已有安装测试更新，在新标签页确认结果。
3. 若新制品有误，保留故障版本和部署证据，恢复上一份已验证的频道锁并按同一流程重新装配、验签和复核。不要覆盖旧标签、降级验签或要求玩家清空站点数据。手动固定预览版的用户需要重新选择频道。
