# StoryGraph Studio v0.2.4

基于 **C++20 核心引擎 + Win32 / Edge WebView2 原生桌面端** 的本地优先、图谱驱动型 AI 长篇小说创作桌面软件（免装 Qt、Release 静态链接 CRT 免装 VC++ 运行库，开箱即用）。

## 开箱即用分发包

在仓库根目录 `release\` 下提供两个直接可用的交付物：
- **`StoryGraphStudio_Setup_v0.2.4_x64.exe`**：单文件 Windows 安装向导（支持自定义安装路径、创建桌面/开始菜单快捷方式、系统“应用和功能”卸载，默认安装到当前用户目录免管理员权限，卸载时完整保留小说工作区）。
- **`StoryGraphStudio_v0.2.4_x64_Portable.zip`**：绿色便携版压缩包，解压后双击 `StoryGraphStudio.exe` 即可运行。

> 运行环境要求：Windows 10/11 (x64)，内置或安装 **Microsoft Edge WebView2 Runtime**（Win11 与新版 Win10 已自带）。

## 核心特性（v0.2.4 安全与性能升级）

- **原子写盘防断电毁稿 & 自动备份轮转（v0.2.4 新增）**：工程保存、应用配置与流量统计全面改为「临时文件 + `FlushFileBuffers`/`fsync` + `MoveFileExW` 原子替换」；每次保存前自动在 `.storygraph_backups/` 留存最近 10 份滚动快照（60 秒节流），杜绝断电/崩溃截断毁稿。
- **长篇性能优化：增量撤销栈 + 增量状态同步（v0.2.4 新增）**：编辑、拖拽故事块/人物/地点/连线改用 O(1) 单实体增量撤销快照（不再每步深拷贝整本小说）；点击切换故事块、进入子层级与块编辑改用 `selection_changed` / `block_patched` 轻量增量同步，百章 50 万字长篇依然流畅。

- **DeepSeek 思考等级完整适配（v0.2.3 新增）**：为 `deepseek-flash`、`deepseek-v4-pro`、`deepseek-chat` 等模型启用顶栏与设置弹窗思考等级切换（自动/关闭/低/高/极高），请求体按官方规范精准发送 `thinking` 与 `reasoning_effort` 参数，并在关闭思考时保留 `temperature`、思考模式下自动保障探测 `max_tokens` 下限。

- **独立「📋 全局要求」编辑器（v0.2.2 新增）**：顶栏一键打开全局写作要求与铁律编辑弹窗，内置常用网文规则快捷标签与实时 Token 估算，写入 `project.json` 并自动注入所有 AI 续写、改写与讨论的稳定缓存前缀。
- **防跨场景抢戏边界 & 物件按需触发（v0.2.2 优化）**：`ContextCompiler` 编译子场景时自动注入后续兄弟子块作为「剧情边界红线」，防止 AI 提前剧透或透支后续高潮；关联物件增加按需出场约束，并全面切换 DeepSeek 默认模型至 `deepseek-flash`。

- **无限层级嵌套故事块与语义缩放画布**：章节大块 -> 场景子块 -> 任意层级子块；支持多色自由贝塞尔连线、悬停线名与放大 ≥130% 自动定位。
- **AI + 人工双轨混用写作工作台**：新增独立大屏 **「✍️ 人工撰写」** 视图（含专注手写模式）与 **「✍ 人工总结编写区」**，支持人工优先 / AI 优先 / 人工+AI 拼合策略、AI 永不自动覆盖手写正文与总结、AI 紧贴人工正文结尾续写、划词局部 AI 改写以及 AI↔人工一键互导。
- **SSE 流式写作 + 一键停止 + 非破坏性 Diff 对比**：原生支持 Gemini / Claude / DeepSeek / Qwen / OpenAI / Ollama 实时流式输出与 `⏹ 停止生成`（自动 429/瞬断重试）；非空白块重写与局部改写先进入候选稿 Diff 对比面板，由作者决定采纳、追加或放弃。
- **划词局部改写 / 扩写 / 润色**：在正文编辑器内划选任意片段，一键触发扩写细节、润色文风、精简节奏、重写或自定义要求改写。
- **真预算裁剪、前文衔接与缓存优化（ContextCompiler）**：
  - 真实执行 `max_context_tokens` 预算上限（按近优先原则淘汰最远历史块）；
  - 默认自动附带紧邻前一块末尾原文（可配字数，保证场景切换文风与动作连贯）；
  - 拆分可缓存稳定背景前缀（自动适配 Claude `cache_control: ephemeral` 与通用前缀缓存）；
  - AI 对话上下文按选中块关联度与预算智能裁剪，百章长篇不线性膨胀；
  - 支持为「自动回写简述」单独指定轻量快模型（始终关闭思考模式）。
- **长篇刚需：全局全文检索 & 撤销重做栈**：`Ctrl+Shift+F` 跨全部块（标题/Prompt/简述/正文）、人物、地点全文高亮检索并直接跳转聚焦；`Ctrl+Z` / `Ctrl+Y` 支持最多 60 步编辑、拖拽、删改与 AI 动作撤销/重做。
- **物件设定及其他设定编辑（新增）**：独立「🧰 物件与设定」双栏工作台，支持记录特殊物件的核心功能、持有者（关联人物 + 流转/状态备注）、所在地点与详细设定，以及规则/势力/体系等其他世界观设定；支持故事块绑定与按参与人物持有者自动注入 AI 上下文、全局检索、AI 讨论自动创建及 Markdown 附录导出。
- **人物关系链 / 地点 2D 版图 / 多模型 Token 流量计 / Git 多结局分支**：本机凭据通过 Windows DPAPI (`CryptProtectData`) 加密保存，绝不写入 Git 仓库；支持导出 Markdown 与纯文本 `.txt`。

## Visual Studio 2022 编译与重新打包

1. 在 Visual Studio 2022 中选择 **“打开本地文件夹”**，直接打开内层目录 `StoryGraphStudio_v0.1\StoryGraphStudio`。
2. 选择顶栏 **生成 -> 全部生成**，启动项选 **`StoryGraphStudio.exe`**。
3. 一键重新生成安装包与便携版：
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File .\package.ps1
   ```
4. 命令行测试：
   ```powershell
   ctest --test-dir out\build\x64-release --output-on-failure
   ```
