# Lang Compiler 词法分析设计

## 接口

```cpp
Token Lexer::nextToken();
const char *tokenKindName(TokenKind kind);
```

`Token` 包含：

| 字段 | 含义 |
| --- | --- |
| `kind` | Token 枚举类型 |
| `text` | Token 原文或解码后的值 |
| `line` | Token 起始行号（从 1 开始） |
| `message` | `UNKNOWN` 时的诊断原因，其他 Token 为空 |

每次调用 `nextToken()` 返回一个 Token；到达输入末尾后返回 `END`。

## Token 类型

### 结束、标识符与字面量

- `END`
- `IDENT`
- `NUMBER`：整数和带小数点的浮点数都归入该类型，通过文本是否含 `.` 区分
- `STRING`
- `BOOL`：枚举值保留，当前词法器不单独产生该类型；布尔值使用 `KW_TRUE`、`KW_FALSE`
- `UNKNOWN`

### 关键字

`if`、`elif`、`else`、`for`、`break`、`continue`、`obj`、`num`、`str`、`bool`、`true`、`false` 分别映射到对应的 `KW_*` Token。

### 界符

`(`、`)`、`{`、`}`、`,`、`;`、`.`。

### 运算符

`+`、`-`、`*`、`/`、`%`、`=`、`==`、`!=`、`<`、`<=`、`>`、`>=`、`&&`、`||`、`!`。

单独的 `&` 或 `|` 不属于合法运算符，会作为非法字符处理。

## 扫描规则

### 空白与注释

- 空格、制表符、回车会被跳过。
- `\n` 被跳过并令 `line++`。
- `//` 到行尾的内容被跳过，但不吞掉后续换行。
- 不支持多行注释，这与原语言文档一致。

### 标识符与关键字

首字符为字母或下划线，后续字符为字母、数字或下划线。扫描完成后先匹配保留字，未匹配时返回 `IDENT`。

字符判断使用 `static_cast<unsigned char>` 后再传给 `<cctype>`，避免负 `char` 导致的未定义行为。

### 数值

- `digits` -> `NUMBER`
- `digits.digits` -> `NUMBER`
- `12.` 中的 `.` 不会被吸收到数字中：词法器回退后先返回 `12`，下一次返回 `DOT`。
- 不支持指数形式（如 `1e9`）和十六进制字面量。

Parser 根据文本是否包含 `.`，分别使用 `std::stoll` 和 `std::stod` 转为 AST 字面量；越界会生成带行号的语法错误。

### 字符串

以 `"` 开始和结束，支持：

| 写法 | 结果 |
| --- | --- |
| `\n` | 换行 |
| `\t` | 制表符 |
| `\"` | 双引号 |
| `\\` | 反斜杠 |

其他反斜杠组合保留反斜杠后的那个字符。

行号维护：

- Token 的 `line` 始终记录字符串开始所在行。
- 字符串中出现原始 `\n` 时，内部 `line` 递增。
- 反斜杠后直接跟 `\n` 时，内部 `line` 也递增，并把换行加入字符串值。
- 因此字符串结束后的下一个 Token 行号正确。

遇到文件末尾仍未找到结束引号时，返回 `UNKNOWN`，`message` 为 `unterminated string literal`。

### 非法字符

无法匹配任何规则时消费一个字符并返回 `UNKNOWN`：

- 可打印字符的消息形如 `illegal character '@'`。
- 不可打印字符以两位十六进制显示。

## Token 输出

命令行：

```powershell
.\build\bin\Release\lang.exe --tokens examples\compiler\expression.gen
```

输出格式固定为：

```text
LINE 2  KW_NUM         "num"
LINE 2  LPAREN         "("
LINE 2  IDENT          "a"
LINE 2  RPAREN         ")"
LINE 2  LBRACE         "{"
LINE 2  NUMBER         "10"
LINE 2  RBRACE         "}"
```

内容使用 JSON 字符串转义，因此换行、制表符、引号和反斜杠都能直接观察。

## 诊断行为

非法字符或未闭合字符串在 `--tokens` 模式下：

1. 输出到该错误 Token 为止的 Token 文本。
2. 在标准错误输出 `Lexical error (line N): ...`。
3. 返回退出码 1。

在 `--ast`、`--emit-ir` 或默认模式下，Parser 获取到 `UNKNOWN` 时立即抛出带行号的 `Lexical error`，命令行返回 1。

## 已知限制

- 不支持多行注释、字符字面量、数组字面量、指数记法和 Unicode 转义。
- 标识符按 C locale 的字母数字规则处理，主要面向 ASCII 标识符。
- Lexer 只提供顺序扫描接口；命令行 Token 模式会循环调用直到 `END` 或 `UNKNOWN`。
