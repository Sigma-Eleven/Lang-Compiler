#!/usr/bin/env python3
"""CLI -> canonical TAC -> test-only VM end-to-end array tests."""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

from cfront_array_test_vm import TacTrap, TacTestVm, parse_tac
from cfront_cli_tests import ROOT, require, require_success, write_source


class Harness:
    def __init__(self, executable: str):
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

    def case(self, name: str):
        return _Case(self, name)

    def summary(self) -> int:
        total = self.passed + self.failed
        print(f"\n{total} tests, {self.passed} passed, {self.failed} failed")
        return 1 if self.failed else 0


class _Case:
    def __init__(self, harness: Harness, name: str):
        self.harness = harness
        self.name = name

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, traceback):
        if exc is None:
            self.harness.passed += 1
            print(f"PASS cfront array E2E: {self.name}")
        else:
            self.harness.failed += 1
            print(f"FAIL cfront array E2E: {self.name}: {exc}")
        return True


def compile_source(harness: Harness, source: str, name: str):
    with tempfile.TemporaryDirectory(prefix="cfront_array_e2e_") as directory:
        path = Path(directory) / name
        write_source(path, source)
        result = harness.command([path])
    require_success(result, name)
    require(result.stderr == "", f"{name}: stderr={result.stderr!r}")
    lines = result.stdout.splitlines()
    require(
        result.stdout.endswith("\n")
        and lines
        and lines[-1].startswith("FUNCTION_END s"),
        f"{name}: incomplete TAC",
    )
    model = parse_tac(result.stdout)
    return result.stdout, model


def compile_and_run(harness: Harness, source: str, name: str):
    text, model = compile_source(harness, source, name)
    vm = TacTestVm(model)
    return text, model, vm.execute(entry="main")


def compile_and_expect_trap(
    harness: Harness,
    source: str,
    name: str,
) -> tuple[str, object, TacTrap]:
    text, model = compile_source(harness, source, name)
    try:
        TacTestVm(model).execute(entry="main")
    except TacTrap as trap:
        require(
            trap.trap_code == "ARRAY_INDEX_OUT_OF_BOUNDS",
            f"{name}: unexpected trap {trap.trap_code}",
        )
        return text, model, trap
    raise AssertionError(f"{name}: expected array bounds trap")


def test_global_arrays_e2e(harness: Harness) -> None:
    with harness.case("real CLI global int/float/char arrays"):
        source = (
            "int gi[3];\n"
            "float gf[2];\n"
            "char gc[2];\n"
            "int main() {\n"
            "  gi[1] = 7;\n"
            "  gf[0] = 1.5;\n"
            "  gc[1] = 'A';\n"
            "  return gi[1] + (int)gf[0] + (int)gc[1];\n"
            "}\n"
        )
        _, model, result = compile_and_run(
            harness, source, "global_arrays.c"
        )
        require(result.return_value == 73, result.return_value)
        ids = {
            symbol.name: symbol.symbol_id
            for symbol in model.symbols.values()
            if symbol.kind == "GLOBAL"
        }
        require(result.snapshot.global_arrays[ids["gi"]].data
                == (0, 7, 0), result.snapshot.global_arrays)
        require(
            result.snapshot.global_arrays[ids["gf"]].data
            == (0x3ff8000000000000, 0),
            result.snapshot.global_arrays,
        )
        require(result.snapshot.global_arrays[ids["gc"]].data
                == (0, 65), result.snapshot.global_arrays)


def test_local_arrays_e2e(harness: Harness) -> None:
    with harness.case("real CLI local int/float/char arrays"):
        source = (
            "int main() {\n"
            "  int a[3];\n"
            "  float f[2];\n"
            "  char c[2];\n"
            "  a[2] = 4;\n"
            "  f[1] = 2.5;\n"
            "  c[0] = 'Z';\n"
            "  return a[2] + (int)f[1] + (int)c[0];\n"
            "}\n"
        )
        _, _, result = compile_and_run(
            harness, source, "local_arrays.c"
        )
        require(result.return_value == 96, result.return_value)
        arrays = result.snapshot.current_frame.arrays
        snapshots = sorted(
            (array.element_type, array.data)
            for array in arrays.values()
        )
        require(
            snapshots == sorted([
                ("int", (0, 0, 4)),
                ("float", (0, 0x4004000000000000)),
                ("char", (90, 0)),
            ]),
            snapshots,
        )


def test_recursive_function_arrays_e2e(harness: Harness) -> None:
    with harness.case("real CLI recursion keeps local arrays isolated"):
        source = (
            "int rec(int n) {\n"
            "  int local[1];\n"
            "  local[0] = n;\n"
            "  if (n <= 0) return local[0];\n"
            "  rec(n - 1);\n"
            "  return local[0];\n"
            "}\n"
            "int main() { return rec(3); }\n"
        )
        _, _, result = compile_and_run(
            harness, source, "recursive_arrays.c"
        )
        require(result.return_value == 3, result.return_value)
        rec_frames = [
            frame for frame in result.snapshot.frames
            if frame.function_name == "rec"
        ]
        require(len(rec_frames) == 4, len(rec_frames))
        values = sorted(
            next(iter(frame.arrays.values())).data[0]
            for frame in rec_frames
        )
        require(values == [0, 1, 2, 3], values)


def test_control_flow_arrays_e2e(harness: Harness) -> None:
    with harness.case("real CLI while/do/for/break/continue arrays"):
        source = (
            "int main() {\n"
            "  int a[6];\n"
            "  int sum = 0;\n"
            "  int i = 0;\n"
            "  while (i < 3) { a[i] = i + 1; i = i + 1; }\n"
            "  do { a[3] = a[3] + 10; } while (0);\n"
            "  for (int j = 0; j < 6; j = j + 1) {\n"
            "    if (j == 4) { break; }\n"
            "    else if (j == 2) { continue; }\n"
            "    else { sum = sum + a[j]; }\n"
            "  }\n"
            "  return sum;\n"
            "}\n"
        )
        _, _, result = compile_and_run(
            harness, source, "control_arrays.c"
        )
        require(result.return_value == 13, result.return_value)


def test_mixed_arrays_and_char_index_e2e(harness: Harness) -> None:
    with harness.case("real CLI mixed arrays and char index conversion"):
        source = (
            "int mix(char ci) {\n"
            "  int ai[3];\n"
            "  float af[2];\n"
            "  char ac[2];\n"
            "  ai[ci] = 7;\n"
            "  af[0] = 2.5;\n"
            "  ac[0] = 'A';\n"
            "  af[1] = af[0] + (float)ai[ci];\n"
            "  return (int)(af[1] + (float)ac[0]);\n"
            "}\n"
            "int main() { return mix('\\x01'); }\n"
        )
        _, _, result = compile_and_run(
            harness, source, "mixed_arrays.c"
        )
        require(result.return_value == 74, result.return_value)


def test_dynamic_out_of_bounds_load_e2e(harness: Harness) -> None:
    with harness.case("real CLI dynamic LOAD out of bounds traps"):
        source = (
            "int read(int index) {\n"
            "  int a[3];\n"
            "  return a[index];\n"
            "}\n"
            "int main() { return read(3); }\n"
        )
        _, model, trap = compile_and_expect_trap(
            harness, source, "bad_load.c"
        )
        read = model.function_by_name("read")
        load = next(
            instruction
            for instructions in read.blocks.values()
            for instruction in instructions
            if instruction.opcode == "ARRAY_LOAD"
        )
        frame = trap.snapshot.current_frame
        require(frame.function_name == "read", frame.function_name)
        require(load.result not in frame.temps, frame.temps)
        require(list(frame.arrays.values())[0].data == (0, 0, 0),
                frame.arrays)


def test_dynamic_out_of_bounds_store_e2e(harness: Harness) -> None:
    with harness.case("real CLI dynamic STORE out of bounds is atomic"):
        source = (
            "int main() {\n"
            "  int a[3];\n"
            "  a[0] = 11;\n"
            "  int i = 3;\n"
            "  a[i] = 99;\n"
            "  return 0;\n"
            "}\n"
        )
        _, model, trap = compile_and_expect_trap(
            harness, source, "bad_store.c"
        )
        main = model.function_by_name("main")
        flat = [
            instruction
            for block_id in main.block_order
            for instruction in main.blocks[block_id]
        ]
        store_index = next(
            index
            for index, instruction in enumerate(flat)
            if instruction.opcode == "ARRAY_STORE"
            and len(instruction.operands) == 2
            and instruction.operands[1].kind == "constant"
            and instruction.operands[1].value == 99
        )
        result_assign = flat[store_index + 1]
        require(result_assign.opcode == "ASSIGN"
                and result_assign.result is not None,
                result_assign)
        frame = trap.snapshot.current_frame
        require(list(frame.arrays.values())[0].data == (11, 0, 0),
                frame.arrays)
        require(result_assign.result not in frame.temps, frame.temps)
        require(trap.location.instruction_index == store_index,
                trap.location)


def test_rhs_side_effects_before_oob_store_e2e(
    harness: Harness,
) -> None:
    with harness.case("real CLI RHS side effects survive STORE trap"):
        source = (
            "int index_calls;\n"
            "int rhs_calls;\n"
            "int idx() { index_calls = index_calls + 1; return 2; }\n"
            "int rhs() { rhs_calls = rhs_calls + 1; return 9; }\n"
            "int main() {\n"
            "  int a[2];\n"
            "  a[idx()] = rhs();\n"
            "  return 0;\n"
            "}\n"
        )
        _, model, trap = compile_and_expect_trap(
            harness, source, "rhs_side_effect.c"
        )
        symbol_ids = {
            symbol.name: symbol.symbol_id
            for symbol in model.symbols.values()
        }
        require(trap.snapshot.globals[symbol_ids["index_calls"]] == 1,
                trap.snapshot.globals)
        require(trap.snapshot.globals[symbol_ids["rhs_calls"]] == 1,
                trap.snapshot.globals)
        main = model.function_by_name("main")
        flat = [
            instruction
            for block_id in main.block_order
            for instruction in main.blocks[block_id]
        ]
        store_index = next(
            index
            for index, instruction in enumerate(flat)
            if instruction.opcode == "ARRAY_STORE"
        )
        result_assign = flat[store_index + 1]
        frame = trap.snapshot.current_frame
        require(frame.function_name == "main", frame.function_name)
        require(frame.instruction_index == store_index, frame)
        require(list(frame.arrays.values())[0].data == (0, 0),
                frame.arrays)
        require(result_assign.result not in frame.temps, frame.temps)
        require(trap.location.instruction_index == store_index,
                trap.location)


def test_valid_boundary_access_e2e(harness: Harness) -> None:
    with harness.case("real CLI indices 0 and length-1 execute normally"):
        source = (
            "int main() {\n"
            "  int a[4];\n"
            "  char first = '\\0';\n"
            "  char last = '\\x03';\n"
            "  a[first] = 12;\n"
            "  a[last] = 30;\n"
            "  return a[first] + a[last];\n"
            "}\n"
        )
        _, _, result = compile_and_run(
            harness, source, "boundary_ok.c"
        )
        require(result.status == "returned", result.status)
        require(result.return_value == 42, result.return_value)


def test_for_and_body_array_reinitialization_e2e(
    harness: Harness,
) -> None:
    with harness.case("real CLI for-init once and loop-body ZERO each run"):
        source = (
            "int main() {\n"
            "  int result = 0;\n"
            "  int i = 0;\n"
            "  for (int state[1]; i < 3; i = i + 1) {\n"
            "    int body[1];\n"
            "    body[0] = body[0] + 1;\n"
            "    state[0] = state[0] + body[0];\n"
            "    result = state[0];\n"
            "  }\n"
            "  return result;\n"
            "}\n"
        )
        _, _, result = compile_and_run(
            harness, source, "loop_rezero.c"
        )
        require(result.return_value == 3, result.return_value)


def test_call_array_element_and_short_circuit_e2e(
    harness: Harness,
) -> None:
    with harness.case("real CLI call gets array element and short-circuits"):
        source = (
            "int identity(int x) { return x; }\n"
            "int main() {\n"
            "  int a[2];\n"
            "  int bad = 100;\n"
            "  int result = 0;\n"
            "  a[0] = 5;\n"
            "  if (a[0] == 0 && a[bad] == 1) result = 1;\n"
            "  if (a[0] != 0 || a[bad] == 1) result = identity(a[0]);\n"
            "  return result;\n"
            "}\n"
        )
        _, _, result = compile_and_run(
            harness, source, "short_circuit_array.c"
        )
        require(result.return_value == 5, result.return_value)


def test_loop_increment_reaches_out_of_bounds_e2e(
    harness: Harness,
) -> None:
    with harness.case("real CLI loop increment traps at the first OOB store"):
        source = (
            "int main() {\n"
            "  int a[3];\n"
            "  int i = 0;\n"
            "  while (i < 4) {\n"
            "    a[i] = i + 1;\n"
            "    i = i + 1;\n"
            "  }\n"
            "  return 0;\n"
            "}\n"
        )
        _, model, trap = compile_and_expect_trap(
            harness, source, "loop_oob.c"
        )
        main = model.function_by_name("main")
        store_block, store_index, _ = next(
            (block_id, index, instruction)
            for block_id in main.block_order
            for index, instruction in enumerate(main.blocks[block_id])
            if instruction.opcode == "ARRAY_STORE"
        )
        result_assign = main.blocks[store_block][store_index + 1]
        frame = trap.snapshot.current_frame
        require(list(frame.arrays.values())[0].data == (1, 2, 3),
                frame.arrays)
        require(
            frame.temps[result_assign.result] == 3,
            frame.temps,
        )
        require(frame.symbols[3] == 3, frame.symbols)
        require(
            trap.location.block_id == store_block
            and trap.location.instruction_index == store_index,
                trap.location)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    arguments = parser.parse_args()
    harness = Harness(arguments.exe)
    test_global_arrays_e2e(harness)
    test_local_arrays_e2e(harness)
    test_recursive_function_arrays_e2e(harness)
    test_control_flow_arrays_e2e(harness)
    test_mixed_arrays_and_char_index_e2e(harness)
    test_dynamic_out_of_bounds_load_e2e(harness)
    test_dynamic_out_of_bounds_store_e2e(harness)
    test_rhs_side_effects_before_oob_store_e2e(harness)
    test_valid_boundary_access_e2e(harness)
    test_for_and_body_array_reinitialization_e2e(harness)
    test_call_array_element_and_short_circuit_e2e(harness)
    test_loop_increment_reaches_out_of_bounds_e2e(harness)
    return harness.summary()


if __name__ == "__main__":
    sys.exit(main())
