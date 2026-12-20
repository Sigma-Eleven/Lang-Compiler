#!/usr/bin/env python3
"""Deterministic signed-64-bit and mixed numeric boundary tests for Lang."""

import argparse
import pathlib
import sys
import tempfile

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

from differential_tests import (  # noqa: E402
    Outcome,
    _signature,
    _value_signature,
    compare_expression,
)

MIN_I64 = -(1 << 63)
MAX_I64 = (1 << 63) - 1


def ok_int(value):
    return ("ok", ("int", value))


def ok_bool(value):
    return ("ok", ("bool", value))


def ok_float(value):
    return ("ok", _value_signature(value))


def expected_matches(outcome, expected):
    if expected[0] == "error":
        return (
            outcome.status == "error"
            and not outcome.unexpected
            and expected[1].lower() in outcome.detail.lower()
        )
    return _signature(outcome) == expected


def build_cases():
    cases = []
    integer_values = (
        MIN_I64, MIN_I64 + 1, -3, -2, -1, 0, 1, 2, 3,
        1 << 31, -(1 << 31), MAX_I64 - 1, MAX_I64,
    )

    for lhs in integer_values:
        for rhs in integer_values:
            for op in ("+", "-", "*"):
                exact = {"+": lhs + rhs, "-": lhs - rhs, "*": lhs * rhs}[op]
                expected = (
                    ok_int(exact) if MIN_I64 <= exact <= MAX_I64
                    else ("error", "Integer overflow")
                )
                cases.append((f"({lhs}) {op} ({rhs})", expected))

    for lhs in integer_values:
        for rhs in integer_values:
            if rhs == 0:
                expected = ("error", "Modulo by zero")
            elif lhs == MIN_I64 and rhs == -1:
                expected = ("error", "Integer overflow")
            else:
                remainder = abs(lhs) % abs(rhs)
                expected = ok_int(-remainder if lhs < 0 else remainder)
            cases.append((f"({lhs}) % ({rhs})", expected))

    for value in integer_values:
        expected = (
            ("error", "Integer overflow") if value == MIN_I64
            else ok_int(-value)
        )
        cases.append((f"-({value})", expected))

    comparison_pivots = (MIN_I64, 0, 1 << 53, MAX_I64)
    for lhs in integer_values:
        for rhs in comparison_pivots:
            for op in ("==", "!=", "<", ">", "<=", ">="):
                expected_value = {
                    "==": lhs == rhs, "!=": lhs != rhs,
                    "<": lhs < rhs, ">": lhs > rhs,
                    "<=": lhs <= rhs, ">=": lhs >= rhs,
                }[op]
                cases.append((f"({lhs}) {op} ({rhs})", ok_bool(expected_value)))

    integer_mixed = (-1, 0, 1, (1 << 53) + 1, MAX_I64)
    float_mixed = (-0.0, 0.0, 1.0, 1.5, float(1 << 53))
    for integer in integer_mixed:
        for floating in float_mixed:
            for lhs, rhs in ((integer, floating), (floating, integer)):
                for op in ("+", "-", "*", "/", "==", "!=", "<", ">", "<=", ">="):
                    if op in ("+", "-", "*", "/"):
                        if op == "/" and rhs == 0.0:
                            expected = ("error", "division by zero")
                        else:
                            left = float(lhs)
                            right = float(rhs)
                            if op == "+":
                                value = left + right
                            elif op == "-":
                                value = left - right
                            elif op == "*":
                                value = left * right
                            else:
                                value = left / right
                            expected = ok_float(value)
                    else:
                        left = float(lhs)
                        right = float(rhs)
                        value = {
                            "==": left == right, "!=": left != right,
                            "<": left < right, ">": left > right,
                            "<=": left <= right, ">=": left >= right,
                        }[op]
                        expected = ok_bool(value)
                    cases.append((f"({lhs}) {op} ({rhs})", expected))
    return cases


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    args = parser.parse_args()
    executable = pathlib.Path(args.exe).resolve()
    cases = build_cases()
    mismatches = []
    expected_errors = 0
    with tempfile.TemporaryDirectory(prefix="lang_integer_boundary_") as temp:
        directory = pathlib.Path(temp)
        for expression, expected in cases:
            if expected[0] == "error":
                expected_errors += 1
            interpreter, tac = compare_expression(executable, expression, directory)
            if not expected_matches(interpreter, expected) or not expected_matches(tac, expected):
                mismatches.append((expression, expected, interpreter, tac))

    if mismatches:
        print(f"FAIL integer-boundary: {len(mismatches)} mismatches in {len(cases)} cases")
        for expression, expected, interpreter, tac in mismatches:
            print(f"EXPR: {expression}")
            print(f"EXPECTED: {expected}")
            print(f"INTERPRETER: {interpreter}")
            print(f"TAC: {tac}")
        return 1
    print(
        f"PASS integer-boundary: {len(cases)} cases, "
        f"{expected_errors} expected errors, 0 mismatches"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
