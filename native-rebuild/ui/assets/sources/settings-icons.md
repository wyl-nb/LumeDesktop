# 设置图标来源

本声明覆盖 `application-settings.js` 和 `titlebar.js` 使用的图标，
包括从 `icons.js` 复用的静态路径。核验日期：2026-09-29。
以下历史相对路径均以只读目录 `H:/refactor/history/lume1.0.1/` 为根。

## Font Awesome Free 7.1.0

- 来源包：`@fortawesome/free-solid-svg-icons`，实装版本 **7.1.0**，不是仅依据依赖版本范围推断。
- 作者：The Font Awesome Team / Fonticons, Inc.。
- 包内版权声明：Copyright 2025 Fonticons, Inc.。
- 官方项目：<https://github.com/FortAwesome/Font-Awesome>。
- 官方许可说明：<https://fontawesome.com/license/free>。
- 版本核验文件：`src/vscode-windhawk-ui/node_modules/@fortawesome/free-solid-svg-icons/package.json`。
- 许可核验文件：`src/vscode-windhawk-ui/node_modules/@fortawesome/free-solid-svg-icons/LICENSE.txt`。

包的许可表达式是 `(CC-BY-4.0 AND MIT)`。其 `LICENSE.txt` 按资源类型区分：

| 资源类型 | 许可 | 本模块使用情况 |
| --- | --- | --- |
| SVG 图标及 JS 文件中的图标数据 | Creative Commons Attribution 4.0 International，简称 **CC BY 4.0** | 仅使用下表列出的静态 SVG 路径 |
| 非字体、非图标的库代码 | MIT | 未引入 Font Awesome 运行时 |
| 字体文件 | SIL OFL 1.1 | 未引入 Font Awesome 字体 |

图标许可全文：<https://creativecommons.org/licenses/by/4.0/>。
MIT 许可说明：<https://opensource.org/licenses/MIT>。
SVG 路径即使来自 JS 包，仍属于图标数据，不能因此改记为仅受 MIT 许可覆盖。

### 使用清单

已核对以下图标的路径和 viewBox 尺寸。
只调整了显示尺寸、CSS 颜色、`currentColor` 填充和无障碍 SVG 包装，
没有重绘图标，也没有复制 Font Awesome React 组件或运行时。

| 包导出名 | 标准图标名 | 当前用途 | viewBox 尺寸 |
| --- | --- | --- | --- |
| `faSliders` | `sliders` | 设置侧栏：通用 | 512×512 |
| `faRocket` | `rocket` | 设置侧栏：开机启动 | 512×512 |
| `faInfoCircle`，别名对应 `faCircleInfo` | `circle-info` | 设置侧栏：关于 | 512×512 |
| `faRotate` | `rotate` | 关于：检查更新 | 512×512 |
| `faGear` | `gear` | 标题栏：设置，复用 `icons.js` | 512×512 |
| `faMusic` | `music` | 标题栏：音乐，复用 `icons.js` | 512×512 |

原版实际入口：

- `src/vscode-windhawk-ui/apps/vscode-windhawk-ui/src/app/settings/SettingsWindow.tsx`。
- `third_party/folia-major/upstream/shared/lume-titlebar/titlebar.ts`。

上述图标的署名为 **Font Awesome Free 7.1.0 by Fonticons, Inc.**，
按 **CC BY 4.0** 使用；来源、许可链接及本模块的展示适配已在本文件列明。

## Lume 原版图片

### Lume 标志

`icons.js` 的 `LUME_LOGO` 来自：

`src/vscode-windhawk-ui/apps/vscode-windhawk-ui/src/app/panel/assets/logo-white.svg`

保留原 `path` 和 512×512 viewBox，将白色填充改为 `currentColor`，
用于关于页标志。

### 图片授权边界

Lume 标志不是 Font Awesome 图标，不适用上述 Font Awesome 许可。
在已核对的历史图片及相邻文件中未找到资产级的独立许可声明；
本文件只记录原版来源与适配，不授予新的图片授权，具体授权范围仍需项目权利方确认。

原生窗口按钮的系统字体字形和既有返回箭头不在本 Font Awesome 清单内。
本声明不修改或取代壁纸页面的既有来源文档。

## 随包要求

本文件须保留在安装目录的 `ui/assets/sources/settings-icons.md`。
现有 `native-rebuild/cmake/StageUi.cmake` 与
`native-rebuild/tests/scripts/package-original-pages.ps1` 均允许复制 `assets/sources/*.md`，
`native-rebuild/packaging/LumeSetup.iss` 递归携带暂存的 `ui` 目录。
不需要另改构建规则；分发上述静态图标时须同时保留本来源声明。
