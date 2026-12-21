# Lang Compiler 测试说明

当前项目只维护 `cfront`。旧 DSL 编译器、解释器及其 Python 测试已移除。

## 测试体系

测试使用 Python 3.13+ 标准库及 C++17，不依赖 pytest 等第三方 Python 包。
编译器本体只需要 C++17 和 CMake；Python 仅用于构建后的自动化测试。

测试通过真实子进程或公共库 API 检查：

- 进程退出码、stdout、stderr 和输出文件。
- 词法、语法、语义诊断及 SourceSpan。
- TAC 指令、Symbol、Temp、基本块、CFG 与数组初始化 must-analysis。
- TAC Printer 完整 Golden 文本和 v1.0 逐字节兼容。
- 真实 C 子集源程序到规范 TAC 的端到端链路。
- 测试 VM 的数组存储、调用帧、动态越界 trap 和 float 原始位模式。

## 环境

- CMake 3.16+。
- 支持 C++17 的编译器。
- Python 3.13+（仅运行 Python 测试时需要）。

CMake 找到 Python 后会把 11 个 cfront C++ 测试程序、数组 VM 单元测试和数组
真实 E2E 注册到 CTest。另创建 `cfront_cli_tests` 与 `cfront_v1_core_tests`
自定义目标。

## 构建

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
```

Windows Release 生成：

```text
build\bin\Release\cfront.exe
```

## CTest：13 项

```powershell
ctest --test-dir build -C Release --output-on-failure
```

13 项包括：

1. `test_cfront_lexer`
2. `test_cfront_parser`
3. `test_cfront_semantic`
4. `test_cfront_tac_types`
5. `test_cfront_tac_generator`
6. `test_cfront_tac_array`
7. `test_cfront_tac_expression`
8. `test_cfront_tac_body`
9. `test_cfront_tac_loop`
10. `test_cfront_ir_verifier`
11. `test_cfront_tac_printer`
12. `test_cfront_array_vm`
13. `test_cfront_array_e2e`

## cfront C++ 测试：165 项

11 个测试程序及其当前用例数：

| 测试程序 | 数量 | 范围 |
| --- | ---: | --- |
| `cfront_lexer_tests` | 17 | Token、诊断、UTF-8 与边界 |
| `cfront_parser_tests` | 19 | v1.0 语法与数组 AST/Parser |
| `cfront_semantic_tests` | 19 | 类型、作用域、数组预算和静态诊断 |
| `cfront_tac_types_tests` | 9 | TAC 数据结构和 binary64 位模式 |
| `cfront_tac_generator_tests` | 17 | 标量表达式、调用和函数生成 |
| `cfront_tac_array_tests` | 6 | 数组元数据、ZERO/LOAD/STORE 和求值顺序 |
| `cfront_tac_expression_tests` | 23 | 表达式、短路和 CAST |
| `cfront_tac_body_tests` | 12 | 声明、控制流和函数体 |
| `cfront_tac_loop_tests` | 14 | while/do/for、循环控制和 CFG |
| `cfront_ir_verifier_tests` | 18 | schema、CFG、Temp、数组预算与 must-analysis |
| `cfront_tac_printer_tests` | 11 | v1.0 与 v1.1 完整 Golden |
| 合计 | **165** | |

也可直接运行 `build\tests\Release\cfront_*_tests.exe`。

## cfront CLI：15 项

`tests/cfront_cli_tests.py` 启动当前构建的真实 `cfront` 进程，覆盖帮助、成功
编译、stdout 与 `-o` 一致性、参数错误、输入/输出错误、诊断、失败时不覆盖
已有输出和 UTF-8 输入。

```powershell
cmake --build build --config Release --target cfront_cli_tests
```

等价命令：

```powershell
python -B tests\cfront_cli_tests.py --exe build\bin\Release\cfront.exe
```

## v1.0 Core E2E：7 项

`tests/cfront_v1_core_tests.py` 使用真实 `cfront` 子进程，覆盖混合算术与转换、
递归、作用域、全局初始化、赋值表达式、数值边界、嵌套控制流/短路 CFG 和错误
诊断矩阵。

```powershell
cmake --build build --config Release --target cfront_v1_core_tests
```

等价命令：

```powershell
python -B tests\cfront_v1_core_tests.py --exe build\bin\Release\cfront.exe
```

## v1.1 数组测试 VM：14 项

`tests/cfront_array_vm_tests.py` 测试 `tests/cfront_array_test_vm.py`：

- 全局/局部 int、float、char 数组与 ZERO。
- 多函数和递归调用帧隔离。
- 动态、char 转换和边界下标。
- 负下标、等于长度和大于长度的 LOAD/STORE trap。
- 失败 LOAD 不定义 Temp、失败 STORE 不写数组。
- RHS 副作用保留和 Trap 后停止执行。
- 正零、负零、次正规数和 NaN payload 位模式传递。
- TAC 格式错误、未初始化数组、步骤上限及 v1.0 标量运行时错误。

```powershell
python -B tests\cfront_array_vm_tests.py
```

该 VM 明确为 test-only reference interpreter，不是生产运行时。

## v1.1 数组真实 E2E：12 项

`tests/cfront_array_e2e_tests.py` 从真实 `.c` 文件启动当前 `cfront.exe`，再将
规范 TAC 交给测试 VM 执行，覆盖：

- 全局和局部数组。
- 递归调用隔离。
- if/else、while、do-while、for、break 和 continue。
- 多类型数组与 char 下标。
- 函数调用传递数组元素和短路跳过越界数组访问。
- 动态 LOAD/STORE 越界 trap。
- RHS 副作用后越界 STORE。
- 合法首尾下标。
- for 初始化一次与循环体数组每轮重新 ZERO。
- 循环递增导致的首次越界。

```powershell
python -B tests\cfront_array_e2e_tests.py --exe build\bin\Release\cfront.exe
```

## 本地最终基线

- cfront C++：**165/165**。
- CTest：**13/13**。
- cfront CLI：**15/15**。
- v1.0 Core E2E：**7/7**。
- 数组 VM：**14/14**。
- 数组真实 E2E：**12/12**。

这些结果来自本地最终回归。远端 CI 状态必须以对应提交的 GitHub Actions 记录
为准，不能由本地结果推断。

## CI 配置

GitHub Actions 在 `windows-2022`、`ubuntu-latest`、`macos-latest` 上执行：

- Release 构建。
- CTest 13 项。
- `cfront_cli_tests.py`。
- `cfront_v1_core_tests.py`。
- cfront 可执行文件上传。

仓库已有三平台全部成功的历史记录是 v1.0 Core 提交 `a8b0081` 的 CI Run
`50791163291`。后续 v1.1 与清理提交的远端结果应以各自 Actions Run 为准。
