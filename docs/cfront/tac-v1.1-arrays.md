# TAC v1.1 一维定长数组扩展契约

## 1. 文档地位与范围

本文档定义 cfront v1.1 的一维定长数组扩展，是对
《TAC v1.0 Core 冻结契约》的受控扩展，不覆盖、不替换 v1.0
规范。v1.0 对现有语言、数据结构、指令、Verifier、Printer 和
运行时抽象机的全部规定继续有效；只有本文档显式扩展的部分按
v1.1 执行。

本文档是已冻结的设计契约。示例均用于说明契约，不代表相应功能
已经实现或已经运行。

### 1.1 支持的扩展

- 一维定长数组，元素类型为 `int`、`float` 或 `char`。
- 全局数组和局部数组。
- 整数下标读取。
- 整数下标赋值。
- UTF-8 源码仍由既有 Lexer 处理；数组只使用
  现有 `[`、`]` Token，不新增关键字或运算符。

### 1.2 明确不支持

- 多维数组。
- 变长数组和运行时决定长度。
- 空长度 `a[]`、由初始化器推导长度。
- 数组初始化列表及任何数组声明初始化器。
- 数组整体读取为标量值、数组整体赋值、数组相等比较。
- 数组作为函数参数、函数返回值或 CAST 源/目标。
- 数组元素为 `void`、数组或非标量类型。
- 指针、数组指针、指针运算、动态分配和地址运算。
- 数组下标使用 `float` 或隐式浮点转整数；显式
  `(int)floatExpr` 先按普通 CAST 得到 `int` 后可以作为下标。
- `ARRAY_BOUNDS_CHECK`、地址 Temp、地址操作数、生产 TAC VM、
  TAC 执行、优化器和机器码生成。

数组是 v1.1 的唯一扩展，不因实现数组而引入其他 C 语言功能。

## 2. 数值和抽象存储单位

以下数值为冻结常量：

| 项目 | 数值或规则 |
| --- | --- |
| 单数组长度 | `1 <= length <= 65536` |
| `int` 抽象元素尺寸 | 8 字节 |
| `float` 抽象元素尺寸 | 8 字节 |
| `char` 抽象元素尺寸 | 1 字节 |
| 每函数局部数组预算 | `1,048,576` 字节（1 MiB） |
| 翻译单元全局数组预算 | `8,388,608` 字节（8 MiB） |

元素尺寸是 TAC 抽象机契约常量，不得使用宿主 C++ 的
`sizeof(int)`、`sizeof(double)`、`sizeof(char)`、结构体填充或
宿主对齐规则推导。

`float` 元素仍保存 IEEE 754 binary64 的完整 64 位模式。数组读写
不得改变正负零、次正规数、Infinity 或 NaN 位模式。

## 3. 源语法、AST 与 Parser

### 3.1 推荐 EBNF

```ebnf
variable-declaration = scalar-declaration | array-declaration ;

scalar-declaration   = type-specifier IDENT
                       ( "=" expression )? ";" ;

array-declaration    = type-specifier IDENT
                       "[" expression "]" ";" ;

for-declaration      = type-specifier IDENT "=" expression
                     | type-specifier IDENT "[" expression "]" ;

postfix-expression   = primary-expression
                     | postfix-expression "(" argument-list? ")"
                     | postfix-expression "[" expression "]" ;

assignment-expression = logical-or-expression
                      ( "=" assignment-expression )? ;
```

- 长度和下标均解析完整表达式，再由 Semantic Analyzer 判断类型、
  常量性和静态越界。
- 当前语言没有逗号表达式；数组下标中的 `expression` 最终由现有
  赋值表达式入口解析。
- 下标与函数调用同属 postfix 层级并左结合。
- Parser 解析第一个下标；若同一 postfix 链紧接着再次出现 `[`，
  必须报 `E_PARSE_ARRAY_MULTIDIMENSIONAL` 并安全恢复，不得将其
  降级为嵌套一维数组。
- 数组声明不得有 `=` 初始化器。`int a[3] = ...` 和
  `int a[3] = { ... }` 都是语法错误。
- 数组参数 `int f(int a[3])` 和数组返回声明均为语法错误。
- `for` 初始化中的数组声明没有初始化器，依赖零初始化；标量
  `for` 声明继续保留当前“必须有初始化器”的规则。

### 3.2 AST 节点

推荐新增以下 C++17 AST 结构；字段名可随实现细节调整，但语义
信息不得减少：

```cpp
struct ArrayDeclarator
{
    ExpressionPtr length;
    SourceSpan leftBracketSpan;
    SourceSpan rightBracketSpan;
    SourceSpan span;
};

enum class NodeKind
{
    // 既有节点...
    SUBSCRIPT_EXPRESSION
};

struct SubscriptExpression final : Expression
{
    ExpressionPtr base;
    ExpressionPtr index;
    SourceSpan leftBracketSpan;
    SourceSpan rightBracketSpan;

    SubscriptExpression(
        ExpressionPtr baseExpression,
        ExpressionPtr indexExpression,
        SourceSpan leftBracket,
        SourceSpan rightBracket,
        SourceSpan sourceSpan);
};

struct VariableDeclaration final : Declaration
{
    TypeSpecifier type;
    std::string name;
    SourceSpan nameSpan;
    std::unique_ptr<ArrayDeclarator> array;
    ExpressionPtr initializer;
    // 构造器与既有字段语义保持，由实现补齐。
};
```

约束：

- `array != nullptr` 表示数组声明，此时 `initializer == nullptr`。
- 标量声明 `array == nullptr`，`initializer` 保持 v1.0 可选语义。
- `ParameterDeclaration` 不增加数组字段。
- `SubscriptExpression` 保存 base、index 以及两处括号 Span，用于
  精确诊断和 `SourceSpan` 传播。
- 当前 Lexer 已产生 `LEFT_BRACKET`、`RIGHT_BRACKET` 并记录位置，
  v1.1 不要求新增 TokenKind。

### 3.3 Parser 行为

- `parseVariableDeclarationAfterName()` 先解析可选数组后缀，再处理
  标量初始化器和分号。
- `parsePostfix()` 遇到 `[` 时解析下标表达式并构造
  `SubscriptExpression`，替换 v1.0 中报
  `E_PARSE_ARRAY_NOT_SUPPORTED` 并跳过的逻辑。
- 第二个连续下标属于语法层不支持的多维数组，由 Parser 报
  `E_PARSE_ARRAY_MULTIDIMENSIONAL`；非数组基址表达式（如
  `f()[i]`、`5[i]`、标量 `x[i]`）由 Semantic Analyzer 报
  `E_SEM_ARRAY_BASE_NOT_ARRAY`。
- 空 `[]`、缺失右括号、第二维 `[]`、数组初始化器、数组参数和
  数组返回使用稳定的 `E_PARSE_ARRAY_*` 诊断并安全恢复到最近声明
  或语句边界。
- 任何 Parser 错误的 ParseResult 仍不得进入 Semantic Analyzer。

建议冻结的语法诊断代码：

- `E_PARSE_ARRAY_LENGTH_MISSING`
- `E_PARSE_ARRAY_CLOSE_EXPECTED`
- `E_PARSE_ARRAY_MULTIDIMENSIONAL`
- `E_PARSE_ARRAY_INITIALIZER_NOT_SUPPORTED`
- `E_PARSE_ARRAY_PARAMETER_NOT_SUPPORTED`
- `E_PARSE_ARRAY_RETURN_NOT_SUPPORTED`

## 4. 语义类型与 SemanticModel

### 4.1 SemanticType

数组必须是类型系统的一部分，不得仅以松散布尔标记附加在 Symbol
上。v1.1 扩展为：

```cpp
enum class SemanticTypeKind
{
    INT,
    FLOAT,
    CHAR,
    VOID,
    ARRAY,
    ERROR
};

struct SemanticType
{
    SemanticTypeKind kind = SemanticTypeKind::ERROR;
    SemanticTypeKind arrayElementKind = SemanticTypeKind::ERROR;
    std::uint32_t arrayLength = 0;
};
```

约束：

- 标量类型的 `arrayElementKind == ERROR` 且 `arrayLength == 0`。
- 数组类型 `kind == ARRAY`，`arrayElementKind` 只能是
  `INT/FLOAT/CHAR`，`arrayLength` 必须位于 `1..65536`。
- 类型相等比较必须同时比较 `kind`、`arrayElementKind` 和
  `arrayLength`。
- `isScalarNumeric()`、`isIntegerLike()`、`commonArithmeticType()`、
  `findImplicitConversion()` 等标量 helper 对 ARRAY 必须返回
  不适用/失败，不能把数组元素类型直接当成数组对象的类型。
- 新增 `isArrayType()`、`arrayElementType()`、`arrayLength()`。
- `void`、ARRAY 或 ERROR 不得作为数组元素类型。
- 表达式值/Temp/CALL 参数/RETURN 值永远不是 ARRAY 类型；ARRAY
  只用于变量声明和对象身份，下标表达式的类型是其元素标量。

### 4.2 Symbol

- 数组仍是 `GLOBAL_VARIABLE` 或 `LOCAL_VARIABLE` Symbol，不新增
  SymbolKind。
- `Symbol.type` 保存第 4.1 节的完整数组 `SemanticType`。
- 数组 Symbol 的 SymbolId 继续由 SymbolTable 分配，翻译单元内
  唯一；遮蔽数组获得不同的 SymbolId。
- 参数 Symbol 永远不能是数组类型。

### 4.3 表达式元数据

SemanticModel 是 Generator 的唯一语义来源。`ExpressionInfo` 增加：

```cpp
struct ArrayAccessInfo
{
    SymbolId arraySymbol = 0;
};

struct ExpressionInfo
{
    // v1.0 既有字段不变...
    std::optional<ArrayAccessInfo> arrayAccess;
};
```

规则：

- 普通标量标识符继续使用 `referencedSymbol` 和 `isLValue`，不设置
  `arrayAccess`。
- 数组标识符单独出现在表达式中时，其 `ExpressionInfo.type` 为
  ARRAY，`isLValue == false`，禁止作为标量使用。
- `SubscriptExpression` 的 `ExpressionInfo`：
  - `type`、`convertedType` 初始为元素标量类型；
  - `isLValue == true`；
  - `referencedSymbol == nullopt`；
  - `arrayAccess.arraySymbol` 必须指向数组变量 Symbol。
- Generator 处理下标读取时必须读取 `arrayAccess.arraySymbol`，
  不得从 AST 名称重新查 Symbol 或重新推导元素类型。
- 下标子表达式独立记录自己的 `ExpressionInfo`。`int` 下标保持
  INT；`char` 下标通过既有 `CHAR_TO_INT` 隐式转换元数据转换为
  INT；其他类型报错。
- 赋值表达式结果的类型是元素标量类型，`isLValue == false`；结果
  值由后续 Temp 表达，与现有标量赋值表达式规则一致。

### 4.4 长度表达式

- 长度表达式按普通表达式完成类型分析后，必须具有 int 或 char
  标量类型并可通过既有隐式转换得到 INT。
- 必须具有 `ExpressionInfo.constantValue` 中的 int 常量值。
  变量、函数调用、赋值、动态表达式均不满足常量要求。
- 常量值低于 1 或高于 65536 报语义错误。
- 常量求值继续使用现有受控 C++17 实现，不得引入宿主 UB。

### 4.5 下标与静态越界

- 下标表达式的原始类型必须是 INT 或 CHAR；INT 不转换，CHAR
  记录 `CHAR_TO_INT`。FLOAT、VOID、ARRAY 报
  `E_SEM_ARRAY_INDEX_NOT_INTEGER`。
- 显式 `(int)floatExpr` 的结果类型是 INT，可以继续作为下标；其
  运行时有限性/范围检查仍由既有 CAST 契约负责。
- 转换后的下标若具有 int64 常量值，则必须检查
  `0 <= index < arrayLength`。静态越界在语义阶段拒绝，不生成 TAC。
- 没有常量值的下标是动态下标，语义阶段接受；运行时范围由抽象机
  trap 保证。

### 4.6 数组误用与诊断

以下情况必须在 Semantic Analyzer 拒绝：

- 数组标识符整体作为任何标量值使用。
- 下标 base 不是数组变量，或 base 是函数调用/字面量等非数组表达式。
- 数组整体作为赋值目标。
- 数组作为算术、比较、逻辑、条件、CAST、CALL 参数或 RETURN 值。
- 数组以 `void` 为元素类型。
- 数组作为参数或返回值。
- 数组长度不是常量、类型不正确或超出范围。
- 下标不是整数类型或静态越界。
- 累计超出局部/全局数组预算。

建议冻结的语义诊断代码：

- `E_SEM_ARRAY_ELEMENT_TYPE`
- `E_SEM_ARRAY_BASE_NOT_ARRAY`
- `E_SEM_ARRAY_LENGTH_TYPE`
- `E_SEM_ARRAY_LENGTH_NOT_CONSTANT`
- `E_SEM_ARRAY_LENGTH_RANGE`
- `E_SEM_ARRAY_INDEX_NOT_INTEGER`
- `E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS`
- `E_SEM_ARRAY_AS_SCALAR`
- `E_SEM_ARRAY_WHOLE_ASSIGNMENT`
- `E_SEM_ARRAY_MEMORY_LIMIT`

任何语义错误均使 Semantic 分析失败，CLI 停在语义阶段，不得调用
Generator 或发布部分成功 TAC。

## 5. TAC 数据结构

### 5.1 TacType 与普通值保持标量

`TacType` 不增加 ARRAY：

```cpp
enum class TacType { INT, FLOAT, CHAR, VOID };
```

`TacOperand`、`TacTarget`、`SymbolRef`、`TempRef` 结构和 v1.0
约束保持不变。数组不是 Operand 值，也不存在“数组 Temp”。

### 5.2 SymbolInfo 是数组形状的唯一权威来源

```cpp
struct TacSymbolInfo
{
    SymbolId id = 0;
    std::string sourceName;
    SymbolKind kind = SymbolKind::GLOBAL_VARIABLE;
    TacType type = TacType::INT;
    std::optional<SymbolId> ownerFunction;
    std::vector<TacType> parameterTypes;
    bool hasDefinition = false;

    // nullopt 表示标量；存在表示一维定长数组。
    std::optional<std::uint32_t> arrayLength;
};
```

- 数组 Symbol 的 `type` 是元素标量类型，`arrayLength` 必须存在且
  位于 `1..65536`。
- 标量、参数、函数 Symbol 的 `arrayLength` 必须为 `nullopt`。
- `TacLocal` 和 `TacParameter` 不重复保存长度。`TacLocal.type`
  必须等于对应 Symbol 的元素类型；数组长度只能通过
  `local.symbol -> symbols -> arrayLength` 查询。
- 不保存第二份长度可避免 Symbol、Local、Global 之间出现矛盾元数据。

### 5.3 全局初始化器

```cpp
struct ArrayZeroInitializer {};

using TacGlobalInitializer =
    std::variant<TacConstant, ArrayZeroInitializer>;

struct TacGlobal
{
    SymbolId symbol = 0;
    TacGlobalInitializer initializer =
        IntConstant{};
};
```

- 非数组全局仍使用 `TacConstant`，其类型必须与 Symbol 元素标量
  类型一致，文本行为与 v1.0 完全相同。
- 数组全局必须使用 `ArrayZeroInitializer`，表示整个数组确定性
  零初始化；不保存也不允许逐元素显式初始化列表。
- `TacProgram.globals` 继续按声明顺序保存标量与数组，不得拆成两个
  无序容器而丢失原始全局声明顺序。

### 5.4 新增指令

```cpp
struct ArrayZeroInstruction
{
    SymbolId array = 0;
    SourceSpan span;
};

struct ArrayLoadInstruction
{
    TempId result = 0;
    TacType resultType = TacType::INT;
    SymbolId array = 0;
    TacOperand index;
    SourceSpan span;
};

struct ArrayStoreInstruction
{
    SymbolId array = 0;
    TacOperand index;
    TacOperand value;
    SourceSpan span;
};

using TacInstruction = std::variant<
    AssignInstruction,
    UnaryInstruction,
    BinaryInstruction,
    CompareInstruction,
    CastInstruction,
    CallInstruction,
    JumpInstruction,
    BranchInstruction,
    ReturnInstruction,
    ArrayZeroInstruction,
    ArrayLoadInstruction,
    ArrayStoreInstruction>;
```

三种新指令均不是 Terminator，不建立 CFG 边。

### 5.5 指令结构约束

`ARRAY_ZERO`：

- `array` 必须是当前函数拥有的局部数组 Symbol。
- 全局数组由程序初始化元数据零化，禁止在函数中使用
  `ARRAY_ZERO` 重新定义全局数组。
- 无操作数、无结果 Temp，执行效果是定义该数组的已初始化状态。

`ARRAY_LOAD`：

- `array` 必须指向局部或全局数组 Symbol。
- `index` 必须是合法标量 `TacOperand`，类型严格为 `INT`。
- `resultType` 必须是该数组的标量元素类型，且不等于 VOID。
- 指令正常完成时定义 `result` Temp；Temp 类型必须与
  `resultType` 一致。

`ARRAY_STORE`：

- `array` 必须指向局部或全局数组 Symbol。
- `index.type` 必须严格为 `INT`。
- `value.type` 必须严格等于该数组元素类型。
- 指令不定义 Temp。数组赋值表达式的结果由后续独立 ASSIGN Temp
  定义。

### 5.6 与普通 Operand/Target 的隔离

- Verifier 的 `validateOperand()` 和 `validateTarget()` 必须在解析
  SymbolRef 后检查 `symbol->arrayLength`；存在时一律报数组 Symbol
  不能作为普通标量 Operand/Target。
- 该检查覆盖 v1.0 全部九种指令，包括 ASSIGN、算术、比较、CAST、
  BRANCH、RETURN、CALL 等。
- 数组指令通过独立的 `SymbolId array` 字段引用数组，不使用
  `SymbolRef` Operand/Target。
- `ARRAY_LOAD/STORE` 的 index/value 仍可使用标量常量、标量
  SymbolRef 或 TempRef，这是合法标量值使用。

## 6. 存储模型与零初始化

### 6.1 全局数组

- 全局数组属于 TacProgram 的静态存储对象，由 TacGlobal 元数据
  描述。
- 抽象机在调用任何函数之前完成全部全局标量和全局数组零初始化。
- 所有零初始化之后，按原始全局声明顺序应用标量全局常量
  initializer；数组没有显式初始化。
- 全局数组在整个程序生命周期内保持同一存储对象。

### 6.2 局部数组

- 每个局部数组 Symbol 在所属函数每次调用的调用帧中拥有独立存储
  槽。
- 递归调用的不同帧拥有不同数组对象。
- 函数入口只分配帧布局，不隐式把局部数组视为已经初始化；其已
  初始化状态由 `ARRAY_ZERO` 建立。
- 同一局部作用域被循环多次执行到声明位置时，对同一 SymbolId 的
  同一帧槽重新执行 `ARRAY_ZERO`。

### 6.3 零初始化时机

| 场景 | 规则 |
| --- | --- |
| A 普通局部声明 | 每次执行到声明位置，执行一次 `ARRAY_ZERO` |
| B while/do-while/for 循环体内的局部声明 | 指令位于 body CFG；每次实际执行到声明位置都重新 ZERO |
| C for 初始化部分的数组声明 | 进入该 for 语句时在初始化位置执行一次；每轮 continue/update/condition 不得重做 |
| D 全局数组 | 任何函数执行前由 TacGlobal 零初始化 |
| E 不可达声明 | 不生成 `ARRAY_ZERO`；Symbol/帧预算仍存在 |

`while`、`do-while` 和 `for` 的 body 均按源码只降级一次，但生成的
body 指令每个运行迭代都会执行。`for` 初始化位于 preheader，回边
目标为 condition 或 update，不回到 preheader。

不可达性沿用 v1.0：当前开放块不存在时，语句降级直接跳过。因此
RETURN、break、continue 之后的数组声明不生成任何 ZERO。

零值表示：

- `int`：`i:0`
- `float`：`f64:0x0000000000000000`，正零
- `char`：`c:0`

`ARRAY_ZERO` 对已验证 IR 不产生运行时 trap；存储大小已由预算
静态限制。

局部数组初始化的契约示意：

```text
FUNCTION_BEGIN s1 main() -> int
  LOCAL s2 values : int[4]
  BLOCK bb0:
    ARRAY_ZERO s2
    RETURN i:0
FUNCTION_END s1
```

## 7. 数组读取、赋值、求值顺序与 trap

### 7.1 下标读取

对 `a[index]`：

1. 完整求值 `index` 的 AST，只求值一次。
2. 按 SemanticModel 转换下标为 `INT`。
3. 在该表达式最终开放块发射 `%tResult : E = ARRAY_LOAD
   sA[indexOperand]`。
4. LOAD 执行时检查动态边界，成功后定义结果 Temp。

若 index 表达式含短路边和函数调用，LOAD 必须追加在 index 降级后的
实际最终开放块，不得追加到已经终结的旧块。

### 7.2 数组元素赋值

对 `a[index] = rhs` 严格冻结为：

1. 完整求值 `index`，包括调用、赋值、短路等副作用，且只求值一次。
2. 将 index 转换为 `INT`。
3. index 最终为可变 SymbolRef 时，新建 Temp 并执行 `ASSIGN` 快照；
   常量或已求值 TempRef 不需再次快照。
4. 完整求值 `rhs`，且只求值一次。
5. 将 RHS 转换到数组元素类型。
6. 执行 `ARRAY_STORE sA[indexOperand], valueOperand`，此时才检查
   动态边界并写入。
7. 执行 `%tResult : E = ASSIGN valueOperand`，定义赋值表达式结果。

第 3 步不能省略。例：

```c
int i = 1;
int ignored = (a[i] = (i = 2));
```

下标必须快照为旧值 1，不能被 RHS 对 i 的修改改变。初始化的结果
类型为元素类型 E。

契约示意，不是实际运行结果：

```text
; index: s4 是可变 int 符号
%t0 : int = ASSIGN s4
; rhs: 计算并转换到元素类型 int
...
%t3 : int = <RHS result>
ARRAY_STORE s2[%t0], %t3
%t4 : int = ASSIGN %t3
```

若下标本身就是已求值 Temp、常量或经过 CAST 的不可变结果，则直接
作为 index Operand，不再产生额外快照。

### 7.3 动态边界与错误码

- 检查条件：`0 <= index && index < arrayLength`。
- 下标是 signed 64-bit INT；负数、等于长度、任何大于长度的值均
  非法。
- 动态越界产生唯一数组运行时错误码：
  `ARRAY_INDEX_OUT_OF_BOUNDS`。
- 不新增 `ARRAY_BOUNDS_CHECK`。边界检查内嵌在
  `ARRAY_LOAD/ARRAY_STORE` 执行语义中。

### 7.4 trap 副作用规则

- `ARRAY_LOAD` 越界：不读取元素、不产生正常结果 Temp，立即 trap。
- `ARRAY_STORE` 越界：边界检查先于写入，数组任何元素都不改变；
  立即 trap。
- 由于边界检查发生在 `ARRAY_STORE` 执行时，第 4、5 步已经执行：
  RHS 的调用、赋值等可观察副作用在 trap 前已经发生，trap 不撤销
  这些副作用。
- trap 是终止型运行时错误：当前表达式、当前基本块和整个程序执行
  立即停止，不执行 `ARRAY_STORE` 后的结果 ASSIGN，也不进入任何
  后续基本块。
- 越界赋值不产生正常赋值结果 Temp。只有 STORE 正常完成后，紧随
  其后的结果 ASSIGN 才执行。
- trap 不回滚此前已完成的全局/局部变量写入；只保证失败指令自身
  不写入、不定义结果。
- 其他 v1.0 运行时错误仍按其契约产生；数组指令不改变整数溢出、
  除零、浮点 CAST 等既有规则。

相关错误层次：

| 层次 | 示例 | 处理 |
| --- | --- | --- |
| 编译期语义错误 | 常量下标 `-1` 或 `length` | Semantic 报错，不生成 TAC |
| IR 验证错误 | 数组长度 0、index 为 float、数组当标量 | Verifier 拒绝，不产生 VerifiedTacProgram |
| 抽象机运行时 trap | 动态 index 运行时为 `length` | 生成成功，抽象机执行时产生 `ARRAY_INDEX_OUT_OF_BOUNDS` |

## 8. 长度与内存预算双重验证

### 8.1 Semantic Analyzer 职责

- 在创建数组 Symbol 前验证长度表达式类型、常量性和
  `1..65536` 范围。
- 维护两个语义累计值：
  - 翻译单元全局数组字节数；
  - 当前函数的局部数组字节数，进入新函数时独立计算。
- 每个数组声明各计一次，包括：
  - 嵌套块；
  - 互斥 if/else 分支；
  - 循环体；
  - for 初始化声明；
  - 当前函数内不可达源码位置的声明。
- 预算只统计数组，不统计标量参数、标量局部变量或运行时栈开销。
- 超限产生 `E_SEM_ARRAY_MEMORY_LIMIT`，Semantic 分析失败，不调用
  Generator。

### 8.2 IR Verifier 独立职责

- Verifier 不信任 SemanticModel 或 Generator 已完成预算检查。
- 它重新验证所有数组 Symbol 的长度、元素类型、owner、TacGlobal/
  TacLocal 对应关系与唯一性。
- 全局按唯一 GLOBAL_VARIABLE 数组 Symbol 重算，并要求对应
  `ArrayZeroInitializer`；不得超过 8 MiB。
- 每个函数按唯一 owned LOCAL_VARIABLE 数组 Symbol 重算；不得超过
  1 MiB。重复 Local 映射先作为 IR 元数据错误拒绝，不能重复计数。
- 超标产生 `E_IR_ARRAY_MEMORY_LIMIT`，不得构造
  VerifiedTacProgram。

### 8.3 溢出安全算法

元素类型先验证为 INT/FLOAT/CHAR，长度已在前一步验证为
`1..65536`。语义分析器和 Verifier 均必须使用 `std::uint64_t`
按以下顺序计算：

```text
elementSize = (elementType == CHAR) ? 1 : 8

if length > UINT64_MAX / elementSize:
    fail
elementBytes = uint64(length) * uint64(elementSize)

if elementBytes > limit:
    fail
if total > limit - elementBytes:
    fail

total = total + elementBytes
```

乘法先取得溢出结果再比较；加法不得写成可能先溢出的
`total + elementBytes > limit`。任何失败均锁存，生成或验证结果中
不得出现部分成功 Program。

## 9. IR Verifier 完整扩展

### 9.1 元数据与结构验证

- 非函数变量 Symbol 的 `arrayLength` 若存在，必须位于
  `1..65536`；`type` 必须是 INT/FLOAT/CHAR。
- FUNCTION、PARAMETER 的 `arrayLength` 必须为 `nullopt`。
- GLOBAL_VARIABLE 数组无 owner，并有唯一 TacGlobal，其 initializer
  必须是 `ArrayZeroInitializer`。
- 标量 GLOBAL 的 initializer 必须是既有 TacConstant 且类型匹配。
- LOCAL_VARIABLE 数组 owner 必须是当前定义函数；TacLocal 与 Symbol
  一一对应，`local.type == symbol.type`。
- 全局/局部总数按第 8 节独立重算。
- `ARRAY_ZERO` 只能引用当前函数 owned LOCAL 数组。
- `ARRAY_LOAD/STORE` 的 array 必须存在且带 arrayLength；标量引用
  必须报 `E_IR_ARRAY_SYMBOL_KIND` 或相应元数据错误。

### 9.2 类型与 schema 验证

- 所有 v1.0 指令继续使用原 schema；对其 SymbolRef Operand/Target
  增加“不得是数组 Symbol”检查。
- `ARRAY_ZERO`：无额外字段；array 必须是合法局部数组。
- `ARRAY_LOAD`：
  - result 在 tempCount 内且类型一致；
  - resultType 为元素类型；
  - index 通过通用 Operand 验证且严格为 INT；
  - array 的元素类型与 resultType 一致。
- `ARRAY_STORE`：
  - index 通过通用 Operand 验证且严格为 INT；
  - value 通过通用 Operand 验证且类型为元素类型；
  - 不存在结果 Temp。
- 不可达基本块中的数组指令仍执行以上全部 Symbol、长度、预算、
  类型和 schema 验证；不可达只影响 must-analysis。

建议冻结的 IR 诊断代码：

- `E_IR_ARRAY_METADATA`
- `E_IR_INVALID_ARRAY_LENGTH`
- `E_IR_ARRAY_MEMORY_LIMIT`
- `E_IR_ARRAY_SYMBOL_KIND`
- `E_IR_ARRAY_AS_SCALAR`
- `E_IR_INVALID_ARRAY_ZERO`
- `E_IR_INVALID_ARRAY_LOAD`
- `E_IR_INVALID_ARRAY_STORE`
- `E_IR_ARRAY_INDEX_TYPE`
- `E_IR_ARRAY_ELEMENT_TYPE`
- `E_IR_ARRAY_NOT_INITIALIZED`

### 9.3 与 Temp must-assignment 的交互

扩展 use/def 收集：

| 指令 | Temp uses | Temp definitions |
| --- | --- | --- |
| `ARRAY_ZERO` | 无 | 无 |
| `ARRAY_LOAD` | `index` 若为 TempRef | `result` |
| `ARRAY_STORE` | `index`、`value` 若为 TempRef | 无 |

v1.0 Transfer 继续按指令顺序先检查 uses、再应用 definitions：

- LOAD 先确认 index Temp 已 must-assigned，再把 result 加入定义集；
- STORE 先确认 index/value Temp 已 must-assigned，不增加 Temp 定义；
- ZERO 不改变 Temp 集合。

Temp 固定点算法、CALL 快照规则、循环回边、不可达 Temp use 豁免均
不改变。

### 9.4 数组初始化 must-analysis

数组已初始化状态与 Temp must-assignment 是两个独立分析。

设 `U` 为当前函数 `TacFunction.locals` 对应且具有
`arrayLength` 的局部数组 Symbol 集合。全局数组不在 U 中，视为
始终已初始化。状态为 U 的位集合。

每块 Transfer `T(B, input)` 顺序扫描指令：

1. `ARRAY_ZERO sA`：把 sA 加入当前状态集合，属于数组定义。
2. `ARRAY_LOAD/STORE sA`：要求 sA 已在当前集合中，属于数组使用；
   状态不变。
3. 其他指令不修改数组状态。

诊断模式下若使用前不在集合，报告
`E_IR_ARRAY_NOT_INITIALIZED`。

固定点规则：

```text
Reachable = 从 entryBlock 沿实际 Terminator 可达的块集合

IN(entry)  = ∅
OUT(entry) = Transfer(entry, ∅)

对每个 Reachable 的非入口块 B：
    OUT(B) 初始 = U

重复直到稳定：
    对每个 Reachable 的非入口块 B：
        PredR(B) = Reachable 中所有指向 B 的前驱块
        IN(B)    = ∩ { OUT(P) | P ∈ PredR(B) }
        OUT(B)   = Transfer(B, IN(B))

固定点收敛后：
    对每个 Reachable 块 B 以诊断模式重新执行 Transfer(B, IN(B))
```

性质：

- entry 从真正空状态开始，不能假定任何局部数组已初始化。
- 非入口 OUT 从上界 U 开始，交集只递减，算法单调收敛。
- 循环回边是普通前驱边，参与 IN 交集和固定点迭代。
- 不可达前驱被 PredR 排除，不能污染可达块交集。
- 不可达块不参与该 must-analysis；不可达块中的 LOAD/STORE 不因
  初始化状态被报告，但结构/类型/schema 仍完整检查。
- 同一数组可多次 ZERO；集合定义是幂等的。
- 全局数组地址不出现在 U 中，不要求函数内 ZERO。

#### 示例 A：菱形 CFG

```text
bb0: BRANCH cond, bb1, bb2
bb1: ARRAY_ZERO sA
     JUMP bb3
bb2: JUMP bb3
bb3: %t0 : int = ARRAY_LOAD sA[i:0]
     RETURN %t0
```

入口可达，`OUT(bb1) = {sA}`、`OUT(bb2) = ∅`，因此
`IN(bb3) = ∅`，bb3 的 LOAD 被拒绝。若 bb0 中 ZERO，或 bb1/bb2
都 ZERO，则 join 的 IN 包含 sA，合法。

#### 示例 B：循环 CFG

```text
bb0: JUMP bb1
bb1: BRANCH cond, bb2, bb3
bb2: ARRAY_ZERO sA
     %t0 : int = ARRAY_LOAD sA[i:0]
     JUMP bb1
bb3: RETURN
```

bb1 的 IN 仍为空，因为存在从 bb0 首次进入的路径；但 bb2 在 LOAD
前先 ZERO，所以合法，且每次执行 body 都重新初始化。若 LOAD 位于
ZERO 前，或 ZERO 只在后续某条件分支而 LOAD 位于合流点，则在相应
可达块被拒绝。该规则允许合法的“循环体内声明”，不会错误要求
声明在循环外预初始化。

#### 示例 C：不可达前驱

```text
bb0: ARRAY_ZERO sA
     JUMP bb2
bb1: JUMP bb2
bb2: %t0 : int = ARRAY_LOAD sA[i:0]
     RETURN %t0
```

bb1 无入口可达前驱，不计入 PredR(bb2)，因此
`IN(bb2) = OUT(bb0) = {sA}`，合法。若仅 bb1 中有 ZERO 而 bb0 中
没有，则 PredR(bb2) 只含 bb0，IN 为空，LOAD 仍被拒绝；不可达块
不能“救援”可达路径。

## 10. TacPrinter 规范输出

Printer 仍只接受 `const VerifiedTacProgram&`，不验证、不推导、
不修改 IR。

### 10.1 声明格式

- 标量全局保持：

```text
GLOBAL s1 x : int = i:0
```

- 数组全局：

```text
GLOBAL s2 data : int[4] = ZERO
```

- 标量局部保持：

```text
LOCAL s3 x : int
```

- 数组局部：

```text
LOCAL s4 values : char[8]
```

数组类型打印为 `<elementType>[<arrayLength>]`。PARAM 永远是标量，
格式不变。GLOBAL 输出顺序保持 `TacProgram.globals` 原顺序。

### 10.2 指令格式

```text
ARRAY_ZERO sA
%tN : T = ARRAY_LOAD sA[index]
ARRAY_STORE sA[index], value
```

- `index` 与 `value` 使用 v1.0 的 Operand 打印规则，如 `i:1`、
  `s7`、`%t3`。
- Temp 结果仍显示 `%tN : T = `。
- 数组 STORE 不显示 Temp 结果。
- 沿用两空格声明缩进、四空格指令缩进、固定空格、`\n` 换行和
  文件末尾换行。
- 不输出指针、进程地址、运行时偏移地址或临时内存地址。

### 10.3 契约示意

以下均为设计格式示意，不是已实现或已运行输出。

声明与零初始化：

```text
GLOBAL s1 data : int[4] = ZERO
FUNCTION_BEGIN s2 main() -> int
  LOCAL s3 local : char[8]
  BLOCK bb0:
    ARRAY_ZERO s3
    RETURN i:0
FUNCTION_END s2
```

动态读取：

```text
%t0 : int = BINARY ADD s4, i:1
%t1 : float = ARRAY_LOAD s3[%t0]
```

动态赋值及赋值表达式结果：

```text
ARRAY_STORE s2[%t0], %t2
%t3 : int = ASSIGN %t2
```

## 11. Python 测试 VM

### 11.1 定位与边界

新增模块建议位于 `tests/cfront_array_test_vm.py`，明确标记为
**test-only reference interpreter**。

- 不属于生产编译器，不进入 C++ 源码、生产库、`cfront`
  可执行文件或 CLI。
- 不增加 CLI 参数，不改变成功/失败输出和退出码。
- 只解释测试中由真实 `cfront` 输出并经 IrVerifier/TacPrinter
  得到的规范 TAC 文本。
- 与旧 DSL 的 `tests/tac_validator.py` 完全独立；旧文件及旧 DSL
  不受影响。
- 不是生产 TAC VM，不承诺性能、并发、资源隔离或作为产品运行器。
- 测试报告和文档必须使用“测试 VM/参考解释器”名称，禁止写成
  “生产 VM 已执行”。

### 11.2 执行范围

为验证数组与现有表达式的组合，测试 VM 至少支持：

- 规范 TAC 的 GLOBAL、LOCAL、PARAM、FUNCTION、BLOCK 解析。
- v1.0 九种指令的测试参考执行：ASSIGN、UNARY、BINARY、COMPARE、
  CAST、CALL、JUMP、BRANCH、RETURN。
- v1.1 的 ARRAY_ZERO、ARRAY_LOAD、ARRAY_STORE。
- 标量 int/float/char 类型检查及 v1.0 已冻结的运算/转换错误语义。
- 使用显式 VM 调用帧和步骤上限，避免依赖 Python 递归深度导致
  不可控崩溃或无限运行。
- 遇到未知指令、非法操作数类型或测试无法解释的结构时立即报告
  测试框架错误，不得静默忽略。

### 11.3 值、数组与下标

- int 值必须落在 signed 64-bit 范围；char 值必须为 0..255。
- Python 测试 VM 中，float 数组元素的底层存储必须是 64 位无符号
  整数，保存 IEEE 754 binary64 原始位模式；该 Python 整数必须
  始终按无符号 64 位范围解释，不得经 Python `float` 中转后再存回。
- Python 测试 VM 中，类型为 float 的 Temp 与 float 数组槽采用
  完全相同的表示：使用 64 位无符号整数保存 IEEE 754 binary64
  原始位模式，整数值始终限制在 `0..0xFFFFFFFFFFFFFFFF`。Temp
  映射中的 float 值也必须保持该原始位模式。
- `ARRAY_ZERO` 对 float 数组的每个元素写入正零位模式
  `0x0000000000000000`。
- `ARRAY_LOAD` 从 float 数组槽读取原始 64 位模式后直接写入新定义
  的 float Temp，不得经过十进制字符串格式化、`float` 数值往返或
  其他可能改变位模式的转换。
- `ARRAY_STORE` 的已转换 value 为 float Temp 时，必须直接从该
  Temp 取得原始 64 位模式并写入数组槽；不得先转换为十进制文本或
  经宿主浮点重新编码。其他合法 float 标量值也按 binary64 原始
  位模式存储。
- float 数组纯 LOAD/STORE 必须逐位保持原值，不得改变负零
  `0x8000000000000000`、NaN payload 或次正规数的位模式；纯
  `ARRAY_LOAD -> float Temp -> ARRAY_STORE` 传递链必须逐位相同。
- 仅在需要执行浮点运算、比较或类型转换时，才允许按 v1.0 契约将
  float 数组或 Temp 中的原始位模式解释为 Python 浮点值。浮点
  运算产生新的 float 结果时，必须按 binary64 编码为 64 位无符号
  位模式后存入结果 Temp。
- 不得在不执行相应浮点运算或类型转换的情况下，对已有 float
  Temp 解码为 Python `float` 后再重新编码；纯传递路径必须原样
  复制其 uint64 位模式。
- 对于 NaN，纯传递路径必须保留原始 payload 位模式；执行浮点
  运算后 NaN payload 是否保留遵循 v1.0 已冻结的浮点语义，测试 VM
  不额外承诺宿主 Python 的 NaN payload 行为。
- 纯 LOAD/STORE 以及 globals、调用帧、数组内容和 Temp 的状态
  快照不得经过可能改变位模式的数值转换；快照必须保留并允许测试
  以无符号 64 位整数直接检查、逐位比较 float Temp 和数组槽的
  原始位模式。
- 全局数组在运行前建立并按元素类型零化。
- 每次函数调用建立独立帧；局部数组初始为未初始化存储对象，
  `ARRAY_ZERO` 后变为全零数组。
- `ARRAY_LOAD/STORE` 先验证 index 类型为 int，再执行有符号范围
  检查；通过后访问 Python 测试容器。
- LOAD 正常时定义 result Temp；STORE 正常时写入且不定义 Temp。

### 11.4 trap 状态

测试 VM 使用专用异常/结果对象表示 trap，至少包含：

- `kind/status = trapped`
- 稳定 `trapCode`
- 函数、块、指令索引和 SourceSpan 对应的位置
- 已执行步骤数
- 可供断言的 globals、调用帧、数组内容与 Temp 映射快照

数组越界固定 `trapCode = "ARRAY_INDEX_OUT_OF_BOUNDS"`。trap 后：

- 不返回正常函数返回值。
- 不再执行当前块剩余指令、后继块或调用者剩余指令。
- 不回滚 trap 前已发生的副作用。
- 失败 LOAD 不创建结果 Temp。
- 失败 STORE 不修改数组，其后的结果 ASSIGN Temp 不存在。

### 11.5 VM 必测契约

测试链路为：

```text
C 子集源码 -> 真实 cfront CLI -> Verified/Printer TAC 文本
           -> 解析 -> Python 测试参考解释器 -> trap/状态断言
```

必须至少有：

1. 合法动态下标 LOAD 返回正确元素且无 trap。
2. 合法动态下标 STORE 修改正确槽且无 trap。
3. 运行时负数下标 LOAD/STORE trap。
4. index 等于数组长度 trap。
5. index 大于数组长度 trap。
6. 越界 LOAD 不产生正常结果 Temp。
7. 越界 STORE 不修改数组，逐位比较哨兵数组保持一致。
8. 越界赋值后的结果 ASSIGN 未执行，结果 Temp 不存在。
9. RHS 含调用/赋值时，越界 trap 前 RHS 副作用保留。
10. 下标 0、length-1 的 int/float/char 合法访问均无 trap。
11. float 数组负零位模式往返：写入并 LOAD
    `0x8000000000000000`，结果仍逐位等于该值。
12. float 数组次正规数位模式往返：写入并 LOAD
    `0x0000000000000001`，结果仍逐位等于该值。
13. float 数组非规范化 NaN payload 位模式往返：写入并 LOAD
    具有非默认 payload 的 quiet NaN `0x7ff8000000000042`，结果仍
    逐位等于该值，不得被规范化。
14. `ARRAY_ZERO` 生成的每个 float 数组元素必须逐位等于正零位模式
    `0x0000000000000000`，包括检查正负号位为 0。
15. float 数组 LOAD 到 float Temp，再 STORE 到另一个 float 数组：
    负零 `0x8000000000000000` 必须在源槽、Temp 和目标槽中逐位相同。
16. 同样执行 float 数组 LOAD → Temp → 另一数组 STORE，验证次正规数
    `0x0000000000000001` 在所有位置逐位相同。
17. 同样执行 float 数组 LOAD → Temp → 另一数组 STORE，验证指定
    quiet NaN payload `0x7ff8000000000042` 在所有位置逐位相同且
    未被规范化。
18. trap 前/正常执行后的状态快照能够直接取得 float Temp 的原始
    uint64 位模式，并与预期值进行逐位相等比较，不经过 Python
    `float` 重新编码。

这些测试验证测试 VM 对抽象机契约的执行结果，不表示生产编译器
CLI 能执行 TAC。

## 12. v1.0 兼容性

- v1.0 不含数组的合法源程序，其语义、SymbolId 分配、TempId/BlockId
  分配和运行结果不得改变。
- 原九种指令结构不变；标量 ASSIGN、UNARY、BINARY、COMPARE、
  CAST、CALL、JUMP、BRANCH、RETURN 的规范文本逐字节不变。
- 原 TAC Printer Golden 必须作为兼容基线逐字节通过；不得借 v1.1
  重整缩进、空格、类型名或操作码。
- 新增三种指令追加到 `TacInstruction` variant，不改变已有九种
  指令的字段。
- `TacType`、普通 Operand/Target 和数组 Symbol 隔离规则保持；
  数组只能通过新元数据和新指令访问。
- SymbolId 仍翻译单元唯一；TempId/BlockId 仍函数内独立、从 0
  连续分配，耗尽规则不变。
- CALL 参数快照、短路 CFG、Temp definite-assignment、循环和 return
  规则不变。
- 旧 DSL `lang` 的源码、目标、CLI、测试和输出完全不受影响。
- 实现语言仍为 C++17，不使用 C++20/23 特性，不增加不必要第三方
  依赖。
- v1.0 契约文档不修改；本文档作为 v1.1 扩展层生效。

## 13. 测试矩阵

| 范围 | 必须覆盖 |
| --- | --- |
| Lexer/Parser | 既有括号 Token/位置；全局、局部、for 数组声明；长度表达式；下标读取/赋值；调用与下标同层；空长度、缺 `]`、多维、初始化器、参数/返回数组的错误 Span |
| 类型 | int/float/char 元素；void 元素拒绝；数组 Symbol 与标量类型严格区分 |
| 长度 | 1、65536 通过；0、65537、负数、float、变量、调用、赋值和非恒定表达式拒绝；char 常量拓宽 |
| 预算 | 局部恰好 1 MiB 通过、超过拒绝；全局恰好 8 MiB 通过、超过拒绝；混合元素类型；uint64 溢出安全路径 |
| 下标 | int/char 隐式转换；float/void/array 拒绝；显式 `(int)float`；常量 `-1/length/length+1` 拒绝；动态下标接受 |
| 静态越界 | 常量表达式、char/int 常量、经显式安全 CAST 后的常量均按最终 int64 值判断 |
| 数组误用 | 整体读取、整体赋值、算术、比较、逻辑、条件、CALL 参数、RETURN、CAST、标量初始化均拒绝 |
| 作用域 | 数组与标量双向遮蔽、嵌套块、for 作用域；SymbolId 独立；遮蔽不串槽 |
| 初始化时机 | 普通局部；while/do/for body 重入；for init 只一次；全局先于函数；不可达声明无 TAC |
| Generator | 全局/局部元数据顺序；ZERO/LOAD/STORE 精确结构；char index CAST；可变 index 快照；RHS 只求值一次；赋值结果 Temp；短路 RHS 数组访问位于可跳过路径；Temp/Block 耗尽与失败原子性 |
| Verifier 元数据 | 非法 arrayLength、元素类型、owner、Local/Symbol 不匹配、全局 initializer variant、预算超限 |
| Verifier schema | 数组作为标量 Operand/Target 被全部旧指令拒绝；ZERO 指向全局/他函数被拒绝；LOAD/STORE 错误 SymbolKind、index/value/result 类型被拒绝 |
| Verifier 数据流 | Temp uses/defs；数组初始化菱形、循环、回边、不可达前驱；ZERO 前后顺序；不可达块 schema 仍拒绝 |
| Printer Golden | 新声明的标量/数组混排顺序；int/float/char 数组；ZERO/LOAD/STORE；常量/动态索引；全部旧 Golden 逐字节不变 |
| Python 测试 VM | 合法 LOAD/STORE；负下标、等于和超过长度；LOAD/STORE 原子性；RHS 副作用保留；trap 后停止；float 位模式往返 |
| CLI/E2E | 真实 cfront 编译数组读取/赋值、全局/局部、循环和 for 初始化；stdout 与 `-o` 一致；失败退出码 1、stdout 为空、既有输出不变；诊断代码和位置准确 |
| 多平台 | Windows、Ubuntu、macOS 构建并运行新增 C++ 测试、CLI/E2E 与全部 v1.0 回归；C++ cfront 数组测试必须真正进入 CI 测试步骤，不能只构建 |

编译期可确定错误必须由 Parser/Semantic 测试验证；动态越界只能在
测试参考解释器中验证 trap，两者不得混为一项测试。

## 14. 实现约束与验收原则

- 实现必须严格遵循已经冻结的 v1.0 及本 v1.1 契约，不自行增加
  初始化列表、空长度推导、数组参数/返回、指针或地址 IR。
- Parser、Semantic、Generator、Verifier、Printer、CLI 和测试应
  按阶段扩展，但任何阶段都不得产生破坏 v1.0 输出的副作用。
- 所有失败继续使用既有“诊断锁存、失败无部分 Program/Verified/
  stdout”规则。
- 测试 VM 只属于测试代码；不得将其并入生产构建或包装为生产 VM。
- 验收必须同时证明：静态非法源程序被拒绝、合法源程序生成规范
  TAC、非法 IR 被 Verifier 拒绝、动态越界由测试参考解释器产生
  精确 trap 且满足副作用规则。
