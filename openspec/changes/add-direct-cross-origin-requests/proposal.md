# Proposal

## Why

用户要求资源服务器零改造：不能依赖对方配置 CORS、部署协议、运行代理，也不能让站点代取数据。此前的 WSS 设计需要资源方配合，已由本方案取代。首个需求是在 Edge + ScriptCat 等脚本管理器中按需读取现有 S3 对象。

## What Changes

- 站点只维护一个可选用户脚本 `onlinegal-script`。首项功能 `vfs-fuckcors` 通过 `GM_xmlhttpRequest` 直连对象存储。网页不获得通用网络请求权限。游戏库直链添加和 VFS 连接失败时提供安装或授权提示。
- 支持用户明确提供的 HTTPS 公开对象或预签名 GET 链接，使用单段 Range 探测大小并按需读取，接入现有 VFS 字节源。站点设置页提供安装、检测、连接和指定区间下载。本地开发站和 v0.0.8alpha 主站支持从未压缩的 ZIP 条目按需启动 KRKR。
- 不要求目标开放浏览器 CORS；仍要求对象可读、支持标准区间请求。没有脚本、没有对象权限或无法可靠按需读取时明确失败。首版不管理长期密钥、不列桶、不替换既有来源。

## Capabilities

### New Capabilities

- `direct-cross-origin-requests`：用户授权的 S3 对象直连及 VFS 随机读取。

### Modified Capabilities

无。

## Impact

涉及 `packages/vfs`、主站静态脚本、游戏库、设置页和 KRKR Web 存储适配器。无需站点后端、Service Worker 路由、S3 CORS 规则或额外的目标服务。`@match` 限制为官方站和本地开发站，`@connect *` 允许任意对象存储域名；安装和对象授权均由用户主动完成。
