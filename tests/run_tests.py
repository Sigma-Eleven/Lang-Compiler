#!/usr/bin/env python3
"""End-to-end system tests for the Lang compiler."""

import argparse
import contextlib
import json
import math
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
sys.path.insert(0, str(SCRIPT_DIR))

import tac_validator  # noqa: E402
from tac_validator import ValidationError, execute_ir, validate_ir  # noqa: E402


TOKEN_LINE_RE = re.compile(r"^LINE (\d+)\s+([A-Z_]+)\s+(.*)$")


class Harness:
    def __init__(self, executable):
        self.executable = Path(executable).resolve()
        self.passed = 0
        self.failed = 0

    def command(self, args, timeout=15):
        return subprocess.run(
            [str(self.executable), *args],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )

    def run_source(self, source, options):
        with tempfile.TemporaryDirectory(prefix="lang_test_") as directory:
            path = Path(directory) / "case.gen"
            with path.open("w", encoding="utf-8", newline="\n") as output:
                output.write(source)
            return self.command([*options, str(path)])

    @contextlib.contextmanager
    def case(self, name):
        try:
            yield
        except Exception as error:  # noqa: BLE001
            self.failed += 1
            print(f"FAIL {name}: {error}")
        else:
            self.passed += 1
            print(f"PASS {name}")

    def summary(self):
        total = self.passed + self.failed
        print(f"\n{total} tests, {self.passed} passed, {self.failed} failed")
        return 1 if self.failed else 0


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def require_success(result, message="command failed"):
    require(
        result.returncode == 0,
        f"{message}: exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}",
    )


def require_failure(result, expected_code, expected_text):
    require(
        result.returncode == expected_code,
        f"expected exit {expected_code}, got {result.returncode}; "
        f"stdout={result.stdout!r}, stderr={result.stderr!r}",
    )
    require(
        expected_text in result.stderr,
        f"stderr missing {expected_text!r}: {result.stderr!r}",
    )


def decode_tokens(text):
    result = []
    for line in text.splitlines():
        match = TOKEN_LINE_RE.fullmatch(line)
        if not match:
            continue
        line_number, kind, encoded = match.groups()
        result.append((int(line_number), kind, json.loads(encoded)))
    return result


def emit_ir(harness, source):
    result = harness.run_source(source, ["--emit-ir"])
    require_success(result, "IR generation failed")
    instructions = result.stdout.splitlines()
    validate_ir(instructions)
    return result, instructions


def run_json_source(harness, source):
    result = harness.run_source(source, [])
    require_success(result, "interpreter failed")
    return json.loads(result.stdout)


def assert_initializer_return(harness, core_source, expected):
    interpreter_source = (
        core_source
        + 'obj("ReturnProbe", 1) { num(out) { x } }\n'
    )
    actual = run_json_source(harness, interpreter_source)[0]["out"]
    _, instructions = emit_ir(harness, core_source)
    tac_environment = execute_ir(instructions)
    require(type(actual) is type(expected) and actual == expected,
            f"Interpreter returned {actual!r} ({type(actual).__name__}), "
            f"expected {expected!r} ({type(expected).__name__})")
    tac_value = tac_environment.get("x")
    require(type(tac_value) is type(expected) and tac_value == expected,
            f"TAC returned {tac_value!r} ({type(tac_value).__name__}), "
            f"expected {expected!r} ({type(expected).__name__})")
    return instructions


def require_close(actual, expected, label):
    require(
        math.isclose(actual, expected, rel_tol=1e-14, abs_tol=1e-15),
        f"{label}: got {actual!r}, expected approximately {expected!r}",
    )


def run_loop_pair(harness, start, end, step, body="sum = sum + i\n",
                  prelude="", extra_fields=()):
    fields = ("count", "sum", "last") + tuple(extra_fields)
    declarations = prelude + "num(count) { 0 }\nnum(sum) { 0 }\nnum(last) { 0 }\n"
    core = (
        declarations
        + f"for(i, {start}, {end}, {step}) {{\n"
        + "  count = count + 1\n"
        + "  last = i\n"
        + body
        + "}\n"
    )
    object_fields = "".join(
        f"  num(out_{field}) {{ {field} }}\n" for field in fields
    )
    interpreter_source = core + 'obj("LoopProbe", 1) {\n' + object_fields + "}\n"
    actual = run_json_source(harness, interpreter_source)[0]
    _, instructions = emit_ir(harness, core)
    tac_environment = execute_ir(instructions)
    require(any(" = LOOP_TEST " in line for line in instructions), instructions)
    require(any(" = LOOP_VALUE " in line for line in instructions), instructions)
    for field in fields:
        require(
            actual[f"out_{field}"] == tac_environment[field],
            f"{field}: Interpreter={actual[f'out_{field}']!r}, "
            f"TAC={tac_environment[field]!r}",
        )
    return actual, instructions, tac_environment


def assert_loop_error(harness, start, end, step, expected_text, prelude="",
                      body="  guard = guard + 1\n"):
    core = (
        prelude
        + "num(guard) { 0 }\n"
        + f"for(i, {start}, {end}, {step}) {{\n{body}}}\n"
    )
    result = harness.run_source(core, [])
    require_failure(result, 1, expected_text)
    require(result.stdout == "", result.stdout)
    _, instructions = emit_ir(harness, core)
    try:
        execute_ir(instructions)
    except ValidationError as error:
        require(expected_text in str(error), str(error))
    else:
        raise AssertionError("TAC execution did not raise the expected loop error")
    return instructions


@contextlib.contextmanager
def without_math_fma():
    original_math = tac_validator.math

    class MathWithoutFma:
        isfinite = staticmethod(math.isfinite)

    tac_validator.math = MathWithoutFma()
    try:
        yield
    finally:
        tac_validator.math = original_math


def suite_lexer(harness):
    source = (
        "// comment ignored\n"
        "num ident_1 42 3.14 \"hello\\nworld\"\n"
        "if elif else for break continue obj str bool true false\n"
        "= == != < <= > >= + - * / % && || ! ( ) { } , ; .\n"
    )
    with harness.case("lexer: all token categories, operators and comments"):
        result = harness.run_source(source, ["--tokens"])
        require_success(result, "--tokens failed")
        tokens = decode_tokens(result.stdout)
        kinds = {kind for _, kind, _ in tokens}
        expected_kinds = {
            "KW_NUM", "IDENT", "NUMBER", "STRING", "KW_IF", "KW_ELIF",
            "KW_ELSE", "KW_FOR", "KW_BREAK", "KW_CONTINUE", "KW_OBJ",
            "KW_STR", "KW_BOOL", "KW_TRUE", "KW_FALSE", "ASSIGN", "EQ",
            "NEQ", "LT", "LE", "GT", "GE", "PLUS", "MINUS", "MUL", "DIV",
            "MOD", "AND", "OR", "NOT", "LPAREN", "RPAREN", "LBRACE",
            "RBRACE", "COMMA", "SEMI", "DOT", "END",
        }
        require(expected_kinds <= kinds, f"missing token kinds: {expected_kinds - kinds}")
        require(all(line in (1, 2, 3, 4, 5) for line, _, _ in tokens), tokens)
        require(not any(text == "comment" for _, _, text in tokens), "comment leaked")
        require((2, "STRING", "hello\nworld") in tokens, "escaped string value mismatch")
        require((2, "NUMBER", "42") in tokens, "integer token mismatch")
        require((2, "NUMBER", "3.14") in tokens, "float token mismatch")

    multiline = 'str(s) { "first\nsecond" }\nafter\n'
    with harness.case("lexer: raw multiline string updates line number"):
        result = harness.run_source(multiline, ["--tokens"])
        require_success(result)
        tokens = decode_tokens(result.stdout)
        string_token = next(token for token in tokens if token[1] == "STRING")
        after_token = next(token for token in tokens if token[1] == "IDENT" and token[2] == "after")
        require(string_token == (1, "STRING", "first\nsecond"), string_token)
        require(after_token[0] == 3, f"after token line was {after_token[0]}")

    escaped_newline = 'str(s) { "a\\\nb" }\nafter\n'
    with harness.case("lexer: escaped newline updates line number"):
        result = harness.run_source(escaped_newline, ["--tokens"])
        require_success(result)
        tokens = decode_tokens(result.stdout)
        after_token = next(token for token in tokens if token[1] == "IDENT" and token[2] == "after")
        require(after_token[0] == 3, f"after token line was {after_token[0]}")

    with harness.case("lexer: illegal character is reported"):
        result = harness.run_source("num(a) { 1 }\n@\n", ["--tokens"])
        require_failure(result, 1, "Lexical error (line 2): illegal character '@'")
        require("UNKNOWN" in result.stdout and '"@"' in result.stdout, result.stdout)

    with harness.case("lexer: unterminated string is reported"):
        result = harness.run_source('str(s) { "unfinished\n', ["--tokens"])
        require_failure(result, 1, "unterminated string literal")
        require("UNKNOWN" in result.stdout, result.stdout)

    with harness.case("lexer: raw NUL is rejected in code, comments and strings"):
        nul = "\0"
        sources = (
            f"num(a) {{ 1 }}{nul}num(b) {{ 2 }}\n",
            f"num(a) {{ 1 }} // comment{nul}suffix\n",
            f'obj("P", 1) {{ str(s) {{ "a{nul}b" }} }}\n',
            f'str(s) {{ "a\\{nul}b" }}\n',
            f'str(s) {{ "ok" }}{nul}num(x) {{ 1 }}\n',
        )
        for source in sources:
            for mode in (["--tokens"], ["--ast"]):
                result = harness.run_source(source, mode)
                require_failure(result, 1, "Lexical error (line 1): illegal character 0x00")
        escaped_zero = harness.run_source('str(s) { "\\0" }\n', ["--tokens"])
        require_success(escaped_zero)
        require((1, "STRING", "0") in decode_tokens(escaped_zero.stdout), escaped_zero.stdout)


def suite_parser(harness):
    with harness.case("parser: declarations, defaults and assignment"):
        result = harness.run_source(
            "num(a) { 1 }\nstr(s) {}\nbool(flag) {}\na = 2\n",
            ["--ast"],
        )
        require_success(result)
        for text in (
            "Program", "DeclStmt type=num name=a line=1",
            "DeclStmt type=str name=s line=2", "DefaultInit",
            "AssignStmt name=a line=4", "LiteralExpr kind=INTEGER value=2",
        ):
            require(text in result.stdout, f"AST missing {text!r}")

    with harness.case("parser: arithmetic precedence"):
        result = harness.run_source("num(c) { a + b * 2 }\n", ["--ast"])
        require_success(result)
        plus = result.stdout.find("BinaryExpr op=+")
        mul = result.stdout.find("BinaryExpr op=*")
        require(0 <= plus < mul, result.stdout)

    with harness.case("parser: parenthesized expression changes tree shape"):
        result = harness.run_source("num(c) { (a + b) * 2 }\n", ["--ast"])
        require_success(result)
        mul = result.stdout.find("BinaryExpr op=*")
        plus = result.stdout.find("BinaryExpr op=+")
        require(0 <= mul < plus, result.stdout)

    with harness.case("parser: if, elif, else, for and nested statements"):
        result = harness.run_source(
            "num(x) { 0 }\n"
            "if (x > 0) { num(a) { x } } elif (x == 0) { num(a) { 1 } } else { num(a) { 2 } }\n"
            "for (i, 1, 3) { if (i == 2) { break {} } }\n",
            ["--ast"],
        )
        require_success(result)
        for text in ("IfStmt", "Elif #1", "Else", "ForStmt iterator=i", "BreakStmt"):
            require(text in result.stdout, f"AST missing {text!r}")

    with harness.case("parser: first initializer expression keeps source line"):
        result = harness.run_source("num(x) {\n  1\n  2\n}\n", ["--ast"])
        require_success(result)
        require("InitBlock:" in result.stdout and "ExprStmt line=2" in result.stdout, result.stdout)

    with harness.case("parser: invalid syntax fails with line number"):
        result = harness.run_source("num(a { 1 }\n", ["--ast"])
        require_failure(result, 1, "Parse error (line 1)")

    with harness.case("parser: lexical error is surfaced in AST mode"):
        result = harness.run_source("num(a) { @ }\n", ["--ast"])
        require_failure(result, 1, "Lexical error (line 1)")

    with harness.case("parser: first initializer assignment followed by expression"):
        source = (
            "num(x) { a = 1; a }\n"
            'obj("T", 1) { num(out) { x } }\n'
        )
        ast = harness.run_source(source, ["--ast"])
        require_success(ast)
        require("InitBlock:" in ast.stdout and "AssignStmt name=a" in ast.stdout, ast.stdout)
        actual = run_json_source(harness, source)
        require(actual == [{"class": "T", "id": 1, "out": 1}], actual)

    with harness.case("parser: assignment-only initializer parses and has no value"):
        actual = run_json_source(
            harness,
            'num(x) { a = 1 }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 0.0}], actual)

    with harness.case("parser: first initializer assignment followed by arithmetic"):
        actual = run_json_source(
            harness,
            'num(x) { a = 2; a + 1 }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 3}], actual)

    with harness.case("parser: first initializer assignment followed by declaration"):
        actual = run_json_source(
            harness,
            'num(x) { a = 1; num(b) { 2 } }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 2}], actual)

    with harness.case("parser: first initializer assignment followed by if"):
        actual = run_json_source(
            harness,
            'num(x) { a = 1; if(a == 1) { 5 } else { 0 } }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 5}], actual)

    with harness.case("parser: first initializer assignment followed by nested block"):
        actual = run_json_source(
            harness,
            'num(x) { a = 1; if(true) { num(b) { a + 1 } b } else { 0 } }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 2}], actual)

    with harness.case("parser: single literal initializer accepts one semicolon"):
        actual = run_json_source(
            harness,
            'num(x) { 1; }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 1}], actual)

    with harness.case("parser: single identifier initializer accepts one semicolon"):
        actual = run_json_source(
            harness,
            'num(a) { 4 }\n'
            'num(x) { a; }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 4}], actual)

    with harness.case("parser: single literal initializer without semicolon is unchanged"):
        actual = run_json_source(
            harness,
            'num(x) { 1 }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 1}], actual)

    with harness.case("parser: empty initializer is unchanged"):
        actual = run_json_source(
            harness,
            'num(x) {}\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 0.0}], actual)

    with harness.case("parser: expression followed by assignment statement"):
        actual = run_json_source(
            harness,
            'num(x) { 1 a = 2; a }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 2}], actual)

    with harness.case("parser: semicolon expression followed by another expression"):
        actual = run_json_source(
            harness,
            'num(a) { 4 }\n'
            'num(x) { a; a + 1 }\n'
            'obj("T", 1) { num(out) { x } }\n',
        )
        require(actual == [{"class": "T", "id": 1, "out": 5}], actual)

    with harness.case("parser: equality after IDENT is not treated as assignment"):
        source = (
            "num(a) { 1 }\n"
            "num(x) { a == 1 }\n"
            'obj("T", 1) { num(out) { x } }\n'
        )
        ast = harness.run_source(source, ["--ast"])
        require_success(ast)
        require("BinaryExpr op==" in ast.stdout and "AssignStmt" not in ast.stdout, ast.stdout)
        actual = run_json_source(harness, source)
        require(actual == [{"class": "T", "id": 1, "out": True}], actual)

    with harness.case("parser: assignment and equality coexist in initializer"):
        source = (
            "num(x) { a = 1; a == 1 }\n"
            'obj("T", 1) { num(out) { x } }\n'
        )
        ast = harness.run_source(source, ["--ast"])
        require_success(ast)
        require("AssignStmt name=a" in ast.stdout and "BinaryExpr op==" in ast.stdout, ast.stdout)
        actual = run_json_source(harness, source)
        require(actual == [{"class": "T", "id": 1, "out": True}], actual)

    with harness.case("parser: IDENT call and member lookahead remain unchanged"):
        ast = harness.run_source(
            "num(x) { foo(1) }\n"
            "num(y) { item.field }\n",
            ["--ast"],
        )
        require_success(ast)
        require("CallExpr" in ast.stdout and "AccessExpr" in ast.stdout, ast.stdout)
        require("AssignStmt" not in ast.stdout, ast.stdout)

    with harness.case("parser: initializer does not swallow repeated semicolons"):
        result = harness.run_source("num(x) { 1;; }\n", ["--ast"])
        require_failure(result, 1, "Expected expression")

    with harness.case("parser: signed 64-bit literal boundaries are enforced"):
        result = harness.run_source("num(x) { -09223372036854775808 }\n", ["--ast"])
        require_success(result)
        require(
            "LiteralExpr kind=INTEGER value=-9223372036854775808" in result.stdout,
            result.stdout,
        )
        require("UnaryExpr" not in result.stdout, result.stdout)
        require_failure(
            harness.run_source("num(x) { 9223372036854775808 }\n", ["--ast"]),
            1, "integer literal out of range: 9223372036854775808",
        )
        require_failure(
            harness.run_source("num(x) { -9223372036854775809 }\n", ["--ast"]),
            1, "integer literal out of range: 9223372036854775809",
        )


def suite_ir(harness):
    with harness.case("ir: simple declarations and assignment"):
        _, lines = emit_ir(harness, "num(a) { 1 }\nb = 2\n")
        require(lines == ["a = 1", "b = 2"], lines)

    with harness.case("ir: required multiplication-before-addition output"):
        _, lines = emit_ir(harness, "num(a) { 10 }\nnum(b) { 20 }\nnum(c) { a + b * 2 }\n")
        require(
            lines[-3:] == ["t1 = b * 2", "t2 = a + t1", "c = t2"],
            lines,
        )
        require(execute_ir(lines)["c"] == 50, "unexpected expression result")

    with harness.case("ir: unary, parentheses, float and string operations"):
        _, lines = emit_ir(
            harness,
            'num(a) { 2 }\nnum(b) { -(a + 3) + 4 * 2 }\n'
            'num(text) { "a" + "b" }\nnum(flag) { !false }\n',
        )
        env = execute_ir(lines)
        require(env["b"] == 3, env)
        require(env["text"] == "ab", env)
        require(env["flag"] is True, env)

    with harness.case("ir: comparison and logical operators"):
        _, lines = emit_ir(
            harness,
            "num(a) { 3 }\nnum(b) { a >= 2 && a != 4 }\nnum(c) { !b || a < 0 }\n",
        )
        env = execute_ir(lines)
        require(env["b"] is True and env["c"] is False, env)

    with harness.case("ir: string literals containing operators and temp names validate"):
        _, lines = emit_ir(
            harness,
            'str(a) { "a + b" }\nstr(b) { "t1" }\nstr(c) { "x" + true }\n',
        )
        env = execute_ir(lines)
        require((env["a"], env["b"], env["c"]) == ("a + b", "t1", "xtrue"), env)

    with harness.case("ir: exact integers and cross-type comparisons match Interpreter"):
        _, lines = emit_ir(
            harness,
            "num(a) { -1 }\nnum(b) { 5 % 2 }\nnum(c) { 9007199254740993 }\n"
            "num(d) { 5.9 % 2.1 }\nbool(eq) { true == 1 }\n"
            "bool(exact) { 9007199254740993 == 9007199254740992 }\n"
            "bool(rel) { 9007199254740993 > 9007199254740992 }\n",
        )
        env = execute_ir(lines)
        require(type(env["a"]) is int and env["a"] == -1, env)
        require(type(env["b"]) is int and env["b"] == 1, env)
        require(type(env["c"]) is int and env["c"] == 9007199254740993, env)
        require(type(env["d"]) is float and env["d"] == 1.0, env)
        require(env["eq"] is False and env["exact"] is False and env["rel"] is True, env)

    with harness.case("ir: integer overflow fails identically in Interpreter and TAC"):
        overflows = (
            "num(bad) { 9223372036854775807 + 1 }\n",
            "num(bad) { -9223372036854775808 - 1 }\n",
            "num(bad) { 9223372036854775807 * 2 }\n",
            "num(bad) { -(-9223372036854775808) }\n",
            "num(bad) { -9223372036854775808 % -1 }\n",
        )
        for source in overflows:
            result = harness.run_source(source, [])
            require_failure(result, 1, "Integer overflow")
            require(result.stdout == "", result.stdout)
            _, lines = emit_ir(harness, source)
            try:
                execute_ir(lines)
            except ValidationError as error:
                require("Integer overflow" in str(error), str(error))
            else:
                raise AssertionError(f"TAC accepted integer overflow: {source!r}")

    with harness.case("ir: temporary names do not collide with user variables"):
        _, lines = emit_ir(harness, "num(t1) { 5 }\nnum(x) { t1 + 2 }\n")
        require("t2 = t1 + 2" in lines, lines)
        require(execute_ir(lines)["x"] == 7, lines)

    with harness.case("ir: if/elif/else labels and selected branch"):
        _, lines = emit_ir(
            harness,
            "num(a) { 2 }\nnum(r) { 0 }\n"
            "if (a == 1) { r = 10 } elif (a == 2) { r = 20 } else { r = 30 }\n",
        )
        require(any(line.startswith("IF_FALSE ") for line in lines), lines)
        require("GOTO" in " ".join(lines), lines)
        require(execute_ir(lines)["r"] == 20, lines)

    with harness.case("ir: for loop increments and inclusive bound"):
        _, lines = emit_ir(
            harness,
            "num(sum) { 0 }\nfor (i, 1, 5) { sum = sum + i }\n",
        )
        labels = [line[:-1] for line in lines if line.endswith(":")]
        require(len(labels) == len(set(labels)), labels)
        require(execute_ir(lines)["sum"] == 15, lines)

    with harness.case("ir: negative and dynamic step values"):
        _, negative = emit_ir(
            harness,
            "num(sum) { 0 }\nfor (i, 5, 1, -2) { sum = sum + i }\n",
        )
        require(execute_ir(negative)["sum"] == 9, negative)
        _, dynamic = emit_ir(
            harness,
            "num(step) { -1 }\nnum(sum) { 0 }\n"
            "for (i, 4, 1, step) { sum = sum + i }\n",
        )
        require(execute_ir(dynamic)["sum"] == 10, dynamic)
        _, zero = emit_ir(
            harness,
            "num(sum) { 0 }\nfor (i, 1, 3, 0) { sum = sum + i }\n",
        )
        try:
            execute_ir(zero)
        except ValidationError as error:
            require("Loop step must not be zero" in str(error), str(error))
        else:
            raise AssertionError("zero step must fail at TAC runtime")

    with harness.case("ir: nested loops keep separate loop contexts"):
        _, lines = emit_ir(
            harness,
            "num(sum) { 0 }\nfor (x, 1, 2) { for (y, 1, x) { sum = sum + y } }\n",
        )
        require(execute_ir(lines)["sum"] == 4, lines)

    with harness.case("ir: break and continue jumps execute their bodies"):
        _, lines = emit_ir(
            harness,
            "num(sum) { 0 }\nnum(skip) { 0 }\nnum(stop) { 0 }\n"
            "for (i, 1, 10) {\n"
            "  if (i == 3) { continue { skip = skip + i } }\n"
            "  if (i == 7) { break { stop = i } }\n"
            "  sum = sum + i\n"
            "}\n",
        )
        env = execute_ir(lines)
        require((env["sum"], env["skip"], env["stop"]) == (18, 3, 7), env)

    with harness.case("ir: break outside loop is a compile error"):
        result = harness.run_source("break {}\n", ["--emit-ir"])
        require_failure(result, 1, "IR generation error (line 1): break used outside a for loop")

    with harness.case("ir: continue outside loop is a compile error"):
        result = harness.run_source("\ncontinue {}\n", ["--emit-ir"])
        require_failure(result, 1, "IR generation error (line 2): continue used outside a for loop")

    with harness.case("ir: object construction is rejected with line number"):
        result = harness.run_source('\nobj("Card", 1) { num(x) { 1 } }\n', ["--emit-ir"])
        require_failure(result, 1, "IR generation error (line 2): object construction is not supported")

    with harness.case("ir: function call is rejected with line number"):
        result = harness.run_source("foo(1)\n", ["--emit-ir"])
        require_failure(result, 1, "IR generation error (line 1): function calls are not supported")

    with harness.case("ir: member access is rejected with line number"):
        result = harness.run_source("a.b\n", ["--emit-ir"])
        require_failure(result, 1, "IR generation error (line 1): member access is not supported")

    with harness.case("loops: positive half step matches Interpreter and TAC"):
        actual, _, env = run_loop_pair(harness, "1", "2", "0.5")
        require((actual["out_count"], env["count"]) == (3, 3), actual)
        require_close(env["sum"], 4.5, "sum")
        require_close(env["last"], 2.0, "last")

    with harness.case("loops: negative half step matches Interpreter and TAC"):
        actual, _, env = run_loop_pair(harness, "2", "1", "-0.5")
        require((actual["out_count"], env["count"]) == (3, 3), actual)
        require_close(env["sum"], 4.5, "sum")
        require_close(env["last"], 1.0, "last")

    with harness.case("loops: strict binary64 stops before decimal 0.3"):
        actual, _, env = run_loop_pair(harness, "0", "0.3", "0.1")
        require((actual["out_count"], env["count"]) == (3, 3), actual)
        require_close(env["sum"], 0.3, "sum")
        require_close(env["last"], 0.2, "last")

    with harness.case("loops: strict negative binary64 stops before zero"):
        actual, _, env = run_loop_pair(harness, "0.3", "0", "-0.1")
        require((actual["out_count"], env["count"]) == (3, 3), actual)
        require_close(env["sum"], 0.6, "sum")
        require_close(env["last"], 0.1, "last")

    with harness.case("loops: 0.2 reaches 1.0 and equal endpoints run once"):
        _, _, env = run_loop_pair(harness, "0", "1", "0.2")
        require(env["count"] == 6, env)
        require_close(env["sum"], 3.0, "sum")
        require_close(env["last"], 1.0, "last")
        _, _, equal_env = run_loop_pair(harness, "2.5", "2.5", "0.5")
        require(equal_env["count"] == 1, equal_env)
        require_close(equal_env["last"], 2.5, "equal endpoint")

    with harness.case("loops: direction mismatch executes zero iterations"):
        _, _, positive_env = run_loop_pair(harness, "3", "1", "1")
        require((positive_env["count"], positive_env["last"]) == (0, 0), positive_env)
        _, _, negative_env = run_loop_pair(harness, "1", "3", "-1")
        require((negative_env["count"], negative_env["last"]) == (0, 0), negative_env)

    with harness.case("loops: mixed integer and floating parameters promote"):
        for start, end, step, expected_count, expected_last in (
            ("0", "1.0", "1", 2, 1.0),
            ("0.0", "2", "1", 3, 2.0),
            ("0", "1", "0.5", 3, 1.0),
        ):
            _, _, env = run_loop_pair(harness, start, end, step)
            require(env["count"] == expected_count, (start, end, step, env))
            require_close(env["last"], expected_last, "mixed loop last")

    with harness.case("loops: all-integer and all-floating modes stay compatible"):
        _, _, integer_env = run_loop_pair(harness, "1", "5", "1")
        require(
            (integer_env["count"], integer_env["sum"], integer_env["last"]) == (5, 15, 5),
            integer_env,
        )
        _, _, float_env = run_loop_pair(harness, "0.0", "1.0", "0.25")
        require(float_env["count"] == 5, float_env)
        require_close(float_env["sum"], 2.5, "float sum")
        require_close(float_env["last"], 1.0, "float last")

    with harness.case("loops: integer, positive and negative zero steps fail at runtime"):
        for step in ("0", "0.0", "-0.0"):
            assert_loop_error(harness, "1", "3", step, "Loop step must not be zero")

    with harness.case("loops: dynamic zero expressions and variables fail at runtime"):
        assert_loop_error(
            harness, "1", "5", "2 - 2", "Loop step must not be zero",
        )
        assert_loop_error(
            harness, "1", "5", "dynamic_step",
            "Loop step must not be zero",
            prelude="num(dynamic_step) { 0.0 }\n",
        )

    with harness.case("loops: start, end and step variables are evaluated once"):
        prelude = (
            "num(start_value) { 0 }\n"
            "num(end_value) { 0.75 }\n"
            "num(step_value) { 0.25 }\n"
        )
        actual, _, env = run_loop_pair(
            harness, "start_value", "end_value", "step_value", prelude=prelude,
        )
        require(env["count"] == 4 and actual["out_count"] == 4, env)
        require_close(env["sum"], 1.5, "variable parameter sum")
        require_close(env["last"], 0.75, "variable parameter last")

    with harness.case("loops: body changes do not alter cached loop parameters"):
        prelude = (
            "num(start_value) { 1 }\n"
            "num(end_value) { 3 }\n"
            "num(step_value) { 1 }\n"
        )
        actual, _, env = run_loop_pair(
            harness,
            "start_value", "end_value", "step_value",
            prelude=prelude,
            body=(
                "  sum = sum + i\n"
                "  start_value = 100\n"
                "  end_value = -100\n"
                "  step_value = 5\n"
            ),
            extra_fields=("start_value", "end_value", "step_value"),
        )
        require((env["count"], env["sum"], env["last"]) == (3, 6, 3), env)
        require(
            (actual["out_start_value"], actual["out_end_value"], actual["out_step_value"]) ==
            (100, -100, 5),
            actual,
        )

    with harness.case("loops: break exits a floating-point loop"):
        _, _, env = run_loop_pair(
            harness, "1", "2", "0.25",
            body=(
                "  sum = sum + i\n"
                "  if(i >= 1.5) { break {} }\n"
            ),
        )
        require(env["count"] == 3, env)
        require_close(env["sum"], 3.75, "break sum")
        require_close(env["last"], 1.5, "break last")

    with harness.case("loops: continue advances a floating-point loop"):
        _, _, env = run_loop_pair(
            harness, "1", "1.5", "0.25",
            body=(
                "  if(i == 1.25) { continue {} }\n"
                "  sum = sum + i\n"
            ),
        )
        require(env["count"] == 3, env)
        require_close(env["sum"], 2.5, "continue sum")
        require_close(env["last"], 1.5, "continue last")

    with harness.case("loops: nested inner break and continue keep outer loop intact"):
        prelude = (
            "num(outer_count) { 0 }\n"
            "num(inner_count) { 0 }\n"
            "num(inner_sum) { 0 }\n"
            "num(outer_sum) { 0 }\n"
        )
        actual, _, env = run_loop_pair(
            harness, "1", "2", "0.5",
            prelude=prelude,
            body=(
                "  outer_count = outer_count + 1\n"
                "  outer_sum = outer_sum + i\n"
                "  for(j, 1, 1.5, 0.25) {\n"
                "    inner_count = inner_count + 1\n"
                "    if(j == 1.25) { continue {} }\n"
                "    if(j == 1.5) { break {} }\n"
                "    inner_sum = inner_sum + j\n"
                "  }\n"
            ),
            extra_fields=("outer_count", "inner_count", "inner_sum", "outer_sum"),
        )
        require(actual["out_count"] == 3 and env["outer_count"] == 3, env)
        require((env["inner_count"], env["inner_sum"]) == (9, 3), env)
        require_close(env["outer_sum"], 4.5, "nested outer sum")

    with harness.case("loops: three-level floating loop nesting"):
        _, _, env = run_loop_pair(
            harness, "1", "1.5", "0.5",
            prelude="num(triple_total) { 0 }\n",
            body=(
                "  for(j, 1, 1.5, 0.5) {\n"
                "    for(k, 1, 1.5, 0.5) {\n"
                "      triple_total = triple_total + 1\n"
                "    }\n"
                "  }\n"
            ),
            extra_fields=("triple_total",),
        )
        require(env["count"] == 2 and env["triple_total"] == 8, env)

    with harness.case("loops: float loop iterator remains scoped to the loop"):
        result = harness.run_source(
            "for(i, 1, 1.5, 0.5) { }\n"
            "i\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: i")
        require(result.stdout == "", result.stdout)

    with harness.case("loops: runtime error in float loop exits and unwinds scope"):
        source = (
            "for(i, 1, 2, 0.5) {\n"
            "  if(i >= 1.5) {\n"
            "    num(local) { i }\n"
            "    1 / 0\n"
            "  }\n"
            "}\n"
        )
        result = harness.run_source(source, [])
        require_failure(result, 1, "Division by zero")
        require(result.stdout == "", result.stdout)
        _, instructions = emit_ir(harness, source)
        try:
            execute_ir(instructions)
        except ValidationError as error:
            require("division by zero" in str(error).lower(), str(error))
        else:
            raise AssertionError("TAC execution did not raise division by zero")

    with harness.case("loops: very small positive and negative steps are stable"):
        _, _, positive = run_loop_pair(harness, "1", "1.01", "0.001")
        _, _, negative = run_loop_pair(harness, "1.01", "1", "-0.001")
        require(positive["count"] == 11 and negative["count"] == 11,
                (positive, negative))
        require_close(positive["last"], 1.01, "small positive last")
        require_close(negative["last"], 1.0, "small negative last")

    with harness.case("loops: non-divisible and close decimal boundaries"):
        _, _, non_divisible = run_loop_pair(harness, "0", "1", "0.3")
        require(non_divisible["count"] == 4, non_divisible)
        require_close(non_divisible["last"], 0.9, "non-divisible last")
        _, _, close = run_loop_pair(harness, "1", "2", "0.1")
        require(close["count"] == 11, close)
        require_close(close["last"], 2.0, "close boundary last")
        require_close(close["sum"], 16.5, "close boundary sum")

    with harness.case("loops: non-finite parameters fail in both execution paths"):
        huge = "1" + ("0" * 200) + ".0"
        prelude = (
            f"num(huge) {{ {huge} }}\n"
            "num(not_finite) { huge * huge }\n"
        )
        assert_loop_error(
            harness, "not_finite", "2", "1",
            "Loop parameters must be finite numbers",
            prelude=prelude,
        )
        assert_loop_error(
            harness, "1", "2", "true",
            "Loop parameters must be numeric",
        )

    with harness.case("loops: excessive iteration count fails explicitly"):
        assert_loop_error(
            harness, "0", "1", "0.000001",
            "Loop iteration limit exceeded",
        )

    with harness.case("loops: safe integer boundary works and overflow is rejected"):
        _, _, env = run_loop_pair(
            harness, "9007199254740990", "9007199254740991", "1", body="",
        )
        require(env["count"] == 2 and env["last"] == 9007199254740991, env)
        assert_loop_error(
            harness, "9007199254740992", "9007199254740992", "1",
            "Loop integer parameter is out of range",
        )

    with harness.case("loops: strict binary64 rejects all true ULP overshoots"):
        positive_one_ulp = "0.0000000000000002220446049250313"
        negative_one_ulp = "0.00000000000000011102230246251565"
        positive_two_ulp = "0.0000000000000004440892098500626"
        negative_two_ulp = positive_one_ulp
        for step in (
            positive_one_ulp,
            "-" + negative_one_ulp,
            positive_two_ulp,
            "-" + negative_two_ulp,
        ):
            actual, _, env = run_loop_pair(
                harness, "1.0", "1.0", step, body="",
            )
            require(actual["out_count"] == 1 and env["count"] == 1,
                    (step, actual, env))
            require_close(env["last"], 1.0, "ULP boundary last")

    with harness.case("loops: strict boundary around previous, equal and next endpoint"):
        previous_actual, _, previous_env = run_loop_pair(
            harness, "0.0", "0.9999999999999999", "1.0", body="",
        )
        require((previous_actual["out_count"], previous_env["count"]) == (1, 1),
                previous_env)
        require_close(previous_env["last"], 0.0, "previous endpoint")
        equal_actual, _, equal_env = run_loop_pair(
            harness, "0.0", "1.0", "1.0", body="",
        )
        require((equal_actual["out_count"], equal_env["count"]) == (2, 2),
                equal_env)
        next_actual, _, next_env = run_loop_pair(
            harness, "0.0", "1.0000000000000002", "1.0", body="",
        )
        require((next_actual["out_count"], next_env["count"]) == (2, 2),
                next_env)

    with harness.case("loops: subnormal strict boundaries do not overrun"):
        min_subnormal = format(5e-324, ".340f").rstrip("0")
        positive_actual, _, positive_env = run_loop_pair(
            harness, "0.0", min_subnormal, min_subnormal, body="",
        )
        negative_actual, _, negative_env = run_loop_pair(
            harness, "0.0", "-" + min_subnormal, "-" + min_subnormal, body="",
        )
        require((positive_actual["out_count"], positive_env["count"]) == (2, 2),
                positive_env)
        require((negative_actual["out_count"], negative_env["count"]) == (2, 2),
                negative_env)

    with harness.case("loops: large-scale equal endpoints stop after one iteration"):
        actual, _, env = run_loop_pair(
            harness, "10000000000000000.0", "10000000000000000.0", "0.1",
            body="",
        )
        require((actual["out_count"], env["count"]) == (1, 1), env)
        require_close(env["last"], 1e16, "large equal last")

    with harness.case("loops: large-scale non-equal endpoint reports no progress"):
        assert_loop_error(
            harness,
            "10000000000000000.0",
            "10000000000000002.0",
            "0.1",
            "Loop iteration made no progress",
        )

    with harness.case("loops: finite parameters can overflow an FMA candidate"):
        huge_start = "1" + ("0" * 308) + ".0"
        huge_end = "17" + ("0" * 307) + ".0"
        assert_loop_error(
            harness, huge_start, huge_end, huge_start,
            "Loop iteration value is not finite",
        )

    with harness.case("loops: negative decimal 1 to 0 excludes binary64 zero"):
        actual, _, env = run_loop_pair(
            harness, "1.0", "0.0", "-0.1",
        )
        require((actual["out_count"], env["count"]) == (10, 10), env)
        require_close(env["last"], 0.1, "negative close last")
        require_close(env["sum"], 5.5, "negative close sum")

    with harness.case("loops: exactly 100000 iterations succeeds"):
        actual, _, env = run_loop_pair(
            harness, "1", "100000", "1", body="",
        )
        require((actual["out_count"], env["count"]) == (100000, 100000), env)
        require(env["last"] == 100000, env)

    with harness.case("loops: floating exactly 100000 iterations ends at out-of-range next candidate"):
        actual, _, env = run_loop_pair(
            harness, "1.0", "100000.0", "1.0", body="",
        )
        require((actual["out_count"], env["count"]) == (100000, 100000), env)
        require(type(actual["out_last"]) is float, actual["out_last"])
        require(type(env["last"]) is float, env["last"])
        require(actual["out_last"] == env["last"] == 100000.0, env)
        next_candidate = math.fma(100000.0, 1.0, 1.0)
        require(next_candidate == 100001.0 and next_candidate > 100000.0,
                next_candidate)

    with harness.case("loops: floating 100001st in-range candidate fails before its body"):
        assert_loop_error(
            harness,
            "1.0",
            "100001.0",
            "1.0",
            "Loop iteration limit exceeded",
            body=(
                "  if(i > 100000.0) { 1 / 0 }\n"
            ),
        )

    with harness.case("loops: continue at exact endpoint exits normally"):
        actual, instructions, env = run_loop_pair(
            harness,
            "10000000000000000.0",
            "10000000000000000.0",
            "0.1",
            body="  continue {}\n",
        )
        require((actual["out_count"], env["count"]) == (1, 1), env)
        require(any(" != " in line for line in instructions), instructions)

    with harness.case("loops: modifying iterator variable does not change candidates"):
        actual, _, env = run_loop_pair(
            harness,
            "1.0", "1.5", "0.5",
            body="  i = 999\n",
        )
        require((actual["out_count"], env["count"]) == (2, 2), env)
        require_close(env["last"], 1.5, "modified iterator last")

    with harness.case("loops: current Python uses math.fma for floating TAC candidates"):
        require(callable(getattr(math, "fma", None)), "math.fma is unavailable")
        actual, _, env = run_loop_pair(harness, "0.0", "1.0", "0.5", body="")
        require((actual["out_count"], env["count"]) == (3, 3), env)
        require_close(env["last"], 1.0, "FMA floating loop last")

    with harness.case("loops: missing math.fma rejects floating TAC candidates explicitly"):
        _, instructions = emit_ir(harness, "for(i, 0.0, 1.0, 0.5) {}\n")
        with without_math_fma():
            try:
                execute_ir(instructions)
            except ValidationError as error:
                require(
                    str(error) == tac_validator.MATH_FMA_REQUIRED,
                    f"unexpected validation error: {error}",
                )
            else:
                raise AssertionError("floating TAC loop accepted missing math.fma")

    with harness.case("loops: missing math.fma still allows integer TAC loops"):
        _, instructions = emit_ir(
            harness,
            "num(sum) { 0 }\nfor(i, 1, 3, 1) { sum = sum + i }\n",
        )
        with without_math_fma():
            validate_ir(instructions)
            env = execute_ir(instructions)
        require(env["sum"] == 6, env)


def suite_cli(harness):
    with harness.case("cli: help documents every mode"):
        result = harness.command(["--help"])
        require_success(result)
        for text in ("--tokens", "--ast", "--emit-ir", "--output", "--help"):
            require(text in result.stdout, result.stdout)

    with harness.case("cli: missing input is an argument error"):
        require_failure(harness.command([]), 2, "missing input script file")

    with harness.case("cli: missing file returns exit code 2"):
        require_failure(harness.command(["no-such-file.gen"]), 2, "Cannot open no-such-file.gen")

    with harness.case("cli: unknown option is rejected"):
        result = harness.command(["examples/in/e1.gen", "--bogus"])
        require_failure(result, 2, "unknown option: --bogus")

    with harness.case("cli: missing output value is rejected"):
        result = harness.command(["examples/in/e1.gen", "--output"])
        require_failure(result, 2, "--output requires a file path")

    with harness.case("cli: multiple input files are rejected"):
        result = harness.command(["examples/in/e1.gen", "examples/in/e2.gen"])
        require_failure(result, 2, "multiple input files")

    with harness.case("cli: execution modes are mutually exclusive"):
        result = harness.command(["--tokens", "--ast", "examples/in/e1.gen"])
        require_failure(result, 2, "mutually exclusive")

    with harness.case("cli: pretty is restricted to interpreter mode"):
        result = harness.command(["--ast", "--pretty", "examples/in/e1.gen"])
        require_failure(result, 2, "--pretty is only valid in interpreter mode")

    expression = "examples/compiler/expression.gen"
    with harness.case("cli: analysis output can be written with --output"):
        with tempfile.TemporaryDirectory(prefix="lang_output_") as directory:
            output = Path(directory) / "expression.tac"
            result = harness.command(["--emit-ir", "-o", str(output), expression])
            require_success(result)
            require(f"Output saved to {output}" in result.stdout, result.stdout)
            lines = output.read_text(encoding="utf-8").splitlines()
            require(lines[-3:] == ["t1 = b * 2", "t2 = a + t1", "c = t2"], lines)

    with harness.case("cli: --output=<file> works in interpreter mode"):
        with tempfile.TemporaryDirectory(prefix="lang_output_") as directory:
            output = Path(directory) / "e1.json"
            result = harness.command(
                ["examples/in/e1.gen", "--pretty", f"--output={output}"]
            )
            require_success(result)
            require(json.loads(output.read_text(encoding="utf-8")) ==
                    json.loads((ROOT / "examples/out/e1.json").read_text(encoding="utf-8")),
                    "saved JSON differs from reference")

    with harness.case("cli: unwritable output path returns exit code 3"):
        with tempfile.TemporaryDirectory(prefix="lang_output_") as directory:
            result = harness.command(["--emit-ir", "-o", directory, expression])
            require_failure(result, 3, "cannot write to")


def suite_interpreter(harness):
    examples = sorted((ROOT / "examples/in").glob("*.gen"))
    require(len(examples) == 11, f"expected 11 original examples, found {len(examples)}")
    for example in examples:
        with harness.case(f"interpreter: {example.stem} matches reference JSON"):
            result = harness.command([str(example)])
            require_success(result, f"{example.name} failed")
            actual = json.loads(result.stdout)
            expected = json.loads(
                (ROOT / "examples/out" / f"{example.stem}.json").read_text(encoding="utf-8")
            )
            require(actual == expected, f"{example.name} JSON differs")

    with harness.case("interpreter: --pretty emits indented JSON"):
        result = harness.command(["examples/in/e1.gen", "--pretty"])
        require_success(result)
        require(result.stdout.startswith("[\n  {"), result.stdout[:80])
        require(json.loads(result.stdout)[0]["class"] == "Test", result.stdout)

    with harness.case("interpreter: break outside loop reports a runtime error"):
        result = harness.run_source("break {}\n", [])
        require_failure(result, 1, "break used outside a for loop")

    with harness.case("interpreter: single object preserves JSON fields"):
        actual = run_json_source(
            harness,
            'obj("Single", 7) {\n'
            '  num(number) { 3 }\n'
            '  str(label) { "ok" }\n'
            '  bool(flag) { true }\n'
            '}\n',
        )
        require(actual == [{
            "class": "Single", "id": 7, "number": 3,
            "label": "ok", "flag": True,
        }], actual)

    with harness.case("interpreter: two-level object restores outer context"):
        actual = run_json_source(
            harness,
            'obj("Outer", 1) {\n'
            '  num(before) { 1 }\n'
            '  obj("Inner", 2) { num(value) { 20 } }\n'
            '  num(after) { before + 2 }\n'
            '}\n',
        )
        require(actual == [
            {"class": "Inner", "id": 2, "value": 20},
            {"class": "Outer", "id": 1, "before": 1, "after": 3},
        ], actual)

    with harness.case("interpreter: three-level object restores each context"):
        actual = run_json_source(
            harness,
            'obj("Outer", 1) {\n'
            '  num(o) { 1 }\n'
            '  obj("Middle", 2) {\n'
            '    num(m) { 2 }\n'
            '    obj("Inner", 3) { num(i) { 3 } }\n'
            '    num(m_after) { m + 4 }\n'
            '  }\n'
            '  num(o_after) { o + 5 }\n'
            '}\n',
        )
        require(actual == [
            {"class": "Inner", "id": 3, "i": 3},
            {"class": "Middle", "id": 2, "m": 2, "m_after": 6},
            {"class": "Outer", "id": 1, "o": 1, "o_after": 6},
        ], actual)

    with harness.case("interpreter: continue from inner object restores outer context"):
        actual = run_json_source(
            harness,
            'obj("Outer", 99) {\n'
            '  num(before) { 1 }\n'
            '  for(i, 1, 2) {\n'
            '    if(i == 1) {\n'
            '      obj("AbortedInner", 2) {\n'
            '        num(temp) { 7 }\n'
            '        continue {}\n'
            '      }\n'
            '    }\n'
            '    after = before + i + 10\n'
            '  }\n'
            '  num(check) { after }\n'
            '}\n',
        )
        require(actual == [{
            "class": "Outer", "id": 99, "before": 1,
            "after": 13, "check": 13,
        }], actual)

    with harness.case("interpreter: break from inner object restores outer context"):
        actual = run_json_source(
            harness,
            'obj("Outer", 10) {\n'
            '  num(marker) { 5 }\n'
            '  for(i, 1, 3) {\n'
            '    if(i == 2) {\n'
            '      obj("StoppedInner", 20) {\n'
            '        num(temp) { i }\n'
            '        break {}\n'
            '      }\n'
            '    }\n'
            '    last = i\n'
            '  }\n'
            '  num(result) { marker + last }\n'
            '}\n',
        )
        require(actual == [{
            "class": "Outer", "id": 10, "marker": 5,
            "last": 1, "result": 6,
        }], actual)

    with harness.case("interpreter: inner object runtime error exits cleanly"):
        result = harness.run_source(
            'obj("Outer", 1) {\n'
            '  num(before) { 1 }\n'
            '  obj("Broken", 2) { num(bad) { 1 / 0 } }\n'
            '  num(after) { before + 2 }\n'
            '}\n',
            [],
        )
        require_failure(result, 1, "Division by zero")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: sibling objects remain independent"):
        actual = run_json_source(
            harness,
            'obj("Sibling", 1) { num(value) { 1 } }\n'
            'obj("Sibling", 2) { num(value) { 2 } }\n'
            'obj("Sibling", 3) { num(value) { 3 } }\n',
        )
        require(actual == [
            {"class": "Sibling", "id": 1, "value": 1},
            {"class": "Sibling", "id": 2, "value": 2},
            {"class": "Sibling", "id": 3, "value": 3},
        ], actual)

    with harness.case("interpreter: if block variable does not leak after normal exit"):
        result = harness.run_source(
            "if(true) { num(hidden) { 9 } }\n"
            "hidden\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: hidden")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: nested blocks retain outer and inner visibility"):
        actual = run_json_source(
            harness,
            "num(result) { 0 }\n"
            "if(true) {\n"
            "  num(a) { 2 }\n"
            "  if(true) {\n"
            "    num(b) { 3 }\n"
            "    result = a + b\n"
            "  }\n"
            "  result = result + a\n"
            "}\n"
            'obj("Scopes", 1) { num(out) { result } }\n',
        )
        require(actual == [{"class": "Scopes", "id": 1, "out": 7}], actual)

    with harness.case("interpreter: for block variable does not leak after loop"):
        result = harness.run_source(
            "for(i, 1, 2) { num(hidden) { i } }\n"
            "hidden\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: hidden")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: continue unwinds if block scope"):
        result = harness.run_source(
            "num(seen) { 0 }\n"
            "for(i, 1, 2) {\n"
            "  if(i == 1) {\n"
            "    num(leak) { 42 }\n"
            "    continue {}\n"
            "  }\n"
            "  seen = leak\n"
            "}\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: leak")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: break unwinds if block scope"):
        result = harness.run_source(
            "for(i, 1, 3) {\n"
            "  if(i == 2) {\n"
            "    num(hidden) { 9 }\n"
            "    break {}\n"
            "  }\n"
            "}\n"
            "hidden\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: hidden")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: returning initializer block cleans its scopes"):
        actual = run_json_source(
            harness,
            "num(result) {\n"
            "  num(a) { 10 }\n"
            "  if(true) {\n"
            "    num(b) { 5 }\n"
            "    a + b\n"
            "  }\n"
            "}\n"
            'obj("ReturnScope", 1) { num(out) { result } }\n',
        )
        require(actual == [{"class": "ReturnScope", "id": 1, "out": 15}], actual)

    with harness.case("interpreter: runtime error inside block exits cleanly"):
        result = harness.run_source(
            "if(true) {\n"
            "  num(local) { 1 }\n"
            "  result = 1 / 0\n"
            "}\n",
            [],
        )
        require_failure(result, 1, "Division by zero")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: repeated continue paths do not accumulate scopes"):
        actual = run_json_source(
            harness,
            "num(total) { 0 }\n"
            "for(i, 1, 5000) {\n"
            "  if(i > 0) {\n"
            "    num(local) { i }\n"
            "    total = total + 1\n"
            "    continue {}\n"
            "  }\n"
            "}\n"
            'obj("Stress", 1) { num(count) { total } }\n',
        )
        require(actual == [{"class": "Stress", "id": 1, "count": 5000}], actual)

    with harness.case("returns: direct trailing expression"):
        instructions = assert_initializer_return(harness, "num(x) { 5 }\n", 5)
        require(instructions == ["x = 5"], instructions)

    with harness.case("returns: top-level terminal if true branch"):
        instructions = assert_initializer_return(
            harness, "num(x) { if(true) { 5 } else { 10 } }\n", 5,
        )
        require("x = 5" in instructions and "x = 10" in instructions, instructions)

    with harness.case("returns: branch trailing expression after declaration"):
        instructions = assert_initializer_return(
            harness,
            "num(x) { num(a) { 1 } if(a == 1) { num(b) { 2 } b + 5 } else { 9 } }\n",
            7,
        )
        require("b = 2" in instructions, instructions)

    with harness.case("returns: terminal branch containing nested if"):
        instructions = assert_initializer_return(
            harness,
            "num(x) { if(true) { if(true) { 5 } else { 6 } } else { 10 } }\n",
            5,
        )
        require("x = 5" in instructions and "x = 6" in instructions, instructions)

    with harness.case("returns: three-level nested if"):
        instructions = assert_initializer_return(
            harness,
            "num(x) { if(true) { if(true) { if(true) { 5 } else { 6 } } else { 7 } } else { 8 } }\n",
            5,
        )
        require("x = 5" in instructions, instructions)

    with harness.case("returns: if/elif/else selects the matching branch"):
        for selected, expected in ((1, 11), (2, 22), (3, 33)):
            core = (
                f"num(selected) {{ {selected} }}\n"
                "num(x) {\n"
                "  if(selected == 1) { 11 }\n"
                "  elif(selected == 2) { 22 }\n"
                "  else { 33 }\n"
                "}\n"
            )
            instructions = assert_initializer_return(harness, core, expected)
            require(f"x = {expected}" in instructions, instructions)

    with harness.case("returns: no else and false condition returns zero"):
        assert_initializer_return(harness, "num(x) { if(false) { 5 } }\n", 0)

    with harness.case("returns: branch trailing declaration returns zero"):
        instructions = assert_initializer_return(
            harness,
            "num(x) { if(true) { num(y) { 7 } } else { 20 } }\n",
            0,
        )
        require("y = 7" in instructions, instructions)
        require("x = y" not in instructions, instructions)

    with harness.case("returns: branch trailing assignment returns zero"):
        instructions = assert_initializer_return(
            harness,
            "num(x) { if(true) { a = 5 } else { 20 } }\n",
            0,
        )
        require("a = 5" in instructions and "x = a" not in instructions, instructions)

    with harness.case("returns: empty initializer returns zero"):
        instructions = assert_initializer_return(harness, "num(x) {}\n", 0)
        require(instructions == ["x = 0"], instructions)

    with harness.case("returns: empty hit branch returns zero"):
        assert_initializer_return(
            harness, "num(x) { if(true) {} else { 10 } }\n", 0,
        )

    with harness.case("returns: top-level terminal declaration keeps existing value"):
        instructions = assert_initializer_return(
            harness, "num(x) { num(a) { 5 } }\n", 5,
        )
        require("a = 5" in instructions and "x = a" in instructions, instructions)

    with harness.case("returns: earlier declaration does not override terminal assignment"):
        instructions = assert_initializer_return(
            harness, "num(x) { num(a) { 5 } a = 7 }\n", 0,
        )
        require(instructions == ["x = 0", "a = 5", "a = 7"], instructions)

    with harness.case("returns: recursive if return cleans nested scopes"):
        instructions = assert_initializer_return(
            harness,
            "num(x) {\n"
            "  if(true) {\n"
            "    num(local) { 5 }\n"
            "    if(true) { local + 1 } else { 0 }\n"
            "  } else { 0 }\n"
            "}\n",
            6,
        )
        require("local = 5" in instructions, instructions)

    with harness.case("returns: declaration branch does not pollute outer scope"):
        result = harness.run_source(
            "num(x) {\n"
            "  if(true) { num(local) { 5 } }\n"
            "  local\n"
            "}\n",
            [],
        )
        require_failure(result, 1, "Undefined variable: local")
        require(result.stdout == "", result.stdout)

    with harness.case("interpreter: signed 64-bit integers and numeric types stay exact"):
        actual = run_json_source(
            harness,
            "num(x) { -1 }\n"
            "num(m) { 5 % 2 }\n"
            "num(hi) { 9007199254740993 }\n"
            "num(lo) { -09223372036854775808 }\n"
            "num(mixed) { 5.9 % 2.1 }\n"
            "bool(eq) { true == 1 }\n"
            "bool(exact) { hi == 9007199254740992 }\n"
            "bool(rel) { hi > 9007199254740992 }\n"
            "str(concat) { \"x\" + true }\n"
            'obj("Exact", 1) {\n'
            "  num(out_x) { x }\n"
            "  num(out_m) { m }\n"
            "  num(out_hi) { hi }\n"
            "  num(out_lo) { lo }\n"
            "  num(out_mixed) { mixed }\n"
            "  num(out_eq) { eq }\n"
            "  num(out_exact) { exact }\n"
            "  num(out_rel) { rel }\n"
            "  str(out_concat) { concat }\n"
            "}\n",
        )
        out = actual[0]
        require(type(out["out_x"]) is int and out["out_x"] == -1, out)
        require(type(out["out_m"]) is int and out["out_m"] == 1, out)
        require(type(out["out_hi"]) is int and out["out_hi"] == 9007199254740993, out)
        require(type(out["out_lo"]) is int and out["out_lo"] == -9223372036854775808, out)
        require(type(out["out_mixed"]) is float and out["out_mixed"] == 1.0, out)
        require(out["out_eq"] is False and out["out_exact"] is False and out["out_rel"] is True, out)
        require(out["out_concat"] == "xtrue", out)

    with harness.case("interpreter: object class and exact id are readable fields"):
        actual = run_json_source(
            harness,
            'obj("Card", 9007199254740993) {\n'
            "  num(idcopy) { id }\n"
            "  str(classcopy) { class }\n"
            "}\n",
        )
        require(actual == [{
            "class": "Card",
            "id": 9007199254740993,
            "idcopy": 9007199254740993,
            "classcopy": "Card",
        }], actual)

    with harness.case("interpreter: whole-number float object fields keep float type"):
        actual = run_json_source(
            harness,
            'obj("FloatRoundTrip", 1) {\n'
            "  num(f) { 1.0 }\n"
            "  num(copy) { f }\n"
            "  num(sum) { copy + 1 }\n"
            "}\n",
        )
        out = actual[0]
        require(type(out["f"]) is float and out["f"] == 1.0, out)
        require(type(out["copy"]) is float and out["copy"] == 1.0, out)
        require(type(out["sum"]) is float and out["sum"] == 2.0, out)

    with harness.case("interpreter and TAC: special string-to-number rules match"):
        core = (
            'bool(inf_gt) { "inf" > 1 }\n'
            'num(hex_value) { "0x10" - 0 }\n'
            'num(hex_float) { "0x1.8p1" - 0 }\n'
            'bool(overflow_exp) { "1e400" < 1 }\n'
            'bool(nan_cmp) { "NaN" <= 1 }\n'
            'bool(neg_inf) { "-infinity" < 0 }\n'
        )
        values = (
            "  num(out_inf_gt) { inf_gt }\n"
            "  num(out_hex_value) { hex_value }\n"
            "  num(out_hex_float) { hex_float }\n"
            "  num(out_overflow_exp) { overflow_exp }\n"
            "  num(out_nan_cmp) { nan_cmp }\n"
            "  num(out_neg_inf) { neg_inf }\n"
        )
        actual = run_json_source(
            harness,
            core + 'obj("StringNumbers", 1) {\n' + values + "}\n",
        )[0]
        _, lines = emit_ir(harness, core)
        tac = execute_ir(lines)
        expected = {
            "inf_gt": True,
            "hex_value": 16.0,
            "hex_float": 3.0,
            "overflow_exp": True,
            "nan_cmp": False,
            "neg_inf": True,
        }
        for key, value in expected.items():
            interpreted = actual[f"out_{key}"]
            require(type(interpreted) is type(value) and interpreted == value, actual)
            require(type(tac[key]) is type(value) and tac[key] == value, tac)

    with harness.case("interpreter: non-finite number cannot serialize as JSON null"):
        huge = "1" + ("0" * 308) + ".0"
        prelude = (
            f"num(huge) {{ {huge} }}\n"
            "num(pos) { huge * huge }\n"
            "num(neg) { -pos }\n"
            "num(nanv) { pos + neg }\n"
        )
        for object_source in (
            'obj("NonFinite", 1) { num(bad) { pos } }\n',
            'obj("NonFinite", 1) { num(bad) { neg } }\n',
            'obj("NonFinite", 1) { num(bad) { nanv } }\n',
            'obj("NonFinite", pos) {}\n',
        ):
            result = harness.run_source(prelude + object_source, [])
            require_failure(result, 1, "Cannot serialize non-finite number")
            require(result.stdout == "", result.stdout)


SUITES = {
    "lexer": suite_lexer,
    "parser": suite_parser,
    "ir": suite_ir,
    "cli": suite_cli,
    "interpreter": suite_interpreter,
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--suite", choices=[*SUITES, "all"], default="all")
    args = parser.parse_args()
    harness = Harness(args.exe)
    if args.suite == "all":
        for suite in SUITES.values():
            suite(harness)
    else:
        SUITES[args.suite](harness)
    return harness.summary()


if __name__ == "__main__":
    raise SystemExit(main())
