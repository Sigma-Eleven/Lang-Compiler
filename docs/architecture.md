# Lang Compiler / cfront 系统架构

Lang Compiler 当前唯一维护的编译器是 `cfront`，一个使用 C++17 实现的 C 语言子集
编译器。旧 DSL 编译器和解释器已从当前源码、构建与测试体系移除。

## 生产编译链

```text
UTF-8 C subset source
  -> Lexer
  -> Parser
  -> AST
  -> Semantic Analyzer
  -> Typed Semantic Model
  -> TAC Generator
  -> IR Verifier
  -> TAC Printer
  -> canonical TAC text
```

该链路只生成规范化 TAC 文本，不生成汇编或机器码，也不执行 TAC。当前没有生产
TAC VM。

## 库与目标

| 目标 | 源文件 | 职责 |
| --- | --- | --- |
| `cfront_lexer` | `src/cfront/diagnostic.cpp`、`lexer.cpp`、`token.cpp` | UTF-8 词法分析、Token 与诊断 |
| `cfront_ast_parser` | `src/cfront/ast.cpp`、`parser.cpp` | AST 与递归下降语法分析 |
| `cfront_semantic` | `semantic_types.cpp`、`symbol_table.cpp`、`semantic_model.cpp`、`semantic_analyzer.cpp`、`semantic_expression.cpp` | 类型、作用域、语义诊断、数组预算与静态越界分析 |
| `cfront_tac_types` | `src/cfront/tac_types.cpp` | TAC 类型、符号、操作数和指令数据结构 |
| `cfront_tac_generator` | `src/cfront/tac_generator*.cpp` | 函数、语句、表达式和数组 TAC 生成 |
| `cfront_ir_verifier` | `src/cfront/ir_verifier.cpp` | TAC schema、Temp、CFG、数组 metadata、预算和初始化 must-analysis |
| `cfront_tac_printer` | `src/cfront/tac_printer.cpp` | 仅消费 `VerifiedTacProgram` 并打印规范 TAC |
| `cfront` | `src/cfront/cfront_main.cpp` | 独立 CLI、输入输出安全和退出码 |

模块依赖方向为：

```text
cfront_lexer
  -> cfront_ast_parser
  -> cfront_semantic
  -> cfront_tac_types
  -> cfront_tac_generator
  -> cfront_ir_verifier
  -> cfront_tac_printer
  -> cfront
```

## v1.0 Core

v1.0 Core 包含：

- `int`、`float`、`char`、`void` 标量类型。
- 全局和局部变量、函数原型/定义、调用和递归。
- 算术、比较、逻辑、赋值、CAST、短路和流程控制。
- 类型化 TAC、IR Verifier、TAC Printer 和独立 CLI。

完整结构、打印格式和运行时抽象机边界见
[TAC v1.0 Core 冻结契约](cfront/tac-v1.0-core.md)。

## v1.1 一维定长数组

v1.1 在 v1.0 Core 上增加：

- `int`、`float`、`char` 元素的一维定长数组，长度 `1..65536`。
- 全局数组 8 MiB、每函数局部数组 1 MiB 的独立预算检查。
- `ARRAY_ZERO`、`ARRAY_LOAD`、`ARRAY_STORE` 专用指令。
- 静态可确定越界在语义分析阶段拒绝；动态越界属于测试参考解释器的
  `ARRAY_INDEX_OUT_OF_BOUNDS` trap。
- IR Verifier 入口可达前驱交集的局部数组初始化 must-analysis。

完整约束见 [TAC v1.1 数组扩展契约](cfront/tac-v1.1-arrays.md)。该契约是 v1.0
Core 的受控扩展，不覆盖原契约。

## 测试专用参考解释器

`tests/cfront_array_test_vm.py` 是 test-only reference interpreter：

- 只位于测试目录，不链接进生产库或 `cfront`。
- 解析 TAC Printer 的规范文本并执行 v1.0 九种指令及三种数组指令。
- 使用显式调用帧，不支持的生产运行时语义明确报框架错误。
- 区分测试框架错误 `TacVmError` 与抽象机运行 trap `TacTrap`。
- float 数组槽和 float Temp 保存 binary64 uint64 原始位模式。

它不是生产 TAC VM，也不改变 CLI 只输出 TAC、不执行 TAC 的边界。

## 测试架构

- cfront C++ 测试通过真实库 API、CLI 和结构化 TAC 输入验证各模块。
- `cfront_cli_tests.py` 启动当前构建的真实 `cfront` 进程。
- `cfront_v1_core_tests.py` 通过 CLI 检查 v1.0 语义、诊断和 TAC/CFG。
- `cfront_array_vm_tests.py` 直接验证测试 VM 契约。
- `cfront_array_e2e_tests.py` 执行真实
  `C -> cfront -> canonical TAC -> test VM` 链路。

测试命令和计数见 [testing.md](testing.md)。

## 历史归档

原 LuduScript 和旧 DSL 的课程设计过程记录位于 `docs/course_design/`。这些文件
只保存历史来源，其中旧命令、旧目标和测试数量不对应当前项目。
