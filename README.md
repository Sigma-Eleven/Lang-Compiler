# Lang Compiler

**Lightweight DSL Compiler and Interpreter**

Lang Compiler 是一个基于 C++17 实现的轻量级领域特定语言（DSL）编译器与解释器。项目实现了从源代码词法分析、语法分析、抽象语法树（AST）构建，到程序解释执行和三地址码（TAC）中间表示生成的语言处理流程，并提供 AST 可视化及多模式命令行接口，涵盖了编译器前端、中间表示生成与解释执行等核心环节。

原始项目：<https://github.com/Sigma-Eleven/LuduScript>。Lang Compiler 在原项目已有的 Lexer、Parser、AST、Interpreter 和 JSON 输出基础上完成课程设计改造，并统一更名为 Lang。

## 功能概览

- 词法分析：关键字、标识符、整数、浮点数、字符串、注释、运算符和界符；记录行号并报告非法字符、未闭合字符串。
- 语法分析：保留递归下降 Parser 和原有优先级；支持声明、赋值、表达式、`if/elif/else`、`for`、对象和流程语句。
- AST：保留原有节点结构，新增文本树输出。
- 中间代码：独立 `IrGenerator` 将 AST 编译为三地址码，支持算术、比较、逻辑、一元运算、初始化块、分支、循环、`break`、`continue`。
- 解释执行：默认模式直接由 Interpreter 遍历 AST 并输出 JSON，不执行 TAC。
- 测试：5 类 CTest 系统测试；当前 Python 脚本共 134 个用例，包含 TAC 结构校验、测试用 TAC 执行器和浮点循环边界验证。

## 编译器总体架构

```text
源代码 (.gen)
    |
    v
+-----------+      +--------+      +-------------+
|  Lexer    | ---> | Parser | ---> |     AST     |
+-----------+      +--------+      +------+------+
     |                                   |
     | --tokens                          +--> AstPrinter --ast
     |                                   |
     |                                   +--> IrGenerator --emit-ir--> TAC
     |                                   |
     |                                   +--> Interpreter (默认)--> JSON
```

活动 C++ 模块统一位于 `namespace lang`：

- `include/lexer.h`、`src/lexer.cpp`：词法分析。
- `include/parser.h`、`src/parser.cpp`、`src/parser_expr.cpp`：语法分析。
- `include/ast.h`、`src/ast.cpp`、`include/ast_printer.h`、`src/ast_printer.cpp`：AST 与可视化。
- `include/interpreter.h`、`src/interpreter.cpp`、`src/interpreter_stmt.cpp`：解释执行与 JSON 输出。
- `include/ir_generator.h`、`src/ir_generator.cpp`：TAC 生成。
- `src/main.cpp`：命令行解析与模式分派。
- `src/legacy/reference_compiler.cpp`：原 LuduScript 项目的遗留参考实现，不参与构建。

## 词法分析原理

`Lexer::nextToken()` 从源字符串当前位置读取字符，依次尝试：

1. 跳过空白和 `//` 单行注释，普通换行递增行号。
2. 识别单字符界符、单字符运算符和双字符运算符。
3. 识别保留字和标识符：以字母或下划线开头，后续为字母、数字或下划线。
4. 识别整数和带小数部分的浮点数。
5. 识别双引号字符串及 `\n`、`\t`、`\"`、`\\` 转义；字符串内原始换行和转义换行都会维护行号。
6. 返回 `END`。无法识别的字符返回 `UNKNOWN`，并附带词法诊断信息。

Token 输出格式：

```text
LINE 2  KW_NUM         "num"
LINE 2  LPAREN         "("
LINE 2  IDENT          "a"
```

详细说明见 [docs/lexer.md](docs/lexer.md)。

## 语法分析原理

Parser 保留原有递归下降结构。表达式优先级从低到高为：

```text
||
&&
== !=
< <= > >=
+ -
* / %
一元 - !
Primary / 调用 / 成员访问
```

语句入口根据当前 Token 分派到 `parseIf`、`parseFor`、`parseObj`、`parseDecl`、流程语句、赋值语句或表达式语句。赋值前瞻使用 Lexer 状态副本，不改变后续 Token 流。错误信息包含源码行号。

详细语法与实现见 [docs/parser.md](docs/parser.md) 和 [docs/syntax.md](docs/syntax.md)。

## AST 设计

AST 使用 C++ 继承与 `std::unique_ptr` 表达树结构：

- `Node`：所有节点共有的 `line` 字段。
- `Expr`：`LiteralExpr`、`IdentExpr`、`UnaryExpr`、`BinaryExpr`、`CallExpr`、`AccessExpr`。
- `Stmt`：`ExprStmt`、`AssignStmt`、`DeclStmt`、`IfStmt`、`ForStmt`、`ObjStmt`、`BreakStmt`、`ContinueStmt`。
- `Program`：语句列表根节点。

`--ast` 输出示例：

```text
Program
  DeclStmt type=num name=a line=2
  Init:
    LiteralExpr kind=INTEGER value=10 line=2
  DeclStmt type=num name=b line=3
  Init:
    LiteralExpr kind=INTEGER value=20 line=3
  DeclStmt type=num name=c line=4
  Init:
    BinaryExpr op=+ line=4
    IdentExpr name=a line=4
    BinaryExpr op=* line=4
    IdentExpr name=b line=4
    LiteralExpr kind=INTEGER value=2 line=4
```

## 三地址码生成原理

`IrGenerator::emitExpr` 后序遍历表达式：

1. 先翻译左子表达式，再翻译右子表达式。
2. 为内部运算申请新的临时变量 `tN`。
3. 生成 `tN = operand1 op operand2`。
4. 外层表达式引用内层临时变量，因此自然保持优先级和括号语义。

`IrGenerator::emitStmt` 翻译语句，并使用全局标签计数器生成唯一标签 `LN`。循环通过 `loops` 栈保存当前层的 `break` 目标和 `continue` 目标，因此嵌套循环不会跳错层。

TAC 输出示例：

```text
num(a) { 10 }
num(b) { 20 }
num(c) { a + b * 2 }
```

生成：

```text
a = 10
b = 20
t1 = b * 2
t2 = a + t1
c = t2
```

常用 TAC 指令格式：

```text
result = operand
result = lhs op rhs
result = op operand
GOTO LN
IF_FALSE operand GOTO LN
LN:
EVAL operand
result = LOOP_TEST start end step index
result = LOOP_VALUE start end step index
```

`LOOP_TEST` 和 `LOOP_VALUE` 是 Lang 自定义的高层 IR 扩展，不是标准 TAC 指令，也不是目标机器指令。当前项目只生成文本 TAC，不生成汇编或机器码。

详细规则见 [docs/ir.md](docs/ir.md)。

## 环境配置

### Windows（推荐）

1. 安装 CMake 3.16 或更高版本。
2. 安装 Visual Studio 2022，并勾选“使用 C++ 的桌面开发”或安装 Visual Studio Build Tools 的 MSVC 工具链与 Windows SDK。
3. 安装 Python 3.13+（仅用于完整系统测试；浮点 TAC 验证需要 `math.fma`。没有 Python 仍可构建编译器本体）。
4. 在 PowerShell 中确认：

```powershell
cmake --version
python --version
```

### Linux / macOS

需要支持 C++17 的编译器（如 GCC 或 Clang）、CMake 3.16+，以及可选的 Python 3.13+。编译器本体不依赖 Python；完整测试和浮点 TAC 验证依赖 Python 3.13+ 的 `math.fma`。

## CMake 构建

在仓库根目录执行 Windows 多配置构建：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
```

生成的可执行文件位于：

```text
build\bin\Release\lang.exe
```

如果在 Linux/macOS 或使用单配置生成器：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
./build/bin/lang --help
```

## 命令行模式

以下 PowerShell 示例在仓库根目录运行：

```powershell
$exe = ".\build\bin\Release\lang.exe"
```

### 1. 默认解释执行模式

执行程序并通过 Interpreter 输出 JSON：

```powershell
& $exe examples\in\e1.gen
& $exe examples\in\poker.gen --pretty
& $exe examples\in\e1.gen --pretty --output examples\out\e1.json
```

`--pretty/-p` 只用于格式化 JSON；分析模式使用它会返回参数错误。

### 2. 仅词法分析

```powershell
& $exe --tokens examples\in\e1.gen
& $exe --tokens examples\compiler\expression.gen --output build\tokens.txt
```

输出每行包含 `LINE`、Token 类型、Token 内容和行号。

### 3. 仅语法分析与 AST

```powershell
& $exe --ast examples\compiler\expression.gen
& $exe --ast examples\in\e1.gen
```

### 4. 生成三地址码

```powershell
& $exe --emit-ir examples\compiler\expression.gen
& $exe --emit-ir examples\compiler\control_flow.gen
& $exe --emit-ir examples\compiler\nested_loops.gen
```

对象语句 `obj(...)`、函数调用和成员访问不在 IR 模式下翻译。例如对 `e1.gen` 使用 `--emit-ir` 会返回非零退出码，并报告 `IR generation error (line ...)`；对象和 JSON 功能继续由默认解释模式支持。

### 帮助与退出码

```powershell
& $exe --help
```

- `0`：成功。
- `1`：词法、语法、IR 生成或解释运行错误。
- `2`：命令行参数错误或输入文件无法打开。
- `3`：输出文件无法写入。

`--tokens`、`--ast`、`--emit-ir` 互斥，只能选择一个；未选择时进入默认解释模式。

## 示例程序

原有 11 个示例保留在 `examples/in/`，基准结果在 `examples/out/`。

新增编译器演示位于 `examples/compiler/`：

- `expression.gen`：变量初始化、加法、乘法和优先级。
- `control_flow.gen`：`if/elif/else`、`for`、`break`、`continue`。
- `nested_loops.gen`：嵌套循环和变量累加。

`examples/compiler/control_flow.gen` 的 TAC 可由测试用验证器执行，结果为 `result = 36`。

## 测试方法

当前测试脚本的分类数量如下，共 **134** 个运行时用例：

| 分类 | 数量 |
| --- | ---: |
| Lexer | 5 |
| Parser | 23 |
| IR/循环 | 53 |
| CLI | 11 |
| Interpreter/示例 | 42 |
| 合计 | 134 |

Interpreter/示例的 42 项包含 31 个静态用例和 11 个动态 JSON 示例；11 个示例已经计入 134，不能再次加算。上述数量来自当前测试脚本，不代表本次编辑刚执行了测试。

先完成 Release 构建，然后运行：

```powershell
ctest --test-dir build -C Release --output-on-failure
```

也可以直接运行完整测试脚本：

```powershell
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite all
```

按类别运行：

```powershell
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite lexer
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite parser
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite ir
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite cli
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite interpreter
```

历史执行记录：Stage 4D 的 Python 套件为 134/134 通过；Stage 4E 本地使用 Python 3.13.11 验证为 Python 134/134、CTest 5/5。它们是历史记录，不是本文档编辑时重新执行的结果。Stage 4E 已将 Python 3.13、CTest 和完整 Python 测试接入 GitHub Actions，但真实三平台 Actions 运行尚待推送触发后验证。

测试说明见 [docs/testing.md](docs/testing.md)。

## 已实现与未实现

### 已实现

- 原有 Lexer、Parser、AST、Interpreter、对象 JSON 输出。
- 跨行字符串行号维护、词法诊断、AST 文本输出。
- Interpreter 嵌套对象上下文安全、块作用域 RAII 清理、初始化块返回语义统一。
- 整数与 binary64 浮点循环参数、严格边界与进展检查、运行时零步长错误和 100000 次迭代上限。
- 表达式、声明/赋值、初始化块、`if/elif/else`、`for`、嵌套循环、`break/continue` 的 TAC 生成。
- 唯一标签、循环上下文栈、临时变量与用户变量避让。
- 四模式命令行、帮助、参数与文件错误处理、非零失败退出码。
- 5 类系统测试和测试用 TAC 结构校验/执行工具。

### 未实现或明确限制

- 不生成 x86/ARM 汇编，当前中间代码终点为文本 TAC。
- IR 模式不翻译 `obj(...)`、函数调用和成员访问，并会明确报错。
- 函数调用、成员访问和数组没有运行时实现；数组也没有语法支持。
- 没有静态类型检查、常量折叠、优化 pass、SSA 转换或诊断恢复。
- `tests/tac_validator.py` 仅是测试辅助工具，不是编译器运行时组件。

## 项目结构

```text
lang/
├── CMakeLists.txt
├── README.md
├── include/
│   ├── ast.h
│   ├── ast_printer.h
│   ├── interpreter.h
│   ├── ir_generator.h
│   ├── lexer.h
│   ├── parser.h
│   └── nlohmann/json.hpp
├── src/
│   ├── ast.cpp
│   ├── ast_printer.cpp
│   ├── interpreter.cpp
│   ├── interpreter_stmt.cpp
│   ├── ir_generator.cpp
│   ├── lexer.cpp
│   ├── main.cpp
│   ├── parser.cpp
│   ├── parser_expr.cpp
│   └── legacy/reference_compiler.cpp
├── examples/
│   ├── compiler/
│   ├── in/
│   └── out/
├── tests/
│   ├── run_tests.py
│   ├── tac_validator.py
│   └── render_screenshots.ps1
└── docs/
    ├── architecture.md
    ├── lexer.md
    ├── parser.md
    ├── ir.md
    ├── testing.md
    ├── syntax.md
    └── course_design/
```

## 原项目来源与改造说明

原始项目 LuduScript：<https://github.com/Sigma-Eleven/LuduScript>，原项目已经包含 Lexer、Parser、AST、Interpreter、JSON 输出和部分示例。

Lang Compiler 没有推倒重写原项目，而是在原代码上修复前端、对象上下文与块作用域缺陷，新增 `AstPrinter`、`IrGenerator`、命令行分阶段入口和测试体系，并完成项目名称独立化。后续整改补齐了初始化块首条赋值与返回语义、严格 binary64 浮点循环、FMA 缺失保护、浮点迭代上限测试以及 CI 自动测试。Stage 3C 的 ULP 容差和重复候选缺陷属于已被 Stage 4C 替代的历史实现，不是当前语义。原项目来源只在本节、课程设计参考来源和改造前基线记录中保留；当前项目、构建目标、可执行文件、命令、测试和展示材料统一使用 Lang / Lang Compiler。

详细材料见：

- [docs/course_design/report.md](docs/course_design/report.md)：正式课程设计报告草稿
- [docs/course_design/materials.md](docs/course_design/materials.md)：改造技术材料与过程记录
- [docs/course_design/project_audit.md](docs/course_design/project_audit.md)：原项目改名前审查基线

## 许可证

原项目采用 Apache 2.0 许可证，详见 [LICENSE](LICENSE)。
