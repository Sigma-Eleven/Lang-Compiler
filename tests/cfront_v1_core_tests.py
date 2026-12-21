#!/usr/bin/env python3
"""End-to-end semantic boundary tests for Lang Compiler v1.0 Core."""

import argparse
import re
import sys
import tempfile
from pathlib import Path

from cfront_cli_tests import (
    Harness,
    require,
    require_failure,
    require_success,
    write_source,
)


FUNCTION_RE = re.compile(
    r"^FUNCTION_BEGIN s(\d+) ([A-Za-z_][A-Za-z0-9_]*)"
    r"\(([^)]*)\) -> (int|float|char|void)$"
)
PARAM_RE = re.compile(
    r"^  PARAM s(\d+) ([A-Za-z_][A-Za-z0-9_]*) : (int|float|char)$"
)
LOCAL_RE = re.compile(
    r"^  LOCAL s(\d+) ([A-Za-z_][A-Za-z0-9_]*) : (int|float|char)$"
)
BLOCK_RE = re.compile(r"^  BLOCK bb(\d+):$")
GLOBAL_RE = re.compile(
    r"^GLOBAL s(\d+) ([A-Za-z_][A-Za-z0-9_]*) : "
    r"(int|float|char) = (.+)$"
)
JUMP_RE = re.compile(r"^JUMP bb(\d+)$")
BRANCH_RE = re.compile(r"^BRANCH (.+), bb(\d+), bb(\d+)$")


def parse_tac(text):
    globals_ = []
    functions = {}
    current = None
    current_block = None
    for line in text.splitlines():
        global_match = GLOBAL_RE.fullmatch(line)
        if global_match:
            globals_.append(
                {
                    "symbol": int(global_match.group(1)),
                    "name": global_match.group(2),
                    "type": global_match.group(3),
                    "constant": global_match.group(4),
                }
            )
            current = None
            current_block = None
            continue

        function_match = FUNCTION_RE.fullmatch(line)
        if function_match:
            current = {
                "symbol": int(function_match.group(1)),
                "name": function_match.group(2),
                "signature": function_match.group(3),
                "return": function_match.group(4),
                "params": [],
                "locals": [],
                "blocks": {},
                "block_order": [],
            }
            functions[current["name"]] = current
            current_block = None
            continue

        if line.startswith("FUNCTION_END "):
            current = None
            current_block = None
            continue

        if current is None:
            continue

        param_match = PARAM_RE.fullmatch(line)
        if param_match:
            current["params"].append(
                {
                    "symbol": int(param_match.group(1)),
                    "name": param_match.group(2),
                    "type": param_match.group(3),
                }
            )
            continue

        local_match = LOCAL_RE.fullmatch(line)
        if local_match:
            current["locals"].append(
                {
                    "symbol": int(local_match.group(1)),
                    "name": local_match.group(2),
                    "type": local_match.group(3),
                }
            )
            continue

        block_match = BLOCK_RE.fullmatch(line)
        if block_match:
            block_id = int(block_match.group(1))
            current_block = []
            current["blocks"][block_id] = current_block
            current["block_order"].append(block_id)
            continue

        if line.startswith("    ") and current_block is not None:
            current_block.append(line[4:])

    return {"globals": globals_, "functions": functions}


def terminator_targets(instruction):
    jump = JUMP_RE.fullmatch(instruction)
    if jump:
        return [int(jump.group(1))]
    branch = BRANCH_RE.fullmatch(instruction)
    if branch:
        return [int(branch.group(2)), int(branch.group(3))]
    if instruction == "RETURN" or instruction.startswith("RETURN "):
        return []
    return None


def validate_cfg(function):
    blocks = function["blocks"]
    order = function["block_order"]
    require(order and set(order) == set(range(len(order))),
            f"{function['name']}: non-dense block IDs {order}")
    require(order[0] == 0, f"{function['name']}: entry block is not bb0")

    successors = {block_id: [] for block_id in order}
    predecessors = {block_id: [] for block_id in order}
    for block_id in order:
        instructions = blocks[block_id]
        require(instructions, f"{function['name']}: empty bb{block_id}")
        terminator_indices = [
            index for index, instruction in enumerate(instructions)
            if terminator_targets(instruction) is not None
        ]
        require(len(terminator_indices) == 1 and
                terminator_indices[0] == len(instructions) - 1,
                f"{function['name']}: invalid terminators in bb{block_id}")
        targets = terminator_targets(instructions[-1])
        for target in targets:
            require(target in blocks,
                    f"{function['name']}: missing target bb{target}")
            successors[block_id].append(target)
            predecessors[target].append(block_id)

    require(not predecessors[0],
            f"{function['name']}: entry block has a predecessor")
    reachable = set()
    worklist = [0]
    while worklist:
        block_id = worklist.pop()
        if block_id in reachable:
            continue
        reachable.add(block_id)
        worklist.extend(successors[block_id])
    require(reachable == set(order),
            f"{function['name']}: unreachable generated blocks")


def compile_written(harness, source, name):
    directory = tempfile.TemporaryDirectory(prefix="cfront_v1_")
    path = Path(directory.name) / name
    write_source(path, source)
    result = harness.command([path])
    return directory, path, result


def test_mixed_arithmetic_and_casts(harness):
    source = (
        "float mixed(int i, char c) {\n"
        "  float x = c + i;\n"
        "  x = x * c;\n"
        "  return i + 1.5;\n"
        "}\n"
        "float conversions(int i, char c, float f) {\n"
        "  int a = (int)f;\n"
        "  char b = (char)f;\n"
        "  int d = (int)c;\n"
        "  float e = (float)c;\n"
        "  float g = (float)i;\n"
        "  char h = (char)i;\n"
        "  return e + g;\n"
        "}\n"
    )
    with harness.case("mixed arithmetic widening and explicit casts"):
        directory, _, result = compile_written(
            harness, source, "mixed.c")
        try:
            require_success(result, "mixed arithmetic")
            require(result.stderr == "", repr(result.stderr))
            view = parse_tac(result.stdout)
            mixed = view["functions"]["mixed"]
            conversions = view["functions"]["conversions"]
            require(mixed["signature"] == "int, char" and
                    mixed["return"] == "float",
                    f"mixed signature mismatch: {mixed}")
            require([param["name"] for param in mixed["params"]] ==
                    ["i", "c"],
                    f"mixed parameter order mismatch: {mixed['params']}")
            require([local["name"] for local in mixed["locals"]] == ["x"],
                    f"mixed local mismatch: {mixed['locals']}")
            validate_cfg(mixed)
            mixed_instructions = mixed["blocks"][0]
            mixed_casts = {
                match.group(1)
                for line in mixed_instructions
                for match in [re.search(r" = CAST ([A-Z_]+) ", line)]
                if match
            }
            require(mixed_casts == {
                "CHAR_TO_INT", "INT_TO_FLOAT", "CHAR_TO_FLOAT"
            }, f"mixed implicit widening set mismatch: {mixed_casts}")
            require(any("BINARY ADD" in line for line in mixed_instructions),
                    mixed_instructions)
            require(any("BINARY MUL" in line for line in mixed_instructions),
                    mixed_instructions)

            validate_cfg(conversions)
            cast_instructions = [
                line
                for instructions in conversions["blocks"].values()
                for line in instructions
                if " = CAST " in line
            ]
            cast_kinds = {
                match.group(1)
                for line in cast_instructions
                for match in [re.search(r" = CAST ([A-Z_]+) ", line)]
                if match
            }
            require(cast_kinds == {
                "CHAR_TO_INT", "CHAR_TO_FLOAT", "INT_TO_FLOAT",
                "INT_TO_CHAR", "FLOAT_TO_INT", "FLOAT_TO_CHAR",
            }, f"explicit cast set mismatch: {cast_kinds}")
        finally:
            directory.cleanup()


def test_prototypes_recursion_and_shadowing(harness):
    source = (
        "int fact(int n);\n"
        "int fact(int n);\n"
        "int fact(int n) {\n"
        "  if (n <= 1) return 1;\n"
        "  return n * fact(n - 1);\n"
        "}\n"
        "int scope(int p) {\n"
        "  int x = p;\n"
        "  { int p = 2; x = p; }\n"
        "  int y = y;\n"
        "  return x + y;\n"
        "}\n"
        "void noop() { }\n"
        "int main() { return fact(5) + scope(3); }\n"
    )
    with harness.case("prototypes, recursion, shadowing, self-init, void return"):
        directory, _, result = compile_written(
            harness, source, "scope.c")
        try:
            require_success(result, "prototype/recursion fixture")
            require(result.stderr == "", repr(result.stderr))
            view = parse_tac(result.stdout)
            require(list(view["functions"]) ==
                    ["fact", "scope", "noop", "main"],
                    list(view["functions"]))
            for function in view["functions"].values():
                validate_cfg(function)

            fact = view["functions"]["fact"]
            fact_calls = [
                line for instructions in fact["blocks"].values()
                for line in instructions if "CALL s" in line
            ]
            require(any(f"CALL s{fact['symbol']}(" in line
                        for line in fact_calls),
                    f"recursive CALL target mismatch: {fact_calls}")

            scope = view["functions"]["scope"]
            require(len(scope["params"]) == 1 and
                    scope["params"][0]["name"] == "p",
                    scope["params"])
            require([item["name"] for item in scope["locals"]] ==
                    ["x", "p", "y"],
                    scope["locals"])
            symbol_ids = [
                scope["params"][0]["symbol"],
                *(item["symbol"] for item in scope["locals"]),
            ]
            require(len(symbol_ids) == len(set(symbol_ids)),
                    f"shadowed symbols reused IDs: {symbol_ids}")
            scope_instructions = [
                line for block_id in scope["block_order"]
                for line in scope["blocks"][block_id]
            ]
            y_symbol = next(item["symbol"] for item in scope["locals"]
                            if item["name"] == "y")
            zero_index = scope_instructions.index(f"ASSIGN s{y_symbol}, i:0")
            require(scope_instructions[zero_index + 1] ==
                    f"ASSIGN s{y_symbol}, s{y_symbol}",
                    "self-initialization did not follow zero initialization")

            noop = view["functions"]["noop"]
            require(noop["blocks"][0] == ["RETURN"],
                    f"void implicit return mismatch: {noop['blocks'][0]}")
        finally:
            directory.cleanup()


def test_globals_assignment_result_and_implicit_return(harness):
    source = (
        "int zero;\n"
        "float half = 1.5;\n"
        "char letter = 'A';\n"
        "void implicit() { }\n"
        "int assign_result(int x) {\n"
        "  int y = (x = 7) + x;\n"
        "  return y;\n"
        "}\n"
        "int main() { return assign_result(zero); }\n"
    )
    with harness.case("global init, assignment value, implicit void return"):
        directory, _, result = compile_written(
            harness, source, "assignment.c")
        try:
            require_success(result, "assignment result fixture")
            require(result.stderr == "", repr(result.stderr))
            view = parse_tac(result.stdout)
            require(view["globals"] == [
                {"symbol": 1, "name": "zero", "type": "int",
                 "constant": "i:0"},
                {"symbol": 2, "name": "half", "type": "float",
                 "constant": "f64:0x3ff8000000000000"},
                {"symbol": 3, "name": "letter", "type": "char",
                 "constant": "c:65"},
            ], view["globals"])
            for function in view["functions"].values():
                validate_cfg(function)
            require(view["functions"]["implicit"]["blocks"][0] == ["RETURN"],
                    view["functions"]["implicit"])
            assign = view["functions"]["assign_result"]
            require(assign["blocks"][0] == [
                "ASSIGN s7, i:0",
                "ASSIGN s6, i:7",
                "%t0 : int = ASSIGN i:7",
                "%t1 : int = BINARY ADD %t0, s6",
                "ASSIGN s7, %t1",
                "RETURN s7",
            ], f"assignment result TAC mismatch: {assign['blocks'][0]}")
        finally:
            directory.cleanup()


def test_numeric_and_character_boundaries(harness):
    valid_source = (
        "int min_direct = -9223372036854775808;\n"
        "int min_grouped = -(9223372036854775808);\n"
        "float zero_exp = 0e999999;\n"
        "float subnormal = 5e-324;\n"
        "float neg_zero = -0.0;\n"
        "char char_zero = '\\0';\n"
        "char char_max = '\\xff';\n"
        "char newline = '\\n';\n"
        "int dyn_i(float x) { return (int)x; }\n"
        "char dyn_c(float x) { return (char)x; }\n"
    )
    with harness.case("numeric and character literal boundaries"):
        directory, _, result = compile_written(
            harness, valid_source, "numbers.c")
        try:
            require_success(result, "numeric boundary fixture")
            require(result.stderr == "", repr(result.stderr))
            view = parse_tac(result.stdout)
            require([item["constant"] for item in view["globals"]] == [
                "i:-9223372036854775808",
                "i:-9223372036854775808",
                "f64:0x0000000000000000",
                "f64:0x0000000000000001",
                "f64:0x8000000000000000",
                "c:0",
                "c:255",
                "c:10",
            ], view["globals"])
            dyn_i = view["functions"]["dyn_i"]
            dyn_c = view["functions"]["dyn_c"]
            require(any("CAST FLOAT_TO_INT" in line
                        for line in dyn_i["blocks"][0]),
                    dyn_i)
            require(any("CAST FLOAT_TO_CHAR" in line
                        for line in dyn_c["blocks"][0]),
                    dyn_c)
        finally:
            directory.cleanup()

    invalid_cases = [
        ("int f() { return 9223372036854775808; }\n",
         "E_SEM_INTEGER_MAGNITUDE_RANGE"),
        ("int f() { return 0 - 9223372036854775808; }\n",
         "E_SEM_INTEGER_MAGNITUDE_RANGE"),
        ("float f() { return 1e309; }\n",
         "E_LEX_FLOAT_OVERFLOW"),
        ("float f() { return 1e-4000; }\n",
         "E_LEX_FLOAT_UNDERFLOW"),
        ("char f() { return 'Ā'; }\n",
         "E_LEX_INVALID_CHAR_LITERAL"),
        ("char f() { return '\\q'; }\n",
         "E_LEX_INVALID_ESCAPE"),
        ("int f() { return (int)9223372036854775808.0; }\n",
         "E_SEM_FLOAT_TO_INT_RANGE"),
        ("char f() { return (char)256.0; }\n",
         "E_SEM_FLOAT_TO_CHAR_RANGE"),
    ]
    with harness.case("numeric and character boundary rejection"):
        for index, (source, code) in enumerate(invalid_cases):
            directory, path, result = compile_written(
                harness, source, f"invalid_{index}.c")
            try:
                require_failure(result, 1, f"error[{code}]",
                                f"numeric invalid case {index}")
                require(result.stdout == "",
                        f"invalid case {index} wrote stdout")
                require(f"{path}:1:" in result.stderr,
                        f"missing source position: {result.stderr!r}")
            finally:
                directory.cleanup()


def test_nested_control_flow_cfg(harness):
    source = (
        "int bump(int x) { return x + 1; }\n"
        "int complex(int a, int b, int c) {\n"
        "  int t = 0;\n"
        "  if (a) { if (b) t = 1; else t = 2; }\n"
        "  else { t = 3; }\n"
        "  while (a) {\n"
        "    if (b) break;\n"
        "    if (c) continue;\n"
        "    a = 0;\n"
        "  }\n"
        "  for (int i = 0; i < 3; i = i + 1) {\n"
        "    if (i == 1) continue;\n"
        "    t = bump(t);\n"
        "  }\n"
        "  do { t = t - 1; } while (t > 0 || (a = 5));\n"
        "  if ((a = 7) && bump(b)) return t; else return 0;\n"
        "  return 99;\n"
        "}\n"
    )
    with harness.case("nested control flow and short-circuit CFG"):
        directory, _, result = compile_written(
            harness, source, "cfg.c")
        try:
            require_success(result, "complex CFG fixture")
            require(result.stderr == "", repr(result.stderr))
            view = parse_tac(result.stdout)
            bump = view["functions"]["bump"]
            complex_fn = view["functions"]["complex"]
            validate_cfg(bump)
            validate_cfg(complex_fn)

            instructions = [
                line for block_id in complex_fn["block_order"]
                for line in complex_fn["blocks"][block_id]
            ]
            require(sum("BRANCH " in line for line in instructions) >= 8,
                    "expected multiple nested branches")
            require(sum("JUMP " in line for line in instructions) >= 6,
                    "expected loop/continue/break jumps")
            require(f"CALL s{bump['symbol']}(" in result.stdout,
                    "for-loop body call missing")
            require(not any("i:99" in line for line in instructions),
                    "unreachable return generated TAC")

            compare_lt_blocks = [
                block_id
                for block_id, block in complex_fn["blocks"].items()
                if len(block) >= 2 and "COMPARE LT" in block[-2]
            ]
            require(len(compare_lt_blocks) == 1,
                    f"for-condition block not unique: {compare_lt_blocks}")
            for_condition = compare_lt_blocks[0]
            update_blocks = [
                block_id
                for block_id, block in complex_fn["blocks"].items()
                if block[-1] == f"JUMP bb{for_condition}" and
                any("BINARY ADD" in line and "i:1" in line
                    for line in block)
            ]
            require(len(update_blocks) == 1,
                    f"for update block mismatch: {update_blocks}")
            update_block = update_blocks[0]
            incoming_to_update = sum(
                block[-1] == f"JUMP bb{update_block}"
                for block in complex_fn["blocks"].values()
            )
            require(incoming_to_update >= 2,
                    "continue/normal fallthrough did not both reach for update")
            require(
                any(" = ASSIGN i:7" in line
                    for block in complex_fn["blocks"].values()
                    for line in block),
                "condition assignment side effect missing",
            )
            require(
                any(block[-1].startswith("BRANCH ") and
                    any(f"CALL s{bump['symbol']}(" in line
                        for line in block)
                    for block in complex_fn["blocks"].values()),
                "condition call/branch block missing",
            )
        finally:
            directory.cleanup()


def test_error_matrix(harness):
    cases = [
        ("int main() { @ return 0; }\n", "E_LEX_INVALID_CHAR"),
        ("int main( { return 0; }\n", "E_PARSE_INVALID_PARAMETER"),
        ("int main() { return missing; }\n",
         "E_SEM_UNDECLARED_IDENTIFIER"),
        ("int main() { int x = 1; int x = 2; return x; }\n",
         "E_SEM_DUPLICATE_DECLARATION"),
        ("int main() { float x = 1.0; int y = x; return y; }\n",
         "E_SEM_INCOMPATIBLE_INITIALIZATION"),
        ("int f(int x); float f(int x) { return 1.0; }\n"
         "int main() { return 0; }\n",
         "E_SEM_FUNCTION_DEFINITION_MISMATCH"),
        ("int f(int x) { return x; }\n"
         "int main() { return f(); }\n",
         "E_SEM_ARGUMENT_COUNT"),
        ("int f(int x) { return x; }\n"
         "int main() { return f(1.0); }\n",
         "E_SEM_ARGUMENT_TYPE"),
        ("void f() { break; }\n", "E_SEM_BREAK_OUTSIDE_LOOP"),
        ("void f() { continue; }\n", "E_SEM_CONTINUE_OUTSIDE_LOOP"),
        ("int f(int x) { if (x) return 1; }\n",
         "E_SEM_MISSING_RETURN"),
        ("void f() { return 1; }\n",
         "E_SEM_RETURN_VALUE_IN_VOID_FUNCTION"),
    ]
    with harness.case("end-to-end diagnostic matrix"):
        for index, (source, code) in enumerate(cases):
            directory, path, result = compile_written(
                harness, source, f"error_{index}.c")
            try:
                require_failure(result, 1, f"error[{code}]",
                                f"error matrix {index}")
                require(result.stdout == "",
                        f"error matrix {index} wrote stdout")
                require(
                    re.search(
                        re.escape(str(path)) + r":\d+:\d+: error\[" +
                        re.escape(code), result.stderr),
                    f"missing file/line/column diagnostic: {result.stderr!r}",
                )
            finally:
                directory.cleanup()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    arguments = parser.parse_args()
    harness = Harness(arguments.exe)
    test_mixed_arithmetic_and_casts(harness)
    test_prototypes_recursion_and_shadowing(harness)
    test_globals_assignment_result_and_implicit_return(harness)
    test_numeric_and_character_boundaries(harness)
    test_nested_control_flow_cfg(harness)
    test_error_matrix(harness)
    return harness.summary()


if __name__ == "__main__":
    sys.exit(main())
