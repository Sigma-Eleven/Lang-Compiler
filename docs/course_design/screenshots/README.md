# Lang Compiler 运行结果图片

> 历史归档说明：这些 PNG 是旧 DSL 阶段的运行结果快照。当前源码已移除旧 DSL
> 及 tests/render_screenshots.ps1，图片只作为课程历史材料保留，不能作为当前
> cfront 功能或当前测试数量的证据。

本目录中的 PNG 由 `tests/render_screenshots.ps1` 生成。脚本会实际调用最终可执行文件、捕获命令输出，再把输出渲染为终端风格的图片，不包含手工编造的结果。

生成命令（PowerShell，仓库根目录）：

```powershell
.\tests\render_screenshots.ps1
```

脚本默认使用：

- 可执行文件：`build\bin\Release\lang.exe`
- 构建目录：`build`
- 输出目录：`docs\course_design\screenshots`

## 图片清单

1. `01_build_and_ctest.png`
   - MSVC Release 增量构建
   - CTest 5/5 通过
   - Stage 5B 当前状态：早期 CTest 截图，标题和测试名仍有效；最终验收前建议用当前阶段产物刷新
2. `02_tokens.png`
   - `--tokens examples\compiler\expression.gen`
   - 当前状态：与当前 26 行 Token 输出一致，保留
3. `03_ast.png`
   - `--ast examples\compiler\expression.gen`
   - 当前状态：与当前 14 行 AST 输出一致，保留
4. `04_emit_ir.png`
   - `--emit-ir examples\compiler\control_flow.gen`
   - **当前状态：已过期。图片仍显示旧版 27 行循环 TAC；当前程序发射 32 行并包含 `LOOP_TEST`、`LOOP_VALUE`。必须在 Stage 5C 用真实可执行文件重新生成，不得手工编辑图片。**
5. `05_json_output.png`
   - 默认解释模式 `examples\in\e1.gen --pretty`
   - 当前状态：与当前 JSON 输出一致，输出对象名称字段为 `"Lang"`，保留

如果课程报告要求使用 Windows Terminal 或 IDE 的窗口截图，可在本人电脑重新执行相同命令后再截屏；本目录图片可作为可重复、与本机实际输出一致的结果图。

Stage 5B 只整改 Markdown，没有运行 `render_screenshots.ps1`，没有覆盖、删除或编辑任何 PNG。Stage 5C 完成 `04_emit_ir.png` 的真实重生成后，应同步核对报告和测试记录中的截图说明。
