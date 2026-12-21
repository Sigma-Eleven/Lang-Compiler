#!/usr/bin/env python3
"""End-to-end tests for the standalone cfront CLI."""

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent


class Harness:
    def __init__(self, executable):
        self.executable = Path(executable).resolve()
        self.passed = 0
        self.failed = 0

    def command(self, args, timeout=20):
        return subprocess.run(
            [str(self.executable), *[str(arg) for arg in args]],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )

    def case(self, name):
        return _Case(self, name)

    def summary(self):
        total = self.passed + self.failed
        print(f"\n{total} tests, {self.passed} passed, {self.failed} failed")
        return 1 if self.failed else 0


class _Case:
    def __init__(self, harness, name):
        self.harness = harness
        self.name = name

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, traceback):
        if exc is None:
            self.harness.passed += 1
            print(f"PASS cfront CLI: {self.name}")
        else:
            self.harness.failed += 1
            print(f"FAIL cfront CLI: {self.name}: {exc}")
        return True


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def require_success(result, label="command failed"):
    require(
        result.returncode == 0,
        f"{label}: exit={result.returncode}, "
        f"stdout={result.stdout!r}, stderr={result.stderr!r}",
    )


def require_failure(result, exit_code, stderr_fragment, label="command"):
    require(
        result.returncode == exit_code,
        f"{label}: expected exit {exit_code}, got {result.returncode}; "
        f"stdout={result.stdout!r}, stderr={result.stderr!r}",
    )
    require(
        stderr_fragment in result.stderr,
        f"{label}: stderr missing {stderr_fragment!r}: {result.stderr!r}",
    )


def write_source(path, source):
    path.write_text(source, encoding="utf-8", newline="\n")


def test_help(harness):
    with harness.case("help"):
        result = harness.command(["--help"])
        require_success(result, "--help")
        require("Usage:" in result.stdout, result.stdout)
        require("-o, --output <file>" in result.stdout, result.stdout)
        require("Supported C subset:" in result.stdout, result.stdout)
        supported = result.stdout.split(
            "Supported C subset:", 1)[1].split("Not supported:", 1)[0]
        unsupported = result.stdout.split(
            "Not supported:", 1)[1].split("Exit status:", 1)[0]
        require("one-dimensional fixed-size arrays" in supported, supported)
        require("pointers, arrays," not in result.stdout, result.stdout)
        require("multidimensional or" in unsupported, unsupported)
        require("variable-length arrays" in unsupported, unsupported)
        require("array parameters/returns" in unsupported, unsupported)
        require("array initializers" in unsupported, unsupported)
        require("whole-array assignment" in unsupported, unsupported)
        require("Full ISO C" in result.stdout, result.stdout)
        require("pointers" in result.stdout, result.stdout)
        require("machine code" in result.stdout, result.stdout)
        require("standard output" in result.stdout, result.stdout)
        require(result.stderr == "", f"unexpected stderr: {result.stderr!r}")


def test_simple_stdout_golden(harness):
    with harness.case("simple int function stdout golden"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "simple.c"
        write_source(source, "int main() { return 42; }\n")
        result = harness.command([source])
        require_success(result)
        expected = (
            "FUNCTION_BEGIN s1 main() -> int\n"
            "  BLOCK bb0:\n"
            "    RETURN i:42\n"
            "FUNCTION_END s1\n"
        )
        require(result.stdout == expected, repr(result.stdout))
        require(result.stderr == "", repr(result.stderr))
        require(result.stdout.endswith("\n"), "missing final newline")
        require("\r" not in result.stdout, "CRLF leaked into TAC output")
        raw = subprocess.run(
            [str(harness.executable), str(source)],
            cwd=str(ROOT),
            capture_output=True,
            timeout=20,
        )
        require_success(raw, "raw stdout")
        require(raw.stdout == expected.encode("utf-8"),
                f"raw stdout is not canonical LF bytes: {raw.stdout!r}")
        require(raw.stderr == b"", f"raw stderr not empty: {raw.stderr!r}")


def test_globals_and_multiple_functions(harness):
    with harness.case("globals and multiple functions"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "multi.c"
        write_source(
            source,
            "int g;\n"
            "int inc(int x) { return x + 1; }\n"
            "int main() { return inc(g); }\n",
        )
        result = harness.command([source])
        require_success(result)
        expected = (
            "GLOBAL s1 g : int = i:0\n"
            "FUNCTION_BEGIN s2 inc(int) -> int\n"
            "  PARAM s3 x : int\n"
            "  BLOCK bb0:\n"
            "    %t0 : int = ASSIGN s3\n"
            "    %t1 : int = BINARY ADD %t0, i:1\n"
            "    RETURN %t1\n"
            "FUNCTION_END s2\n"
            "FUNCTION_BEGIN s4 main() -> int\n"
            "  BLOCK bb0:\n"
            "    %t0 : int = ASSIGN s1\n"
            "    %t1 : int = CALL s2(%t0)\n"
            "    RETURN %t1\n"
            "FUNCTION_END s4\n"
        )
        require(result.stdout == expected, repr(result.stdout))
        require(result.stderr == "", repr(result.stderr))


def test_expressions_conversions_calls(harness):
    with harness.case("expressions, conversions and calls"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "expr.c"
        write_source(
            source,
            "float scale(int i, char c) {\n"
            "  float x = (c + i) * 1.5;\n"
            "  return x + i;\n"
            "}\n"
            "int main() { return (int)scale(3, 'A'); }\n",
        )
        result = harness.command([source])
        require_success(result)
        require(result.stderr == "", repr(result.stderr))
        for text in (
            "FUNCTION_BEGIN s1 scale(int, char) -> float",
            "CAST CHAR_TO_INT",
            "CAST INT_TO_FLOAT",
            "BINARY MUL",
            "CALL s1(",
            "CAST FLOAT_TO_INT",
            "RETURN",
        ):
            require(text in result.stdout, f"missing {text!r}: {result.stdout!r}")


def test_control_flow(harness):
    with harness.case("if/else, loops, break/continue, short-circuit"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "control.c"
        write_source(
            source,
            "int logic(int a, int b) {\n"
            "  if (a && b) return 1; else return 0;\n"
            "}\n"
            "int loops(int n) {\n"
            "  int s = 0;\n"
            "  for (int i = 0; i < n; i = i + 1) {\n"
            "    if (i == 1) continue;\n"
            "    if (i == 2) break;\n"
            "    s = s + i;\n"
            "  }\n"
            "  while (s > 0) { s = s - 1; }\n"
            "  do { n = n - 1; } while (n > 0 || s > 0);\n"
            "  return s;\n"
            "}\n",
        )
        result = harness.command([source])
        require_success(result)
        require(result.stderr == "", repr(result.stderr))
        require("FUNCTION_BEGIN s1 logic(int, int) -> int" in result.stdout,
                result.stdout)
        require("FUNCTION_BEGIN" in result.stdout and "loops" in result.stdout,
                result.stdout)
        require("BRANCH " in result.stdout, result.stdout)
        require("JUMP " in result.stdout, result.stdout)
        require("COMPARE LT" in result.stdout, result.stdout)
        require(result.stdout.endswith("FUNCTION_END s4\n"), result.stdout)


def test_output_file_matches_stdout(harness):
    with harness.case("-o output matches stdout exactly"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        directory = Path(directory)
        source = directory / "case.c"
        output = directory / "case.tac"
        write_source(
            source,
            "int g = 5;\nfloat f(int x) { return x + 1.5; }\n",
        )
        to_stdout = harness.command([source])
        require_success(to_stdout)
        written = harness.command([source, "-o", output])
        require_success(written)
        require(written.stdout == "", repr(written.stdout))
        require(written.stderr == "", repr(written.stderr))
        require(output.exists(), "output file was not created")
        file_text = output.read_bytes().decode("utf-8")
        require(file_text == to_stdout.stdout, "file output differs from stdout")
        shorthand = directory / "case_eq.tac"
        written_eq = harness.command(
            [source, f"--output={shorthand}"])
        require_success(written_eq)
        require(shorthand.read_bytes().decode("utf-8") == to_stdout.stdout,
                "--output=<file> differs from stdout")


def test_missing_input(harness):
    with harness.case("missing input file"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        missing = Path(directory) / "missing.c"
        result = harness.command([missing])
        require_failure(result, 2, "cannot open input file", "missing input")
        require(result.stdout == "", repr(result.stdout))


def test_argument_errors(harness):
    with harness.case("argument errors"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        directory = Path(directory)
        source = directory / "case.c"
        output = directory / "case.tac"
        write_source(source, "int main() { return 0; }\n")
        cases = [
            ([], "missing input source file"),
            (["--unknown"], "unknown option"),
            ([source, "-o"], "requires a file path"),
            ([source, "-o", output, "-o", directory / "again.tac"],
             "more than once"),
            ([source, directory / "second.c"], "multiple input files"),
            ([source, "--output="], "must not be empty"),
        ]
        for args, fragment in cases:
            result = harness.command(args)
            require_failure(result, 2, fragment, f"args={args!r}")
            require(result.stdout == "", f"argument error wrote stdout: {result.stdout!r}")


def test_lexical_error(harness):
    with harness.case("lexical error diagnostics"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "lex.c"
        write_source(source, "int main() { @ return 0; }\n")
        result = harness.command([source])
        require_failure(result, 1, "error[E_LEX_INVALID_CHAR]", "lexical error")
        require(f"{source}:1:" in result.stderr, result.stderr)
        require(result.stdout == "", f"lexical error wrote TAC: {result.stdout!r}")


def test_syntax_error(harness):
    with harness.case("syntax error diagnostics"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "parse.c"
        write_source(source, "int main( { return 0; }\n")
        result = harness.command([source])
        require_failure(result, 1, "error[E_PARSE_", "syntax error")
        require(f"{source}:1:" in result.stderr, result.stderr)
        require(result.stdout == "", f"syntax error wrote TAC: {result.stdout!r}")

        deep_source = Path(directory) / "deep.c"
        write_source(
            deep_source,
            "int main() { return " + "(" * 256 + "1" + ")" * 256 + "; }\n",
        )
        deep_result = harness.command([deep_source])
        require_failure(
            deep_result,
            1,
            "error[E_PARSE_NESTING_LIMIT]",
            "deep nesting subprocess",
        )
        require(
            deep_result.stderr.count("error[E_PARSE_NESTING_LIMIT]") == 1,
            f"deep nesting diagnostic was duplicated: {deep_result.stderr!r}",
        )
        require(
            deep_result.stdout == "",
            f"deep nesting wrote TAC: {deep_result.stdout!r}",
        )

        unclosed_source = Path(directory) / "unclosed_if.c"
        unclosed_lines = (
            ["int main() {"]
            + ["if (1) {"] * 50
            + ["return 0;"]
        )
        write_source(unclosed_source, "\n".join(unclosed_lines) + "\n")
        unclosed_result = harness.command([unclosed_source])
        require_failure(
            unclosed_result,
            1,
            "error[E_PARSE_UNEXPECTED_EOF]",
            "unclosed nested if subprocess",
        )
        require(
            unclosed_result.stderr.count("error[E_PARSE_UNEXPECTED_EOF]") == 1,
            f"EOF diagnostic was duplicated: {unclosed_result.stderr!r}",
        )


def test_semantic_error_and_order(harness):
    with harness.case("semantic errors preserve order"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "semantic.c"
        write_source(source, "int main() { return first + second; }\n")
        result = harness.command([source])
        require_failure(
            result, 1, "error[E_SEM_UNDECLARED_IDENTIFIER]", "semantic error")
        first = result.stderr.find("'first'")
        second = result.stderr.find("'second'")
        require(first >= 0 and second > first,
                f"semantic diagnostics out of order: {result.stderr!r}")
        require(result.stdout == "", f"semantic error wrote TAC: {result.stdout!r}")


def test_failure_leaves_output_untouched(harness):
    with harness.case("compile failure leaves output untouched"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        directory = Path(directory)
        source = directory / "broken.c"
        existing = directory / "existing.tac"
        absent = directory / "absent.tac"
        write_source(source, "int main( { return 0; }\n")
        existing.write_bytes(b"sentinel\n")
        failed_existing = harness.command([source, "-o", existing])
        require_failure(failed_existing, 1, "error[E_PARSE_", "syntax error -o")
        require(existing.read_bytes() == b"sentinel\n",
                "failed compile modified existing output file")
        failed_absent = harness.command([source, "-o", absent])
        require_failure(failed_absent, 1, "error[E_PARSE_", "syntax error new -o")
        require(not absent.exists(), "failed compile created partial output file")
        require(failed_existing.stdout == "" and failed_absent.stdout == "",
                "failed compile wrote stdout")


def test_same_input_and_output(harness):
    with harness.case("input/output path alias is rejected"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "same.c"
        original = "int main() { return 7; }\n"
        write_source(source, original)
        result = harness.command([source, "-o", source])
        require_failure(result, 2, "same file", "same path")
        require(result.stdout == "", repr(result.stdout))
        require(source.read_text(encoding="utf-8") == original,
                "input file was modified")


def test_utf8_input(harness):
    with harness.case("UTF-8 source file"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        source = Path(directory) / "utf8.c"
        write_source(
            source,
            "// 中文注释：保持 UTF-8 输入\n"
            "int main() { return 'A'; }\n",
        )
        result = harness.command([source])
        require_success(result)
        require("CAST CHAR_TO_INT c:65" in result.stdout, result.stdout)
        require(result.stderr == "", repr(result.stderr))
        require("中文注释" not in result.stdout, "comment leaked into TAC")


def test_output_errors(harness):
    with harness.case("output open/write failures return nonzero"), \
            tempfile.TemporaryDirectory(prefix="cfront_cli_") as directory:
        directory = Path(directory)
        source = directory / "ok.c"
        write_source(source, "int main() { return 0; }\n")
        missing_directory = directory / "missing" / "out.tac"
        result = harness.command([source, "-o", missing_directory])
        require_failure(result, 3, "cannot write output file", "missing output directory")
        require(result.stdout == "", repr(result.stdout))
        directory_target = directory / "output_dir"
        directory_target.mkdir()
        result_directory = harness.command([source, "-o", directory_target])
        require_failure(result_directory, 3, "cannot write output file",
                        "output target is a directory")
        require(result_directory.stdout == "", repr(result_directory.stdout))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    arguments = parser.parse_args()
    harness = Harness(arguments.exe)
    test_help(harness)
    test_simple_stdout_golden(harness)
    test_globals_and_multiple_functions(harness)
    test_expressions_conversions_calls(harness)
    test_control_flow(harness)
    test_output_file_matches_stdout(harness)
    test_missing_input(harness)
    test_argument_errors(harness)
    test_lexical_error(harness)
    test_syntax_error(harness)
    test_semantic_error_and_order(harness)
    test_failure_leaves_output_untouched(harness)
    test_same_input_and_output(harness)
    test_utf8_input(harness)
    test_output_errors(harness)
    return harness.summary()


if __name__ == "__main__":
    sys.exit(main())
