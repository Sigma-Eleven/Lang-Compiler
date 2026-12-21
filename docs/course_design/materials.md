# Lang Compiler 课程设计技术材料

> 历史归档说明：本文记录旧 DSL 与早期建设过程。当前源码已移除旧 DSL 实现、
> 测试、示例及 lang 可执行目标；下文旧命令和测试数量不再是当前项目入口。

> 说明：本文件是改造过程与技术材料汇编，不是正式课程设计报告正文。正式报告草稿见 `report.md`。本文件不包含虚构的成员姓名、学号、贡献比例或截图。

> 历史阅读说明：第 1–13 节保留了改名与早期编译器改造阶段的过程记录，其中出现的 51 项测试、早期 IR 指令集、旧循环算法、`build/stage5` 路径和早期 AI 贡献清单均是**当时历史事实**，不代表当前最终状态。Stage 1–4E 的后续整改、当前 134 项测试口径、严格 binary64 循环、FMA 保护和 CI 配置统一汇总在第 16 节；历史记录不删除也不改写成当前结果。

## 1. 项目背景和设计目标

### 1.1 原始项目

- 原始项目（历史名称）：LuduScript
- 原始地址：<https://github.com/Sigma-Eleven/LuduScript>
- 本地审查基线提交：`97a9a5b0`（`main`，与 `origin/main` 一致）
- 语言与标准：C++17
- 原始用途：面向游戏卡牌数据生成的领域特定语言

原始项目已经实现：

- 词法分析器 Lexer
- 递归下降语法分析器 Parser
- 抽象语法树 AST
- 树遍历解释器 Interpreter
- JSON 对象输出
- `num`、`str`、`bool`、`obj`、`if/elif/else`、`for`、`break/continue` 等语言结构

因此，本次课程设计不是从零编写新项目，而是在原项目上补充编译器后端前端之间的中间表示环节。

### 1.2 设计目标

1. 保留原 Lexer、Parser、AST 和 Interpreter。
2. 使用 TAC（Three-Address Code，三地址码）作为中间代码。
3. 新增独立 IR Generator，不把中间代码逻辑混入解释器。
4. 提供 `--tokens`、`--ast`、`--emit-ir` 分段观察编译过程。
5. 默认模式继续生成原 JSON，不破坏示例。
6. 对不支持的 AST 结构明确报错并带行号。
7. 建立能重复执行的自动化测试与真实测试记录。
8. 不把 AI 辅助写成人工从零完成，不虚构人工贡献。

## 2. 项目整体架构

```text
                    +-----------+
源代码 .gen ------> |  Lexer    | -- --tokens --> Token 序列
                    +-----+-----+
                          |
                          v
                    +-----------+
                    |  Parser   | --> Parse/Lexical 错误
                    +-----+-----+
                          |
                          v
                    +-----------+
                    |    AST    |
                    +--+--+--+--+
                       |  |  |
          +------------+  |  +--------------+
          |               |                 |
          v               v                 v
   +-------------+ +-------------+ +----------------+
   | AstPrinter  | | Interpreter | | IrGenerator    |
   | --ast       | | 默认模式     | | --emit-ir      |
   +-------------+ +------+------+ +-------+--------+
                          |                |
                          v                v
                      JSON 输出           TAC 输出
```

模块边界：

| 模块 | 输入 | 输出 | 本次状态 |
| --- | --- | --- | --- |
| Lexer | 源字符串 | Token | 保留并修复 |
| Parser | Lexer | AST | 保留并修复 |
| AST | Parser | 树结构 | 保留，新增打印器 |
| Interpreter | AST | JSON | 保留并修复作用域 |
| AstPrinter | AST | 文本树 | 新增 |
| IrGenerator | AST | TAC | 新增 |
| CLI | 参数与文件 | 分模式结果/退出码 | 重构 |
| System Tests | 可执行文件 | 测试结果 | 新增 |

更详细说明见 `docs/architecture.md`。

## 3. 词法分析设计

### 3.1 Token

Token 由 `kind`、`text`、`line`、`message` 组成。`line` 记录起始行号，`message` 用于 `UNKNOWN` 词法错误。

Token 类别包括：

- 结束与标识符：`END`、`IDENT`
- 字面量：`NUMBER`、`STRING`、`KW_TRUE`、`KW_FALSE`
- 类型与对象关键字：`KW_NUM`、`KW_STR`、`KW_BOOL`、`KW_OBJ`
- 控制关键字：`KW_IF`、`KW_ELIF`、`KW_ELSE`、`KW_FOR`、`KW_BREAK`、`KW_CONTINUE`
- 界符：`LPAREN`、`RPAREN`、`LBRACE`、`RBRACE`、`COMMA`、`SEMI`、`DOT`
- 运算符：`PLUS`、`MINUS`、`MUL`、`DIV`、`MOD`、`EQ`、`ASSIGN`、`NEQ`、`LT`、`GT`、`LE`、`GE`、`AND`、`OR`、`NOT`
- 错误：`UNKNOWN`

### 3.2 扫描流程

`Lexer::nextToken()`：

1. `skipWhitespace()` 跳过空白、换行和 `//` 注释。
2. 按单字符界符、单字符运算符、双字符运算符匹配。
3. 按首字符区分标识符、数字和字符串。
4. 标识符扫描后检查保留字。
5. 数值扫描整数以及小数点后确有数字的浮点数。
6. 字符串处理转义并在原始换行/转义换行处递增行号。
7. 无法匹配时返回带诊断信息的 `UNKNOWN`。

### 3.3 本次修复

- 原实现字符串跨行时不递增 `line`，现在原始换行和反斜杠换行均维护行号。
- 字符串 Token 的行号记录起始行，后续 Token 的行号正确推进。
- `std::isalpha` 等调用改为先转 `unsigned char`，避免负值字符的未定义行为。
- 未闭合字符串和非法字符的消息可区分。
- 新增 `tokenKindName()`，`--tokens` 输出 Token 类型、内容和行号。

详见 `docs/lexer.md`。

## 4. 语法分析设计

### 4.1 递归下降

Parser 保留原结构：

- `parseProgram()` 循环解析顶层语句。
- `parseStmt()` 按当前 Token 分派语句类型。
- 赋值使用 Lexer 副本前瞻 `IDENT ASSIGN`。
- 表达式由 `src/parser_expr.cpp` 按优先级递归下降。

优先级从低到高：

```text
|| -> && -> == != -> < <= > >= -> + - -> * / % -> 一元 - ! -> Primary
```

调用和成员访问后缀由 `parseCall` 处理，但当前执行与 IR 阶段不支持，它们用于保留语法结构并产生明确错误。

### 4.2 支持的语句

- `num/str/bool(name){...}`
- `name = expr`
- 表达式语句
- `if (...) {} elif (...) {} else {}`
- `for(i, ...)`
- `obj("Class", id) {}`
- `break {}`、`continue {}`

### 4.3 本次修复

1. 表达式语句构造前先读取 `expr->line`，再移动 `expr`，消除实参求值顺序导致的空指针风险。
2. 初始化块第一个表达式转换前保存原行号，不再使用后续当前 Token 行号。
3. Parser 在预读/消费时发现 `UNKNOWN`，直接报告 `Lexical error (line N)`。
4. 整数和浮点数转换捕获越界异常并补充源码行号。

详见 `docs/parser.md` 和 `docs/syntax.md`。

## 5. AST 设计

AST 以 `Node` 为基类保存 `line`。

表达式节点：

- `LiteralExpr`：整数、浮点、字符串、布尔
- `IdentExpr`
- `UnaryExpr`
- `BinaryExpr`
- `CallExpr`
- `AccessExpr`

语句节点：

- `Program`
- `ExprStmt`
- `AssignStmt`
- `DeclStmt`：单表达式 `init` 或语句块 `initBlock`
- `IfStmt`：条件、then、多个 elif、else
- `ForStmt`：迭代变量、1～3 个参数、循环体
- `ObjStmt`
- `BreakStmt`、`ContinueStmt`：带跳转前执行块

节点通过 `std::unique_ptr` 表达所有权。Parser 使用 `std::move` 把子节点交给父节点。

新增 `AstPrinter` 后，命令行可用：

```powershell
.\build\bin\Release\lang.exe --ast examples\compiler\expression.gen
```

直接观察树形。例如 `a + b * 2` 的 AST 中 `+` 的右子节点是 `*`，说明优先级已经体现在树结构中。

## 6. 早期阶段的中间代码设计（历史）

> 以下 6.1–6.7 记录最初 TAC 改造阶段。Stage 3C 起新增 `LOOP_TEST/LOOP_VALUE`，Stage 4C 又替换了其中的循环算法；旧枚举、旧动态步长和“固定零步长归一化为 1”不得当作当前实现。当前状态见 6.8 与第 16 节。

### 6.1 IR 表示

早期阶段 `TacInstruction` 使用以下枚举（历史列表，未包含后来新增的循环扩展）：

- `ASSIGN`
- `BINARY`
- `UNARY`
- `GOTO`
- `IF_FALSE`
- `LABEL`
- `EVAL`

文本格式：

```text
x = operand
t1 = lhs op rhs
t1 = -x
t2 = !flag
GOTO L1
IF_FALSE t1 GOTO L2
L2:
EVAL x
```

### 6.2 表达式翻译

后序生成临时变量：

```text
num(a) { 10 }
num(b) { 20 }
num(c) { a + b * 2 }
```

实际生成：

```text
a = 10
b = 20
t1 = b * 2
t2 = a + t1
c = t2
```

生成前先遍历 AST 收集全部名称。临时变量计数器跳过用户已有名称，因此用户声明 `t1` 时编译器会使用 `t2`。

### 6.3 声明与初始化块

- 无初始化：按类型生成 `0`、`""`、`false`。
- 单表达式：表达式结果赋给声明变量。
- 初始化块：先给默认值，翻译内部语句；最后一个表达式或返回分支覆盖声明值。

### 6.4 分支

`emitIf` 为每次条件和结束位置申请全局唯一标签：

```text
<cond>
IF_FALSE cond GOTO L_next
<then>
GOTO L_end
L_next:
...
L_end:
```

`IrGenerator` 用 `labelCounter` 保证整个程序内标签不重复。

### 6.5 循环

早期阶段 `emitFor` 的循环过程为（历史算法，Stage 4C 后已不再使用）：

1. 按 1～3 个参数确定 start、end、step。
2. 将 end 和 step 复制到临时变量，防止循环体修改源变量影响已求值边界。
3. 生成条件比较与 `IF_FALSE`。
4. 循环体后生成迭代变量加步长与回跳。
5. 负步长使用 `>=`；动态步长在运行期判断零值和正负；固定零步长归一化为 1。

上述“固定零步长归一化为 1”及简单 `i <= end` / `i = i + step` 结构只属于早期历史实现。当前实现对任意正负零步长均在运行时报告 `Loop step must not be zero`，不进行归一化。

### 6.6 break/continue

使用 `std::vector<LoopContext>`：

```text
LoopContext { breakLabel, continueLabel }
```

进入循环压栈，离开弹栈。`break`/`continue` 先翻译其执行块，再跳转到栈顶对应标签。嵌套循环自然支持。

循环外使用会在生成阶段抛出带行号错误。

### 6.7 不支持节点

对象、调用、成员访问、未知 AST 节点均明确失败。不会静默忽略节点或输出不完整 TAC。

详见 `docs/ir.md`。

### 6.8 当前指令集与循环语义（Stage 4C/4D）

当前 `TacKind` 在 `ASSIGN/BINARY/UNARY/GOTO/IF_FALSE/LABEL/EVAL` 基础上新增：

```text
result = LOOP_TEST start end step index
result = LOOP_VALUE start end step index
```

二者是 Lang 自定义高层 IR 扩展，不是标准 TAC 或机器码指令。`LOOP_TEST` 根据快照参数和内部迭代索引判断候选有效性与错误；`LOOP_VALUE` 计算候选值。`start/end/step` 按源码顺序各求值一次并保存临时变量快照。

当前循环语义：全整数且安全范围内走整数路径，任一浮点参数走 IEEE-754 binary64；浮点候选使用 FMA，不使用 ULP 容差；正步长严格 `candidate <= end`，负步长严格 `candidate >= end`，后续候选必须沿步长方向严格前进；非有限候选、零步长、无进展、整数越界均报错。候选命中终点时执行当前轮后正常退出，越界时正常退出，范围内仍有第 100001 个候选时报告迭代上限错误。`break` 直接退出，`continue` 汇入终点检查。TAC 测试执行器使用 Python 3.13+ 的 `math.fma`，缺失时明确失败，纯整数路径不依赖 FMA。

## 7. 关键算法说明

### 7.1 表达式后序遍历

```text
emitExpr(BinaryExpr(lhs, op, rhs)):
    left  = emitExpr(lhs)
    right = emitExpr(rhs)
    temp  = newTemp()
    emit(temp = left op right)
    return temp
```

时间复杂度与 AST 节点数成线性关系。

### 7.2 标签分配

每次需要标签时调用 `newLabel()`，返回 `L1`、`L2`……，不复用已分配名称。

### 7.3 循环上下文栈

进入循环时把结束标签和增量标签压栈；`break/continue` 只读取栈顶。嵌套深度为 d 时，查询复杂度 O(1)，栈空间 O(d)。

### 7.4 测试用 TAC 验证

测试验证器按行解析指令：

- 第一遍记录标签并检查重复。
- 检查所有跳转目标存在。
- 按顺序记录已经定义的 `tN`，使用前必须已出现。
- 执行阶段用程序计数器 pc 模拟 `GOTO/IF_FALSE`。

## 8. 环境配置步骤

本次真实验收环境：

- Windows
- Visual Studio 2022 Community，MSVC 19.44
- Windows SDK 10.0.26100.0
- CMake 4.2.0-rc3
- Python 3.14.7（早期改名验收环境；当前全量测试最低要求为 Python 3.13+）

配置步骤：

1. 安装 Visual Studio 2022 或 Build Tools。
2. 勾选 MSVC x64/x86 生成工具和 Windows SDK。
3. 安装 CMake 3.16+。
4. 安装 Python 3.13+ 及带 `math.fma` 的标准库（全量测试需要；编译器本体不依赖 Python；CI 固定 Python 3.13）。
5. 打开 PowerShell，进入仓库目录。
6. 确认：

```powershell
cmake --version
python --version
```

## 9. 分步运行步骤

### 9.1 配置

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

### 9.2 构建

```powershell
cmake --build build --config Release --parallel 4
```

输出：

```text
build\bin\Release\lang.exe
```

### 9.3 词法分析

```powershell
.\build\bin\Release\lang.exe --tokens examples\compiler\expression.gen
```

### 9.4 语法分析与 AST

```powershell
.\build\bin\Release\lang.exe --ast examples\compiler\expression.gen
```

### 9.5 生成 TAC

```powershell
.\build\bin\Release\lang.exe --emit-ir examples\compiler\expression.gen
.\build\bin\Release\lang.exe --emit-ir examples\compiler\control_flow.gen
```

### 9.6 默认解释与 JSON

```powershell
.\build\bin\Release\lang.exe examples\in\e1.gen --pretty
.\build\bin\Release\lang.exe examples\in\poker.gen --pretty
```

### 9.7 自动化测试

```powershell
ctest --test-dir build -C Release --output-on-failure
```

## 10. 早期测试用例和实际测试结果（历史快照）

### 10.1 基线测试

改造前：

- MSVC 编译成功，有 3 条警告。
- 11 个原示例中 9 个与基准一致。
- `e1` 缺少对象字段，`e2` 缺少 `c`。
- `e3` 的旧基准来自“对象内赋值优先改全局变量”的历史提交，与 `e1/e2` 的对象字段基准互相矛盾。统一对象字段优先级后，`e3` 实际会保留对象字段 `"sum": 25`，因此同步更新了 `examples/out/e3.json`；`sum_1/sum_2/sum_3` 仍为 55/45/25。
- CTest 1/1 失败，原因是测试引用不存在的 `scripts/generate_poker_deck.gen`。
- 未知参数和缺失 `--output` 值静默成功。

### 10.2 早期改名阶段历史测试

当时完整验证使用 `build/stage5`（**历史路径**；当前交付要求项目内不保留构建目录，验收构建放在项目外）：

```text
1/5 Test #1: test_lexer ....................... Passed
2/5 Test #2: test_parser ...................... Passed
3/5 Test #3: test_ir .......................... Passed
4/5 Test #4: test_cli ......................... Passed
5/5 Test #5: test_interpreter ................. Passed

100% tests passed, 0 tests failed out of 5
```

当时测试脚本共 51 个子用例并全部通过；后续 Stage 1、3A–C、4C–D 扩充到当前 134 项。以下 51 项仅作为早期阶段证据保留：

```text
51 tests, 51 passed, 0 failed
```

其中 IR 用例实际验证了：

- `t1 = b * 2`、`t2 = a + t1`、`c = t2` 的指令顺序。
- 标签唯一、跳转目标存在、临时变量先定义后使用。
- `if/elif/else` 选择正确分支。
- 1 到 5 求和为 15。
- 早期阶段记录的负步长、动态步长和零步长兼容行为；零步长归一化为 1 已在 Stage 3C/4C 后续整改中改为运行时错误，不能作为当前语义。
- 嵌套循环结果为 4。
- `break/continue` 执行块和跳转结果为 `sum=18, skip=3, stop=7`。
- 循环外流程语句、对象、调用、成员访问均返回错误且消息带行号。
- 11 个原示例 JSON 全部与基准一致。

早期命令输出见 `docs/course_design/test_record.md`；当前脚本统计、Stage 4D/4E 历史执行记录及未验证事项见该文件后半部分。

## 11. 原有项目与本次改造的区别

| 方面 | 原始项目 | 改造后 |
| --- | --- | --- |
| Lexer | 基本可用，跨行字符串行号有误 | 修复行号、类型转换和诊断 |
| Token 观察 | 无 | `--tokens` |
| Parser | 递归下降，存在移动后访问和行号错误 | 修复两处前端问题并显示词法错误 |
| AST 观察 | 无 | `AstPrinter` + `--ast` |
| 中间代码 | 无 | 独立 `IrGenerator` + `--emit-ir` |
| 表达式 IR | 无 | 算术、比较、逻辑、一元、优先级 |
| 控制流 IR | 无 | 分支、循环、嵌套、break/continue |
| 不支持节点 | 无统一行为 | 带行号失败，不静默忽略 |
| 解释器 | e1/e2 与基准冲突 | 对象字段读写优先级统一，11 个示例通过 |
| 命令行 | 仅默认模式，部分参数静默忽略 | 四种互斥模式、帮助、完整错误码 |
| 构建 | scripts 路径失效，测试失败 | 显式源清单，安装规则修正 |
| 测试 | 1 个失效 CTest | 早期阶段 5 类 CTest、51 个子用例；当前脚本 134 项 |
| 文档 | 含未实现功能描述和错误路径 | 与实际实现同步，并记录限制 |

Git 证据：

- 原始功能可从 `git log`、原 `src/lexer.cpp`、`src/parser*.cpp`、`src/interpreter*.cpp` 查看。
- 本次修改在当前工作区，尚未提交或推送。
- 提交前可运行：

```powershell
git status --short
git diff --stat
git diff -- src include CMakeLists.txt tests docs
```

将当前工作区与基线提交 `97a9a5b0` 比较，即可区分原有代码与本次新增内容。

## 12. 参考代码来源

1. 原始 LuduScript 仓库：<https://github.com/Sigma-Eleven/LuduScript>，包括原 Lexer、Parser、AST、Interpreter、示例、语法文档和随仓库附带的 `include/nlohmann/json.hpp`。
2. C++17 标准库：`std::string`、`std::vector`、`std::unique_ptr`、`std::optional`、`std::unordered_set`、`std::runtime_error`，以及 `<fstream>`、`<sstream>`、`<iomanip>`、`<stdexcept>`、`<cctype>`。
3. CMake 与 CTest：项目配置、安装规则和测试注册。
4. Python 3.13+ 标准库（含 `math.fma`）：`subprocess`、`tempfile`、`pathlib`、`json`、`re`、`argparse` 等，用于全量测试、浮点 TAC 验证和脚本工具；编译器本体不依赖 Python。
5. 本次新增 C++ 代码由 AI 在本任务中编写，任务需求来自用户提供的课程设计改造说明。

本次没有下载或复制其他编译原理课程代码。`nlohmann/json.hpp` 是原仓库已有文件，本次未新增第三方编译依赖。

## 13. AI 辅助使用说明

### 13.1 AI 实际完成的工作

在当前 Codex 工作会话中，AI 根据用户提供的课程设计要求和本地仓库路径完成了：

1. 逐文件阅读原 Lexer、Parser、AST、Interpreter、CMake、README、语法文档和全部示例。
2. 在全新 VS 2022 构建目录中复现基线配置和编译。
3. 运行原 11 个示例并与 JSON 基准做语义比较，发现 `e1/e2` 额外缺陷。
4. 执行原 CTest，确认其引用不存在的 `scripts/generate_poker_deck.gen`。
5. 检查错误参数行为，确认未知参数和缺失 `--output` 值被静默忽略。
6. 修复 Lexer 跨行行号和 Parser 求值顺序/行号问题。
7. 编写 `AstPrinter`、Token 输出和 `IrGenerator`。
8. 重构命令行入口并实现退出码规则。
9. 修复解释器对象字段读写优先级并回归 11 个示例。
10. 最初编写 51 项系统测试、TAC 验证器和 CMake CTest 注册；后续阶段扩充至当前 134 项，Stage 1–4E 的后续 AI 工作见第 16 节。
11. 更新 README、语法与架构/测试文档，并编写课程设计材料。
12. 执行全新构建、CTest、示例与错误分支验收。
13. 编写截图渲染脚本，调用真实可执行文件并把实际输出生成 5 张 PNG 运行结果图。

### 13.2 AI 提供的实现建议

- 不修改语言语法，保留原 AST 和递归下降 Parser。
- TAC 使用文本指令并通过 `IrProgram` 保留结构化表示。
- 表达式使用后序临时变量生成，天然保持优先级。
- 循环控制使用上下文栈，避免嵌套跳转错误。
- 动态步长在 IR 中判断零值和正负。
- IR 阶段拒绝对象/调用/成员访问，避免生成语义不完整的伪代码。
- 测试调用真实可执行文件，并用测试专用执行器抽查 TAC 语义。

### 13.3 哪些代码由 AI 协助编写

本次新增：

- `include/ast_printer.h`、`src/ast_printer.cpp`
- `include/ir_generator.h`、`src/ir_generator.cpp`
- `tests/run_tests.py`、`tests/tac_validator.py`
- `docs/architecture.md`、`docs/lexer.md`、`docs/parser.md`、`docs/ir.md`、`docs/testing.md`
- `docs/course_design/project_audit.md`、`materials.md`、`report.md`、`README.md`、`test_record.md`
- `examples/compiler/*.gen`

本次由 AI 修改：

- `include/lexer.h`、`src/lexer.cpp`
- `src/parser.cpp`、`src/parser_expr.cpp`
- `include/interpreter.h`、`src/interpreter.cpp`、`src/interpreter_stmt.cpp`
- `src/main.cpp`
- `CMakeLists.txt`
- `README.md`、`docs/syntax.md`
- `examples/out/e3.json`

### 13.4 人工贡献的真实记录

截至本文档编写时，真实发生的人工输入为：

- 用户提供完整课程设计改造要求。
- 用户提供原项目本地仓库位置并确认改造成果；项目现已统一迁移到 `D:\all\编译原理\keshe\lang`。
- 用户询问示例编号 `e1/e2` 的含义。

截至此时：

- 没有虚构“人工编写比例”。
- 没有把 AI 生成的代码声称为人工手写。
- 尚未发生用户对本次新增代码的人工修改；若用户随后进行了人工检查、修改或调试，应在提交前如实补充到本节。

### 13.5 如何验证 AI 生成代码

已执行的机器验证：

1. MSVC `/W4 /utf-8` Release 构建 0 警告。
2. 5 个 CTest 全部通过。
3. 最初 51 个端到端断言全部通过（早期历史结果；当前脚本为 134 项，后续历史执行见第 16 节）。
4. 11 个原示例 JSON 全部与基准一致。
5. TAC 经结构校验和简化执行验证。
6. 非法 Token、语法、IR 节点和命令行参数均验证非零退出码。
7. 5 张运行结果 PNG 均由最终命令输出生成，并已人工目视检查图像内容。

仍需人工完成：

1. 本人阅读关键代码和文档，确认理解设计。
2. 在本人电脑按 README 从零运行一次。
3. 检查截图与报告排版。
4. 根据本人实际参与情况补充人工贡献、姓名、学号。

## 14. 项目总结

本次改造保留了原 LuduScript 的有效前端和解释器，在其上增加了可观察的 Token、AST 文本输出和独立 TAC 生成器，使 Lang Compiler 具备“源程序 → Token → AST → 三地址码”的完整前端到中间代码流程。默认模式继续输出原 JSON，对象相关功能没有被删除。

同时，改造修复了原项目已确认的前端缺陷、对象作用域不一致、失效 CMake 测试和宽松参数处理，并使用真实构建与自动化测试验证。当前结果支持课程设计中“词法分析、语法分析、中间代码生成、分步运行、测试和文档”的核心要求。

## 15. 尚未解决的问题与后续方向

1. 没有目标代码生成后端，不产生汇编或机器码。
2. IR 不支持对象、函数调用、成员访问和数组。
3. 没有静态类型检查、符号表语义分析或优化 pass。
4. Parser 遇到第一个错误就停止，没有恢复策略。
5. TAC 是面向课程的线性文本 IR，没有 SSA 和循环变量符号表隔离。
6. 测试用 TAC 执行器仅用于验证当前项目定义的 TAC 子集，不生成汇编或机器码，也不是正式运行环境或目标代码后端。
7. 报告首页信息、最终人工复核说明需用户本人补齐并核对；`04_emit_ir.png` 是旧循环 TAC 截图，等待 Stage 5C 用真实程序重新生成。

## 16. Stage 1–4E 后续整改与当前状态

第 1–15 节保留早期过程。后续阶段在不改写历史事实的前提下完成：

| 阶段 | 后续工作 |
| --- | --- |
| Stage 1 | 修复 Interpreter 嵌套对象上下文丢失和 `break/continue` 路径块作用域泄漏，采用 RAII/上下文守卫并新增回归测试 |
| Stage 3A | 修复初始化块首条赋值前瞻、单表达式后的单个可选分号，保留多分号拒绝 |
| Stage 3B | 统一 Interpreter 与 IR Generator 的初始化块末尾表达式、嵌套 `if`、分支声明/赋值和未命中返回规则 |
| Stage 3C | 初次实现整数/浮点循环、零步长错误和 `LOOP_TEST/LOOP_VALUE`；随后独立审计发现 ULP 容差误收真实越界候选、大尺度 FMA 重复候选两个缺陷，因此该版本不是最终正确语义 |
| Stage 4A–4B | 只读比较严格 binary64 与十进制精确方案，确认删除 ULP 容差、使用 FMA、严格边界和严格进展检查 |
| Stage 4C | 删除全部 ULP 容差；候选非有限 → 严格进展 → 严格边界 → 迭代上限的顺序统一落到 Interpreter 与 TAC 测试执行器；命中终点时执行当前轮后正常退出 |
| Stage 4D | 删除普通乘加回退；Python 缺少 `math.fma` 时明确报告需要 Python 3.13+，纯整数路径保持可用；补齐浮点 100000 次成功、第 100001 个候选越界正常结束及范围内报上限的自动化测试 |
| Stage 4E | GitHub Actions 固定 Python 3.13、验证 `math.fma`、向 CMake 传入同一解释器、执行 Release 构建、CTest 和完整 Python 套件，测试成功后才上传附件；发布条件未扩大 |
| Stage 5A–5B | Stage 5A 只读审计文档与截图；Stage 5B 仅整改 Markdown，统一当前语义、测试口径和历史/未验证状态，不改源码、测试、CI 或 PNG |

### 16.1 当前测试口径

当前 `tests/run_tests.py` 静态统计为 Lexer 5、Parser 23、IR/循环 53、CLI 11、Interpreter/示例 42，共 **134** 项。Interpreter/示例的 42 项包含 31 个静态用例和 11 个动态 JSON 示例；11 个示例已计入 134，不能重复加算。TAC 执行器每次执行最多 10,000,000 步，循环候选上限为 100,000，二者不是同一计数器。

### 16.2 历史执行记录与未验证事项

- Stage 4D 历史执行记录：Python **134/134** 通过。
- Stage 4E 本地历史执行记录：Python 3.13.11 下 Python **134/134**、CTest **5/5**。
- Stage 4D/4E 结果由先前阶段实际命令产生，不是 Stage 5B 文档修改时重新运行的结果。
- GitHub Actions 三平台真实运行尚未触发验证，不能写作 CI 已通过。
- `docs/course_design/screenshots/04_emit_ir.png` 仍是旧循环 TAC 截图，必须在 Stage 5C 用真实程序重新生成；Stage 5B 未修改任何 PNG。
- 报告姓名、学号、班级、本人实际贡献、指导教师和提交日期继续保持待填写，不推定贡献比例。
