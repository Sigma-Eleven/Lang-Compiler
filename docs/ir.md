# Lang Compiler 三地址码中间代码生成

## 模块接口

头文件 `include/ir_generator.h` 定义：

- `IrError`：IR 生成错误，消息包含源码行号。
- `TacKind`：指令种类。
- `TacInstruction`：结构化指令字段。
- `IrProgram`：指令列表和文本输出。
- `IrGenerator::generate(const Program &)`：从 AST 生成 IR。

IR 生成器只读取 AST，不修改 AST，也不依赖 Interpreter。

## 指令集合

当前文本 TAC 使用以下格式：

| 种类 | 文本格式 | 含义 |
| --- | --- | --- |
| 赋值 | `x = operand` | 将常量或变量赋给目标 |
| 二元运算 | `t1 = lhs op rhs` | 算术、比较或逻辑运算 |
| 一元运算 | `t1 = -operand` 或 `t1 = !operand` | 一元负号或逻辑非 |
| 无条件跳转 | `GOTO L1` | 跳到标签 |
| 条件跳转 | `IF_FALSE t1 GOTO L2` | 条件为假时跳转 |
| 标签 | `L1:` | 跳转目标 |
| 表达式求值 | `EVAL operand` | 保留普通表达式语句的求值行为 |
| 循环条件 | `t = LOOP_TEST start end step index` | 判断当前索引对应的候选值是否有效 |
| 循环候选值 | `t = LOOP_VALUE start end step index` | 计算当前索引的循环候选值 |

`IrProgram::toString()` 每条指令占一行。

`LOOP_TEST` 和 `LOOP_VALUE` 是 Lang 自定义的高层 IR 扩展，用于原子地表达整数/浮点混合循环条件与候选值，不是标准 TAC 指令，也不是目标机器指令。TAC 的终点是文本 IR；当前没有汇编或机器码后端。

## 表达式翻译

支持：

- 整数、浮点数、字符串、布尔字面量
- 标识符
- 一元 `-`、`!`
- `+`、`-`、`*`、`/`、`%`
- `==`、`!=`、`<`、`<=`、`>`、`>=`
- `&&`、`||`
- 括号（Parser 已把括号反映到 AST 结构）

算法为后序遍历：

1. 翻译左操作数得到操作数或临时变量。
2. 翻译右操作数得到操作数或临时变量。
3. 申请新的 `tN`。
4. 生成二元/一元指令并返回 `tN`。

示例：

```text
num(a) { 10 }
num(b) { 20 }
num(c) { a + b * 2 }
```

输出：

```text
a = 10
b = 20
t1 = b * 2
t2 = a + t1
c = t2
```

`*` 先于 `+` 翻译，因此 `t1` 是乘法结果，最终赋值引用 `t2`。

### 临时变量命名

`IrGenerator` 在生成前遍历 AST，收集标识符、声明名、赋值目标、循环变量等名称。`newTemp()` 递增全局计数器，并跳过已被源代码使用的名称：

```text
num(t1) { 5 }
num(x) { t1 + 2 }
```

生成结果是：

```text
t1 = 5
t2 = t1 + 2
x = t2
```

这样不会用编译器临时变量覆盖用户变量。控制流汇合处允许对已存在临时变量再次赋值；每个临时变量在每次使用前仍必须已经有定义。

## 声明与赋值

### 默认值

没有初始化表达式或初始化块时：

| 类型 | 默认值 |
| --- | --- |
| `num` | `0` |
| `str` | `""` |
| `bool` | `false` |

### 单表达式初始化

```text
num(x) { a + 1 }
```

生成表达式 TAC 后赋值给 `x`。

### 初始化块

复杂初始化块先给声明目标赋类型默认值，然后翻译块内全部语句。顶层末尾语句的规则与 Interpreter 保持一致：

- `ExprStmt`：把该表达式结果赋给声明目标。
- `IfStmt`：先把目标置为 `0`，再递归处理命中分支的末尾。分支末尾是表达式时赋给目标；是另一个 `if` 时继续递归；是声明或赋值时不传播值，目标保持 `0`；没有 `else` 且条件均不命中时保持 `0`。
- 顶层末尾直接是 `DeclStmt`：这是既有兼容行为，内部声明仍正常翻译，并把该声明的值复制给外层目标。
- 其他顶层末尾语句：正常翻译，目标保留此前值或类型默认值。

需要区分“顶层末尾声明”和“`if` 分支末尾声明”：前者复制声明值，后者不返回声明值，命中该分支时声明目标结果为 `0`。Interpreter 与 IR Generator 均已按此规则统一。

例如：

```text
num(result) {
    num(x) { 1 }
    if (x == 1) {
        x + 2
    } else {
        0
    }
}
```

目标 `result` 先得到默认值，再由命中的分支覆盖为表达式结果。

## 条件语句

`if/elif/else` 使用标签和条件跳转。总体模式：

```text
<计算 cond1>
IF_FALSE cond1 GOTO L2
<then 主体>
GOTO L1
L2:
<计算 cond2>
IF_FALSE cond2 GOTO L4
<elif 主体>
GOTO L1
L4:
<else 主体>
L1:
```

标签由程序级 `labelCounter` 生成，整个 `IrProgram` 内不重复。每个 `GOTO`/`IF_FALSE` 的标签都在稍后发出。

没有 `else` 时，假分支直接落到结束标签，仍保持控制流结构显式。

## 循环语句

Lang 支持三种写法：

```text
for(i, count)           // start = 1, end = count, step = 1
for(i, start, end)      // step = 1
for(i, start, end, step)
```

默认参数为一参数形式 `start=1, end=count, step=1`，两参数形式 `step=1`。`start`、`end`、`step` 在进入循环时按源码顺序各求值一次并保存到编译器临时变量；循环体修改源变量不改变已经保存的边界或步长快照，修改用户迭代变量也不改变内部候选值。

### 当前循环 TAC 结构

`emitFor()` 使用迭代索引和项目自定义的 `LOOP_TEST/LOOP_VALUE`，不再生成旧版 `i <= end`、`i = i + step` 或“动态步长归一化为 1”的指令序列：

```text
tStart = <start 快照>
tEnd = <end 快照>
tStep = <step 快照>
tIndex = 0
Lcond:
tTest = LOOP_TEST tStart tEnd tStep tIndex
IF_FALSE tTest GOTO Lend
tValue = LOOP_VALUE tStart tEnd tStep tIndex
i = tValue
<循环体>
Lcontinue:
tNotEnd = tValue != tEnd
IF_FALSE tNotEnd GOTO Lend
tIndex = tIndex + 1
GOTO Lcond
Lend:
```

- `LOOP_TEST` 根据 `start/end/step` 快照和迭代索引判断当前候选是否有效；无效时跳到结束标签。
- `LOOP_VALUE` 用同一组快照与索引计算当前候选值，结果先保存到独立临时变量，再赋给用户迭代变量。
- `break` 直接跳到 `Lend`；`continue` 汇入 `Lcontinue`，先执行 `tValue != tEnd` 的终点检查，再决定正常结束还是推进索引。
- 候选值等于终点时，当前轮循环体已经执行，随后在 `Lcontinue` 正常退出；候选值超出边界时，在下一次 `LOOP_TEST` 正常返回假。范围内仍存在第 100001 个候选值时报告迭代上限错误。

### 循环运行时语义契约

`IrGenerator` 负责发射上述高层指令。默认 Interpreter 不读取这些 TAC，而是直接执行 AST，并采用与下列规则相同的循环算法；测试用 TAC 执行器负责解释执行这些高层指令并按相同规则核对结果：

1. 三个参数均为整数且位于安全整数范围时走整数路径；任一参数为浮点数时提升为 IEEE-754 binary64 浮点路径。
2. 参数必须为数值且有限，零步长在运行时报告 `Loop step must not be zero`，不再按 1 处理；全整数路径检查安全范围，非数值、非有限或不安全整数均有明确错误。
3. 浮点候选值为 `fma(index, step, start)`；检查顺序为候选有限性、严格方向进展、严格边界、迭代上限。
4. 不使用 ULP 宽容差。正步长严格要求 `candidate <= end`，负步长严格要求 `candidate >= end`；候选相对上一候选必须沿步长方向严格前进，否则报告 `Loop iteration made no progress`。候选非有限时报告 `Loop iteration value is not finite`。
5. 当候选通过有限性、严格进展和边界检查时，`LOOP_TEST` 对索引 `0..99999`（最多 100000 次）返回真；范围内仍存在索引 `100000`（第 100001 个候选）时报告 `Loop iteration limit exceeded`；索引候选已经越界则正常返回假。
6. 整数路径不依赖浮点 FMA。浮点路径的 TAC 测试执行器必须使用 Python 3.13+ 的 `math.fma`；缺失时报告版本要求，不静默改用普通乘加。

文本 TAC 不为每个循环生成独立符号表，非法地在循环外引用 `i` 时不会在 IR 生成阶段做作用域拒绝；完整作用域规则由解释器路径负责。测试执行器运行后会把 `i` 保留在其变量表中，这是测试工具的简化边界，不代表 Lang 允许在循环外访问迭代变量。

## 循环上下文与 break/continue

`IrGenerator` 维护：

```cpp
struct LoopContext {
    std::string breakLabel;
    std::string continueLabel;
};
std::vector<LoopContext> loops;
```

进入 `emitFor` 后压入当前层的结束标签和增量标签；嵌套循环时栈顶始终是最近一层。`break` 和 `continue` 先翻译各自执行块，再分别 `GOTO` 到结束标签或增量标签。

不在循环内时：

```text
IR generation error (line N): break used outside a for loop
IR generation error (line N): continue used outside a for loop
```

## 不支持节点的明确错误

| AST 节点 | 行为 |
| --- | --- |
| `ObjStmt` | 报对象构造不支持，提示使用默认解释模式 |
| `CallExpr` | 报函数调用不支持 |
| `AccessExpr` | 报成员访问不支持 |
| 未知表达式/语句 | 报 unsupported node |

错误均为 `IrError`，带源码行号，命令行退出码为 1，不会产生缺失部分的伪 IR。

对象 JSON、函数调用语法解析仍由原 Interpreter/Parser 边界保留；对象完整执行使用默认模式。

## TAC 执行验证

`tests/tac_validator.py` 是 Python 3.13+ 测试工具，不属于 `lang.exe`，也不是正式目标代码后端。它完成两类工作：

1. **结构验证**
   - 每条指令符合文本格式。
   - 标签不重复。
   - 每个跳转目标存在。
   - 使用的 `tN` 在当前位置之前已经定义。
2. **简化执行**
   - 支持赋值、一元/二元运算、条件跳转、无条件跳转、`EVAL`、`LOOP_TEST`、`LOOP_VALUE`。
   - 每次执行最多 10,000,000 个 TAC 步骤；循环候选次数上限为 100,000。
   - 浮点候选使用 `math.fma`，并针对 ULP 越界、次正规数、大尺度无进展、FMA 溢出、缺失 FMA 和浮点 100000/100001 边界进行验证。
   - 用于验证表达式、分支、循环、嵌套循环、`break/continue` 及 Interpreter/TAC 两端结果是否一致。

该执行器不处理对象，也不替代正式解释器或目标代码后端。未知指令、非法参数、重复标签、无效跳转和未定义临时变量仍会报错。

## 当前未包含的 IR 能力

- 目标代码生成（汇编或机器码）
- 对象 TAC 表示与运行时对象表
- 函数调用、成员访问、数组
- 类型检查和类型标注
- 常量折叠、公共子表达式消除、死代码消除
- SSA 形式和优化 pass
