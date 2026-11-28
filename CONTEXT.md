# CONTEXT

- **目标**：C++20+Win32/WebView2 零运行库 AI+人工小说工具。
- **现状与决策**：v0.2.3 修复 DeepSeek 思考等级（5档+`thinking`/`reasoning_effort`）；`last_reasoning` 随 `project.json` 持久化并可折叠回看（不导出/不占上下文）；包入 `latest/release/`。
- **避坑**：MinGW 静链；兼容 `SGPK`/`SGPR`；DPAPI 隔离。
- **下一步**：拉取 `latest/` 跑 `--milestone`，实测 v0.2.3。
