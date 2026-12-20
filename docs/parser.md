# Lang Compiler 语法分析设计

## 递归下降结构

Parser 在构造时预读第一个 Token。`peek()` 返回当前 Token，`consume()` 读取下一个 Token，`match()` 在类型匹配时消费，`expect()` 在不匹配时调用 `error()`。

语句解析位于 `src/parser.cpp`，表达式解析位于 `src/parser_expr.cpp`，两者通过 `Parser` 的私有成员函数协作。

## 语法

下面是当前实现接受的语句结构，方括号表示可选：

```text
Program      := Statement* END

Statement    := IfStmt
              | ForStmt
              | ObjStmt
              | Declaration
              | BreakStmt
              | ContinueStmt
              | Assignment
              | ExpressionStatement

IfStmt       := "if" "(" Expr ")" Block
                ("elif" "(" Expr ")" Block)*
                ("else" Block)?

ForStmt      := "for" "(" IDENT "," Expr
                ("," Expr ("," Expr)?)? ")" Block

ObjStmt      := "obj" "(" STRING "," Expr ")" Block

Declaration  := ("num" | "str" | "bool") "(" IDENT ")" [ Initializer ] [";"]
Initializer  := "{" [ Expr | Statement* ] "}"

Assignment   := IDENT "=" Expr [";"]

BreakStmt    := "break" Block
ContinueStmt := "continue" Block

ExpressionStatement := Expr [";"]
Block        := "{" Statement* "}"
```

赋值只作为语句出现，不是一般表达式。

## 表达式优先级

从低到高：

| 层级 | 函数 | 运算符 | 结合性 |
| --- | --- | --- | --- |
| 1 | `parseLogicalOr` | `\|\|` | 左结合 |
| 2 | `parseLogicalAnd` | `&&` | 左结合 |
| 3 | `parseEquality` | `==`、`!=` | 左结合 |
| 4 | `parseComparison` | `<`、`<=`、`>`、`>=` | 左结合 |
| 5 | `parseAddition` | `+`、`-` | 左结合 |
| 6 | `parseMultiplication` | `*`、`/`、`%` | 左结合 |
| 7 | `parseUnary` | 一元 `-`、`!` | 右结合递归 |
| 8 | `parsePrimary` | 字面量、标识符、括号 | 基础 |
| 9 | `parseCall` | `(...)`、`.member` 后缀 | 左结合循环 |

例如 `a + b * 2` 构造为 `BinaryExpr("+", a, BinaryExpr("*", b, 2))`。

## Primary 与后缀

`parsePrimary` 接受：

- 整数或浮点数
- 字符串
- `true` / `false`
- 标识符
- 括号表达式

随后 `parseCall` 循环处理：

- `callee(arg1, arg2, ...)` -> `CallExpr`
- `target.member` -> `AccessExpr`

当前 Interpreter 和 IrGenerator 都不支持这两种节点，但 Parser 保留其语法与 AST 表示，以便报错具有准确节点和行号。

## 声明与初始化块

声明先解析类型、变量名，再检查 `{`。

- 没有 `{` 或 `{}`：默认初始化，Interpreter 使用 `0`、`""`、`false`。
- `{ expr }` 且表达式后立即遇到 `}`：保存为 `DeclStmt::init`。
- 其他 `{ ... }`：保存为 `DeclStmt::initBlock` 语句列表，由 Interpreter 以最后一个表达式或可返回分支的值作为初始化结果。

Parser 会先尝试把初始化块开头可解析为表达式的内容转换为 `ExprStmt`，随后继续解析块中的声明、赋值、控制流等语句。转换前已保存原表达式行号，修复了原实现误用后续 Token 行号的问题。

初始化块进入单表达式快速路径前，若首 Token 是 `IDENT`，Parser 会复制当前 `Lexer` 并检查下一 Token：

- 下一 Token 是 `ASSIGN` 时，跳过单表达式快速路径，按普通语句块解析，从而支持 `num(x) { a = 1; a }` 等首条赋值的初始化块。
- 下一 Token 是 `EQ` 或其他 Token 时仍进入表达式路径，因此不会把 `a == 1` 误判为赋值。
- 复制 Lexer 只用于前瞻，不改变主 Lexer 状态。

单表达式快速路径在 `parseExpr()` 后通过 `match(SEMI)` 消费至多一个可选分号；若随后遇到 `}`，该表达式保存为 `DeclStmt::init` 并保持单表达式返回值语义。若后面还有语句，则先把已解析表达式按原行号转换为首条 `ExprStmt`，再继续解析剩余语句。第二个连续分号不会被吞掉，仍会作为非法语法报错。

## 赋值前瞻

当语句开头是 `IDENT` 时，Parser 复制当前 `Lexer` 状态并读取下一个 Token：

- 若下一个 Token 是 `ASSIGN`，走 `AssignStmt` 分支。
- 否则走普通表达式语句分支，由 `parseExpr` 从原当前位置开始解析。

复制 Lexer 不改变主 Lexer 的位置，因此前瞻不会吞掉 Token。

## AST 构造中的行号修复

原表达式语句分支写为：

```cpp
return std::make_unique<ExprStmt>(std::move(expr), expr->line);
```

函数实参求值顺序不明确，`std::move(expr)` 与 `expr->line` 的相对顺序无法依赖，存在移动后解引用风险。现改为：

```cpp
int line = expr->line;
return std::make_unique<ExprStmt>(std::move(expr), line);
```

初始化块首个表达式的 `ExprStmt` 也在移动前保存行号。

## AST 可视化

`src/ast_printer.cpp` 使用 `dynamic_cast` 只读分派节点，不修改 AST。打印内容包括：

- 节点类型与源码行号
- 声明类型、变量名、迭代变量、类名、成员名
- 运算符
- 条件、参数、分支、初始化块和语句体的层级
- 字符串转义值、整数、浮点数和布尔字面量

接口：

```cpp
std::string printAst(const Program &program);
```

## 错误提示

语法错误格式：

```text
Parse error (line N): <expected message> but got '<token text>'
```

当前 Token 为 `UNKNOWN` 时，改为词法错误格式：

```text
Lexical error (line N): illegal character '@'
```

数值字面量超出 `long long` 或 `double` 可表示范围时，也会报告带行号的错误。

## 已知限制

- 错误立即抛出，不进行同步恢复，因此一次运行只报告首个错误。
- 没有语义分析阶段；Parser 不检查未声明变量、重复声明或类型匹配。
- `while`、用户自定义函数、数组字面量等语法不存在。
- 原始语法文档中 `true&false` 的写法不合法，实际逻辑与运算符是 `&&`。
