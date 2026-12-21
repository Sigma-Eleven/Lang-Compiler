# Lang Compiler 测试说明

## 测试体系

项目使用 Python 3.13+ 标准库编写端到端测试，不依赖 pytest 等第三方测试框架。Python 3.13+ 和 `math.fma` 仅是全量测试与浮点 TAC 验证的要求，编译器本体仍可只用 C++17 和 CMake 构建。测试通过子进程调用当前构建生成的真实 `lang` 或 `cfront` 可执行文件，并检查：

- 退出码
- 标准输出
- 标准错误
- 写入文件的输出内容
- JSON 语义
- TAC 文本结构
- cfront TAC 的基本块、终结指令和 CFG 关系
- cfront 数组 TAC 指令、初始化 must-analysis 与动态越界 trap
- float 数组槽和 float Temp 的 binary64 原始位模式
- 旧 DSL 测试辅助工具对部分 TAC 的执行结果

`tests/run_tests.py` 是旧 DSL Python 测试入口，`tests/tac_validator.py` 是旧 DSL 测试专用的 IR 文本校验与执行工具。`tests/cfront_cli_tests.py` 和 `tests/cfront_v1_core_tests.py` 分别验证 cfront CLI 契约和 v1.0 Core 端到端语义。`tests/cfront_array_test_vm.py` 是 test-only/reference interpreter，`tests/cfront_array_vm_tests.py` 和 `tests/cfront_array_e2e_tests.py` 分别验证数组 TAC 运行时契约和真实 `cfront` 输出到测试 VM 的端到端链路。

## 环境

- CMake 3.16+
- C++17 编译器
- Python 3.13+，且标准库提供 `math.fma`（编译器本体不依赖 Python）

CMake 配置时会查找 Python 3 解释器；找到后注册 Python 驱动的 CTest，并创建 `cfront_cli_tests` 和 `cfront_v1_core_tests` 自定义目标。当前构建共有 15 项 CTest，包括 C++ 测试、旧 DSL 系统套件、差分测试、整数边界测试、cfront IR Verifier、TAC Printer、数组 VM 和数组 E2E。没有 Python 时仍可构建两个编译器，但 Python 驱动的测试不会注册并出现配置警告。当前 CI 明确通过 `actions/setup-python@v5` 固定 Python 3.13，并把该解释器传给 CMake；浮点 TAC 验证缺少 `math.fma` 时会明确失败，不会退回普通乘加。

## 运行方式

以下命令均从仓库根目录执行，使用 Windows、Visual Studio 2022 x64 的 Release 构建产物。

先配置并构建：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
```

### 1. CTest：15 项

```powershell
ctest --test-dir build -C Release --output-on-failure
```

CTest 中的旧 DSL 套件调用 `tests/run_tests.py`，另有 `value_state_tests`、`tests/differential_tests.py`、`tests/integer_boundary_tests.py`、cfront Parser/Semantic/数组 Generator/IR Verifier/TAC Printer 测试，以及 `tests/cfront_array_vm_tests.py` 和 `tests/cfront_array_e2e_tests.py`。

### 2. 旧 DSL Python：145 项

直接运行完整旧 DSL 测试脚本：

```powershell
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite all
```

可按类别运行：

```powershell
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite lexer
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite parser
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite ir
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite cli
python -B tests\run_tests.py --exe build\bin\Release\lang.exe --suite interpreter
```

### 3. cfront CLI：15 项

测试文件为 `tests/cfront_cli_tests.py`。它启动实际构建的 `cfront` 进程，检查帮助、成功编译、`-o` 文件一致性、参数错误、输入/输出错误、诊断、失败时输出文件不变及 UTF-8 输入。

通过 CMake 自定义目标执行：

```powershell
cmake --build build --config Release --target cfront_cli_tests
```

目标依赖 `cfront`，并通过 `$<TARGET_FILE:cfront>` 传入当前配置的可执行文件。等价地，也可以直接调用脚本：

```powershell
python -B tests\cfront_cli_tests.py --exe build\bin\Release\cfront.exe
```

### 4. cfront v1.0 Core E2E：7 项

测试文件为 `tests/cfront_v1_core_tests.py`。它使用真实 `cfront` CLI 子进程，覆盖混合算术与拓宽、显式转换、函数原型与递归、遮蔽和自初始化、全局初始化、赋值表达式结果、数值与字符边界、嵌套控制流与短路 CFG，以及端到端错误诊断矩阵。

通过 CMake 自定义目标执行：

```powershell
cmake --build build --config Release --target cfront_v1_core_tests
```

等价地，也可以直接调用脚本：

```powershell
python -B tests\cfront_v1_core_tests.py --exe build\bin\Release\cfront.exe
```

### 5. cfront v1.1 数组测试 VM：14 项

测试文件为 `tests/cfront_array_vm_tests.py`，被测实现为 `tests/cfront_array_test_vm.py`。它解析 TAC Printer 的规范文本，使用显式调用帧执行 v1.0 九种指令和 `ARRAY_ZERO`、`ARRAY_LOAD`、`ARRAY_STORE`。14 项覆盖全局/局部数组、递归帧隔离、多函数隔离、char 下标、边界访问、负/等于/大于长度的 LOAD/STORE trap、RHS 副作用保留、float 正负零/次正规数/NaN payload 传递、框架错误及 v1.0 标量运行时 trap。

该 VM 明确标注为 **test-only reference interpreter**，不进入 C++ 生产库、`cfront` 或 CLI，不是生产 TAC VM。

```powershell
python -B tests\cfront_array_vm_tests.py
```

该脚本同时注册为 CTest `test_cfront_array_vm`。

### 6. cfront v1.1 数组真实 E2E：12 项

测试文件为 `tests/cfront_array_e2e_tests.py`。每项从真实 `.c` 文件启动当前构建的 `cfront.exe`，解析其规范 TAC，再交给测试 VM 执行，覆盖全局/局部 int/float/char 数组、递归隔离、if/else 与循环控制流、char 下标、动态 LOAD/STORE trap、函数传入越界下标、RHS 副作用后 STORE trap、合法边界、for 初始化和循环体重新 ZERO、函数调用数组元素及短路跳过越界访问。

```powershell
python -B tests\cfront_array_e2e_tests.py --exe build\bin\Release\cfront.exe
```

该脚本同时注册为 CTest `test_cfront_array_e2e`。

## 用例分类

### 词法分析：6 项

- 全部主要 Token 类别、运算符、界符和注释跳过
- 原始多行字符串的行号维护
- 转义换行后的行号维护
- 非法字符诊断
- 未闭合字符串诊断
- 代码、注释和字符串中的原始 NUL 字符拒绝

### 语法分析：24 项

- 声明、默认值、赋值 AST
- 算术优先级树形
- 括号改变树形
- `if/elif/else`、`for`、嵌套与 `break`
- 初始化块第一个表达式行号
- 非法语法行号
- AST 模式词法错误展示
- 初始化块首条赋值、后接表达式/声明/分支/嵌套块
- 单表达式后可选的单个分号、空初始化块和多个分号拒绝
- `IDENT + ASSIGN` 与 `IDENT + EQ` 的前瞻区分
- 函数调用、成员访问前瞻以及原始行号保持

### 中间代码与循环：56 项

- 声明与赋值
- 必需的先乘后加输出
- 一元、括号、浮点和字符串表达式
- 比较与逻辑运算
- 临时变量不与用户 `t1` 冲突
- `if/elif/else` 标签和分支结果
- `for` 闭区间累加
- 负步长与动态步长结果；当前正负零步长作为运行时错误验证
- 嵌套循环上下文
- `break/continue` 执行块与跳转结果
- 循环外 `break`
- 循环外 `continue`
- 对象语句拒绝
- 函数调用拒绝
- 成员访问拒绝
- 初始化块直接表达式、递归 `if`、分支声明/赋值返回 `0` 及作用域清理
- 整数/浮点循环参数、方向不匹配、运行时零步长、参数快照和循环变量作用域
- 浮点严格 binary64 边界、正负 1/2 ULP 越界、次正规数、大尺度无进展和 FMA 溢出
- 浮点路径恰好 100000 次成功、第 100001 个范围内候选报上限错误
- 当前 Python 使用 `math.fma`、缺失 `math.fma` 时浮点候选明确失败、纯整数路径不依赖 FMA
- `break`、`continue`、终点命中、嵌套浮点循环及 Interpreter/TAC 执行结果对照

每个成功 IR 用例都会经过 `--emit-ir`、`validate_ir()` 和适用的 `execute_ir()`；结构验证包括：

- 指令可识别
- 标签唯一
- 跳转目标存在
- 临时变量使用前有定义

数值和基础类型用例还会由测试执行器运行并核对变量结果。

### 命令行：11 项

- `--help`
- 无输入
- 输入文件不存在
- 未知选项
- `--output` 缺少值
- 多个输入文件
- 模式互斥
- `--pretty` 与模式冲突
- `--output/-o`
- `--output=<file>`
- 输出路径不可写

### 解释器与原示例：48 项

- 37 个静态用例覆盖运行错误、对象上下文恢复、嵌套/同级对象、块作用域 RAII、`break/continue` 解栈、初始化块返回、精确数值语义及回归。
- 动态循环对 `examples/in` 全部 11 个示例与 `examples/out` JSON 语义比较，因此 48 = 37 + 11。
- 11 个 JSON 示例已经包含在总数 145 中，不属于额外加算的测试。

## 旧 DSL TAC 测试验证器边界

`tests/tac_validator.py`：

- 属于旧 DSL 测试工具，不属于 C++ 编译器源码，不链接进 `lang.exe` 或 `cfront.exe`。
- 支持当前生成的 TAC 子集：赋值、一元/二元运算、`GOTO`、`IF_FALSE`、标签、`EVAL`、`LOOP_TEST`、`LOOP_VALUE`。
- 支持数值、布尔和字符串，其中 `%` 对整数按向零截断的余数处理。
- TAC 执行器每次调用最多执行 10,000,000 步；循环候选次数上限为 100,000，两者不是同一计数。
- 浮点循环候选使用 `math.fma`，缺失时报告需要 Python 3.13+；整数候选不依赖 `math.fma`。
- 不执行对象构造；对象属于解释器路径。

它仅用于旧 DSL 课程设计中的结构验证和语义抽查，不是 cfront 的 IR Verifier，不是生产级 TAC VM，也不是正式目标代码后端，不生成汇编或机器码。

## cfront CLI 测试：15 项

`tests/cfront_cli_tests.py` 通过独立子进程启动当前构建的 `cfront` 可执行文件，并检查退出码、标准输出、标准错误和输出文件。15 项覆盖：

- `--help` 和简单整型函数的标准输出格式。
- 全局变量、多函数、表达式、转换、函数调用、条件、循环和短路逻辑。
- `-o` 文件与标准输出逐字节一致。
- 缺失输入、参数错误、词法错误、语法错误和语义诊断。
- 编译失败时既有输出文件不变、输入输出路径别名拒绝。
- UTF-8 源文件和输出打开/写入失败。

CMake 自定义目标 `cfront_cli_tests` 依赖 `cfront`，并传入当前配置的目标路径。Windows Release 命令见[运行方式](#运行方式)。

## cfront v1.0 Core E2E 测试：7 项

`tests/cfront_v1_core_tests.py` 使用真实 `cfront` CLI 子进程，并解析、检查实际 TAC 文本和 CFG。7 项覆盖：

- `char`、`int`、`float` 混合算术拓宽和显式类型转换。
- 函数原型、递归、变量遮蔽、自初始化和 `void` 返回。
- 全局零初始化与显式初始化、赋值表达式结果和隐式 `void` 返回。
- 数值与字符字面量的合法边界和越界拒绝。
- 多层嵌套控制流、循环 `continue`/更新目标和短路表达式 CFG。
- 端到端错误诊断矩阵及失败输出隔离。

CMake 自定义目标 `cfront_v1_core_tests` 依赖 `cfront`，并传入当前配置的目标路径。Windows Release 命令见[运行方式](#运行方式)。

## 基线结果（改造前）

日期：2026-12-20

环境：Windows、CMake 4.2.0-rc3、MSVC 19.44、Visual Studio 2022。

原项目在沙箱外调用已安装 Visual Studio 工具链后成功编译，存在 3 条 MSVC 警告。11 个原示例对比时：

- 9 个一致
- `e1`、`e2` 不一致

修复对象字段优先级后，旧 `e3.json` 中“对象不保留 `sum` 字段”的历史结果与 `e1/e2` 基准冲突，因此同步把 `e3.json` 更新为包含 `"sum": 25` 的对象字段优先结果；其余数值字段保持不变。

原 CTest 结果：

```text
1/1 Test #1: test_poker_generation ... ***Failed
Cannot open .../scripts/generate_poker_deck.gen
0% tests passed, 1 tests failed out of 1
```

构造阶段还确认：未知参数和缺失的 `--output` 参数值原本会被静默忽略并返回 0。

完整记录见 [project_audit.md](course_design/project_audit.md)。

## 当前测试统计与已有 CI 验证

- CTest：**15 项**。
- 旧 DSL Python：**145 项**，分类为 Lexer 6、Parser 24、IR/循环 56、CLI 11、Interpreter/示例 48。
- cfront CLI：**15 项**。
- cfront v1.0 Core E2E：**7 项**。
- cfront v1.1 数组 VM 单元测试：**14 项**。
- cfront v1.1 数组真实 E2E：**12 项**。

GitHub Actions 当前配置在 Windows、Ubuntu、macOS 上构建并运行 CTest 15 项、旧 DSL Python 145 项、cfront CLI 15 项和 v1.0 Core E2E 7 项；数组 VM 与数组 E2E 已注册为 CTest 第 14、15 项。

仓库已有的三平台成功结果是提交 `a8b0081` 对应的 CI Run `50791163291`：Windows、Ubuntu、macOS 均通过 CTest 8/8、旧 DSL Python 145/145、cfront CLI 15/15 和 cfront v1.0 Core E2E 7/7。这是 v1.0 Core 的历史 CI 结果，不代表 v1.1 数组扩展已经完成远端 CI；v1.1 的最终本地构建与 15 项 CTest 结果需在统一提交后由新的 Actions 运行确认。

历史验收记录与截图详见 [test_record.md](course_design/test_record.md)。
