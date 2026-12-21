# Lang Compiler

**Dual Compiler Project: Legacy DSL and CFront C Subset**

Lang Compiler 是一个基于 C++17 实现的编译器项目，当前包含两个相互独立的编译器：

- `lang`：项目原有的轻量级领域特定语言（DSL）编译器与解释器，提供 AST 可视化、文本 TAC 生成和 JSON 解释执行。
- `cfront`：在现有工程基础设施上新增的 C 语言子集编译器，提供独立的命令行入口和从词法分析到规范化 TAC 输出的完整流水线。`cfront` 不是完整 ISO C 编译器。

两者使用各自的入口、编译流程和测试命令；`lang` 的原有行为继续保留，`cfront` 不依赖 `lang` 的解释执行路径。

原始项目：<https://github.com/Sigma-Eleven/LuduScript>。Lang Compiler 在原项目已有的 Lexer、Parser、AST、Interpreter 和 JSON 输出基础上完成课程设计改造，并统一更名为 Lang。

## 功能概览

### lang（旧 DSL）

- 词法分析：关键字、标识符、整数、浮点数、字符串、注释、运算符和界符；记录行号并报告非法字符、未闭合字符串。
- 语法分析：保留递归下降 Parser 和原有优先级；支持声明、赋值、表达式、`if/elif/else`、`for`、对象和流程语句。
- AST：保留原有节点结构，新增文本树输出。
- 中间代码：独立 `IrGenerator` 将 AST 编译为三地址码，支持算术、比较、逻辑、一元运算、初始化块、分支、循环、`break`、`continue`。
- 解释执行：默认模式直接由 Interpreter 遍历 AST 并输出 JSON，不执行 TAC。

### cfront（v1.0 Core 与 v1.1 一维定长数组）

- 编译流水线：Lexer → Parser → AST → Semantic Analyzer → Typed Semantic Model → TAC Generator → IR Verifier → TAC Printer。
- 语言范围：v1.0 Core 支持标量类型、全局和局部变量、函数、表达式、类型转换、条件和循环；v1.1 在此基础上增加一维定长数组扩展。
- 输出与验证：对生成的类型化 TAC 执行 IR 验证，再输出确定性的规范化 TAC 文本；不生成机器码，也不执行 TAC。
- 测试 VM：`tests/cfront_array_test_vm.py` 是仅供测试使用的参考解释器，用于验证数组 TAC 语义与动态越界 trap，不是生产 TAC VM。
- 测试：CTest 15 项；旧 DSL Python 测试 145 项；`cfront` CLI 测试 15 项；`cfront` v1.0 Core E2E 测试 7 项；数组 VM 单元测试 14 项；真实数组 E2E 测试 12 项。

## 双编译器总体架构

### 旧 DSL `lang`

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

### C 语言子集 `cfront`

```text
C 子集源代码 (.c)
    |
    v
Lexer -> Parser -> AST -> Semantic Analyzer -> Typed Semantic Model
                                                  |
                                                  v
                                      TAC Generator -> IR Verifier
                                                           |
                                                           v
                                                   TAC Printer -> TAC 文本
```

旧 DSL 的活动 C++ 模块统一位于 `namespace lang`：

- `include/lexer.h`、`src/lexer.cpp`：词法分析。
- `include/parser.h`、`src/parser.cpp`、`src/parser_expr.cpp`：语法分析。
- `include/ast.h`、`src/ast.cpp`、`include/ast_printer.h`、`src/ast_printer.cpp`：AST 与可视化。
- `include/interpreter.h`、`src/interpreter.cpp`、`src/interpreter_stmt.cpp`：解释执行与 JSON 输出。
- `include/ir_generator.h`、`src/ir_generator.cpp`：TAC 生成。
- `src/main.cpp`：`lang` 命令行解析与模式分派。
- `src/legacy/reference_compiler.cpp`：原 LuduScript 项目的遗留参考实现，不参与构建。

`cfront` 的模块位于 `include/cfront/` 和 `src/cfront/`，覆盖 Lexer、Parser、AST、Semantic Analyzer、TAC 数据类型、Generator、IR Verifier 和 TAC Printer；独立入口为 `src/cfront/cfront_main.cpp`。`tests/cfront_array_test_vm.py` 位于测试目录，只作为测试参考解释器消费规范 TAC 文本，不链接进任何生产目标。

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

`LOOP_TEST` 和 `LOOP_VALUE` 是旧 DSL `lang` 自定义的高层 IR 扩展，不是标准 TAC 指令，也不是目标机器指令。`lang` 和 `cfront` 都只生成文本中间表示，不生成汇编或机器码。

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

Windows Release 构建同时生成旧 DSL 入口和新 C 子集入口：

```text
build\bin\Release\lang.exe
build\bin\Release\cfront.exe
```

其他生成器以实际 CMake 配置为准：运行时输出根目录由 `CMAKE_RUNTIME_OUTPUT_DIRECTORY` 设置为构建目录下的 `bin`；Visual Studio 等多配置生成器会在其中追加配置名，单配置生成器通常直接输出到 `bin`。

如果在 Linux/macOS 或使用单配置生成器：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
./build/bin/lang --help
./build/bin/cfront --help
```

## cfront：C 语言子集编译器

`cfront` 是独立的 C 语言子集编译器。它读取 UTF-8 源文件，依次执行 Lexer、Parser、AST 构建、Semantic Analyzer、类型化 Semantic Model、TAC Generator、IR Verifier 和 TAC Printer，最终输出结构化三地址码（TAC）文本。当前实现以 v1.0 Core 为基线，并通过 v1.1 受控扩展加入一维定长数组。输出不是目标机器码，当前 CLI 也不执行 TAC。

### 使用方式

在仓库根目录、完成上面的 Release 构建后，可以直接运行：

```powershell
.\build\bin\Release\cfront.exe --help
.\build\bin\Release\cfront.exe input.c
.\build\bin\Release\cfront.exe input.c -o output.tac
```

- 不带 `-o` 时，成功编译的规范化 TAC 写入标准输出。
- 使用 `-o` 或 `--output` 时，TAC 写入指定文件；`--output=<file>` 也是受支持的写法。
- 编译诊断写入标准错误。成功时标准错误为空。
- 编译失败时不会向标准输出写入部分 TAC，也不会用失败结果覆盖既有输出文件。
- 输入路径与输出路径相同或指向同一文件时会安全拒绝。

退出码：

- `0`：编译成功或显示 `--help`。
- `1`：词法、语法、语义、TAC 生成或 IR 验证错误。
- `2`：参数错误、输入读取错误或输入/输出路径冲突。
- `3`：输出文件写入错误。

### v1.0 Core 功能边界

当前支持：

- `int`、`float`、`char`、`void` 标量类型。
- 全局和局部标量变量及其初始化规则。
- 函数原型、定义、参数、调用和递归。
- 算术、比较、逻辑短路、一元表达式、赋值和显式/隐式类型转换。
- `if`/`else`、`while`、`do-while`、`for`。
- `break`、`continue`、`return`，以及 `void` 函数可达正常出口的隐式返回。
- 类型化 TAC 生成、IR 验证和规范化 TAC 打印。

当前明确不支持：

- 完整 ISO C。
- 预处理器。
- 指针。
- 数组。v1.0 Core 基线不含数组；当前一维定长数组由下方 v1.1 受控扩展提供。
- 结构体、联合体和枚举。
- 字符串和标准库。
- 机器码生成、TAC 执行、生产级 TAC VM 和优化器。

### v1.1 一维定长数组扩展

当前 `cfront` 在 v1.0 Core 之上支持：

- `int`、`float`、`char` 元素的一维定长全局数组和局部数组；不支持 `void` 元素、多维数组和变长数组。
- 数组长度必须是编译期常量，范围为 `1..65536`。
- 全局数组总量不超过 8 MiB；每个函数的局部数组总量不超过 1 MiB。抽象尺寸为 `char` 1 字节、`int`/`float` 8 字节，Semantic Analyzer 与 IR Verifier 独立检查。
- 全局数组在任何函数执行前零初始化；局部数组在声明点执行 `ARRAY_ZERO`，`for` 初始化数组只在进入循环时初始化一次，循环体局部数组每次到达声明点重新初始化。
- 下标必须是 `int` 或可隐式转换为 `int` 的 `char`，`float` 下标拒绝。编译期可确定的越界在 Semantic Analyzer 中拒绝；动态越界由抽象机契约规定为 `ARRAY_INDEX_OUT_OF_BOUNDS` trap。
- 规范化 TAC 使用 `ARRAY_ZERO`、`ARRAY_LOAD`、`ARRAY_STORE`，数组类型打印为 `T[N]`，全局零初始化打印为 `= ZERO`。数组 Symbol 不作为普通标量 Operand/Target。
- IR Verifier 检查数组元数据、Global/Local 映射、指令 schema、Temp use/def、预算，以及基于可达前驱交集的初始化 must-analysis。

当前明确不支持：

- 数组初始化列表或任何数组声明初始化器、空长度推导、数组整体赋值。
- 数组参数、数组返回值、数组作为普通标量表达式或 CAST 操作数。
- 多维数组、变长数组、指针、地址 Temp 和 `ARRAY_BOUNDS_CHECK` 指令。
- 生产 TAC VM、TAC 执行后端、优化器和机器码生成。`tests/cfront_array_test_vm.py` 仅用于测试，能够执行规范 TAC 并检查数组 trap，不属于 `cfront` 运行时。

## lang 命令行模式（旧 DSL）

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

当前测试体系包含六组入口：

| 测试组 | 数量 | 说明 |
| --- | ---: | --- |
| CTest | 15 | C++ 单元测试、旧 DSL 系统套件、差分和整数边界、数组 VM 与数组 E2E |
| 旧 DSL Python 测试 | 145 | `tests/run_tests.py --suite all` |
| cfront CLI 测试 | 15 | 真实 `cfront` 进程、输出和诊断契约 |
| cfront v1.0 Core E2E | 7 | 语言语义、错误矩阵和 TAC/CFG 结构 |
| cfront v1.1 数组 VM | 14 | 规范 TAC 解析、数组存储、递归帧、Trap 与浮点位模式 |
| cfront v1.1 数组 E2E | 12 | 真实 `cfront` 输出到测试 VM 的完整数组链路 |

旧 DSL Python 测试的分类数量如下，共 **145** 个运行时用例：

| 分类 | 数量 |
| --- | ---: |
| Lexer | 6 |
| Parser | 24 |
| IR/循环 | 56 |
| CLI | 11 |
| Interpreter/示例 | 48 |
| 合计 | 145 |

IR/循环实际为 56 项，因此上表合计为 6 + 24 + 56 + 11 + 48 = 145。Interpreter/示例的 48 项包含 37 个静态用例和 11 个动态 JSON 示例；11 个示例已经计入 145，不能再次加算。

先完成 Windows Release 构建，然后在仓库根目录运行以下测试：

```powershell
# CTest: 15 项
ctest --test-dir build -C Release --output-on-failure

# 旧 DSL Python: 145 项
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite all

# cfront CLI: 15 项
cmake --build build --config Release --target cfront_cli_tests

# cfront v1.0 Core E2E: 7 项
cmake --build build --config Release --target cfront_v1_core_tests

# cfront v1.1 数组 VM: 14 项
python -B tests\cfront_array_vm_tests.py

# cfront v1.1 数组真实 E2E: 12 项
python -B tests\cfront_array_e2e_tests.py --exe build\bin\Release\cfront.exe
```

两个 `cfront` 测试目标依赖 `cfront`，并由 CMake 通过 `$<TARGET_FILE:cfront>` 传入当前 Release 构建的可执行文件。也可以直接从源码根目录调用脚本：

```powershell
python -B tests\cfront_cli_tests.py --exe build\bin\Release\cfront.exe
python -B tests\cfront_v1_core_tests.py --exe build\bin\Release\cfront.exe
python -B tests\cfront_array_vm_tests.py
python -B tests\cfront_array_e2e_tests.py --exe build\bin\Release\cfront.exe
```

旧 DSL Python 测试也可按类别运行：

```powershell
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite lexer
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite parser
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite ir
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite cli
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite interpreter
```

GitHub Actions 当前配置在 Windows、Ubuntu、macOS 上构建并执行 CTest 15 项、旧 DSL Python 145 项、cfront CLI 15 项和 v1.0 Core E2E 7 项；新增数组 VM 和数组 E2E 已注册为 CTest 第 14、15 项。仓库已有的三平台成功记录是提交 `a8b0081` 的 CI Run `50791163291`，其结果为 CTest 8/8、旧 DSL Python 145/145、cfront CLI 15/15、v1.0 Core E2E 7/7；该历史记录不代表 v1.1 提交已经完成远端 CI。

测试说明见 [docs/testing.md](docs/testing.md)。

## 已实现与未实现

### lang（旧 DSL）已实现

- 原有 Lexer、Parser、AST、Interpreter、对象 JSON 输出。
- 跨行字符串行号维护、词法诊断、AST 文本输出。
- Interpreter 嵌套对象上下文安全、块作用域 RAII 清理、初始化块返回语义统一。
- 整数与 binary64 浮点循环参数、严格边界与进展检查、运行时零步长错误和 100000 次迭代上限。
- 表达式、声明/赋值、初始化块、`if/elif/else`、`for`、嵌套循环、`break/continue` 的 TAC 生成。
- 唯一标签、循环上下文栈、临时变量与用户变量避让。
- 四模式命令行、帮助、参数与文件错误处理、非零失败退出码。
- 旧 DSL 测试用 TAC 结构校验/执行工具。

### cfront（v1.0 Core 与 v1.1 数组）已实现

- 独立于 `lang` 的 C 子集 CLI、构建目标和完整编译流水线。
- 标量类型、变量、函数、表达式、转换、条件、循环和流程控制。
- 一维定长 `int`/`float`/`char` 全局与局部数组、静态越界诊断、数组零初始化、动态越界抽象机 trap 契约。
- 类型化 TAC 生成、IR 验证、数组初始化 must-analysis 和确定性规范化 TAC 打印。
- cfront CLI 端到端测试、v1.0 Core 测试，以及仅用于测试的 Python 数组 VM 和真实数组 E2E。

### 未实现或明确限制

- `lang` 的 IR 模式不翻译 `obj(...)`、函数调用和成员访问，并会明确报错；它没有这些特性的运行时实现，数组也没有语法支持。
- `lang` 没有静态类型检查、常量折叠、优化 pass、SSA 转换或诊断恢复。
- `cfront` 不是完整 ISO C，不支持预处理器、指针、多维数组、变长数组、数组初始化列表、数组参数或返回、结构体、联合体、枚举、字符串和标准库。
- 两个入口都不生成 x86/ARM 汇编或机器码。`cfront` 的输出终点是 TAC 文本，当前没有生产级 TAC VM、TAC 执行器或优化器；`tests/cfront_array_test_vm.py` 只是测试参考解释器。
- `tests/tac_validator.py` 仅是旧 DSL 的测试辅助工具，不是编译器运行时组件，也不是 cfront 的 IR Verifier。

## 项目结构

```text
lang/
├── CMakeLists.txt
├── README.md
├── include/
│   ├── ast.h
│   ├── ast_printer.h
│   ├── cfront/                 # cfront 公开接口：Lexer、Parser、Semantic、TAC、Verifier、Printer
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
│   ├── cfront/                 # cfront 实现与独立 CLI 入口 cfront_main.cpp
│   └── legacy/reference_compiler.cpp
├── examples/
│   ├── compiler/
│   ├── in/
│   └── out/
├── tests/
│   ├── cfront_*.cpp            # cfront 模块与契约测试
│   ├── cfront_cli_tests.py     # cfront CLI 测试
│   ├── cfront_v1_core_tests.py # v1.0 Core E2E 测试
│   ├── cfront_array_test_vm.py # 测试专用数组 TAC 参考解释器
│   ├── cfront_array_vm_tests.py
│   ├── cfront_array_e2e_tests.py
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
    ├── cfront/tac-v1.0-core.md
    ├── cfront/tac-v1.1-arrays.md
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
