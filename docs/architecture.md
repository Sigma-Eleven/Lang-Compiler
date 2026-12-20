# Lang Compiler 系统架构

Lang Compiler 是一个基于 C++17 的轻量级 DSL 编译器与解释器（Lightweight DSL Compiler and Interpreter）。

## 设计目标

改造遵循以下边界：

1. 继续使用 C++17，不引入编译器运行时第三方依赖。
2. 保留原 Lexer、Parser、AST、Interpreter 和 JSON 输出。
3. 中间代码模块与解释执行模块相互独立，均只消费 AST。
4. 命令行模式互斥，失败时返回非零退出码。
5. 对尚未支持 IR 的 AST 节点明确报错，不静默忽略。
6. 活动代码使用统一的 `namespace lang`，第三方 JSON 库和历史参考实现不纳入该命名空间。

## 模块关系

```text
                    +-------------------+
  .gen source ----> |      Lexer        | -- --tokens --> Token stream
                    +---------+---------+
                              |
                              v
                    +-------------------+
                    |      Parser       | --> Parse/Lexical errors
                    +---------+---------+
                              |
                              v
                    +-------------------+
                    |        AST        |
                    +----+----+----+----+
                         |    |    |
             +-----------+    |    +-------------+
             |                |                  |
             v                v                  v
      +--------------+  +-------------+  +-------------------+
      | AstPrinter   |  | Interpreter |  | IrGenerator       |
      | (--ast)      |  | (default)   |  | (--emit-ir)       |
      +--------------+  +------+------+  +---------+---------+
                               |                   |
                               v                   v
                          JSON output           TAC output
```

## 源文件职责

| 文件 | 职责 |
| --- | --- |
| `include/lexer.h`、`src/lexer.cpp` | 字符扫描、Token 定义、Token 类型名称、词法诊断 |
| `include/parser.h`、`src/parser.cpp` | 语句与声明解析、赋值前瞻、语法错误 |
| `src/parser_expr.cpp` | 表达式优先级递归下降、Primary、调用和成员访问语法 |
| `include/ast.h`、`src/ast.cpp` | AST 节点定义与构造 |
| `include/ast_printer.h`、`src/ast_printer.cpp` | AST 文本树打印 |
| `include/interpreter.h`、`src/interpreter.cpp` | 值系统、环境、表达式求值 |
| `src/interpreter_stmt.cpp` | 语句执行、作用域、对象和 JSON 输出 |
| `include/ir_generator.h`、`src/ir_generator.cpp` | TAC 数据结构、表达式与语句翻译 |
| `src/main.cpp` | 参数解析、模式分派、文件读写、退出码 |
| `tests/run_tests.py` | 端到端分类测试 |
| `tests/tac_validator.py` | 测试用 TAC 结构验证与执行器 |

`src/legacy/reference_compiler.cpp` 是原 LuduScript 项目的遗留参考实现，保留用于来源说明，不在 CMake 编译目标或 `namespace lang` 内。

## 数据流

### Token 模式

```text
source -> Lexer::nextToken() repeatedly -> formatToken() -> stdout/file
```

遇到 `UNKNOWN` 时输出已扫描 Token 与 `Lexical error`，退出码为 1。该模式不创建 Parser。

### AST 模式

```text
source -> Lexer -> Parser -> Program AST -> printAst() -> stdout/file
```

该模式验证词法与语法，但不执行程序。

### IR 模式

```text
source -> Lexer -> Parser -> Program AST -> IrGenerator -> IrProgram -> TAC
```

`IrProgram` 保存结构化 `TacInstruction` 列表，并通过 `toString()` 输出可打印文本。当前命令行输出文本形式。

`IrGenerator` 与 `Interpreter` 是消费 AST 的两条独立路径：IR 路径只生成 TAC，不执行程序；默认解释路径直接遍历 AST 执行并产生 JSON，不读取或执行 TAC。当前项目没有把 TAC 转换为汇编或机器码的后端。

### 默认解释模式

```text
source -> Lexer -> Parser -> Program AST -> Interpreter -> JSON
```

对象、原有示例以及初始化块、条件、循环和流程语句继续由该路径处理。

## 模式隔离

`src/main.cpp` 中的 `Mode` 只有四个值：

- `INTERPRET`
- `TOKENS`
- `AST`
- `IR`

`--tokens`、`--ast`、`--emit-ir` 任一出现后设置 `modeSpecified`；再出现第二个分析模式会抛出参数错误。`--pretty` 只允许默认解释模式；`--output/-o` 可用于所有模式。

各模式只调用自己需要的模块，因此：

- `--tokens` 不会因语法错误失败。
- `--ast` 不会执行程序或触发运行时错误。
- `--emit-ir` 不会执行 Interpreter。
- 默认模式不会生成 Token、AST 或 IR 文本。

## 错误处理与退出码

| 退出码 | 含义 | 示例 |
| --- | --- | --- |
| 0 | 成功 | 任意合法模式 |
| 1 | 词法、语法、IR 或运行错误 | `Parse error`、`IR generation error` |
| 2 | 参数或输入文件错误 | 未知选项、缺少输入文件、`Cannot open` |
| 3 | 输出文件错误 | 目标路径不可写 |

所有编译错误都写入标准错误；正常分析结果写入标准输出或 `--output` 文件。

## 解释器作用域

对象内部的名称解析优先级为：

1. 非全局变量栈项，例如当前 `for` 的迭代变量。
2. 当前对象已经声明的字段。
3. 全局变量。
4. 对象中仍未解析的名称按原有兼容行为作为字符串字段名处理。

对象内赋值遵循相同优先级：若目标是非全局栈变量则更新它；否则更新或创建当前对象字段。该规则使 `e1/e2/e3` 等示例的对象字段行为一致。

## IR 边界

IR 生成器当前支持：

- 基本字面量和变量引用。
- 一元、算术、比较、逻辑运算。
- 变量声明、默认值、赋值、初始化块。
- `if/elif/else`。
- `for` 的 1 至 3 参数形式、整数和浮点参数、正负及动态步长。
- `break`、`continue` 及其执行块。

循环由项目自定义的高层指令 `result = LOOP_TEST start end step index` 和 `result = LOOP_VALUE start end step index` 表示。`LOOP_TEST` 根据快照参数和迭代索引判断候选值是否有效，`LOOP_VALUE` 计算当前候选值；它们不是标准 TAC 或目标机器指令，语义由解释器规则和测试用 TAC 执行器按同一算法实现。

浮点循环采用严格 IEEE-754 binary64 语义：全整数且安全范围内走整数路径，任一浮点参数则提升为 double；候选值使用 FMA，不使用 ULP 容差，严格检查方向进展和边界。零步长、参数或候选非有限、无进展、整数越界以及范围内仍有第 100001 个候选时均产生明确错误。`start/end/step` 在进入循环时按源码顺序各求值一次并保存快照。

IR 生成器明确拒绝：

- `ObjStmt`
- `CallExpr`
- `AccessExpr`
- 未知 AST 节点
- 循环外 `break`/`continue`

拒绝时抛出 `IrError`，消息包含源码行号，命令行返回 1。

当前没有优化器、SSA、静态类型检查、类型标注、数组表示或目标代码生成；IR 的终点是文本 TAC 和仅供测试的验证/执行工具，不是完整传统编译器的机器码后端。

## 测试架构

测试不直接链接内部类，而是像用户一样调用编译后的 `lang`：

```text
CTest
  -> Python 3.13+ tests/run_tests.py
       -> subprocess(lang mode ...)
       -> compare JSON / text / exit code
       -> tac_validator.py validates and executes emitted TAC
```

`tac_validator.py` 不参与编译流程，只用于验证生成指令的结构并解释执行当前支持的 TAC 子集。浮点候选必须使用 Python 3.13+ 的 `math.fma`，缺失时会明确报错；它不是正式目标代码后端。
