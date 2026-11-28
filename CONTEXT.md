# CONTEXT

- **目标**：C++20+Win32/WebView2 零运行库 AI+人工混用小说写作工具。
- **现状与决策**：v0.2.2 新增顶栏「📋 全局要求」编辑器；`ContextCompiler` 补齐后续场景防抢戏红线与物件按需约束；默认模型切至 `deepseek-flash`；修复乱码并交叉编译安装包/便携版入 `latest/release/`。
- **避坑**：MinGW 须静态链接 `libstdc++`/`winpthread`；安装包兼容 `SGPK`/`SGPR`；密钥 DPAPI 隔离。
- **下一步**：拉取 `latest/` 跑 `sync_storage.py --milestone`，安装 v0.2.2 实测。
