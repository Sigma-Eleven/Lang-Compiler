# LuduScript 原有项目审查报告

> 历史归档说明：本文仅记录改名前原项目的审查基线；其中旧 DSL 已不是当前产品，
> 相关源码、测试和示例已从当前仓库删除。原始历史仍保存在 Git 与正式备份中。

> 历史基线说明：本文记录项目改名为 Lang Compiler 之前，对原项目 LuduScript 的只读审查结果。文中的原仓库 URL、旧可执行文件名和旧目录路径仅用于交代历史事实；当前项目统一使用 Lang Compiler / Lang。

## 审查范围与基线

- 审查日期：2026-12-20
- 原始仓库：<https://github.com/Sigma-Eleven/LuduScript>
- 基线提交：`97a9a5b0`（`main`，与 `origin/main` 一致）
- 审查对象：`include/`、`src/`、`CMakeLists.txt`、`README.md`、`docs/syntax.md`、`examples/in/`、`examples/out/`
- 审查方式：逐文件阅读、全新目录配置构建、运行全部示例并对比 JSON、执行 CTest、检查命令行错误分支

## 原有功能

### 已确认可以工作

1. `Lexer` 能识别当前语言使用的基本 Token：整数、浮点数、字符串、标识符、关键字、界符和大多数运算符。
2. `Lexer` 支持空白、换行、单行 `//` 注释及字符串转义。
3. `Parser` 使用递归下降分析，表达式优先级从低到高为：
   `||`、`&&`、`== !=`、`< <= > >=`、`+ -`、`* / %`、一元 `- !`、基本表达式。
4. `AST` 能表示声明、赋值、表达式、`if/elif/else`、`for`、`obj`、`break`、`continue`、函数调用和成员访问语法节点。
5. `Interpreter` 能执行变量、对象、条件、循环及初始化块，并生成 JSON 数组。
6. `--pretty`、`--output/-o`、`--output=` 在参数完整时能够工作。
7. 使用 MSVC 19.44（Visual Studio 2022）可以在全新目录中配置并编译当前 `main`。

### 基线执行结果

配置与构建命令：

```powershell
cmake -S . -B build\audit-vs -G "Visual Studio 17 2022" -A x64
cmake --build build\audit-vs --config Release --parallel 4
```

构建成功，生成 `build/audit-vs/bin/Release/luduscript.exe`。MSVC 报告 3 条警告：

- `src/interpreter.cpp` 中局部变量 `val` 遮蔽外层同名变量。
- `src/interpreter.cpp` 中 `evalCall` 的参数 `c` 未使用。
- `src/interpreter.cpp` 中 `evalAccess` 的参数 `a` 未使用。

全部 11 个 `examples/in/*.gen` 已用改造前程序运行，并与 `examples/out/*.json` 做 JSON 语义比较：

- 通过：`e3`、`e4`、`e5`、`e6`、`e7`、`e8`、`e9`、`e10`、`poker`，共 9 个。
- 不一致：`e1`、`e2`。
- `e1` 实际输出缺少 `a`、`b`、`c`、`d`、`flag`、`name` 字段，仅有 `class`、`id`、`version`。
- `e2` 实际输出缺少字段 `c`。

原因已定位到 `src/interpreter_stmt.cpp` 的对象内赋值分支：它先在全局变量栈中查找同名变量，找到后直接更新全局变量，没有按示例和语法文档的预期写入当前对象。`e1` 在对象内给全局同名变量 `a/b/c/d` 赋值，`e2` 在对象内给全局同名变量 `c` 赋值，因此触发该问题。

## 已确认问题

### 词法分析

1. 字符串中出现原始换行符时，`line` 没有递增，后续 Token 行号错误。
2. 字符串中反斜杠后紧跟换行符时，`line` 同样没有递增。
3. 未闭合字符串只返回 `UNKNOWN`，Token 中没有可区分的诊断原因。
4. `std::isalpha`、`std::isalnum`、`std::isdigit` 直接接收 `char`；对负值字符存在未定义行为风险。
5. 非法字符虽返回 `UNKNOWN`，但没有独立的词法错误接口或可读说明。

### 语法分析

1. `ExprStmt` 构造表达式为
   `std::make_unique<ExprStmt>(std::move(expr), expr->line)`。
   实参求值顺序不明确，移动 `expr` 后再访问 `expr->line` 存在空指针解引用风险。
2. 初始化块把第一个表达式转换为 `ExprStmt` 时使用 `cur.line`，记录的是表达式之后当前 Token 的行号，不是表达式自身行号。
3. `Parser` 遇到 `UNKNOWN` 时只生成一般语法错误，不能直接展示未闭合字符串、非法字符等词法原因。
4. 语法错误后没有恢复机制，首个错误即终止；这是当前递归下降设计的限制，不影响“错误即失败”的要求。

### AST 与解释器

1. 项目没有 AST 文本序列化或可视化输出接口。
2. 对象体内赋值优先修改外层同名变量，导致 `e1`、`e2` 与仓库基准输出不一致。
3. `CallExpr`、`AccessExpr` 可以被 Parser 构造，但 Interpreter 明确不支持，错误信息不包含源码行号。
4. `break`、`continue` 在循环外会出现未捕获的内部控制异常，错误信息不清晰。

### 构建与命令行

1. `CMakeLists.txt` 安装规则引用不存在的 `scripts/` 目录。
2. `CMakeLists.txt` 的 CTest 目标运行不存在的 `scripts/generate_poker_deck.gen`，基线执行 `ctest` 为 0/1 通过。
3. `CMakeLists.txt` 使用 `GLOB_RECURSE` 收集源文件，新增文件后需要重新配置。
4. 命令行只支持默认解释模式，没有 `--tokens`、`--ast`、`--emit-ir`、`--help`。
5. 未知参数会被静默忽略并返回 0。
6. `--output` 缺少参数值时会被静默忽略并返回 0。
7. 多个模式或重复位置参数缺少校验。

### 文档与示例

1. `README.md` 的构建后运行命令写成 `./bin/luduscript examples/in/e1.gen`，但按 README 进入 `build/` 后，示例实际位于 `../examples/in/`，路径不一致。
2. `README.md` 将 `output`、`print`、`random`、`shuffle`、`length`、`push`、`pop` 列为内置函数，但当前 `Interpreter::evalCall` 对所有函数调用都报 “Function calls not supported”。
3. `README.md` 提到数组操作，但 AST、Lexer 和 Interpreter 均没有数组类型及数组字面量。
4. `docs/syntax.md` 示例写有 `true&false`，Lexer 实际只识别逻辑与运算符 `&&`。
5. `docs/syntax.md` 声称字面量和运算符不能单独作为表达式，但当前 Parser 接受任意 Primary 作为表达式语句。
6. 仓库没有自动化系统测试，也没有 IR、架构、课程设计过程材料。

## 需要修改的文件

### 前端与解释器

- `include/lexer.h`、`src/lexer.cpp`
- `include/parser.h`、`src/parser.cpp`
- `include/interpreter.h`、`src/interpreter_stmt.cpp`、`src/interpreter.cpp`

### 新增模块

- `include/ast_printer.h`、`src/ast_printer.cpp`
- `include/ir_generator.h`、`src/ir_generator.cpp`
- `src/main.cpp`（多模式命令行集成）

### 构建、测试与文档

- `CMakeLists.txt`
- `README.md`、`docs/syntax.md`
- `docs/architecture.md`、`docs/lexer.md`、`docs/parser.md`、`docs/ir.md`、`docs/testing.md`
- `docs/course_design/` 下的课程设计报告材料
- `tests/` 下的可重复系统测试与 TAC 验证工具
- 新增编译器演示输入和基准输出（不删除任何原有示例）

## 计划新增的模块

1. **Token 序列输出**：保留现有 `Lexer::nextToken()`，增加 Token 类型名称与诊断信息，由命令行 `--tokens` 展示类型、内容、行号。
2. **AST 可视化**：只读遍历现有 AST 节点，输出带层级、类型、名称和行号的文本树。
3. **独立 IR Generator**：直接消费 AST，生成三地址码；维护临时变量计数器、标签计数器和循环上下文栈。
4. **TAC 系统测试与验证器**：验证指令结构、临时变量、标签唯一性和跳转目标，并可对不含对象的数值 TAC 做执行验证。
5. **课程设计文档集**：区分原仓库已有能力、本次新增能力、实测结果和未实现范围。

## 可能影响原有功能的改动

1. 修复对象内赋值优先级后，`e1`、`e2` 输出会变为仓库已有 `examples/out/e1.json`、`e2.json` 的预期结果；其余对象示例需要回归确认。
2. Lexer 增加诊断字段不改变现有 Token 枚举值和 `nextToken()` 调用方式。
3. Parser 仅修复求值顺序、行号和词法错误展示，不改变现有语法。
4. 默认模式继续调用原有 Interpreter 并输出 JSON；`--tokens`、`--ast`、`--emit-ir` 与默认模式互斥。
5. IR 生成支持基本类型、变量、算术/比较/逻辑/一元表达式、初始化块、`if/elif/else`、`for`、`break`、`continue`；对象语句、函数调用和成员访问将明确报错，不静默跳过。
6. CMake 最低版本提高到现有环境可用的明确目标，保留 C++17，不引入第三方运行时依赖；系统测试使用标准库 Python 3 作为测试运行器。

## 第一阶段结论

原项目的 Lexer、Parser、AST、Interpreter 和 JSON 输出主体可以复用，不需要推倒重写。主要工作应集中在：修复已定位的前端与对象赋值缺陷、增加只读的 Token/AST 展示层、新增独立 TAC 生成器、重构命令行参数校验、修复构建测试配置，并用真实测试结果支撑文档。
