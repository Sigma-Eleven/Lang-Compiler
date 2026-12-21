#!/usr/bin/env python3
"""Unit tests for the test-only cfront array TAC reference interpreter."""

from __future__ import annotations

import argparse
import sys
import textwrap

from cfront_array_test_vm import (
    TacExecutionError,
    TacParseError,
    TacTrap,
    parse_tac,
    run_tac,
)


def tac(text: str) -> str:
    return textwrap.dedent(text).lstrip("\n")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


class Harness:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0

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
            print(f"PASS cfront array VM: {self.name}")
        else:
            self.harness.failed += 1
            print(f"FAIL cfront array VM: {self.name}: {exc}")
        return True


def expect_trap(text: str, code: str, *, entry: str = "main",
                arguments=(), step_limit: int = 100000) -> TacTrap:
    try:
        run_tac(
            text, entry=entry, arguments=arguments, step_limit=step_limit
        )
    except TacTrap as trap:
        require(
            trap.trap_code == code and trap.status == "trapped",
            f"expected trap {code}, got {trap.trap_code}",
        )
        require(trap.snapshot is not None, "trap has no state snapshot")
        return trap
    raise AssertionError(f"expected trap {code}, execution returned")


def test_global_arrays_zero_initialization(harness: Harness) -> None:
    with harness.case("global int/float/char arrays initialize to zero"):
        text = tac("""
            GLOBAL s1 gi : int[2] = ZERO
            GLOBAL s2 gf : float[2] = ZERO
            GLOBAL s3 gc : char[2] = ZERO
            FUNCTION_BEGIN s4 main() -> int
              BLOCK bb0:
                %t0 : int = ARRAY_LOAD s1[i:0]
                %t1 : float = ARRAY_LOAD s2[i:1]
                %t2 : char = ARRAY_LOAD s3[i:1]
                %t3 : int = CAST CHAR_TO_INT %t2
                %t4 : int = BINARY ADD %t0, %t3
                RETURN %t4
            FUNCTION_END s4
        """)
        result = run_tac(text)
        require(result.status == "returned", result.status)
        require(result.return_value == 0, result.return_value)
        require(result.snapshot.global_arrays[1].data == (0, 0),
                result.snapshot.global_arrays[1])
        require(result.snapshot.global_arrays[2].data == (0, 0),
                result.snapshot.global_arrays[2])
        require(result.snapshot.global_arrays[3].data == (0, 0),
                result.snapshot.global_arrays[3])
        require(result.snapshot.current_frame.temps[1] == 0,
                result.snapshot.current_frame.temps)


def test_global_array_read_write_types(harness: Harness) -> None:
    with harness.case("global array store and load for all element types"):
        text = tac("""
            GLOBAL s1 gi : int[2] = ZERO
            GLOBAL s2 gf : float[2] = ZERO
            GLOBAL s3 gc : char[2] = ZERO
            FUNCTION_BEGIN s4 main() -> int
              BLOCK bb0:
                ARRAY_STORE s1[i:1], i:-7
                ARRAY_STORE s2[i:1], f64:0x3ff8000000000000
                ARRAY_STORE s3[i:1], c:255
                %t0 : int = ARRAY_LOAD s1[i:1]
                %t1 : float = ARRAY_LOAD s2[i:1]
                %t2 : char = ARRAY_LOAD s3[i:1]
                %t3 : int = CAST CHAR_TO_INT %t2
                %t4 : int = BINARY ADD %t0, %t3
                RETURN %t4
            FUNCTION_END s4
        """)
        result = run_tac(text)
        require(result.return_value == 248, result.return_value)
        require(result.snapshot.global_arrays[1].data == (0, -7),
                result.snapshot.global_arrays[1])
        require(
            result.snapshot.global_arrays[2].data
            == (0, 0x3ff8000000000000),
            result.snapshot.global_arrays[2],
        )
        require(result.snapshot.global_arrays[3].data == (0, 255),
                result.snapshot.global_arrays[3])
        require(result.snapshot.current_frame.temps[1]
                == 0x3ff8000000000000,
                result.snapshot.current_frame.temps)


def test_local_arrays_zero_and_isolation(harness: Harness) -> None:
    with harness.case("local arrays zero independently and keep raw bits"):
        text = tac("""
            FUNCTION_BEGIN s1 main() -> int
              LOCAL s2 ai : int[2]
              LOCAL s3 af : float[2]
              LOCAL s4 ac : char[2]
              BLOCK bb0:
                ARRAY_ZERO s2
                ARRAY_ZERO s3
                ARRAY_ZERO s4
                ARRAY_STORE s2[i:0], i:5
                ARRAY_STORE s2[i:1], i:9
                ARRAY_STORE s3[i:0], f64:0x8000000000000000
                ARRAY_STORE s3[i:1], f64:0x0000000000000001
                ARRAY_STORE s4[i:0], c:65
                ARRAY_STORE s4[i:1], c:255
                %t0 : float = ARRAY_LOAD s3[i:0]
                %t1 : int = ARRAY_LOAD s2[i:1]
                %t2 : char = ARRAY_LOAD s4[i:1]
                %t3 : int = CAST CHAR_TO_INT %t2
                %t4 : int = BINARY ADD %t1, %t3
                RETURN %t4
            FUNCTION_END s1
        """)
        result = run_tac(text)
        frame = result.snapshot.current_frame
        require(result.return_value == 264, result.return_value)
        require(frame.arrays[2].data == (5, 9), frame.arrays[2])
        require(
            frame.arrays[3].data
            == (0x8000000000000000, 0x0000000000000001),
            frame.arrays[3],
        )
        require(frame.arrays[4].data == (65, 255), frame.arrays[4])
        require(frame.temps[0] == 0x8000000000000000, frame.temps)


def test_recursive_frame_array_isolation(harness: Harness) -> None:
    with harness.case("recursive calls keep independent local arrays"):
        text = tac("""
            FUNCTION_BEGIN s1 rec(int) -> int
              PARAM s2 n : int
              LOCAL s3 a : int[1]
              BLOCK bb0:
                ARRAY_ZERO s3
                ARRAY_STORE s3[i:0], s2
                %t0 : int = COMPARE GT s2, i:0
                BRANCH %t0, bb1, bb2
              BLOCK bb1:
                %t1 : int = ASSIGN s2
                %t2 : int = BINARY SUB %t1, i:1
                %t3 : int = ASSIGN %t2
                %t4 : int = CALL s1(%t3)
                %t5 : int = ARRAY_LOAD s3[i:0]
                RETURN %t5
              BLOCK bb2:
                %t6 : int = ARRAY_LOAD s3[i:0]
                RETURN %t6
            FUNCTION_END s1
        """)
        result = run_tac(text, entry="rec", arguments=(3,))
        require(result.return_value == 3, result.return_value)
        rec_frames = [
            frame for frame in result.snapshot.frames
            if frame.function_name == "rec"
        ]
        require(len(rec_frames) == 4, len(rec_frames))
        require(
            sorted(frame.arrays[3].data[0] for frame in rec_frames)
            == [0, 1, 2, 3],
            [frame.arrays[3].data for frame in rec_frames],
        )


def test_multiple_functions_local_array_isolation(harness: Harness) -> None:
    with harness.case("different functions and forward calls isolate arrays"):
        text = tac("""
            FUNCTION_BEGIN s1 main() -> int
              BLOCK bb0:
                %t0 : int = CALL s2()
                %t1 : int = CALL s4()
                %t2 : int = BINARY ADD %t0, %t1
                RETURN %t2
            FUNCTION_END s1
            FUNCTION_BEGIN s2 f() -> int
              LOCAL s3 values : int[1]
              BLOCK bb0:
                ARRAY_ZERO s3
                ARRAY_STORE s3[i:0], i:7
                %t0 : int = ARRAY_LOAD s3[i:0]
                RETURN %t0
            FUNCTION_END s2
            FUNCTION_BEGIN s4 g() -> int
              LOCAL s5 values : int[1]
              BLOCK bb0:
                ARRAY_ZERO s5
                ARRAY_STORE s5[i:0], i:9
                %t0 : int = ARRAY_LOAD s5[i:0]
                RETURN %t0
            FUNCTION_END s4
        """)
        result = run_tac(text)
        require(result.return_value == 16, result.return_value)
        completed = result.snapshot.frames
        require(len(completed) == 3, len(completed))
        require(
            any(frame.arrays.get(3)
                and frame.arrays[3].data == (7,) for frame in completed),
            "f frame array snapshot missing",
        )
        require(
            any(frame.arrays.get(5)
                and frame.arrays[5].data == (9,) for frame in completed),
            "g frame array snapshot missing",
        )


def test_char_index_cast_and_mixed_scalar_math(harness: Harness) -> None:
    with harness.case("char index conversion and scalar/array mixing"):
        text = tac("""
            GLOBAL s1 count : int = i:1
            FUNCTION_BEGIN s2 main() -> int
              LOCAL s3 values : int[3]
              BLOCK bb0:
                ARRAY_ZERO s3
                ARRAY_STORE s3[i:1], i:10
                %t0 : char = ASSIGN c:1
                %t1 : int = CAST CHAR_TO_INT %t0
                %t2 : int = ARRAY_LOAD s3[%t1]
                %t3 : int = ASSIGN s1
                %t4 : int = BINARY ADD %t2, %t3
                RETURN %t4
            FUNCTION_END s2
        """)
        result = run_tac(text)
        require(result.return_value == 11, result.return_value)
        require(result.snapshot.current_frame.temps[1] == 1,
                result.snapshot.current_frame.temps)


def test_boundary_indices_all_types(harness: Harness) -> None:
    with harness.case("indices 0 and length-1 succeed for all element types"):
        text = tac("""
            GLOBAL s1 ai : int[2] = ZERO
            GLOBAL s2 af : float[2] = ZERO
            GLOBAL s3 ac : char[2] = ZERO
            FUNCTION_BEGIN s4 main() -> int
              BLOCK bb0:
                ARRAY_STORE s1[i:0], i:10
                ARRAY_STORE s1[i:1], i:20
                ARRAY_STORE s2[i:0], f64:0x0000000000000000
                ARRAY_STORE s2[i:1], f64:0x8000000000000000
                ARRAY_STORE s3[i:0], c:0
                ARRAY_STORE s3[i:1], c:255
                %t0 : int = ARRAY_LOAD s1[i:0]
                %t1 : int = ARRAY_LOAD s1[i:1]
                %t2 : float = ARRAY_LOAD s2[i:0]
                %t3 : float = ARRAY_LOAD s2[i:1]
                %t4 : char = ARRAY_LOAD s3[i:0]
                %t5 : char = ARRAY_LOAD s3[i:1]
                %t6 : int = CAST CHAR_TO_INT %t5
                %t7 : int = BINARY ADD %t0, %t1
                %t8 : int = BINARY ADD %t7, %t6
                RETURN %t8
            FUNCTION_END s4
        """)
        result = run_tac(text)
        require(result.return_value == 285, result.return_value)
        require(result.snapshot.current_frame.temps[2] == 0,
                result.snapshot.current_frame.temps)
        require(result.snapshot.current_frame.temps[3]
                == 0x8000000000000000,
                result.snapshot.current_frame.temps)


def test_dynamic_out_of_bounds_load_and_store(harness: Harness) -> None:
    with harness.case("dynamic negative/equal/greater LOAD and STORE trap"):
        _run_dynamic_out_of_bounds_load_and_store()


def _run_dynamic_out_of_bounds_load_and_store() -> None:
    load_text = tac("""
        FUNCTION_BEGIN s1 f(int) -> int
          PARAM s2 index : int
          LOCAL s3 values : int[2]
          BLOCK bb0:
            ARRAY_ZERO s3
            ARRAY_STORE s3[i:0], i:11
            ARRAY_STORE s3[i:1], i:22
            %t0 : int = ARRAY_LOAD s3[s2]
            RETURN %t0
        FUNCTION_END s1
    """)
    store_text = tac("""
        FUNCTION_BEGIN s1 f(int) -> int
          PARAM s2 index : int
          LOCAL s3 values : int[2]
          BLOCK bb0:
            ARRAY_ZERO s3
            ARRAY_STORE s3[i:0], i:11
            ARRAY_STORE s3[i:1], i:22
            %t0 : int = ASSIGN i:99
            ARRAY_STORE s3[s2], %t0
            %t1 : int = ASSIGN i:7
            RETURN i:0
        FUNCTION_END s1
    """)

    for index, expected in ((0, 11), (1, 22)):
        require(
            run_tac(load_text, entry="f", arguments=(index,)).return_value
            == expected,
            f"valid load index {index}",
        )
    for bad_index in (-1, 2, 3):
        trap = expect_trap(
            load_text, "ARRAY_INDEX_OUT_OF_BOUNDS",
            entry="f", arguments=(bad_index,),
        )
        frame = trap.snapshot.current_frame
        require(trap.location.block_id == 0,
                trap.location)
        require(trap.location.instruction_index == 3,
                trap.location)
        require(frame.arrays[3].data == (11, 22), frame.arrays[3])
        require(0 not in frame.temps, frame.temps)
        require(trap.steps == 4, trap.steps)

        trap = expect_trap(
            store_text, "ARRAY_INDEX_OUT_OF_BOUNDS",
            entry="f", arguments=(bad_index,),
        )
        frame = trap.snapshot.current_frame
        require(trap.location.instruction_index == 4,
                trap.location)
        require(frame.arrays[3].data == (11, 22), frame.arrays[3])
        require(frame.temps.get(0) == 99, frame.temps)
        require(1 not in frame.temps, frame.temps)
        require(trap.steps == 5, trap.steps)


def test_rhs_side_effect_precedes_store_trap(harness: Harness) -> None:
    with harness.case("RHS side effects survive out-of-bounds ARRAY_STORE"):
        text = tac("""
            GLOBAL s1 data : int[1] = ZERO
            GLOBAL s2 index_calls : int = i:0
            GLOBAL s3 rhs_calls : int = i:0
            GLOBAL s4 later_calls : int = i:0
            FUNCTION_BEGIN s5 index_fn() -> int
              BLOCK bb0:
                %t0 : int = ASSIGN s2
                %t1 : int = BINARY ADD %t0, i:1
                ASSIGN s2, %t1
                %t2 : int = ASSIGN %t1
                RETURN i:1
            FUNCTION_END s5
            FUNCTION_BEGIN s6 rhs_fn() -> int
              BLOCK bb0:
                %t0 : int = ASSIGN s3
                %t1 : int = BINARY ADD %t0, i:1
                ASSIGN s3, %t1
                %t2 : int = ASSIGN %t1
                RETURN i:9
            FUNCTION_END s6
            FUNCTION_BEGIN s7 main() -> int
              BLOCK bb0:
                %t0 : int = CALL s5()
                %t1 : int = CALL s6()
                ARRAY_STORE s1[%t0], %t1
                %t2 : int = ASSIGN %t1
                %t3 : int = ASSIGN s4
                %t4 : int = BINARY ADD %t3, i:1
                ASSIGN s4, %t4
                %t5 : int = ASSIGN %t4
                RETURN i:0
            FUNCTION_END s7
        """)
        trap = expect_trap(text, "ARRAY_INDEX_OUT_OF_BOUNDS")
        frame = trap.snapshot.current_frame
        require(frame.function_name == "main", frame.function_name)
        require(trap.snapshot.globals[2] == 1,
                trap.snapshot.globals)
        require(trap.snapshot.globals[3] == 1,
                trap.snapshot.globals)
        require(trap.snapshot.globals[4] == 0,
                trap.snapshot.globals)
        require(trap.snapshot.global_arrays[1].data == (0,),
                trap.snapshot.global_arrays[1])
        require(frame.temps.get(0) == 1 and frame.temps.get(1) == 9,
                frame.temps)
        require(2 not in frame.temps, frame.temps)
        require(trap.location.instruction_index == 2, trap.location)
        require(
            sum(
                completed.function_name in ("index_fn", "rhs_fn")
                for completed in trap.snapshot.frames
                if not completed.active
            ) == 2,
            "expected one completed snapshot for each RHS/index call",
        )


def test_float_bit_pattern_roundtrip(harness: Harness) -> None:
    with harness.case("float array LOAD/STORE preserves raw uint64 bits"):
        patterns = (
            0x0000000000000000,
            0x8000000000000000,
            0x0000000000000001,
            0x3ff8000000000000,
            0x7ff8000000000042,
        )
        for bits in patterns:
            text = tac(f"""
                GLOBAL s1 source : float[1] = ZERO
                GLOBAL s2 target : float[1] = ZERO
                FUNCTION_BEGIN s3 main() -> int
                  BLOCK bb0:
                    ARRAY_STORE s1[i:0], f64:0x{bits:016x}
                    %t0 : float = ARRAY_LOAD s1[i:0]
                    ARRAY_STORE s2[i:0], %t0
                    %t1 : float = ARRAY_LOAD s2[i:0]
                    RETURN i:0
                FUNCTION_END s3
            """)
            result = run_tac(text)
            frame = result.snapshot.current_frame
            require(
                result.snapshot.global_arrays[1].data == (bits,),
                f"source bits {bits:#x}: "
                f"{result.snapshot.global_arrays[1]}",
            )
            require(
                frame.temps[0] == bits and frame.temps[1] == bits,
                f"float Temp bits {bits:#x}: {frame.temps}",
            )
            require(
                result.snapshot.global_arrays[2].data == (bits,),
                f"target bits {bits:#x}: "
                f"{result.snapshot.global_arrays[2]}",
            )

        zero_text = tac("""
            FUNCTION_BEGIN s1 main() -> int
              LOCAL s2 values : float[3]
              BLOCK bb0:
                ARRAY_ZERO s2
                RETURN i:0
            FUNCTION_END s1
        """)
        zero_result = run_tac(zero_text)
        require(
            zero_result.snapshot.current_frame.arrays[2].data
            == (0, 0, 0),
            zero_result.snapshot.current_frame.arrays[2],
        )


def test_float_temp_snapshot_on_trap(harness: Harness) -> None:
    with harness.case("trap snapshot exposes raw float Temp and array bits"):
        text = tac("""
            FUNCTION_BEGIN s1 f(int) -> int
              PARAM s2 index : int
              LOCAL s3 values : float[2]
              BLOCK bb0:
                ARRAY_ZERO s3
                ARRAY_STORE s3[i:0], f64:0x8000000000000000
                ARRAY_STORE s3[i:1], f64:0x7ff8000000000042
                %t0 : float = ARRAY_LOAD s3[i:1]
                ARRAY_STORE s3[s2], %t0
                RETURN i:0
            FUNCTION_END s1
        """)
        trap = expect_trap(
            text, "ARRAY_INDEX_OUT_OF_BOUNDS",
            entry="f", arguments=(2,),
        )
        frame = trap.snapshot.current_frame
        require(frame.temps[0] == 0x7ff8000000000042, frame.temps)
        require(
            frame.arrays[3].data
            == (0x8000000000000000, 0x7ff8000000000042),
            frame.arrays[3],
        )


def test_parser_and_framework_errors(harness: Harness) -> None:
    with harness.case("malformed TAC produces TacParseError, not TacTrap"):
        malformed = [
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    MAGIC\n"
                "    RETURN i:0\n"
                "FUNCTION_END s1\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    %t0 : double = ASSIGN i:1\n"
                "    RETURN i:0\n"
                "FUNCTION_END s1\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    RETURN bogus\n"
                "FUNCTION_END s1\n"
            ),
            (
                "GLOBAL s1 value : int = i:0\n"
                "FUNCTION_BEGIN s2 main() -> int\n"
                "  BLOCK bb0:\n"
                "    ASSIGN s1\n"
                "    RETURN i:0\n"
                "FUNCTION_END s2\n"
            ),
            (
                "GLOBAL s1 bad : int[0] = ZERO\n"
            ),
            (
                "GLOBAL s1 bad : int[65537] = ZERO\n"
            ),
            (
                "GLOBAL s1 values : int[2] = ZERO\n"
                "FUNCTION_BEGIN s2 main() -> int\n"
                "  BLOCK bb0:\n"
                "    %t0 : float = ARRAY_LOAD s1[i:0]\n"
                "    RETURN i:0\n"
                "FUNCTION_END s2\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    JUMP bb9\n"
                "FUNCTION_END s1\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    RETURN %t0\n"
                "FUNCTION_END s1\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    %t0 : int = ASSIGN i:0\n"
                "    CALL s2(%t0)\n"
                "    RETURN i:0\n"
                "FUNCTION_END s1\n"
                "FUNCTION_BEGIN s2 f(int, int) -> void\n"
                "  PARAM s3 x : int\n"
                "  PARAM s4 y : int\n"
                "  BLOCK bb0:\n"
                "    RETURN\n"
                "FUNCTION_END s2\n"
            ),
            (
                "FUNCTION_BEGIN s1 main() -> int\n"
                "  BLOCK bb0:\n"
                "    CALL s99()\n"
                "    RETURN i:0\n"
                "FUNCTION_END s1\n"
            ),
        ]
        for index, text in enumerate(malformed):
            try:
                parse_tac(text)
            except TacParseError:
                continue
            except Exception as error:
                raise AssertionError(
                    f"case {index} raised {type(error).__name__}: {error}"
                ) from error
            raise AssertionError(f"malformed case {index} was accepted")


def test_runtime_framework_errors(harness: Harness) -> None:
    with harness.case("uninitialized arrays and limits are framework errors"):
        uninitialized = tac("""
            FUNCTION_BEGIN s1 main() -> int
              LOCAL s2 values : int[1]
              BLOCK bb0:
                %t0 : int = ARRAY_LOAD s2[i:0]
                RETURN %t0
            FUNCTION_END s1
        """)
        parse_tac(uninitialized)
        try:
            run_tac(uninitialized)
        except TacExecutionError as error:
            require("ARRAY_ZERO" in str(error), str(error))
        else:
            raise AssertionError("uninitialized local array was accepted")

        infinite = tac("""
            FUNCTION_BEGIN s1 main() -> int
              BLOCK bb0:
                JUMP bb1
              BLOCK bb1:
                JUMP bb1
            FUNCTION_END s1
        """)
        try:
            run_tac(infinite, step_limit=20)
        except TacExecutionError as error:
            require("step limit" in str(error), str(error))
        else:
            raise AssertionError("infinite loop exceeded no step limit")

        one_param = tac("""
            FUNCTION_BEGIN s1 f(int) -> int
              PARAM s2 x : int
              BLOCK bb0:
                RETURN s2
            FUNCTION_END s1
        """)
        try:
            run_tac(one_param, entry="f")
        except TacExecutionError as error:
            require("expected 1 arguments" in str(error), str(error))
        else:
            raise AssertionError("wrong argument count was accepted")


def test_scalar_runtime_traps(harness: Harness) -> None:
    with harness.case("integer and float conversion runtime errors trap"):
        overflow = tac("""
            FUNCTION_BEGIN s1 main() -> int
              BLOCK bb0:
                %t0 : int = BINARY ADD i:9223372036854775807, i:1
                RETURN %t0
            FUNCTION_END s1
        """)
        trap = expect_trap(overflow, "INTEGER_OVERFLOW")
        require(0 not in trap.snapshot.current_frame.temps,
                trap.snapshot.current_frame.temps)

        bad_cast = tac("""
            FUNCTION_BEGIN s1 main() -> int
              BLOCK bb0:
                %t0 : int = CAST FLOAT_TO_INT f64:0x7ff0000000000000
                RETURN %t0
            FUNCTION_END s1
        """)
        expect_trap(bad_cast, "FLOAT_TO_INT_OUT_OF_RANGE")

        division = tac("""
            FUNCTION_BEGIN s1 main() -> int
              BLOCK bb0:
                %t0 : int = BINARY DIV i:-7, i:2
                %t1 : int = BINARY MOD i:-7, i:2
                %t2 : int = BINARY ADD %t0, %t1
                RETURN %t2
            FUNCTION_END s1
        """)
        result = run_tac(division)
        require(result.return_value == -4, result.return_value)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.parse_args()
    harness = Harness()
    test_global_arrays_zero_initialization(harness)
    test_global_array_read_write_types(harness)
    test_local_arrays_zero_and_isolation(harness)
    test_recursive_frame_array_isolation(harness)
    test_multiple_functions_local_array_isolation(harness)
    test_char_index_cast_and_mixed_scalar_math(harness)
    test_boundary_indices_all_types(harness)
    test_dynamic_out_of_bounds_load_and_store(harness)
    test_rhs_side_effect_precedes_store_trap(harness)
    test_float_bit_pattern_roundtrip(harness)
    test_float_temp_snapshot_on_trap(harness)
    test_parser_and_framework_errors(harness)
    test_runtime_framework_errors(harness)
    test_scalar_runtime_traps(harness)
    return harness.summary()


if __name__ == "__main__":
    sys.exit(main())
