# Lang Compiler 课程设计报告

> 历史归档说明：本文是旧 DSL 与早期课程设计阶段报告，文中的 `lang` 命令、旧
> 语法、示例、134 项测试、截图状态及 CI 待验证描述均为历史事实。当前源码已
> 移除旧 DSL，仅维护 cfront；当前说明见根目录 README、docs/testing.md 和
> docs/cfront 契约。

**项目名称：** Lang Compiler  
**项目定位：** Lightweight DSL Compiler and Interpreter  
**学院：** 待填写  
**专业：** 待填写  
**班级：** 待填写  
**成员姓名：** 待填写  
**学号：** 待填写  
**指导教师：** 待填写  
**完成日期：** 待填写

> 文档状态说明：本文件是正式课程设计报告的正文草稿，技术章节已按 Stage 5B 的当前源码、134 项测试脚本和 Stage 1–4E 记录更新；个人身份信息、本人实际贡献细节、最终人工复核意见及 Stage 5C 待重新生成的 TAC 截图尚待完成，不能视为已签核的最终提交版。

## 摘要

本课程设计以 C++17 实现一个轻量级领域特定语言编译器与解释器 Lang Compiler。项目提供从源程序到中间表示的完整前端流程：Lexer 将源文本转换为 Token，Parser 通过递归下降构造 AST，AstPrinter 输出可观察语法树，Interpreter 提供默认解释执行与 JSON 输出，IrGenerator 将 AST 编译为三地址码（TAC）。命令行支持默认解释、`--tokens`、`--ast`、`--emit-ir` 四种互斥模式，并实现错误码、输出文件、CTest 和 Python 系统测试。

本项目不是从零原创。其基础结构和部分功能来自原 LuduScript 项目（<https://github.com/Sigma-Eleven/LuduScript>）。本次工作保留了原 Lexer、Parser、AST、Interpreter 与 JSON 能力，修复了若干前端和作用域缺陷，新增 AST 输出、TAC 生成、分阶段 CLI、自动化测试和课程材料，并将项目独立更名为 Lang Compiler。

**关键词：** C++17；编译原理；词法分析；递归下降；抽象语法树；三地址码；解释器

## 1. 项目背景与设计目标

### 1.1 原始项目背景

原始项目地址：<https://github.com/Sigma-Eleven/LuduScript>

原始项目是一个面向游戏卡牌数据生成的 DSL，已经包含：

- 词法分析 Lexer
- 语法分析 Parser
- 抽象语法树 AST
- 树遍历解释器 Interpreter
- 对象与 JSON 输出
- `num`、`str`、`bool`、`obj`、`if/elif/else`、`for`、`break/continue` 等语法

### 1.2 本次设计目标

1. 在原有代码基础上增加可独立观察的 Token 和 AST 输出。
2. 新增独立的 IR Generator，将 AST 转换为三地址码。
3. 保留默认 Interpreter 与 JSON 输出。
4. 支持 `if/elif/else`、循环、嵌套循环和 `break/continue` 的 TAC 控制流。
5. 对不支持的 AST 节点明确报错并包含源码行号。
6. 建立可重复的自动化测试和真实运行结果记录。
7. 将项目对外名称、目录、CMake、可执行文件、命名空间、文档和截图统一为 Lang Compiler / Lang。
8. 如实保留原项目来源、已有功能、本次修改和 AI 辅助过程。

## 2. 需求分析与项目范围

### 2.1 功能需求

- 识别关键字、标识符、数值、字符串、注释、运算符和界符。
- 构造表达原有优先级关系的 AST。
- 使用三地址码表示算术、比较、逻辑、一元运算和临时变量。
- 将分支和循环转换为标签与条件/无条件跳转。
- 保留原解释器和对象 JSON 功能。
- 命令行模式互斥，错误时返回非零退出码。

### 2.2 非功能需求

- 使用 C++17，不引入新的编译器运行时依赖。
- 在 Windows MSVC 环境可配置、编译和测试，同时保持 CMake 跨平台配置。
- 测试必须检查实际文件、文本、JSON 和退出码。
- 不在未经用户确认的情况下把对象、函数调用或成员访问描述为已支持 IR。
- 不虚构成员信息、人工贡献、测试结果或截图。

### 2.3 支持边界

IR 阶段支持基本类型、变量、初始化块、算术/比较/逻辑/一元表达式、分支和循环。对象构造、函数调用和成员访问在 IR 模式中明确报错，对象完整执行继续由默认解释模式负责。项目不生成汇编或机器码，也没有优化 pass。

## 3. 总体架构

```text
源代码 (.gen)
    |
    v
 Lexer -- --tokens --> Token 序列
    |
    v
 Parser --> 词法/语法错误
    |
    v
   AST
    |
    +--> AstPrinter --ast --> 文本树
    |
    +--> Interpreter (默认) --> JSON
    |
    +--> IrGenerator --emit-ir --> TAC
```

活动 C++ 模块统一使用 `namespace lang`。`src/legacy/reference_compiler.cpp` 是原项目遗留参考实现，不参与活动构建，也不加入新命名空间。第三方 `include/nlohmann/json.hpp` 保持原样。

主要模块职责：

| 模块 | 职责 |
| --- | --- |
| `Lexer` | 源文本到 Token |
| `Parser` | Token 到 AST，递归下降和优先级处理 |
| AST | 保存程序结构与源码行号 |
| `AstPrinter` | 只读输出 AST 层级文本 |
| `Interpreter` | 默认树遍历执行与 JSON 输出 |
| `IrGenerator` | AST 到 TAC |
| `main.cpp` | 命令行参数、模式分派、文件读写和退出码 |

## 4. 词法分析设计

### 4.1 Token 类型

Token 保存类型、内容、行号和诊断消息。主要类型包括：

- 结束与标识符：`END`、`IDENT`
- 字面量：`NUMBER`、`STRING`、`KW_TRUE`、`KW_FALSE`
- 类型与对象关键字：`KW_NUM`、`KW_STR`、`KW_BOOL`、`KW_OBJ`
- 控制关键字：`KW_IF`、`KW_ELIF`、`KW_ELSE`、`KW_FOR`、`KW_BREAK`、`KW_CONTINUE`
- 界符与运算符
- 错误：`UNKNOWN`

### 4.2 扫描过程

`Lexer::nextToken()` 先跳过空白和 `//` 注释，再按运算符、界符、标识符、数字和字符串规则匹配。标识符扫描后检查保留字；数字区分整数与小数；字符串支持 `\n`、`\t`、`\"`、`\\`。

### 4.3 本次修复

- 字符串原始换行及转义换行时正确递增行号。
- `std::isalpha` 等调用先转换为 `unsigned char`，避免未定义行为。
- 未闭合字符串和非法字符提供不同诊断。
- 新增 Token 类型名称与 `--tokens` 输出。

## 5. 语法分析设计

Parser 采用递归下降。表达式优先级从低到高为：

```text
|| -> && -> == != -> < <= > >= -> + - -> * / % -> 一元 - ! -> Primary
```

语句包括变量声明、赋值、表达式、`if/elif/else`、`for`、对象、`break` 和 `continue`。赋值语句通过复制 Lexer 状态进行前瞻。声明支持默认初始化、单表达式初始化和复杂初始化块。

本次修复：

1. 构造 `ExprStmt` 前先保存 `expr->line`，再移动 `expr`，避免未指定求值顺序导致的空指针风险。
2. 初始化块首个表达式语句保留原表达式行号。
3. Parser 在发现 `UNKNOWN` 时直接报告词法错误。
4. 数值字面量越界时给出带行号错误。

Stage 3A 进一步修复了初始化块解析：

1. 初始化块首 Token 为 `IDENT` 时，通过 Lexer 副本检查下一 Token；若为 `ASSIGN` 则跳过单表达式快速路径，按语句块解析，严格区分 `ASSIGN` 与 `EQ`，且不改变主 Lexer 状态。
2. 单表达式快速路径后只消费一个可选分号；随后是 `}` 时保持单表达式初始化语义，后面还有语句时按原行号转换为首条 `ExprStmt` 并继续解析。
3. 多个连续分号仍按非法语法拒绝，表达式优先级和结合性不变。

## 6. AST 与可视化设计

AST 以 `Node` 保存行号，以 `std::unique_ptr` 管理子树所有权。

表达式节点包括 `LiteralExpr`、`IdentExpr`、`UnaryExpr`、`BinaryExpr`、`CallExpr`、`AccessExpr`；语句节点包括声明、赋值、表达式、分支、循环、对象、流程语句和 `Program` 根节点。

`AstPrinter` 使用 `dynamic_cast` 只读访问节点，输出类型、运算符、变量名、字面量值、层级和源码行号。例如 `a + b * 2` 中加法节点的右子节点是乘法节点，可直接验证优先级。

## 7. 解释器与 JSON 输出

Interpreter 通过环境栈管理变量作用域，支持数值、字符串、布尔和对象 JSON。默认模式不经过 IR，直接遍历 AST，执行完成后将对象数组序列化为 JSON。

本次统一了对象内名称解析优先级：

1. 当前非全局局部变量，例如循环迭代变量。
2. 当前对象字段。
3. 全局变量。

该修复解决了原实现中对象内赋值错误更新全局变量、读取时字段又被全局变量遮蔽的问题。原有 11 个示例经过回归，全部与新基准 JSON 一致；`e1` 示例对象中的名称已更新为 `"Lang"`，`e3` 基准保留对象字段 `sum`。

Stage 1 还修复了两类上下文安全问题：嵌套对象执行时通过上下文守卫保存并在正常或异常退出时恢复外层对象，内层结束后可继续写入外层字段；块执行、循环体、条件体、对象体和初始化块通过 `ScopeGuard` 成对管理作用域入栈/出栈，`break`、`continue`、`return` 路径及运行时异常不会造成变量泄漏或作用域栈累积。

初始化块返回语义在 Stage 3B 统一：顶层末尾直接表达式返回表达式值；顶层末尾 `if` 递归检查命中分支的末尾表达式，分支末尾声明或赋值不返回声明值而返回 `0`，无匹配且无 `else` 返回 `0`；顶层末尾直接声明保留把声明值复制给外层声明的既有行为。Interpreter 与 IrGenerator 均有对应测试。

## 8. 三地址码生成设计

### 8.1 TAC 格式

```text
x = operand
t1 = lhs op rhs
t1 = -operand
t1 = !operand
GOTO L1
IF_FALSE t1 GOTO L2
L2:
EVAL operand
result = LOOP_TEST start end step index
result = LOOP_VALUE start end step index
```

`LOOP_TEST` 与 `LOOP_VALUE` 是项目自定义高层 IR 扩展，不是标准 TAC 指令或目标机器指令。当前项目只输出文本 TAC，不生成汇编或机器码。

### 8.2 表达式翻译

表达式采用后序遍历。先翻译左右子表达式，再申请临时变量并生成运算指令。翻译前遍历 AST 收集用户变量名，临时变量 `tN` 会避开用户同名变量。

### 8.3 控制流翻译

- 分支使用唯一标签、`IF_FALSE` 和 `GOTO`。
- `for` 将 `start/end/step` 按源码顺序各求值一次并保存快照，再以内部迭代索引发射 `LOOP_TEST`、`IF_FALSE`、`LOOP_VALUE`、循环体、终点检查和索引推进。
- 全整数且位于安全范围时走整数路径，任一浮点参数时走 IEEE-754 binary64 路径；浮点候选使用 FMA，不使用 ULP 容差。正步长严格检查 `candidate <= end`，负步长严格检查 `candidate >= end`，候选必须沿步长方向严格前进，否则报告 `Loop iteration made no progress`。
- 零步长运行时报告 `Loop step must not be zero`，不再归一化为 1；非数值、非有限参数、非有限候选和安全整数范围外均有明确错误。
- 候选等于终点时执行当前轮后正常退出；超出范围时正常退出；范围内仍有第 100001 个候选时报告 `Loop iteration limit exceeded`。`break` 直接退出，`continue` 汇入终点检查。
- `LoopContext` 栈保存最近循环的 `breakLabel` 和 `continueLabel`，支持嵌套以及带执行块的流程语句。

Stage 3C 曾首次引入 `LOOP_TEST/LOOP_VALUE`，但其 ULP 容差会把真实越界候选纳入循环，大尺度 FMA 还可能产生重复候选，因此不是最终正确版本。Stage 4C 删除容差、增加严格进展和终点命中检查后才形成当前语义；相关旧实现不应作为最终算法描述。

### 8.4 明确错误

对象构造、函数调用、成员访问、未知节点、循环外 `break/continue` 都会抛出带行号的 `IrError`，不会生成残缺 IR。

## 9. 命令行与错误处理

CMake 可执行目标已统一为 `lang`，程序名为 `lang.exe`。命令行模式：

- 默认：解释执行并输出 JSON。
- `--tokens`：仅词法分析。
- `--ast`：词法、语法分析并输出 AST。
- `--emit-ir`：生成 TAC。

三种分析选项互斥；`--pretty` 仅用于默认模式的 JSON 格式化；`--output/-o` 或 `--output=` 可写文件。退出码：

| 退出码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 1 | 词法、语法、IR 或运行错误 |
| 2 | 参数错误或输入文件错误 |
| 3 | 输出文件错误 |

## 10. 项目命名独立化

最终名称规范：

| 内容 | 名称 |
| --- | --- |
| 项目名称 | Lang Compiler |
| 简称 | Lang |
| 根目录 | `lang` |
| GitHub 仓库名（预留） | `lang` |
| CMake project | `Lang` |
| 可执行文件 | `lang.exe` |
| C++ 命名空间 | `lang` |

活动代码 6 个头文件、9 个编译源文件统一使用 `namespace lang`；第三方 JSON 和历史参考代码除外。CMake、CPack、安装目录、GitHub Actions、测试临时前缀、示例品牌值和 5 张截图全部使用 Lang。旧名称只保留在原项目 URL、来源说明、改造前基线和历史参考文件说明中。

### 10.1 Stage 1–4E 整改记录

| 阶段 | 实际整改 | 当前定位 |
| --- | --- | --- |
| Stage 1 | Interpreter 使用 RAII 守卫恢复嵌套对象上下文、清理块作用域；新增对象/作用域回归测试 | 当前有效 |
| Stage 3A | Parser 修复初始化块首条赋值前瞻、单表达式后的单个可选分号；保留多分号拒绝 | 当前有效 |
| Stage 3B | 统一 Interpreter 与 IR Generator 的初始化块末尾表达式、嵌套 `if`、分支声明/赋值和终点未命中返回规则 | 当前有效 |
| Stage 3C | 初次实现整数/浮点循环参数、运行时零步长错误及 `LOOP_TEST/LOOP_VALUE` | 历史阶段；其 ULP 容差和重复候选缺陷不是最终语义 |
| Stage 4A–4B | 只读比较二进制浮点严格边界与十进制精确语义，最终确认 IEEE-754 binary64 严格方案和检查顺序 | 设计依据 |
| Stage 4C | 删除 ULP 容差，严格边界与严格进展，非有限优先，终点命中后正常退出，补强 Interpreter/TAC 对照测试 | 当前有效 |
| Stage 4D | `tac_validator.py` 缺少 `math.fma` 时明确失败；纯整数不受影响；补齐浮点 100000/100001 边界自动化测试 | 当前有效 |
| Stage 4E | GitHub Actions 固定 Python 3.13、检查 `math.fma`、核对 CMake/CTest 解释器、执行 CTest 与完整 Python 套件，成功后才允许上传和发布 | 配置已写入；真实 Actions 运行尚未验证 |

Stage 5A 已完成只读文档审计并识别旧测试数量、旧循环/TAC 说明和过期截图；Stage 5B 据其整改本文档及配套材料，不修改源码、测试、CI 或 PNG。

## 11. 测试与结果

### 11.1 测试体系

- CTest 注册 `test_lexer`、`test_parser`、`test_ir`、`test_cli`、`test_interpreter`。
- `tests/run_tests.py` 通过子进程调用真实 `lang.exe`。当前脚本共 134 个运行时用例：Lexer 5、Parser 23、IR/循环 53、CLI 11、Interpreter/示例 42；后者包含 31 个静态用例和 11 个动态 JSON 示例，11 个示例已计入 134。
- `tests/tac_validator.py` 验证 TAC 指令格式、标签唯一、跳转目标存在、临时变量先定义后使用，并执行数值/布尔/字符串及 `LOOP_TEST/LOOP_VALUE` 子集。TAC 执行步骤上限为 10,000,000，循环候选上限为 100,000；浮点候选要求 Python 3.13+ 的 `math.fma`。
- 测试工具不链接进编译器，不冒充正式后端。

### 11.2 全新构建结果

编译器本体使用 C++17、CMake 3.16+ 和 C++17 编译器；Windows 验收环境为 Visual Studio 17 2022、MSVC 19.44 与 CMake 4.2.0-rc3。全量测试要求 Python 3.13+ 和 `math.fma`；Stage 4E 本地历史验证使用 Python 3.13.11，CI 配置固定 Python 3.13。编译器本体不依赖 Python。

配置和编译命令：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
```

早期改名验收的历史结果：配置成功，Release 编译 0 警告，生成 `build\bin\Release\lang.exe`。后续阶段为保持交付目录无构建产物，验收构建使用项目外 `lang-build-stage*` 目录；本文不把早期构建写成 Stage 5B 新执行的结果。

### 11.3 自动化结果

```powershell
ctest --test-dir build -C Release --output-on-failure
python tests\run_tests.py --exe build\bin\Release\lang.exe --suite all
```

早期改名验收的历史结果为 CTest 5/5、Python 51/51；当前测试脚本已扩展到 134 项，不能继续把 51 写成当前最终数量。

Stage 4D 历史执行记录为 Python **134/134** 通过；Stage 4E 本地使用 Python 3.13.11 的验证记录为 Python **134/134**、CTest **5/5**。这些是先前阶段记录，不是 Stage 5B 文档整改时重新运行的结果。GitHub Actions 的三平台真实运行尚待提交并推送后触发验证。

### 11.4 功能验证

- 11 个原示例 JSON 全部通过，扑克牌示例生成 54 个对象。
- Token 输出包含类型、内容、行号。
- AST 输出体现 `a + b * 2` 的先乘后加结构。
- 表达式 TAC 为 `t1 = b * 2`、`t2 = a + t1`、`c = t2`。
- 当前 `control_flow.gen` 使用 `LOOP_TEST/LOOP_VALUE`，实际生成 32 行 TAC；测试执行语义为 `total=18`、`result=36`。早期记录的 27 行是旧循环结构，不再代表当前输出。
- 非法字符、未闭合字符串、语法错误、对象 IR、未知参数、缺失文件、缺失输出参数均返回预期非零退出码。
- Stage 4D 测试覆盖缺失 `math.fma` 明确失败、纯整数 TAC 不依赖 FMA、浮点 100000 次成功、第 100001 个范围内候选报上限错误，以及 Interpreter 与 TAC 执行结果对照。

### 11.5 截图状态

运行结果图片位于 `screenshots/`，报告草稿引用如下：

- [01_build_and_ctest.png](screenshots/01_build_and_ctest.png)：早期 Lang CTest 5/5 截图，最终验收前建议刷新。
- [02_tokens.png](screenshots/02_tokens.png)：当前 Token 输出，有效。
- [03_ast.png](screenshots/03_ast.png)：当前 AST 输出，有效。
- [04_emit_ir.png](screenshots/04_emit_ir.png)：仍显示旧循环 TAC，**已过期，必须在 Stage 5C 用真实程序重新生成**。
- [05_json_output.png](screenshots/05_json_output.png)：当前解释器 JSON 输出，有效。

历史验收与 Stage 4D/4E 记录的区别见 `test_record.md`。

## 12. 原项目与本次工作的区别

| 方面 | 原 LuduScript 项目 | Lang Compiler |
| --- | --- | --- |
| 项目名称与构建标识 | LuduScript / luduscript | Lang Compiler / Lang / lang |
| 词法分析 | 已有基础 Lexer | 修复行号与诊断，增加 Token 输出 |
| 语法分析 | 已有递归下降 | 修复行号与移动后访问问题 |
| AST | 已有树结构 | 新增 AstPrinter |
| 中间代码 | 无 | 新增独立 TAC 生成器 |
| 控制流 IR | 无 | 分支、循环、嵌套、break/continue |
| 解释器 | 已有 | 保留并修复对象作用域 |
| 命令行 | 默认执行，部分错误静默 | 四模式、互斥检查、完整退出码 |
| 测试 | 失效 CTest | 5 类 CTest；当前脚本 134 项，历史局部结果分阶段记录 |
| 文档与图片 | 基础 README/语法 | 架构、前端、IR、测试、课程材料和真实截图 |
| 命名空间 | 全局 | 活动模块 `namespace lang` |

## 13. 参考代码来源

1. 原 LuduScript 仓库：<https://github.com/Sigma-Eleven/LuduScript>。原项目提供 Lexer、Parser、AST、Interpreter、示例、部分文档和 `include/nlohmann/json.hpp`。
2. C++17 标准库和 CMake/CTest。
3. Python 3.13+ 标准库用于全量测试、浮点 TAC 验证和图片生成脚本；编译器本体不依赖 Python。
4. 本次新增的 IR、AST 输出、CLI 重构、测试和命名独立化代码由 AI 在用户任务要求下协助完成。

没有把原项目已有代码声称为本次从零编写，也没有复制其他课程设计代码。

## 14. AI 辅助与人工贡献说明

### 14.1 AI 辅助完成的工作

- 阅读并审查原 Lexer、Parser、AST、Interpreter、构建配置、示例和文档。
- 复现原构建、示例差异、失效测试和参数问题。
- 修复前端和对象作用域问题。
- 编写 AstPrinter、IrGenerator、CLI 改造和测试工具。
- 执行 Lang Compiler 的命名空间、CMake、CI、测试、示例、文档和截图统一改名。
- 运行各阶段全新外部目录构建、CTest、Python 测试和错误分支验证。
- 按用户审查要求修复对象上下文/作用域、Parser 初始化块、统一返回语义和严格 binary64 浮点循环；执行 Stage 4A–4B 只读语义分析、Stage 4C 修复、Stage 4D FMA/边界测试及 Stage 4E CI 整改。
- 执行 Stage 5A 只读文档审计，并在 Stage 5B 根据审计事实整改 Markdown；不修改源码、测试或截图。

### 14.2 用户实际参与的工作

已确认的事实：

- 用户提供课程设计原始要求、项目路径和改造目标。
- 用户明确要求保留原项目来源及改造历史。
- 用户在多次审查后最终确定正式名称为 Lang Compiler，简称 Lang。
- 用户要求不得虚构人工贡献、测试结果或截图，并禁止擅自提交、添加远程或推送。
- 用户确认了循环语义决策：允许整数与浮点参数、零步长运行时错误、初始化块末尾 `if` 递归返回、分支末尾声明不返回值、赋值语句不返回值，并批准按阶段实施与审查。

截至本报告草稿生成时，用户尚未完成最终人工复核和答辩准备；若用户进行了代码检查、修改或调试，应在提交前如实补充，不推测比例。本文档中的 AI 操作也不得表述为用户独立手写完成。

### 14.3 已执行的人工复核建议

1. 按 README 在本人电脑重新配置、编译和运行测试。
2. 阅读 `IrGenerator`、Parser 行号修复和 CLI 参数校验代码。
3. 对照 `test_record.md` 检查实际输出。
4. Stage 5C 重新生成过期 TAC 截图后，查看 5 张截图是否满足学校格式要求。
5. 填写个人信息、实际人工贡献和最终日期。

## 15. 总结与已知限制

Lang Compiler 在保留原 LuduScript 前端和解释器的基础上，新增可观察 AST、独立 TAC 生成和分阶段命令行，建立了自动化测试体系，并完成统一命名和仓库独立化。项目能够以 C++17 在 Windows MSVC 下构建，默认解释与对象 JSON 能力保留；Stage 4D/4E 的历史执行记录显示 Python 134/134、CTest 5/5，GitHub Actions 真实结果仍待验证。

已知限制：

- 不生成汇编或机器码。
- IR 不支持对象、函数调用、成员访问和数组。
- 无静态类型检查、优化 pass、SSA 和错误恢复。
- TAC 变量模型不在生成阶段实现循环作用域符号表。
- 测试用 TAC 执行器不是正式运行后端。
- `04_emit_ir.png` 是旧递归循环 TAC，等待 Stage 5C 重新生成；GitHub Actions 真实三平台运行尚未验证。
- 正式报告的姓名、学号、班级、本人贡献和最终人工复核尚待填写。
