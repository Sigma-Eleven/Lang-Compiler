# TAC v1.0 Core 冻结契约

本文档是 cfront C 语言子集编译器的 Typed Three-Address Code（TAC）
规范。源语言语义已在阶段 2 冻结，TAC 契约在阶段 4 冻结，并在阶段 5A
落盘。

## 1. 实现状态与规范边界

阶段 5A 已实现本文档第 3 节声明的 TAC 数据结构。以下组件尚未实现：

- TacGenerator
- IrVerifier
- VerifiedTacProgram
- TacPrinter
- 生产 TAC VM
- 优化器
- C 子集 CLI

文中运行时错误、IEEE binary64 运算和动态浮点转换边界属于未来 TAC
抽象机的规范；不表示当前项目已经能够执行这些行为。

## 2. 总体架构

```text
C Source
  -> Lexer -> Parser -> AST -> SemanticAnalyzer
  -> TranslationUnit + SemanticModel
  -> TacGenerator
  -> TacProgram
  -> IrVerifier
  -> VerifiedTacProgram
  -> TacPrinter
  -> Canonical TAC text
```

未来 Generator 接口契约：

```cpp
TacGenerationResult TacGenerator::generate(
    const TranslationUnit& unit,
    const SemanticModel& model) const;
```

TranslationUnit 必须覆盖 SemanticModel 的完整使用期，并在 generate
调用期间保持存活、不得移动或销毁。TacProgram 不保存 AST 节点指针、
SemanticModel 地址或 Symbol 裸指针；生成完成后可独立存在。

Generator 消费 SemanticModel 已提供的类型、Symbol 绑定、隐式/显式
转换、调用目标、短路信息和控制流结论，不重新推导语义，不重新解析
源代码。

## 3. TAC 数据结构

### 3.1 ID 与类型

```cpp
using TempId = std::uint32_t;
using BlockId = std::uint32_t;
using TempCount = std::uint64_t;
using SymbolId = cfront::SymbolId; // std::uint64_t

enum class TacType { INT, FLOAT, CHAR, VOID };
```

- SymbolId 由 Semantic Analyzer 分配，翻译单元内唯一；TAC 不重编号。
- TempId 和 BlockId 在每个函数内独立编号，从 0 开始。
- TempId 必须稠密覆盖 `0..tempCount-1`。
- BlockId 必须唯一并等于 `function.blocks` 中的下标。
- `tempCount` 使用 `uint64_t`，允许最大值 `2^32`。
- Generator 的 next 计数器必须使用 uint64_t。下一次待分配 ID 超过
  `UINT32_MAX` 时，生成失败并返回
  `E_TAC_TEMP_ID_EXHAUSTED` 或 `E_TAC_BLOCK_ID_EXHAUSTED`。
- 禁止截断回绕、从 0 重用或与已有 ID 冲突。生成失败不得返回部分
  TacProgram。

### 3.2 常量

```cpp
struct IntConstant   { std::int64_t value; };
struct FloatConstant { std::uint64_t binary64Bits; };
struct CharConstant  { std::uint8_t value; };
using TacConstant = std::variant<IntConstant, FloatConstant, CharConstant>;
```

- IntConstant 保存完整 signed 64-bit 值，包含安全的 INT64_MIN。
- FloatConstant 直接保存 IEEE 754 binary64 的 64 位模式，无损保留
  正负零、次正规数、有限值、Infinity 和 NaN 位模式。
- double 与位模式之间的辅助转换必须使用 `memcpy`，不得格式化、
  十进制往返或重新计算后恢复。
- CharConstant 严格为 0..255。

### 3.3 Operand 与 Target

```cpp
struct SymbolRef { SymbolId id; };
struct TempRef   { TempId id; };

using OperandStorage = std::variant<TacConstant, SymbolRef, TempRef>;
struct TacOperand { TacType type; OperandStorage storage; };

using TargetStorage = std::variant<SymbolRef, TempRef>;
struct TacTarget { TacType type; TargetStorage storage; };
```

- TacOperand 保存显式 TacType，可为常量、Symbol 或临时量。
- Void 永远不能作为普通 Operand 或 Target 类型。
- TacTarget 只能是可写 Symbol 或 TempRef，不能是常量。
- 变量读取直接用 SymbolRef Operand；变量写入用 TacTarget。
- 函数身份通过 SymbolRef/Function SymbolId 表达，不依赖名称字符串。

### 3.4 符号与函数元数据

```cpp
struct TacGlobal {
    SymbolId symbol;
    TacConstant initializer; // 必需，且与 Symbol 类型匹配
};

struct TacSymbolInfo {
    SymbolId id;
    std::string sourceName; // 仅显示，不承担身份识别
    SymbolKind kind;
    TacType type;           // 函数为返回类型
    std::optional<SymbolId> ownerFunction;
    std::vector<TacType> parameterTypes;
    bool hasDefinition;
};

struct TacParameter { SymbolId symbol; TacType type; std::string sourceName; };
struct TacLocal     { SymbolId symbol; TacType type; std::string sourceName; };
```

函数原型只保存在 TacProgram.symbols 中；functions 只保存函数定义。
源码同名遮蔽由不同 SymbolId 区分。

### 3.5 指令

操作码、操作符、比较类型和 CAST 类型全部使用强类型枚举，不使用
字符串 opcode。指令使用 `std::variant`：

```cpp
using TacInstruction = std::variant<
    AssignInstruction,
    UnaryInstruction,
    BinaryInstruction,
    CompareInstruction,
    CastInstruction,
    CallInstruction,
    JumpInstruction,
    BranchInstruction,
    ReturnInstruction>;
```

每种指令保存必要的 SourceSpan，供未来 IrVerifier 和诊断使用。

- `AssignInstruction`: TacTarget + 同类型 TacOperand。
- `UnaryInstruction`: NEGATE/LOGICAL_NOT，Temp 结果与结果类型。
- `BinaryInstruction`: ADD/SUBTRACT/MULTIPLY/DIVIDE/MODULO。
- `CompareInstruction`: EQUAL/NOT_EQUAL/LESS/LESS_EQUAL/GREATER/
  GREATER_EQUAL，结果类型为 Int。
- `CastInstruction`: 六种 CastKind，Temp 结果与结果类型。
- `CallInstruction`: optional 结果 Temp、结果类型、Function SymbolId、
  `std::vector<TempRef>` 参数、Span。
- `JumpInstruction`: 目标 BlockId。
- `BranchInstruction`: 标量条件 Operand、真/假 BlockId。
- `ReturnInstruction`: optional 值 Operand。

不定义 CONST、LOAD、STORE、ARG、EVAL、TRAP 或 eager 逻辑指令。

### 3.6 Block、Function、Program 与结果

```cpp
struct TacBlock {
    BlockId id;
    std::vector<TacInstruction> instructions;
};

struct TacFunction {
    SymbolId symbol;
    std::string sourceName;
    TacType returnType;
    std::vector<TacParameter> parameters;
    std::vector<TacLocal> locals;
    BlockId entryBlock;
    TempCount tempCount;
    std::vector<TacBlock> blocks;
};

struct TacProgram {
    std::vector<TacSymbolInfo> symbols;
    std::vector<TacGlobal> globals;
    std::vector<TacFunction> functions;
};
```

TacGenerationResult 明确区分成功与失败：

- 成功结果携带完整 TacProgram，诊断列表为空或仅含非致命信息。
- 失败结果只携带稳定代码、消息和 SourceSpan 的 DiagnosticList。
- 失败结果的 `program()` 和 `takeProgram()` 必须为空。
- TacProgram 是未验证 IR，不表示已经通过 IrVerifier。

## 4. 表达式降级

- 严格使用 SemanticModel 的 ExpressionInfo，不重新推导。
- 常量直接作为 Operand；整数 magnitude 2^63 只能由直接
  `NEGATE(IntegerLiteral{2^63})` 特殊路径生成安全的
  IntConstant{INT64_MIN}，不得生成非法正向 2^63 常量。
- 普通二元表达式按冻结的左到右顺序：完整求值左值，再完整求值
  右值，随后发射指令。
- 子表达式被父节点消费前，必须按其 `implicitConversion` 生成 CAST。
- 一元正号经必要 char→int 转换后是恒等，不产生 UNARY。
- 一元负号生成 NEGATE；逻辑非生成 LOGICAL_NOT。
- CastExpression 读取 `explicitCastTarget` 生成一个 CAST。
- 赋值表达式先确定左值 Symbol 目标，再求值 RHS、执行转换、发射
  ASSIGN。赋值表达式的结果是转换后的 RHS Operand，类型等于左值
  类型，因此支持右结合和嵌套赋值。
- 函数调用作为普通表达式值时产生结果 Temp；void 调用不产生值。

## 5. 类型转换

六种合法底层 CAST，不定义重复的恒等转换：

| CastKind | 源类型 | 目标类型 |
| --- | --- | --- |
| CHAR_TO_INT | Char | Int |
| CHAR_TO_FLOAT | Char | Float |
| INT_TO_FLOAT | Int | Float |
| INT_TO_CHAR | Int | Char |
| FLOAT_TO_INT | Float | Int |
| FLOAT_TO_CHAR | Float | Char |

隐式转换只可能来自 CHAR_TO_INT、CHAR_TO_FLOAT、INT_TO_FLOAT。
后三种缩小转换只能由显式 cast 触发。隐式和显式转换共用相同底层
CAST 指令，但由不同 SemanticModel 字段触发。

FLOAT_TO_INT 和 FLOAT_TO_CHAR 的运行时顺序必须是：

1. 检查 binary64 值有限，拒绝 NaN 和正负 Infinity；
2. 在浮点域向零截断；
3. 检查目标范围；
4. 只有确认安全后才执行 C++ 整数转换。

FLOAT_TO_INT 接受截断后的 `[-2^63, 2^63)`；FLOAT_TO_CHAR 接受
`[0,255]`。不得在检查之前进行可能越界的 C++ 转换。

## 6. 初始化

### 6.1 全局变量

- 全局变量在程序启动时首先全部按类型零初始化：
  - int：`i:0`
  - float：binary64 正零 `f64:0x0000000000000000`
  - char：`c:0`
- 零初始化之后、任何函数执行之前应用每个 TacGlobal.initializer。
- TacGlobal.initializer 必须始终存在、非 void 且与 Symbol 类型一致。
- 全局显式初始化不得依赖普通函数调用或运行期表达式。
- 全局初始化只存在于 TacProgram.globals 元数据，不生成函数指令。

### 6.2 局部变量与参数

- 局部声明在实际执行位置先写入类型零值，随后才求值并写入显式
  初始化表达式。
- 无显式初始化时只写入类型零值。
- 不可达声明不生成初始化指令。
- 参数由 CALL 实参传入，不执行零初始化。
- for 的声明变量同样在实际 for 初始化位置执行零初始化和显式
  初始化，不得移到函数入口。

## 7. CALL 参数求值与独立快照

- 实参严格从左到右求值。
- 每个实参求值完成后立即执行 SemanticModel 指定的隐式转换。
- 每个参数随后必须分配到全新的 TempId，并发射
  `%tSnapshot : T = ASSIGN convertedValue`。
- 即使实参是常量、SymbolRef、已有 TempRef、CAST 结果或嵌套 CALL
  结果，也必须生成独立的新参数快照 Temp。
- 保存第 i 个参数快照之后，才能继续求值第 i+1 个实参。
- CallInstruction.arguments 的类型严格为 `std::vector<TempRef>`，
  顺序与函数参数列表一致。
- CALL 本身不执行隐式转换。
- Verifier 必须确认每个参数 Temp 在 CALL 前满足 must-assignment，
  在函数内只有一个 ASSIGN 定义，且不能跨参数或跨 CALL 复用。

嵌套调用与递归调用遵循同一规则。

## 8. 表达式语句求值保留规则

表达式语句可以丢弃最终不再使用的计算结果，但不得省略具有可观察
副作用或可能触发运行时错误的指令。即使结果未使用，仍必须生成并
执行：

- CALL；
- 可能发生整数溢出的 ADD、SUBTRACT、MULTIPLY；
- 可能发生整数溢出的 NEGATE；
- 整数 DIVIDE/MODULO 及除零、溢出检查；
- 可能越界或接收到非有限输入的动态 FLOAT_TO_INT/FLOAT_TO_CHAR；
- 其他根据抽象机契约可能产生运行时错误的操作。

只有既无副作用又不可能触发运行时错误的纯计算，才允许省略不使用的
结果。当前不实现优化器，不得仅因结果不使用便删除指令；直接保守
生成全部计算是合规策略，也是 5B 的推荐策略。

该规则同样适用于嵌套表达式中未被后续计算使用的子树。短路的 RHS
是否执行仍必须遵守 BRANCH 短路规则，不能因结果未使用而改变控制流。

## 9. 短路逻辑

`&&` 和 `||` 必须降级为基本块和 BRANCH，不得生成 eager AND/OR。

- `&&`: 结果 Temp 先赋 int 0；左值为假直接到 end；为真才进入 RHS
  块；RHS 为真时赋结果 1。
- `||`: 结果 Temp 先赋 int 1；左值为真直接到 end；为假才进入 RHS
  块；RHS 为假时赋结果 0。

BRANCH 直接接受 Int、Float、Char：数值非零为真，NaN 为真，
+0.0 和 -0.0 为假。结果 Temp 在分支前已初始化，保证合流点满足
must-assignment。

## 10. CFG 与控制流

- 每个基本块必须非空。
- 每个基本块必须且只能有一个 Terminator，且必须是最后一条指令。
- 合法 Terminator 只有 JumpInstruction、BranchInstruction、
  ReturnInstruction。
- 不存在隐式 fallthrough；所有控制流转移通过显式终结指令表达。
- 入口块必须存在且没有前驱。
- 循环必须有 preheader/独立条件块，回边不得直接进入入口块。
- 不生成没有用途的 join 块。
- 所有跳转/分支目标必须存在。
- while 的 continue 指向条件块。
- do-while 的 continue 指向条件块；do-while 至少执行一次 body。
- for 的 continue 指向更新块，更新完成后跳回条件块。
- break 指向最内层循环的结束块。
- 嵌套 break/continue 使用目标栈解析。
- 不可达源语句不生成 TAC。
- 不可达基本块若由手工/异常 IR 提供，仍检查结构、操作数和类型，
  但不参加入口可达 Temp must-assignment。

void 函数只在 SemanticModel 的 requiresImplicitVoidReturn 为 true 时
在可达正常出口追加无值 RETURN；非 void 函数由 reachableEnd=false
保证所有出口已 RETURN，Generator 不重新推导返回路径。

## 11. 运行时抽象机契约

### 11.1 整数

- int 为 signed 64 位。
- ADD、SUBTRACT、MULTIPLY、NEGATE 越界产生 INTEGER_OVERFLOW。
- DIVIDE 除零产生 INTEGER_DIVIDE_BY_ZERO。
- MODULO 除零产生 INTEGER_MODULO_BY_ZERO。
- INT64_MIN / -1 与 INT64_MIN % -1 产生 INTEGER_OVERFLOW。
- 整数除法向零截断；余数符号随被除数。
- 抽象机实现不得执行造成 C++ signed overflow 或除零 UB 的宿主操作。

### 11.2 浮点

- Float 遵循 IEEE 754 binary64 round-to-nearest ties-to-even。
- 溢出产生正负 Infinity；0/0 产生 NaN；非零/0 产生带符号 Infinity。
- 保留 signed zero 和次正规数。
- 比较使用 IEEE 语义：NaN 的 EQ/LT/LE/GT/GE 为 false，NE 为 true。
- 浮点溢出不以普通整数 trap 表示。

### 11.3 动态 CAST 与错误码

动态 FLOAT_TO_INT/FLOAT_TO_CHAR 失败产生：

- FLOAT_TO_INT_OUT_OF_RANGE
- FLOAT_TO_CHAR_OUT_OF_RANGE

不设置显式 TRAP 指令。能否产生错误由具体指令及运行值决定，抽象机
在指令执行时报告稳定错误码。当前项目没有生产 TAC VM，以上是未来
执行环境必须实现的契约。

## 12. IrVerifier 契约（未来实现）

Verifier 输入未验证 TacProgram，成功返回拥有程序的
VerifiedTacProgram；失败返回带 `E_IR_*` 代码的 DiagnosticList，
不得创建 Verified 对象。

### 12.1 完整 Symbol 对应关系

- 每个 SymbolId 非 0 且在 symbols 中唯一。
- GLOBAL_VARIABLE 与 globals 一一对应，类型匹配且非 void。
- 每个 Function Symbol 与签名/定义状态一致；hasDefinition=true
  时 functions 中恰有一个定义，false 时没有定义。
- 每个 TacFunction 必须引用存在且 hasDefinition=true 的 Function
  Symbol，sourceName/返回类型/参数类型必须匹配。
- PARAMETER/LOCAL 的 ownerFunction 合法且只在所属函数中出现一次，
  类型非 void。
- 每个函数内的 Parameter、Local 和外部 Global 引用均查回元数据。
- CALL 目标必须是存在且有定义的 Function Symbol。

### 12.2 指令与类型

- Operand/Target 不允许 void；Symbol/Temp 类型与使用位置匹配。
- TempId 必须位于 tempCount 范围，跨所有定义保持同一类型。
- ASSIGN 源/目标类型相同。
- NEGATE 只接受 Int/Float；LOGICAL_NOT 接受标量并产生 Int。
- ADD/SUB/MUL/DIV 两侧同类型 Int 或 Float；MOD 仅 Int。
- COMPARE 两侧同类型 Int 或 Float并产生 Int。
- CAST 的源类型、目标类型、resultType 与 CastKind 精确一致。
- 每个 CALL 参数必须为 TempRef，数量/类型匹配函数签名；参数 snapshot
  具有唯一 ASSIGN 定义，不可跨参数或跨调用复用。
- RETURN 值必须与函数返回类型精确匹配；非 void 不得缺失值，void
  不得带值。

### 12.3 CFG 与可达性

- block ID 必须稠密且唯一，entryBlock 必须存在。
- 每块非空、最后且唯一指令为 Terminator。
- JUMP/BRANCH 目标必须存在；Branch 条件必须为标量。
- 入口块无前驱。
- 后继/前驱由 Terminator 构造。
- 从入口执行可达性遍历，不可达块仍执行结构/操作数/类型检查。

### 12.4 Temp must-assignment

仅对入口可达块执行固定点分析：

```text
Reachable = 从 entryBlock 沿 CFG 可达的块集合
IN(entry) = ∅
OUT(entry) = Transfer(entry, ∅)

对每个非入口 B ∈ Reachable:
    OUT(B) 初始 = AllTemps
    迭代:
        IN(B) = ∩ { OUT(P) | P ∈ Reachable 且边 P → B }
        OUT(B) = Transfer(B, IN(B))
```

Transfer 按块内指令顺序执行：使用 Temp 前先检查它位于当前已定义集合，
目标为 Temp 时再把它加入集合。不可达前驱不得参与可达块交集。不可达块
不参与固定点分析，但其他局部校验仍执行。固定点后检查所有可达块中的
Temp 使用。

## 13. TacPrinter 契约（未来实现）

- 只接受 `const VerifiedTacProgram&`。
- 不修改 IR、不推导类型、不修复错误。
- 标识符：`s<SymbolId>`、`%t<TempId>`、`bb<BlockId>`。
- 常量：`i:<十进制>`、`f64:0x<16位小写hex>`、`c:<十进制>`。
- Temp 目标始终显示类型，Symbol 目标类型来自声明元数据。
- Canonical 指令格式：
  - `ASSIGN sX, value`
  - `%tN : T = ASSIGN value`
  - `%tN : T = UNARY OP value`
  - `%tN : T = BINARY OP left, right`
  - `%tN : int = COMPARE OP left, right`
  - `%tN : T = CAST KIND value`
  - `%tN : T = CALL sF(args...)`
  - `CALL sF(args...)`
  - `JUMP bbN`
  - `BRANCH cond, bbTrue, bbFalse`
  - `RETURN value` / `RETURN`
- 函数、参数、局部变量、全局变量、块和指令按结构化存储顺序输出。

## 14. 明确不支持

- 指针、数组、结构体、联合体、枚举。
- 预处理器、标准库、字符串表达式、位运算。
- 机器码、汇编与目标代码生成。
- 优化器、SSA。
- 生产 TAC VM、显式 TRAP 指令。
- v1.0 Core 之外的函数/控制流语法。

本契约不改变已经冻结的 C 语言子集语义。

## 15. 规范性示例

以下示例中的 SymbolId 仅在各自程序内编号。Float 常量使用 binary64
位模式。每个基本块非空且只有一个位于末尾的终结指令。

### 15.1 简单算术和变量初始化

```c
int main() { int a = 10; int b = 20; return a + b * 2; }
```

```text
FUNCTION_BEGIN s1 main() -> int
  LOCAL s2 a : int
  LOCAL s3 b : int
  BLOCK bb0:
    ASSIGN s2, i:0
    ASSIGN s2, i:10
    ASSIGN s3, i:0
    ASSIGN s3, i:20
    %t0 : int = BINARY MUL s3, i:2
    %t1 : int = BINARY ADD s2, %t0
    RETURN %t1
FUNCTION_END s1
```

### 15.2 混合类型与隐式转换

```c
float f(int i, char c) {
    float x = (c + i) * 1.5;
    return x + i;
}
```

```text
FUNCTION_BEGIN s1 f(int, char) -> float
  PARAM s2 i : int
  PARAM s3 c : char
  LOCAL s4 x : float
  BLOCK bb0:
    ASSIGN s4, f64:0x0000000000000000
    %t0 : int = CAST CHAR_TO_INT s3
    %t1 : int = BINARY ADD s2, %t0
    %t2 : float = CAST INT_TO_FLOAT %t1
    %t3 : float = BINARY MUL %t2, f64:0x3ff8000000000000
    ASSIGN s4, %t3
    %t4 : float = CAST INT_TO_FLOAT s2
    %t5 : float = BINARY ADD s4, %t4
    RETURN %t5
FUNCTION_END s1
```

### 15.3 显式 CAST

```c
int f(float x) { return (int)x + (char)x; }
```

```text
FUNCTION_BEGIN s1 f(float) -> int
  PARAM s2 x : float
  BLOCK bb0:
    %t0 : int = CAST FLOAT_TO_INT s2
    %t1 : char = CAST FLOAT_TO_CHAR s2
    %t2 : int = CAST CHAR_TO_INT %t1
    %t3 : int = BINARY ADD %t0, %t2
    RETURN %t3
FUNCTION_END s1
```

### 15.4 if/else

```c
int max(int a, int b) { if (a > b) return a; else return b; }
```

```text
FUNCTION_BEGIN s1 max(int, int) -> int
  PARAM s2 a : int
  PARAM s3 b : int
  BLOCK bb0:
    %t0 : int = COMPARE GT s2, s3
    BRANCH %t0, bb1, bb2
  BLOCK bb1:
    RETURN s2
  BLOCK bb2:
    RETURN s3
FUNCTION_END s1
```

### 15.5 while

```c
int sum(int n) {
    int s = 10;
    int i = 1;
    while (i <= n) { s = s + i; i = i + 1; }
    return s;
}
```

```text
FUNCTION_BEGIN s1 sum(int) -> int
  PARAM s2 n : int
  LOCAL s3 s : int
  LOCAL s4 i : int
  BLOCK bb0:
    ASSIGN s3, i:0
    ASSIGN s3, i:10
    ASSIGN s4, i:0
    ASSIGN s4, i:1
    JUMP bb1
  BLOCK bb1:
    %t0 : int = COMPARE LE s4, s2
    BRANCH %t0, bb2, bb3
  BLOCK bb2:
    %t1 : int = BINARY ADD s3, s4
    ASSIGN s3, %t1
    %t2 : int = BINARY ADD s4, i:1
    ASSIGN s4, %t2
    JUMP bb1
  BLOCK bb3:
    RETURN s3
FUNCTION_END s1
```

### 15.6 do-while

```c
int down(int x) { do { x = x - 1; } while (x > 0); return x; }
```

```text
FUNCTION_BEGIN s1 down(int) -> int
  PARAM s2 x : int
  BLOCK bb0:
    JUMP bb1
  BLOCK bb1:
    %t0 : int = BINARY SUB s2, i:1
    ASSIGN s2, %t0
    JUMP bb2
  BLOCK bb2:
    %t1 : int = COMPARE GT s2, i:0
    BRANCH %t1, bb1, bb3
  BLOCK bb3:
    RETURN s2
FUNCTION_END s1
```

### 15.7 for、break、continue

```c
int f(int n) {
    int s = 0;
    for (int i = 0; i < n; i = i + 1) {
        if (i == 2) break;
        if (i == 1) continue;
        s = s + i;
    }
    return s;
}
```

```text
FUNCTION_BEGIN s1 f(int) -> int
  PARAM s2 n : int
  LOCAL s3 s : int
  LOCAL s4 i : int
  BLOCK bb0:
    ASSIGN s3, i:0
    ASSIGN s3, i:0
    ASSIGN s4, i:0
    ASSIGN s4, i:0
    JUMP bb1
  BLOCK bb1:
    %t0 : int = COMPARE LT s4, s2
    BRANCH %t0, bb2, bb7
  BLOCK bb2:
    %t1 : int = COMPARE EQ s4, i:2
    BRANCH %t1, bb3, bb4
  BLOCK bb3:
    JUMP bb7
  BLOCK bb4:
    %t2 : int = COMPARE EQ s4, i:1
    BRANCH %t2, bb6, bb5
  BLOCK bb5:
    %t3 : int = BINARY ADD s3, s4
    ASSIGN s3, %t3
    JUMP bb6
  BLOCK bb6:
    %t4 : int = BINARY ADD s4, i:1
    ASSIGN s4, %t4
    JUMP bb1
  BLOCK bb7:
    RETURN s3
FUNCTION_END s1
```

### 15.8 && 与 || 短路

```c
int f(int a, int b, int c) { return a && (b || c); }
```

```text
FUNCTION_BEGIN s1 f(int, int, int) -> int
  PARAM s2 a : int
  PARAM s3 b : int
  PARAM s4 c : int
  BLOCK bb0:
    %t0 : int = ASSIGN i:0
    BRANCH s2, bb1, bb6
  BLOCK bb1:
    %t1 : int = ASSIGN i:1
    BRANCH s3, bb4, bb2
  BLOCK bb2:
    BRANCH s4, bb4, bb3
  BLOCK bb3:
    %t1 : int = ASSIGN i:0
    JUMP bb4
  BLOCK bb4:
    BRANCH %t1, bb5, bb6
  BLOCK bb5:
    %t0 : int = ASSIGN i:1
    JUMP bb6
  BLOCK bb6:
    RETURN %t0
FUNCTION_END s1
```

### 15.9 函数调用、参数转换与嵌套调用

```c
float scaled(int a, float b) { return a * b; }
float demo(int v) {
    char c = 'A';
    return scaled(c, scaled(v, 3));
}
```

```text
FUNCTION_BEGIN s1 scaled(int, float) -> float
  PARAM s2 a : int
  PARAM s3 b : float
  BLOCK bb0:
    %t0 : float = CAST INT_TO_FLOAT s2
    %t1 : float = BINARY MUL %t0, s3
    RETURN %t1
FUNCTION_END s1
FUNCTION_BEGIN s4 demo(int) -> float
  PARAM s5 v : int
  LOCAL s6 c : char
  BLOCK bb0:
    ASSIGN s6, c:0
    ASSIGN s6, c:65
    %t0 : int = CAST CHAR_TO_INT s6
    %t1 : int = ASSIGN %t0
    %t2 : int = ASSIGN s5
    %t3 : float = CAST INT_TO_FLOAT i:3
    %t4 : float = ASSIGN %t3
    %t5 : float = CALL s1(%t2, %t4)
    %t6 : float = ASSIGN %t5
    %t7 : float = CALL s1(%t1, %t6)
    RETURN %t7
FUNCTION_END s4
```

### 15.10 递归调用

```c
int factorial(int n) {
    if (n <= 1) return 1;
    return n * factorial(n - 1);
}
```

```text
FUNCTION_BEGIN s1 factorial(int) -> int
  PARAM s2 n : int
  BLOCK bb0:
    %t0 : int = COMPARE LE s2, i:1
    BRANCH %t0, bb1, bb2
  BLOCK bb1:
    RETURN i:1
  BLOCK bb2:
    %t1 : int = BINARY SUB s2, i:1
    %t2 : int = ASSIGN %t1
    %t3 : int = CALL s1(%t2)
    %t4 : int = BINARY MUL s2, %t3
    RETURN %t4
FUNCTION_END s1
```

### 15.11 void 调用与隐式 RETURN

```c
void sink(int x) { if (x > 0) return; }
void caller() { sink(1); }
```

```text
FUNCTION_BEGIN s1 sink(int) -> void
  PARAM s2 x : int
  BLOCK bb0:
    %t0 : int = COMPARE GT s2, i:0
    BRANCH %t0, bb1, bb2
  BLOCK bb1:
    RETURN
  BLOCK bb2:
    RETURN
FUNCTION_END s1
FUNCTION_BEGIN s3 caller() -> void
  BLOCK bb0:
    %t0 : int = ASSIGN i:1
    CALL s1(%t0)
    RETURN
FUNCTION_END s3
```

### 15.12 同名遮蔽

```c
int f(int p) {
    int x = p;
    { int p = 2; x = p; }
    return x;
}
```

```text
FUNCTION_BEGIN s1 f(int) -> int
  PARAM s2 p : int
  LOCAL s3 x : int
  LOCAL s4 p : int
  BLOCK bb0:
    ASSIGN s3, i:0
    ASSIGN s3, s2
    ASSIGN s4, i:0
    ASSIGN s4, i:2
    ASSIGN s3, s4
    RETURN s3
FUNCTION_END s1
```
