# Lang Compiler 测试说明

## 测试体系

项目使用 Python 3.13+ 标准库编写端到端测试，不依赖 pytest 等第三方测试框架。Python 3.13+ 和 `math.fma` 仅是全量测试与浮点 TAC 验证的要求，编译器本体仍可只用 C++17 和 CMake 构建。测试通过子进程调用真实生成的 `lang` 可执行文件，并检查：

- 退出码
- 标准输出
- 标准错误
- 写入文件的输出内容
- JSON 语义
- TAC 文本结构
- 部分 TAC 执行结果

`tests/run_tests.py` 是测试入口，`tests/tac_validator.py` 是测试专用 TAC 校验与执行工具。

## 环境

- CMake 3.16+
- C++17 编译器
- Python 3.13+，且标准库提供 `math.fma`（编译器本体不依赖 Python）

CMake 配置时会查找 Python 3 解释器；找到后注册 5 个 CTest。没有 Python 时仍可构建编译器，但系统测试不会注册并出现配置警告。当前 CI 明确通过 `actions/setup-python@v5` 固定 Python 3.13，并把该解释器传给 CMake；浮点 TAC 验证缺少 `math.fma` 时会明确失败，不会退回普通乘加。

## 运行方式

Windows：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

直接运行脚本：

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

## 用例分类

### 词法分析：5 项

- 全部主要 Token 类别、运算符、界符和注释跳过
- 原始多行字符串的行号维护
- 转义换行后的行号维护
- 非法字符诊断
- 未闭合字符串诊断

### 语法分析：23 项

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

### 中间代码与循环：53 项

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

### 解释器与原示例：42 项

- 31 个静态用例覆盖运行错误、对象上下文恢复、嵌套/同级对象、块作用域 RAII、`break/continue` 解栈、初始化块返回及语义回归。
- 动态循环对 `examples/in` 全部 11 个示例与 `examples/out` JSON 语义比较，因此 42 = 31 + 11。
- 11 个 JSON 示例已经包含在总数 134 中，不属于额外加算的测试。

## TAC 测试验证器边界

`tests/tac_validator.py`：

- 不属于 C++ 编译器源码，不链接进 `lang.exe`。
- 支持当前生成的 TAC 子集：赋值、一元/二元运算、`GOTO`、`IF_FALSE`、标签、`EVAL`、`LOOP_TEST`、`LOOP_VALUE`。
- 支持数值、布尔和字符串，其中 `%` 对整数按向零截断的余数处理。
- TAC 执行器每次调用最多执行 10,000,000 步；循环候选次数上限为 100,000，两者不是同一计数。
- 浮点循环候选使用 `math.fma`，缺失时报告需要 Python 3.13+；整数候选不依赖 `math.fma`。
- 不执行对象构造；对象属于解释器路径。

它用于课程设计中的结构验证和语义抽查，是测试辅助工具，不是正式目标代码后端，也不生成汇编或机器码。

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

## 历史执行记录（改名与早期改造阶段）

截至早期改名验收时，曾清理旧构建并用 Lang Compiler 从零生成 `build`。以下是该阶段的真实历史记录，不代表当前 134 项套件：

```text
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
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
```

同一构建产物当时直接运行 `tests/run_tests.py --suite all`：

```text
51 tests, 51 passed, 0 failed
```

MSVC Release 构建新增/修改源码为 0 条警告。

## Stage 4D/4E 历史执行记录

- Stage 4D：Python 完整套件 **134/134** 通过，包含 `math.fma` 缺失模拟、纯整数 TAC 不依赖 FMA、浮点 100000 次成功和第 100001 个候选边界测试。
- Stage 4E：本地使用 Python 3.13.11 验证 Python **134/134**、CTest **5/5**；CI workflow 已固定 Python 3.13、运行 CTest 和完整 Python 套件，并保持测试位于发布之前。
- 这些结果是历史执行记录，不是 Stage 5B 文档整改时重新运行的结果。

## 当前脚本统计与未验证事项

- 当前 `tests/run_tests.py` 静态统计为 Lexer 5、Parser 23、IR/循环 53、CLI 11、Interpreter/示例 42，合计 **134**。
- GitHub Actions 的 Ubuntu、Windows、macOS 真实运行尚待提交推送后触发并核对，不能写成 CI 已通过。
- 历史验收与截图状态详见 [test_record.md](course_design/test_record.md)。
