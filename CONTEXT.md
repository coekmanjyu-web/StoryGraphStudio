# CONTEXT

- **目标**：C++20+Win32/WebView2 零运行库 AI+人工小说工具。
- **现状与决策**：v0.2.4 落地原子写盘与 `.storygraph_backups/` 10份备份；撤销栈改单实体增量，选中/编辑改 `selection_changed`/`block_patched`（50万字存7ms）；包入 `latest/release/`。
- **避坑**：MinGW 静链；兼容 `SGPK`/`SGPR`；DPAPI 隔离。
- **下一步**：拉取 `latest/` 跑 `--milestone`，实测 v0.2.4。
