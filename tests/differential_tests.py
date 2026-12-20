#!/usr/bin/env python3
"""Deterministic Interpreter/TAC differential tests for Lang expressions."""

import argparse
import json
import math
import pathlib
import random
import subprocess
import sys
import tempfile
from dataclasses import dataclass

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

from tac_validator import ValidationError, execute_ir  # noqa: E402


@dataclass(frozen=True)
class Outcome:
    status: str
    type_name: str = ""
    value: object = None
    detail: str = ""
    unexpected: bool = False


def _value_signature(value):
    if type(value) is float:
        if math.isnan(value):
            return ("float", "nan")
        if math.isinf(value):
            return ("float", "inf" if value > 0 else "-inf")
        if value == 0.0:
            return ("float", "-0" if math.copysign(1.0, value) < 0 else "+0")
    return (type(value).__name__, value)


def _signature(outcome):
    if outcome.status != "ok":
        return ("error", outcome.unexpected)
    return ("ok", _value_signature(outcome.value))


def run_interpreter(executable, expression, directory):
    source = (
        f"num(value) {{ {expression} }}\n"
        'obj("Diff", 1) { num(out) { value } }\n'
    )
    path = directory / "interpreter.gen"
    path.write_text(source, encoding="utf-8", newline="\n")
    result = subprocess.run(
        [str(executable), str(path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=15,
    )
    if result.returncode == 0:
        value = json.loads(result.stdout)[0]["out"]
        return Outcome("ok", type(value).__name__, value)
    detail = f"exit={result.returncode}\nstdout={result.stdout}\nstderr={result.stderr}"
    return Outcome("error", detail=detail, unexpected=result.returncode != 1)


def run_tac(executable, expression, directory):
    source = f"num(value) {{ {expression} }}\n"
    path = directory / "tac.gen"
    path.write_text(source, encoding="utf-8", newline="\n")
    emitted = subprocess.run(
        [str(executable), "--emit-ir", str(path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        timeout=15,
    )
    if emitted.returncode != 0:
        detail = (
            f"emit-exit={emitted.returncode}\n"
            f"stdout={emitted.stdout}\nstderr={emitted.stderr}"
        )
        return Outcome("error", detail=detail, unexpected=emitted.returncode != 1)
    instructions = emitted.stdout.splitlines()
    try:
        value = execute_ir(instructions).get("value")
    except ValidationError as error:
        return Outcome("error", detail=f"ValidationError: {error}")
    except Exception as error:  # Unexpected executor defect must fail the test.
        return Outcome(
            "error",
            detail=f"unexpected {type(error).__name__}: {error}",
            unexpected=True,
        )
    return Outcome("ok", type(value).__name__, value)


def compare_expression(executable, expression, directory):
    return run_interpreter(executable, expression, directory), run_tac(
        executable, expression, directory
    )


def build_cases(seed=20261220):
    values = (
        "0", "1", "-1", "2", "5", "9007199254740993",
        "9223372036854775807", "-9223372036854775808",
        "0.0", "1.0", "-0.5", "2.5", '"2"', '"2.5"', '"abc"',
        '""', "true", "false",
    )
    operators = ("+", "-", "*", "/", "%", "==", "!=", "<", ">", "<=", ">=", "&&", "||")
    generator = random.Random(seed)
    cases = [
        f"{generator.choice(values)} {generator.choice(operators)} "
        f"{generator.choice(values)}"
        for _ in range(350)
    ]
    cases.extend((
        "9007199254740993 == 9007199254740992",
        "9007199254740993 > 9007199254740992",
        '"x" + true',
        '"5.9" % 2.1',
        "true + false",
        '-"2" == 2',
    ))
    return cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--seed", type=int, default=20261220)
    args = parser.parse_args()
    executable = pathlib.Path(args.exe).resolve()
    cases = build_cases(args.seed)
    mismatches = []
    with tempfile.TemporaryDirectory(prefix="lang_diff_") as temp:
        directory = pathlib.Path(temp)
        for expression in cases:
            interpreter, tac = compare_expression(executable, expression, directory)
            if _signature(interpreter) != _signature(tac):
                mismatches.append((expression, interpreter, tac))

    if mismatches:
        print(f"FAIL differential: {len(mismatches)} mismatches in {len(cases)} cases")
        for expression, interpreter, tac in mismatches:
            print(f"EXPR: {expression}")
            print(f"INTERPRETER: {interpreter}")
            print(f"TAC: {tac}")
        return 1
    print(
        f"PASS differential: {len(cases)} cases matched, "
        f"seed={args.seed}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
