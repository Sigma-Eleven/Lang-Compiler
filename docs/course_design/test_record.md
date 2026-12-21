# Lang Compiler 改名后早期验收记录（历史快照）

> 历史归档说明：本文中的 lang 可执行文件、旧 DSL 测试、示例、截图和计数均已
> 被后续 cfront 实现替代，旧 DSL 当前源码也已移除。本文仅保留课程设计过程证据。

> 历史状态说明：第 1–12 节记录项目完成统一改名时的真实验收，其中 51/51、旧循环 TAC、27 条控制流指令和当时截图状态均为**早期阶段历史事实**，不再是当前最终结果。Stage 1–4E 后续整改、当前 134 项统计、Stage 4D/4E 历史执行记录、尚未验证的 GitHub Actions 及待 Stage 5C 重新生成的截图见第 13 节。

## 1. 验收环境

- 日期：2026-12-20
- 项目根目录：`D:\all\编译原理\keshe\lang`
- 系统：Windows
- 生成器：Visual Studio 17 2022，x64
- 编译器：MSVC 19.44.35228.0
- CMake：4.2.0-rc3
- Python：3.14.7
- 项目名称：Lang Compiler
- 可执行文件：`build\bin\Release\lang.exe`

改名前项目备份：

`D:\all\编译原理\keshe\pre-lang-backup-original-20261220-105637`

备份包含 788 个文件、47,565,218 字节，逐文件 SHA-256 对比缺失 0、额外 0、不一致 0。另保留中间命名状态备份：

`D:\all\编译原理\keshe\pre-lang-backup-intermediate-20261220-105830`

## 2. 全新 CMake 配置

命令：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

实际结果：

```text
-- Selecting Windows SDK version 10.0.26100.0 to target Windows 10.0.26300.
-- The CXX compiler identification is MSVC 19.44.35228.0
-- Detecting CXX compiler ABI info
-- Detecting CXX compile features
-- Configuring done (1.9s)
-- Generating done (0.0s)
-- Build files have been written to: D:/all/编译原理/keshe/lang/build
```

退出码：0。

## 3. Release 编译

命令：

```powershell
cmake --build build --config Release --parallel 4
```

实际结果：

```text
ast.cpp
ast_printer.cpp
interpreter.cpp
interpreter_stmt.cpp
ir_generator.cpp
lexer.cpp
main.cpp
parser.cpp
parser_expr.cpp
正在生成代码...
lang.vcxproj -> D:\all\编译原理\keshe\lang\build\bin\Release\lang.exe
```

退出码：0，编译警告 0。

## 4. CTest

命令：

```powershell
ctest --test-dir build -C Release --output-on-failure
```

实际结果：

```text
1/5 Test #1: test_lexer .......................   Passed    0.12 sec
2/5 Test #2: test_parser ......................   Passed    0.13 sec
3/5 Test #3: test_ir ..........................   Passed    0.22 sec
4/5 Test #4: test_cli .........................   Passed    0.14 sec
5/5 Test #5: test_interpreter .................   Passed    0.19 sec

100% tests passed, 0 tests failed out of 5
Total Test time (real) = 0.80 sec
```

## 5. Python 自动化测试

命令：

```powershell
python tests\run_tests.py --exe build\bin\Release\lang.exe --suite all
```

实际结果：

```text
51 tests, 51 passed, 0 failed
```

分布：Lexer 5、Parser 7、IR 15、CLI 11、Interpreter/示例 13。

## 6. 示例与解释器 JSON

11 个 `examples/in/*.gen` 均与 `examples/out/*.json` 做 JSON 语义比较，全部通过。

```powershell
.\build\bin\Release\lang.exe examples\in\e1.gen --pretty
```

实际输出中对象 `name` 字段为 `"Lang"`：

```json
{
  "a": 10,
  "b": 20,
  "c": "Hello",
  "class": "Test",
  "d": true,
  "flag": false,
  "id": 1,
  "name": "Lang",
  "version": 1.0
}
```

```powershell
.\build\bin\Release\lang.exe examples\in\poker.gen | ConvertFrom-Json | Measure-Object
```

实际结果：54 个对象。

## 7. Token 输出

```powershell
.\build\bin\Release\lang.exe --tokens examples\compiler\expression.gen
```

退出码 0。前几行：

```text
LINE 2  KW_NUM         "num"
LINE 2  LPAREN         "("
LINE 2  IDENT          "a"
LINE 2  RPAREN         ")"
LINE 2  LBRACE         "{"
LINE 2  NUMBER         "10"
LINE 2  RBRACE         "}"
```

## 8. AST 输出

```powershell
.\build\bin\Release\lang.exe --ast examples\compiler\expression.gen
```

退出码 0。输出以 `Program` 开头，包含 `DeclStmt`、`Init`、`BinaryExpr op=+` 和右子节点 `BinaryExpr op=*`，准确反映先乘后加的树结构。

## 9. TAC 输出

```powershell
.\build\bin\Release\lang.exe --emit-ir examples\compiler\expression.gen
```

退出码 0：

```text
a = 10
b = 20
t1 = b * 2
t2 = a + t1
c = t2
```

```powershell
.\build\bin\Release\lang.exe --emit-ir examples\compiler\control_flow.gen
```

退出码 0，共 27 条指令，包含 `if/elif/else`、`for`、`break`、`continue`、唯一标签与回跳。测试用 TAC 执行器结果为：

```text
instructions=27 total=18 result=36
```

测试还覆盖负步长、动态步长、零步长和嵌套循环。

## 10. 错误输入与输出文件

```text
lang.exe --emit-ir examples\in\e1.gen
Error: IR generation error (line 12): object construction is not supported by --emit-ir; use the default interpreter mode
exit=1

lang.exe examples\in\missing.gen
Cannot open examples\in\missing.gen
exit=2

lang.exe examples\in\e1.gen --unknown
Argument error: unknown option: --unknown
exit=2

lang.exe examples\in\e1.gen --output
Argument error: --output requires a file path
exit=2
```

输出文件模式：

```powershell
.\build\bin\Release\lang.exe --emit-ir examples\compiler\expression.gen --output build\acceptance-ir.txt
```

退出码 0，提示 `Output saved to build\acceptance-ir.txt`，文件内容为 5 条表达式 TAC 指令。

## 11. 截图重新生成

```powershell
.\tests\render_screenshots.ps1
```

退出码 0。脚本真实调用 `build\bin\Release\lang.exe` 并重新生成、覆盖以下 5 张 PNG：

- `screenshots/01_build_and_ctest.png`：标题 `Lang Compiler - Release build and CTest`，显示 `lang.vcxproj`、`lang.exe` 和 CTest 5/5。
- `screenshots/02_tokens.png`：标题 `Lang Compiler - Lexical analysis (--tokens)`，命令使用 `lang.exe`。
- `screenshots/03_ast.png`：标题 `Lang Compiler - Syntax analysis (--ast)`，显示表达式 AST。
- `screenshots/04_emit_ir.png`：标题 `Lang Compiler - Three-address code (--emit-ir)`，显示控制流 TAC。
- `screenshots/05_json_output.png`：标题 `Lang Compiler - Interpreter JSON mode`，输出 `"name": "Lang"`。

5 张图片均已逐张目视核对，不含旧名称或中间候选名称。

## 12. 验收结论

| 项目 | 结果 |
| --- | --- |
| 全新配置 | 通过 |
| Release 编译 | 通过，0 警告 |
| CTest | 通过，5/5 |
| Python 系统测试 | 通过，51/51 |
| 原有 11 个示例 JSON | 通过，11/11 |
| Token / AST / TAC | 通过 |
| 错误退出码与输出文件 | 通过 |
| 5 张真实运行截图 | 已重新生成并核对 |
| Git commit / remote / push | 未执行 |

## 13. Stage 5B 核对的当前状态

### 13.1 当前测试脚本

- `tests/run_tests.py` 当前静态统计：Lexer 5、Parser 23、IR/循环 53、CLI 11、Interpreter/示例 42，共 **134** 项。
- Interpreter/示例的 42 项包含 31 个静态用例和 11 个动态 JSON 示例；11 个示例已经计入 134，不能额外重复加算。
- `tests/tac_validator.py` 支持当前 TAC 子集，包括 `LOOP_TEST/LOOP_VALUE`；执行器步数上限为 10,000,000，循环候选上限为 100,000。
- 浮点 TAC 候选要求 Python 3.13+ 的 `math.fma`，缺失时明确失败，不退回普通乘加；纯整数路径不依赖 `math.fma`。

### 13.2 后续历史执行记录

- Stage 4D：Python 完整套件 **134/134** 通过。
- Stage 4E：本地使用 Python 3.13.11 验证 Python **134/134**、CTest **5/5**。
- Stage 4D 覆盖缺失 `math.fma` 模拟、纯整数 TAC、FMA 溢出、ULP/次正规数/大尺度边界、浮点恰好 100000 次成功、第 100001 个候选越界正常结束及范围内报上限，并执行 Interpreter/TAC 对照。
- Stage 4E 本地 Release 构建、CTest 和完整 Python 套件均有真实命令记录；CI workflow 已加入 Python 3.13、解释器一致性检查、CTest 和完整 Python 测试，测试位于上传与发布之前。

以上均为先前阶段的历史执行记录，**不是 Stage 5B 文档整改时重新运行的结果**。

### 13.3 尚未验证与待完成

- GitHub Actions 在 Ubuntu、Windows、macOS runner 上的真实运行尚待提交推送后触发，不能标记为 CI 已通过。
- `screenshots/04_emit_ir.png` 仍显示旧循环 TAC，必须在 Stage 5C 用真实程序重新生成；本阶段未修改或删除 PNG。
- `screenshots/01_build_and_ctest.png` 是早期 CTest 截图，最终验收前建议刷新；02 Token、03 AST、05 JSON 仍与当前输出一致。
- `docs/course_design/report.md` 技术内容已按当前源码与阶段历史整改，但姓名、学号、班级、本人实际贡献、指导教师、提交日期和最终人工复核仍需用户本人填写，不能视为已签核定稿。
