# Lang Compiler

Lang Compiler 是一个使用 C++17 实现的 C 语言子集编译器。当前唯一维护的编译器产品是
`cfront`，目标是从 C 子集源文件生成经过验证的规范三地址码（TAC）文本。

项目在原有 LuduScript 项目的工程基础上扩展而来。旧 DSL 编译器与解释器已从当前
源码、构建目标和测试体系中移除；原始项目和旧 DSL 历史仅保存在 Git 历史、课程
资料及正式备份中，不再作为当前产品功能提供。

## 编译流水线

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

- 生产编译器使用 C++17，不依赖编译器运行时第三方库。
- `cfront` 输出结构化、规范化的 TAC 文本。
- 当前不生成汇编或机器码。
- 当前不存在生产 TAC VM，不能用 `cfront` 执行 TAC。
- `tests/cfront_array_test_vm.py` 是仅供测试使用的参考解释器，不属于生产构建。

## 功能范围

### v1.0 Core

支持：

- `int`、`float`、`char`、`void` 标量类型。
- 全局和局部标量变量及其初始化规则。
- 函数原型、定义、参数、调用和递归。
- 算术、比较、逻辑短路、一元表达式、赋值和显式/隐式类型转换。
- `if`/`else`、`while`、`do-while`、`for`。
- `break`、`continue`、`return` 和 `void` 函数隐式返回。
- 类型化 TAC 生成、IR 验证和确定性 TAC 打印。

### v1.1 一维定长数组

v1.1 是对 v1.0 Core 的受控扩展，当前支持：

- `int`、`float`、`char` 元素的一维定长全局数组和局部数组。
- 数组长度为编译期常量，范围 `1..65536`。
- 全局数组总量不超过 8 MiB；每函数局部数组总量不超过 1 MiB。
- `char` 元素按 1 字节、`int`/`float` 元素按 8 字节进行抽象预算计算。
- Semantic Analyzer 与 IR Verifier 独立检查数组元数据、类型和预算。
- 全局数组在执行任何函数前零初始化；局部数组在声明执行点通过 `ARRAY_ZERO`
  初始化。
- `for` 初始化中的数组只在 preheader 初始化一次；循环体局部数组每次到达声明点
  重新初始化。
- 下标必须为 `int` 或可隐式转换为 `int` 的 `char`，最终统一为 INT。
- 编译期可确定的越界在 Semantic Analyzer 中拒绝；动态越界由抽象机契约规定为
  `ARRAY_INDEX_OUT_OF_BOUNDS` trap。
- 新增 `ARRAY_ZERO`、`ARRAY_LOAD`、`ARRAY_STORE`；数组类型打印为 `T[N]`，
  全局数组初始化打印为 `= ZERO`。
- IR Verifier 对局部数组初始化执行基于入口可达前驱交集的 must-analysis。
- 数组赋值顺序为：index 求值、必要快照、RHS 求值、转换、`ARRAY_STORE`、结果
  Temp。

当前明确不支持：

- 完整 ISO C、预处理器、字符串和标准库。
- 指针、地址 Temp、指针运算和动态分配。
- 多维数组、变长数组、空长度推导和数组初始化列表。
- 数组整体赋值、数组参数、数组返回值和数组整体作为标量表达式。
- `ARRAY_BOUNDS_CHECK` 指令、生产 TAC VM、优化器和机器码生成。

详细 TAC 规范见：

- [TAC v1.0 Core 冻结契约](docs/cfront/tac-v1.0-core.md)
- [TAC v1.1 一维定长数组扩展契约](docs/cfront/tac-v1.1-arrays.md)

## 构建

需要支持 C++17 的编译器与 CMake 3.16 或更高版本。Python 3.13+ 仅用于测试，
不是编译器本体运行依赖。

Windows、Visual Studio 2022：

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 4
```

生成的可执行文件：

```text
build\bin\Release\cfront.exe
```

Linux/macOS 单配置生成器：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 4
./build/bin/cfront --help
```

其他生成器的输出路径遵循 `CMAKE_RUNTIME_OUTPUT_DIRECTORY`；多配置生成器会在
`bin` 下追加配置名。`build/` 是用户自行生成的目录，不属于仓库源文件。

## cfront CLI

```powershell
.\build\bin\Release\cfront.exe --help
.\build\bin\Release\cfront.exe input.c
.\build\bin\Release\cfront.exe input.c -o output.tac
.\build\bin\Release\cfront.exe input.c --output output.tac
.\build\bin\Release\cfront.exe input.c --output=output.tac
```

- 默认将规范化 TAC 写入标准输出。
- `-o`、`--output` 和 `--output=<file>` 将 TAC 写入文件。
- 编译诊断写入标准错误；成功时标准错误为空。
- 编译失败时标准输出为空，且不会覆盖已有输出文件。
- 输入与输出指向同一文件或同一文件别名时拒绝执行。

退出码：

- `0`：成功或显示 `--help`。
- `1`：词法、语法、语义、TAC 生成或 IR 验证错误。
- `2`：参数错误、输入读取错误或输入/输出路径冲突。
- `3`：输出文件写入错误。

## 测试

Python 测试仅依赖标准库。CMake 找到 Python 后将 cfront C++ 测试、数组测试 VM
和真实数组 E2E 注册进 CTest。当前 CTest 共 13 项：

```powershell
ctest --test-dir build -C Release --output-on-failure
```

全部 cfront C++ 测试共 11 个程序、165 项用例，涵盖：

- Lexer。
- Parser。
- Semantic Analyzer。
- TAC 类型与 Generator。
- 数组生成。
- IR Verifier 与初始化 must-analysis。
- TAC Printer Golden。

其他测试入口：

```powershell
# cfront CLI：15 项
cmake --build build --config Release --target cfront_cli_tests

# v1.0 Core E2E：7 项
cmake --build build --config Release --target cfront_v1_core_tests

# v1.1 数组测试 VM：14 项
python -B tests\cfront_array_vm_tests.py

# v1.1 数组真实 CLI -> TAC -> VM E2E：12 项
python -B tests\cfront_array_e2e_tests.py --exe build\bin\Release\cfront.exe
```

等价地可直接调用：

```powershell
python -B tests\cfront_cli_tests.py --exe build\bin\Release\cfront.exe
python -B tests\cfront_v1_core_tests.py --exe build\bin\Release\cfront.exe
```

本地最终测试基线为：

- cfront C++：165/165。
- CTest：13/13。
- CLI：15/15。
- v1.0 Core E2E：7/7。
- 数组 VM：14/14。
- 数组真实 E2E：12/12。

详细说明见 [docs/testing.md](docs/testing.md)。

## CI

GitHub Actions 在 Windows、Ubuntu、macOS 上执行 Release 构建、13 项 CTest 和
cfront CLI/v1.0 Core E2E。工作流同时上传 `cfront` 可执行文件。

仓库已有的三平台成功历史记录对应 v1.0 Core 提交 `a8b0081`（CI Run
`50791163291`）。后续 v1.1 数组扩展及清理提交的远端状态应以对应提交的
GitHub Actions 运行记录为准，不能由本地测试结果推断远端 CI 已成功。

## 项目结构

```text
lang/
├── CMakeLists.txt
├── README.md
├── include/
│   └── cfront/                 # Lexer、Parser、Semantic、TAC、Verifier、Printer API
├── src/
│   └── cfront/                 # cfront 实现与独立 CLI 入口
├── tests/
│   ├── cfront_*.cpp            # cfront C++ 单元与契约测试
│   ├── cfront_cli_tests.py     # CLI 测试
│   ├── cfront_v1_core_tests.py # v1.0 Core E2E
│   ├── cfront_array_test_vm.py # 测试专用参考解释器
│   ├── cfront_array_vm_tests.py
│   └── cfront_array_e2e_tests.py
└── docs/
    ├── architecture.md
    ├── testing.md
    ├── cfront/
    │   ├── tac-v1.0-core.md
    │   └── tac-v1.1-arrays.md
    └── course_design/          # 历史课程设计归档，不是当前功能说明
```

## 历史来源

项目最初基于原 LuduScript 工程和课程设计基础设施演化而来。旧 DSL 的当前实现、
测试和示例已在 v1.1 完成后移除；课程设计材料保留在 `docs/course_design/` 作为
历史归档。原始项目的完整历史与备份保存在项目目录之外，不属于当前生产代码。

## 许可证

原项目采用 Apache 2.0 许可证，详见 [LICENSE](LICENSE)。
