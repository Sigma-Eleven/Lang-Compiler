#!/usr/bin/env python3
"""Test-only reference interpreter for canonical cfront TAC v1.1.

This module is not part of the compiler, CLI, or a production TAC VM.
It exists only to validate the frozen v1.0 scalar and v1.1 array runtime
contracts from tests. The implementation deliberately uses explicit call
frames instead of Python recursion.
"""

from __future__ import annotations

from dataclasses import dataclass, field
import math
import re
import struct
from typing import Iterable, Optional


MIN_INT64 = -(1 << 63)
MAX_INT64 = (1 << 63) - 1
UINT64_MASK = (1 << 64) - 1
SIGN_BIT64 = 1 << 63

SCALAR_TYPES = frozenset(("int", "float", "char"))
ALL_TYPES = frozenset(("int", "float", "char", "void"))
CAST_TYPES = {
    "CHAR_TO_INT": ("char", "int"),
    "CHAR_TO_FLOAT": ("char", "float"),
    "INT_TO_FLOAT": ("int", "float"),
    "INT_TO_CHAR": ("int", "char"),
    "FLOAT_TO_INT": ("float", "int"),
    "FLOAT_TO_CHAR": ("float", "char"),
}

TERMINATORS = frozenset(("JUMP", "BRANCH", "RETURN"))

IDENTIFIER = r"[A-Za-z_][A-Za-z0-9_]*"
GLOBAL_RE = re.compile(
    rf"^GLOBAL s(\d+) ({IDENTIFIER}) : "
    r"((?:int|float|char)(?:\[[0-9]+\])?) = (.+)$"
)
FUNCTION_BEGIN_RE = re.compile(
    rf"^FUNCTION_BEGIN s(\d+) ({IDENTIFIER})"
    r"\(([^)]*)\) -> (int|float|char|void)$"
)
FUNCTION_END_RE = re.compile(r"^FUNCTION_END s(\d+)$")
PARAM_LOCAL_RE = re.compile(
    rf"^  (PARAM|LOCAL) s(\d+) ({IDENTIFIER}) : "
    r"((?:int|float|char)(?:\[[0-9]+\])?)$"
)
BLOCK_RE = re.compile(r"^  BLOCK bb(\d+):$")

TYPE_SPEC_RE = re.compile(
    r"^(int|float|char)(?:\[([0-9]+)\])?$"
)
INT_CONSTANT_RE = re.compile(r"^i:(-?(?:0|[1-9][0-9]*))$")
FLOAT_CONSTANT_RE = re.compile(r"^f64:0x([0-9a-f]{16})$")
CHAR_CONSTANT_RE = re.compile(r"^c:([0-9]+)$")
SYMBOL_OPERAND_RE = re.compile(r"^s(\d+)$")
TEMP_OPERAND_RE = re.compile(r"^%t(\d+)$")
TEMP_ARGUMENT_RE = re.compile(r"^%t(\d+)$")

SYMBOL_ASSIGN_RE = re.compile(r"^ASSIGN s(\d+), (.+)$")
RESULT_RE = re.compile(
    r"^%t(\d+) : (int|float|char) = (.+)$"
)
RESULT_ASSIGN_RE = re.compile(r"^ASSIGN (.+)$")
RESULT_UNARY_RE = re.compile(r"^UNARY (NEG|NOT) (.+)$")
RESULT_BINARY_RE = re.compile(
    r"^BINARY ([A-Z]+) ([^,]+), (.+)$"
)
RESULT_COMPARE_RE = re.compile(
    r"^COMPARE ([A-Z]+) ([^,]+), (.+)$"
)
RESULT_CAST_RE = re.compile(r"^CAST ([A-Z_]+) (.+)$")
RESULT_CALL_RE = re.compile(r"^CALL s(\d+)\((.*)\)$")
RESULT_ARRAY_LOAD_RE = re.compile(
    r"^ARRAY_LOAD s(\d+)\[(.+)\]$"
)
VOID_CALL_RE = re.compile(r"^CALL s(\d+)\((.*)\)$")
JUMP_RE = re.compile(r"^JUMP bb(\d+)$")
BRANCH_RE = re.compile(r"^BRANCH ([^,]+), bb(\d+), bb(\d+)$")
ARRAY_ZERO_RE = re.compile(r"^ARRAY_ZERO s(\d+)$")
ARRAY_STORE_RE = re.compile(
    r"^ARRAY_STORE s(\d+)\[([^\]]+)\], (.+)$"
)


class TacVmError(Exception):
    """Base class for test-VM framework and malformed-input errors."""


class TacParseError(TacVmError):
    """Canonical TAC text or static schema is invalid."""


class TacExecutionError(TacVmError):
    """TAC is malformed for execution or exceeds a VM test limit."""


class _TrapSignal(Exception):
    def __init__(self, trap_code: str):
        super().__init__(trap_code)
        self.trap_code = trap_code


@dataclass(frozen=True)
class ExecutionLocation:
    line: int
    function_symbol: int
    function_name: str
    block_id: int
    instruction_index: int

    def __str__(self) -> str:
        return (
            f"{self.function_name}[s{self.function_symbol}] "
            f"bb{self.block_id} instruction {self.instruction_index} "
            f"(TAC line {self.line})"
        )


class TacTrap(Exception):
    """Abstract-machine runtime trap; never used for malformed test input."""

    def __init__(
        self,
        trap_code: str,
        location: ExecutionLocation,
        *,
        steps: int = 0,
        snapshot: Optional["VmSnapshot"] = None,
    ):
        self.trap_code = trap_code
        self.trapCode = trap_code
        self.location = location
        self.steps = steps
        self.snapshot = snapshot
        self.status = "trapped"
        super().__init__(f"{trap_code} at {location}")


@dataclass(frozen=True)
class Operand:
    kind: str
    value: int
    constant_type: Optional[str] = None


@dataclass(frozen=True)
class Instruction:
    opcode: str
    line: int
    operands: tuple[Operand, ...] = ()
    result: Optional[int] = None
    result_type: Optional[str] = None
    target_symbol: Optional[int] = None
    operator: Optional[str] = None
    call_target: Optional[int] = None
    array_symbol: Optional[int] = None
    targets: tuple[int, ...] = ()


@dataclass(frozen=True)
class SymbolInfo:
    symbol_id: int
    name: str
    kind: str
    value_type: str
    owner_function: Optional[int] = None
    array_length: Optional[int] = None


@dataclass(frozen=True)
class GlobalDecl:
    symbol_id: int
    initializer: int
    array_length: Optional[int]


@dataclass(frozen=True)
class Parameter:
    symbol_id: int
    value_type: str
    name: str


@dataclass(frozen=True)
class Local:
    symbol_id: int
    value_type: str
    name: str
    array_length: Optional[int]


@dataclass
class FunctionModel:
    symbol_id: int
    name: str
    parameter_types: tuple[str, ...]
    return_type: str
    parameters: list[Parameter] = field(default_factory=list)
    locals: list[Local] = field(default_factory=list)
    blocks: dict[int, list[Instruction]] = field(default_factory=dict)
    block_order: list[int] = field(default_factory=list)
    temp_types: dict[int, str] = field(default_factory=dict)


@dataclass
class TacProgramModel:
    symbols: dict[int, SymbolInfo] = field(default_factory=dict)
    globals: list[GlobalDecl] = field(default_factory=list)
    functions: dict[int, FunctionModel] = field(default_factory=dict)

    def function_by_name(self, name: str) -> FunctionModel:
        matches = [
            function
            for function in self.functions.values()
            if function.name == name
        ]
        if len(matches) != 1:
            raise TacExecutionError(
                f"entry function {name!r} is missing or ambiguous"
            )
        return matches[0]


@dataclass(frozen=True)
class ArraySnapshot:
    element_type: str
    length: int
    initialized: bool
    data: Optional[tuple[int, ...]]


@dataclass(frozen=True)
class FrameSnapshot:
    function_symbol: int
    function_name: str
    block_id: int
    instruction_index: int
    active: bool
    symbols: dict[int, int]
    temps: dict[int, int]
    arrays: dict[int, ArraySnapshot]


@dataclass(frozen=True)
class VmSnapshot:
    steps: int
    globals: dict[int, int]
    global_arrays: dict[int, ArraySnapshot]
    frames: tuple[FrameSnapshot, ...]

    @property
    def current_frame(self) -> FrameSnapshot:
        if not self.frames:
            raise TacExecutionError("snapshot has no frames")
        return self.frames[-1]


@dataclass(frozen=True)
class ExecutionResult:
    status: str
    return_value: Optional[int]
    steps: int
    snapshot: VmSnapshot


@dataclass
class _ArrayStorage:
    element_type: str
    length: int
    initialized: bool = False
    data: Optional[list[int]] = None


@dataclass
class _Frame:
    function: FunctionModel
    block_id: int = 0
    pc: int = 0
    symbols: dict[int, int] = field(default_factory=dict)
    temps: dict[int, int] = field(default_factory=dict)
    arrays: dict[int, _ArrayStorage] = field(default_factory=dict)
    return_temp: Optional[int] = None

    def location(self, instruction: Instruction) -> ExecutionLocation:
        return ExecutionLocation(
            line=instruction.line,
            function_symbol=self.function.symbol_id,
            function_name=self.function.name,
            block_id=self.block_id,
            instruction_index=self.pc,
        )


def _error(line: int, message: str) -> TacParseError:
    return TacParseError(f"TAC line {line}: {message}")


def _parse_scalar_type(text: str, line: int) -> tuple[str, Optional[int]]:
    match = TYPE_SPEC_RE.fullmatch(text)
    if match is None:
        raise _error(line, f"unknown scalar type {text!r}")
    value_type = match.group(1)
    if match.group(2) is None:
        return value_type, None
    length = int(match.group(2))
    if not 1 <= length <= 65536:
        raise _error(line, f"array length {length} is outside 1..65536")
    return value_type, length


def _parse_constant(text: str, line: int) -> Operand:
    match = INT_CONSTANT_RE.fullmatch(text)
    if match is not None:
        value = int(match.group(1))
        if not MIN_INT64 <= value <= MAX_INT64:
            raise _error(line, f"int constant out of range: {text!r}")
        return Operand("constant", value, "int")

    match = FLOAT_CONSTANT_RE.fullmatch(text)
    if match is not None:
        return Operand("constant", int(match.group(1), 16), "float")

    match = CHAR_CONSTANT_RE.fullmatch(text)
    if match is not None:
        value = int(match.group(1))
        if not 0 <= value <= 255:
            raise _error(line, f"char constant out of range: {text!r}")
        return Operand("constant", value, "char")

    raise _error(line, f"malformed constant {text!r}")


def _parse_operand(text: str, line: int) -> Operand:
    match = SYMBOL_OPERAND_RE.fullmatch(text)
    if match is not None:
        return Operand("symbol", int(match.group(1)))
    match = TEMP_OPERAND_RE.fullmatch(text)
    if match is not None:
        return Operand("temp", int(match.group(1)))
    if text.startswith(("i:", "f64:", "c:")):
        return _parse_constant(text, line)
    raise _error(line, f"illegal operand {text!r}")


def _parse_call_arguments(text: str, line: int) -> tuple[Operand, ...]:
    if text == "":
        return ()
    result: list[Operand] = []
    for raw in text.split(","):
        token = raw.strip()
        match = TEMP_ARGUMENT_RE.fullmatch(token)
        if match is None:
            raise _error(line, f"CALL argument is not a TempRef: {token!r}")
        result.append(Operand("temp", int(match.group(1))))
    return tuple(result)


def _parse_result_instruction(
    temp_id: int,
    result_type: str,
    rhs: str,
    line: int,
) -> Instruction:
    match = RESULT_ASSIGN_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "ASSIGN", line, (_parse_operand(match.group(1), line),),
            result=temp_id, result_type=result_type,
        )

    match = RESULT_UNARY_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "UNARY", line, (_parse_operand(match.group(2), line),),
            result=temp_id, result_type=result_type,
            operator=match.group(1),
        )

    match = RESULT_BINARY_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "BINARY", line,
            (
                _parse_operand(match.group(2), line),
                _parse_operand(match.group(3), line),
            ),
            result=temp_id, result_type=result_type,
            operator=match.group(1),
        )

    match = RESULT_COMPARE_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "COMPARE", line,
            (
                _parse_operand(match.group(2), line),
                _parse_operand(match.group(3), line),
            ),
            result=temp_id, result_type=result_type,
            operator=match.group(1),
        )

    match = RESULT_CAST_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "CAST", line, (_parse_operand(match.group(2), line),),
            result=temp_id, result_type=result_type,
            operator=match.group(1),
        )

    match = RESULT_CALL_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "CALL", line,
            _parse_call_arguments(match.group(2), line),
            result=temp_id, result_type=result_type,
            call_target=int(match.group(1)),
        )

    match = RESULT_ARRAY_LOAD_RE.fullmatch(rhs)
    if match is not None:
        return Instruction(
            "ARRAY_LOAD", line,
            (_parse_operand(match.group(2), line),),
            result=temp_id, result_type=result_type,
            array_symbol=int(match.group(1)),
        )

    raise _error(line, f"unknown result instruction {rhs!r}")


def _parse_instruction(raw: str, line: int) -> Instruction:
    match = SYMBOL_ASSIGN_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "ASSIGN", line, (_parse_operand(match.group(2), line),),
            target_symbol=int(match.group(1)),
        )

    match = RESULT_RE.fullmatch(raw)
    if match is not None:
        return _parse_result_instruction(
            int(match.group(1)), match.group(2), match.group(3), line
        )

    match = VOID_CALL_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "CALL", line,
            _parse_call_arguments(match.group(2), line),
            call_target=int(match.group(1)),
        )

    match = JUMP_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "JUMP", line, targets=(int(match.group(1)),)
        )

    match = BRANCH_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "BRANCH", line, (_parse_operand(match.group(1), line),),
            targets=(int(match.group(2)), int(match.group(3))),
        )

    if raw == "RETURN":
        return Instruction("RETURN", line)
    if raw.startswith("RETURN "):
        return Instruction(
            "RETURN", line, (_parse_operand(raw[7:], line),)
        )

    match = ARRAY_ZERO_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "ARRAY_ZERO", line, array_symbol=int(match.group(1))
        )

    match = ARRAY_STORE_RE.fullmatch(raw)
    if match is not None:
        return Instruction(
            "ARRAY_STORE", line,
            (
                _parse_operand(match.group(2), line),
                _parse_operand(match.group(3), line),
            ),
            array_symbol=int(match.group(1)),
        )

    raise _error(line, f"unknown opcode or malformed instruction {raw!r}")


def _add_symbol(
    program: TacProgramModel,
    symbol: SymbolInfo,
    line: int,
) -> None:
    if symbol.symbol_id == 0:
        raise _error(line, "SymbolId 0 is invalid")
    if symbol.symbol_id in program.symbols:
        raise _error(
            line, f"duplicate SymbolId {symbol.symbol_id}"
        )
    program.symbols[symbol.symbol_id] = symbol


def parse_tac(text: str) -> TacProgramModel:
    """Parse and statically validate canonical Printer TAC text."""
    if "\r" in text:
        raise TacParseError("TAC must use LF line endings")
    if text and not text.endswith("\n"):
        raise TacParseError("TAC must end with a newline")

    program = TacProgramModel()
    current_function: Optional[FunctionModel] = None
    current_block: Optional[list[Instruction]] = None
    seen_block = False
    function_names: set[str] = set()

    for line_number, raw_line in enumerate(text.splitlines(), start=1):
        if raw_line == "":
            raise _error(line_number, "blank lines are not canonical")

        global_match = GLOBAL_RE.fullmatch(raw_line)
        if global_match is not None:
            if current_function is not None:
                raise _error(
                    line_number, "GLOBAL inside function definition"
                )
            symbol_id = int(global_match.group(1))
            name = global_match.group(2)
            value_type, array_length = _parse_scalar_type(
                global_match.group(3), line_number
            )
            raw_initializer = global_match.group(4)
            if array_length is not None:
                if raw_initializer != "ZERO":
                    raise _error(
                        line_number,
                        "array global initializer must be ZERO",
                    )
                initializer = 0
            else:
                if raw_initializer == "ZERO":
                    raise _error(
                        line_number,
                        "scalar global cannot use ZERO initializer",
                    )
                constant = _parse_constant(
                    raw_initializer, line_number
                )
                if constant.constant_type != value_type:
                    raise _error(
                        line_number,
                        "global initializer type does not match symbol",
                    )
                initializer = constant.value
            _add_symbol(
                program,
                SymbolInfo(
                    symbol_id, name, "GLOBAL", value_type,
                    array_length=array_length,
                ),
                line_number,
            )
            program.globals.append(
                GlobalDecl(symbol_id, initializer, array_length)
            )
            continue

        begin_match = FUNCTION_BEGIN_RE.fullmatch(raw_line)
        if begin_match is not None:
            if current_function is not None:
                raise _error(
                    line_number, "nested FUNCTION_BEGIN is invalid"
                )
            symbol_id = int(begin_match.group(1))
            name = begin_match.group(2)
            if name in function_names:
                raise _error(
                    line_number,
                    f"duplicate function definition {name!r}",
                )
            function_names.add(name)
            raw_signature = begin_match.group(3)
            if raw_signature == "":
                parameter_types: tuple[str, ...] = ()
            else:
                parts = [part.strip() for part in raw_signature.split(",")]
                if any(part not in SCALAR_TYPES for part in parts):
                    raise _error(
                        line_number,
                        f"unsupported parameter type list {raw_signature!r}",
                    )
                parameter_types = tuple(parts)
            return_type = begin_match.group(4)
            if return_type not in ALL_TYPES:
                raise _error(
                    line_number,
                    f"unknown return type {return_type!r}",
                )
            _add_symbol(
                program,
                SymbolInfo(symbol_id, name, "FUNCTION", return_type),
                line_number,
            )
            current_function = FunctionModel(
                symbol_id, name, parameter_types, return_type
            )
            program.functions[symbol_id] = current_function
            current_block = None
            seen_block = False
            continue

        end_match = FUNCTION_END_RE.fullmatch(raw_line)
        if end_match is not None:
            if current_function is None:
                raise _error(
                    line_number, "FUNCTION_END outside function"
                )
            if int(end_match.group(1)) != current_function.symbol_id:
                raise _error(
                    line_number,
                    "FUNCTION_END SymbolId does not match FUNCTION_BEGIN",
                )
            current_function = None
            current_block = None
            seen_block = False
            continue

        if current_function is None:
            raise _error(
                line_number, f"unrecognized top-level line {raw_line!r}"
            )

        declaration_match = PARAM_LOCAL_RE.fullmatch(raw_line)
        if declaration_match is not None:
            if seen_block:
                raise _error(
                    line_number,
                    "PARAM/LOCAL declarations must precede blocks",
                )
            kind = declaration_match.group(1)
            symbol_id = int(declaration_match.group(2))
            name = declaration_match.group(3)
            value_type, array_length = _parse_scalar_type(
                declaration_match.group(4), line_number
            )
            if kind == "PARAM":
                if array_length is not None:
                    raise _error(
                        line_number, "PARAM cannot be an array"
                    )
                _add_symbol(
                    program,
                    SymbolInfo(
                        symbol_id, name, "PARAMETER", value_type,
                        owner_function=current_function.symbol_id,
                    ),
                    line_number,
                )
                current_function.parameters.append(
                    Parameter(symbol_id, value_type, name)
                )
            else:
                _add_symbol(
                    program,
                    SymbolInfo(
                        symbol_id, name, "LOCAL", value_type,
                        owner_function=current_function.symbol_id,
                        array_length=array_length,
                    ),
                    line_number,
                )
                current_function.locals.append(
                    Local(symbol_id, value_type, name, array_length)
                )
            continue

        block_match = BLOCK_RE.fullmatch(raw_line)
        if block_match is not None:
            seen_block = True
            block_id = int(block_match.group(1))
            if block_id in current_function.blocks:
                raise _error(
                    line_number, f"duplicate BlockId bb{block_id}"
                )
            current_function.block_order.append(block_id)
            current_block = []
            current_function.blocks[block_id] = current_block
            continue

        if raw_line.startswith("    "):
            if current_block is None:
                raise _error(
                    line_number, "instruction outside a basic block"
                )
            current_block.append(
                _parse_instruction(raw_line[4:], line_number)
            )
            continue

        raise _error(
            line_number, f"unrecognized function line {raw_line!r}"
        )

    if current_function is not None:
        raise TacParseError(
            f"function {current_function.name!r} is missing FUNCTION_END"
        )
    for function in program.functions.values():
        _validate_function(program, function)
    return program


def _resolve_operand_type(
    operand: Operand,
    function: FunctionModel,
    program: TacProgramModel,
    line: int,
) -> str:
    if operand.kind == "constant":
        assert operand.constant_type is not None
        return operand.constant_type
    if operand.kind == "symbol":
        symbol = program.symbols.get(operand.value)
        if symbol is None:
            raise _error(
                line, f"operand references unknown SymbolId s{operand.value}"
            )
        if symbol.array_length is not None:
            raise _error(
                line,
                f"array symbol s{operand.value} cannot be a scalar operand",
            )
        if symbol.kind == "GLOBAL":
            return symbol.value_type
        if (
            symbol.kind not in ("PARAMETER", "LOCAL")
            or symbol.owner_function != function.symbol_id
        ):
            raise _error(
                line,
                f"symbol s{operand.value} is not visible in "
                f"function {function.name}",
            )
        return symbol.value_type
    if operand.kind == "temp":
        if operand.value not in function.temp_types:
            raise _error(
                line, f"TempId %t{operand.value} has no definition"
            )
        return function.temp_types[operand.value]
    raise _error(line, f"unsupported operand kind {operand.kind!r}")


def _require_scalar_result(
    instruction: Instruction,
    function: FunctionModel,
    line: int,
) -> tuple[int, str]:
    if instruction.result is None or instruction.result_type is None:
        raise _error(line, "instruction is missing a result Temp")
    if instruction.result_type not in SCALAR_TYPES:
        raise _error(line, "result Temp type must be scalar")
    actual = function.temp_types.get(instruction.result)
    if actual != instruction.result_type:
        raise _error(
            line,
            f"result Temp %t{instruction.result} conflicts with "
            "its definition type",
        )
    return instruction.result, instruction.result_type


def _validate_array_symbol(
    symbol_id: int,
    function: FunctionModel,
    program: TacProgramModel,
    line: int,
    *,
    local_only: bool,
) -> SymbolInfo:
    symbol = program.symbols.get(symbol_id)
    if symbol is None:
        raise _error(line, f"unknown array SymbolId s{symbol_id}")
    if symbol.array_length is None:
        raise _error(line, f"symbol s{symbol_id} is not an array")
    if symbol.value_type not in SCALAR_TYPES:
        raise _error(
            line, f"array s{symbol_id} has invalid element type"
        )
    if local_only:
        if (
            symbol.kind != "LOCAL"
            or symbol.owner_function != function.symbol_id
        ):
            raise _error(
                line,
                f"ARRAY_ZERO target s{symbol_id} is not an owned local array",
            )
    elif symbol.kind == "LOCAL":
        if symbol.owner_function != function.symbol_id:
            raise _error(
                line,
                f"array s{symbol_id} belongs to another function",
            )
    elif symbol.kind != "GLOBAL":
        raise _error(
            line, f"symbol s{symbol_id} cannot be used as an array"
        )
    return symbol


def _validate_instruction(
    instruction: Instruction,
    function: FunctionModel,
    program: TacProgramModel,
) -> None:
    line = instruction.line
    op = instruction.opcode
    operand_types = [
        _resolve_operand_type(item, function, program, line)
        for item in instruction.operands
    ]

    if op == "ASSIGN":
        if instruction.target_symbol is not None:
            symbol = program.symbols.get(instruction.target_symbol)
            if symbol is None:
                raise _error(
                    line,
                    f"ASSIGN target s{instruction.target_symbol} is unknown",
                )
            if symbol.array_length is not None:
                raise _error(
                    line, "array symbol cannot be an ASSIGN target"
                )
            if symbol.kind == "GLOBAL":
                target_type = symbol.value_type
            elif (
                symbol.kind in ("PARAMETER", "LOCAL")
                and symbol.owner_function == function.symbol_id
            ):
                target_type = symbol.value_type
            else:
                raise _error(
                    line,
                    f"ASSIGN target s{symbol.symbol_id} is not visible",
                )
        else:
            _, target_type = _require_scalar_result(
                instruction, function, line
            )
        if len(operand_types) != 1 or operand_types[0] != target_type:
            raise _error(line, "ASSIGN source and target types differ")
        return

    if op == "UNARY":
        _, result_type = _require_scalar_result(
            instruction, function, line
        )
        if len(operand_types) != 1 or instruction.operator not in ("NEG", "NOT"):
            raise _error(line, "malformed UNARY instruction")
        if instruction.operator == "NEG":
            if operand_types[0] not in ("int", "float"):
                raise _error(line, "UNARY NEG operand must be int or float")
            if result_type != operand_types[0]:
                raise _error(line, "UNARY NEG result type mismatch")
        else:
            if operand_types[0] not in SCALAR_TYPES or result_type != "int":
                raise _error(line, "UNARY NOT types are invalid")
        return

    if op == "BINARY":
        _, result_type = _require_scalar_result(
            instruction, function, line
        )
        if (
            len(operand_types) != 2
            or instruction.operator
            not in ("ADD", "SUB", "MUL", "DIV", "MOD")
            or result_type not in ("int", "float")
            or operand_types[0] != result_type
            or operand_types[1] != result_type
        ):
            raise _error(line, "BINARY operand or result types are invalid")
        if instruction.operator == "MOD" and result_type != "int":
            raise _error(line, "BINARY MOD requires int operands")
        return

    if op == "COMPARE":
        _, result_type = _require_scalar_result(
            instruction, function, line
        )
        if (
            result_type != "int"
            or len(operand_types) != 2
            or operand_types[0] not in ("int", "float")
            or operand_types[0] != operand_types[1]
            or instruction.operator
            not in ("EQ", "NE", "LT", "LE", "GT", "GE")
        ):
            raise _error(line, "COMPARE operand or result types are invalid")
        return

    if op == "CAST":
        _, result_type = _require_scalar_result(
            instruction, function, line
        )
        if len(operand_types) != 1 or instruction.operator not in CAST_TYPES:
            raise _error(line, "malformed CAST instruction")
        source_type, target_type = CAST_TYPES[instruction.operator]
        if operand_types[0] != source_type or result_type != target_type:
            raise _error(line, "CAST kind and types do not match")
        return

    if op == "CALL":
        target = program.symbols.get(instruction.call_target or 0)
        if (
            target is None
            or target.kind != "FUNCTION"
            or instruction.call_target not in program.functions
        ):
            raise _error(line, "CALL target is not a defined function")
        callee = program.functions[target.symbol_id]
        if tuple(operand_types) != callee.parameter_types:
            raise _error(line, "CALL argument count or types do not match")
        if any(item.kind != "temp" for item in instruction.operands):
            raise _error(line, "CALL arguments must be TempRefs")
        if target.value_type == "void":
            if instruction.result is not None:
                raise _error(line, "void CALL cannot define a result Temp")
        else:
            if (
                instruction.result is None
                or instruction.result_type != target.value_type
            ):
                raise _error(
                    line, "non-void CALL result type does not match callee"
                )
            _require_scalar_result(instruction, function, line)
        return

    if op == "JUMP":
        if len(instruction.targets) != 1:
            raise _error(line, "malformed JUMP")
        return

    if op == "BRANCH":
        if (
            len(instruction.targets) != 2
            or len(operand_types) != 1
            or operand_types[0] not in SCALAR_TYPES
        ):
            raise _error(line, "BRANCH condition or targets are invalid")
        return

    if op == "RETURN":
        if function.return_type == "void":
            if instruction.operands:
                raise _error(line, "void RETURN must not have a value")
        else:
            if (
                len(operand_types) != 1
                or operand_types[0] != function.return_type
            ):
                raise _error(line, "RETURN value type does not match function")
        return

    if op == "ARRAY_ZERO":
        assert instruction.array_symbol is not None
        _validate_array_symbol(
            instruction.array_symbol,
            function,
            program,
            line,
            local_only=True,
        )
        if instruction.operands or instruction.result is not None:
            raise _error(line, "ARRAY_ZERO has invalid operands or result")
        return

    if op == "ARRAY_LOAD":
        _, result_type = _require_scalar_result(
            instruction, function, line
        )
        assert instruction.array_symbol is not None
        array = _validate_array_symbol(
            instruction.array_symbol,
            function,
            program,
            line,
            local_only=False,
        )
        if result_type != array.value_type:
            raise _error(
                line, "ARRAY_LOAD result type does not match element type"
            )
        if len(operand_types) != 1 or operand_types[0] != "int":
            raise _error(line, "ARRAY_LOAD index must be int")
        return

    if op == "ARRAY_STORE":
        assert instruction.array_symbol is not None
        array = _validate_array_symbol(
            instruction.array_symbol,
            function,
            program,
            line,
            local_only=False,
        )
        if (
            len(operand_types) != 2
            or operand_types[0] != "int"
            or operand_types[1] != array.value_type
        ):
            raise _error(line, "ARRAY_STORE index or value type is invalid")
        if instruction.result is not None:
            raise _error(line, "ARRAY_STORE must not define a result Temp")
        return

    raise _error(line, f"unsupported opcode {op!r}")


def _validate_function(
    program: TacProgramModel,
    function: FunctionModel,
) -> None:
    actual_parameter_types = tuple(
        parameter.value_type for parameter in function.parameters
    )
    if actual_parameter_types != function.parameter_types:
        raise TacParseError(
            f"function {function.name}: PARAM declarations do not match "
            "the function signature"
        )
    if (
        not function.block_order
        or function.block_order != list(range(len(function.block_order)))
    ):
        raise TacParseError(
            f"function {function.name}: block IDs must be dense from bb0"
        )
    if any(not function.blocks[block_id] for block_id in function.block_order):
        raise TacParseError(
            f"function {function.name}: empty basic blocks are invalid"
        )

    definitions: dict[int, list[str]] = {}
    array_load_results: set[int] = set()
    for block_id in function.block_order:
        for instruction in function.blocks[block_id]:
            if instruction.result is not None:
                if instruction.result_type not in SCALAR_TYPES:
                    raise _error(
                        instruction.line,
                        "Temp definition requires a scalar type",
                    )
                definitions.setdefault(instruction.result, []).append(
                    instruction.result_type
                )
                if instruction.opcode == "ARRAY_LOAD":
                    array_load_results.add(instruction.result)

    if definitions:
        highest = max(definitions)
        missing = [
            temp_id
            for temp_id in range(highest + 1)
            if temp_id not in definitions
        ]
        if missing:
            raise TacParseError(
                f"function {function.name}: missing Temp definitions "
                f"before %t{highest}: {missing}"
            )
    for temp_id, types in definitions.items():
        unique_types = set(types)
        if len(unique_types) != 1:
            raise TacParseError(
                f"function {function.name}: TempId %t{temp_id} has "
                "conflicting definition types"
            )
        function.temp_types[temp_id] = next(iter(unique_types))
        if temp_id in array_load_results and len(types) != 1:
            raise TacParseError(
                f"function {function.name}: ARRAY_LOAD result %t{temp_id} "
                "must have exactly one definition"
            )

    predecessors: dict[int, list[int]] = {
        block_id: [] for block_id in function.block_order
    }
    for block_id in function.block_order:
        instructions = function.blocks[block_id]
        terminators = [
            index
            for index, instruction in enumerate(instructions)
            if instruction.opcode in TERMINATORS
        ]
        if len(terminators) != 1 or terminators[0] != len(instructions) - 1:
            raise TacParseError(
                f"function {function.name}: bb{block_id} must end with "
                "exactly one terminator"
            )
        for instruction in instructions:
            _validate_instruction(instruction, function, program)
            for target in instruction.targets:
                if target not in function.blocks:
                    raise _error(
                        instruction.line,
                        f"jump targets missing block bb{target}",
                    )
                predecessors[target].append(block_id)
    if predecessors[0]:
        raise TacParseError(
            f"function {function.name}: entry block bb0 has a predecessor"
        )


def _value_in_range(value_type: str, value: int) -> bool:
    if value_type == "int":
        return MIN_INT64 <= value <= MAX_INT64
    if value_type == "char":
        return 0 <= value <= 255
    if value_type == "float":
        return type(value) is int and 0 <= value <= UINT64_MASK
    return False


def _decode_float(bits: int) -> float:
    return struct.unpack(">d", bits.to_bytes(8, "big"))[0]


def _encode_float(value: float) -> int:
    return struct.unpack(">Q", struct.pack(">d", value))[0]


def _ieee_divide(left: float, right: float) -> float:
    if right != 0.0:
        return left / right
    if left == 0.0 or math.isnan(left):
        return math.nan
    negative = math.copysign(1.0, left) != math.copysign(1.0, right)
    return -math.inf if negative else math.inf


def _checked_int(value: int, code: str = "INTEGER_OVERFLOW") -> int:
    if value < MIN_INT64 or value > MAX_INT64:
        raise _TrapSignal(code)
    return value


def _integer_divide(left: int, right: int) -> int:
    if right == 0:
        raise _TrapSignal("INTEGER_DIVIDE_BY_ZERO")
    if left == MIN_INT64 and right == -1:
        raise _TrapSignal("INTEGER_OVERFLOW")
    quotient = abs(left) // abs(right)
    return -quotient if (left < 0) != (right < 0) else quotient


def _integer_modulo(left: int, right: int) -> int:
    if right == 0:
        raise _TrapSignal("INTEGER_MODULO_BY_ZERO")
    if left == MIN_INT64 and right == -1:
        raise _TrapSignal("INTEGER_OVERFLOW")
    return left - _integer_divide(left, right) * right


def _truth(value_type: str, value: int) -> bool:
    if value_type == "float":
        return _decode_float(value) != 0.0
    return value != 0


def _binary_scalar(
    value_type: str,
    operator: str,
    left: int,
    right: int,
) -> int:
    if value_type == "int":
        if operator == "ADD":
            return _checked_int(left + right)
        if operator == "SUB":
            return _checked_int(left - right)
        if operator == "MUL":
            return _checked_int(left * right)
        if operator == "DIV":
            return _integer_divide(left, right)
        if operator == "MOD":
            return _integer_modulo(left, right)
        raise TacExecutionError(f"unsupported int BINARY op {operator}")

    left_float = _decode_float(left)
    right_float = _decode_float(right)
    if operator == "ADD":
        result = left_float + right_float
    elif operator == "SUB":
        result = left_float - right_float
    elif operator == "MUL":
        result = left_float * right_float
    elif operator == "DIV":
        result = _ieee_divide(left_float, right_float)
    else:
        raise TacExecutionError(f"unsupported float BINARY op {operator}")
    return _encode_float(result)


def _compare_scalar(
    value_type: str,
    operator: str,
    left: int,
    right: int,
) -> int:
    if value_type == "float":
        left_value = _decode_float(left)
        right_value = _decode_float(right)
    else:
        left_value = left
        right_value = right
    if operator == "EQ":
        result = left_value == right_value
    elif operator == "NE":
        result = left_value != right_value
    elif operator == "LT":
        result = left_value < right_value
    elif operator == "LE":
        result = left_value <= right_value
    elif operator == "GT":
        result = left_value > right_value
    elif operator == "GE":
        result = left_value >= right_value
    else:
        raise TacExecutionError(f"unsupported COMPARE op {operator}")
    return 1 if result else 0


def _cast_scalar(kind: str, value: int) -> int:
    if kind == "CHAR_TO_INT":
        return value
    if kind == "CHAR_TO_FLOAT":
        return _encode_float(float(value))
    if kind == "INT_TO_FLOAT":
        return _encode_float(float(value))
    if kind == "INT_TO_CHAR":
        return value & 0xFF
    if kind in ("FLOAT_TO_INT", "FLOAT_TO_CHAR"):
        decoded = _decode_float(value)
        if not math.isfinite(decoded):
            code = (
                "FLOAT_TO_INT_OUT_OF_RANGE"
                if kind == "FLOAT_TO_INT"
                else "FLOAT_TO_CHAR_OUT_OF_RANGE"
            )
            raise _TrapSignal(code)
        truncated = math.trunc(decoded)
        if kind == "FLOAT_TO_INT":
            if not MIN_INT64 <= truncated <= MAX_INT64:
                raise _TrapSignal("FLOAT_TO_INT_OUT_OF_RANGE")
            return int(truncated)
        if not 0 <= truncated <= 255:
            raise _TrapSignal("FLOAT_TO_CHAR_OUT_OF_RANGE")
        return int(truncated)
    raise TacExecutionError(f"unsupported CAST kind {kind}")


class TacTestVm:
    """Test-only canonical TAC executor with explicit call frames."""

    def __init__(
        self,
        program: TacProgramModel,
        *,
        step_limit: int = 100000,
        call_depth_limit: int = 256,
    ):
        if step_limit <= 0 or call_depth_limit <= 0:
            raise TacExecutionError("VM limits must be positive")
        self.program = program
        self.step_limit = step_limit
        self.call_depth_limit = call_depth_limit
        self.steps = 0
        self.globals: dict[int, int] = {}
        self.global_arrays: dict[int, _ArrayStorage] = {}
        self.frames: list[_Frame] = []
        self.completed_frames: list[FrameSnapshot] = []

    @classmethod
    def from_text(
        cls,
        text: str,
        **limits: int,
    ) -> "TacTestVm":
        return cls(parse_tac(text), **limits)

    def _initialize_globals(self) -> None:
        self.globals = {}
        self.global_arrays = {}
        for declaration in self.program.globals:
            symbol = self.program.symbols[declaration.symbol_id]
            if declaration.array_length is not None:
                self.global_arrays[declaration.symbol_id] = _ArrayStorage(
                    symbol.value_type,
                    declaration.array_length,
                    initialized=True,
                    data=[0] * declaration.array_length,
                )
            else:
                self.globals[declaration.symbol_id] = declaration.initializer

    def _make_frame(
        self,
        function: FunctionModel,
        arguments: Iterable[int],
        *,
        return_temp: Optional[int] = None,
    ) -> _Frame:
        argument_list = list(arguments)
        if len(argument_list) != len(function.parameters):
            raise TacExecutionError(
                f"function {function.name}: expected "
                f"{len(function.parameters)} arguments, got "
                f"{len(argument_list)}"
            )
        frame = _Frame(function=function, return_temp=return_temp)
        for parameter, value in zip(function.parameters, argument_list):
            if not _value_in_range(parameter.value_type, value):
                raise TacExecutionError(
                    f"function {function.name}: argument for "
                    f"{parameter.name} is invalid for {parameter.value_type}"
                )
            frame.symbols[parameter.symbol_id] = value
        for local in function.locals:
            if local.array_length is not None:
                frame.arrays[local.symbol_id] = _ArrayStorage(
                    local.value_type, local.array_length
                )
        return frame

    def execute(
        self,
        entry: str = "main",
        arguments: Iterable[int] = (),
    ) -> ExecutionResult:
        self.steps = 0
        self.completed_frames = []
        self._initialize_globals()
        function = self.program.function_by_name(entry)
        self.frames = [self._make_frame(function, arguments)]

        while self.frames:
            frame = self.frames[-1]
            instructions = frame.function.blocks[frame.block_id]
            if frame.pc < 0 or frame.pc >= len(instructions):
                raise TacExecutionError(
                    f"function {frame.function.name}: execution left bb"
                    f"{frame.block_id} without a terminator"
                )
            instruction = instructions[frame.pc]
            if self.steps >= self.step_limit:
                raise TacExecutionError(
                    f"step limit {self.step_limit} exceeded"
                )
            self.steps += 1
            try:
                result = self._execute_instruction(frame, instruction)
            except _TrapSignal as trap:
                raise TacTrap(
                    trap.trap_code,
                    frame.location(instruction),
                    steps=self.steps,
                    snapshot=self.snapshot(),
                ) from None
            if result is not None:
                return result
        raise TacExecutionError("VM stopped without a return value")

    def _execute_instruction(
        self,
        frame: _Frame,
        instruction: Instruction,
    ) -> Optional[ExecutionResult]:
        op = instruction.opcode
        if op == "ASSIGN":
            value = self._read_operand(frame, instruction.operands[0])
            if instruction.target_symbol is not None:
                self._write_symbol(frame, instruction.target_symbol, value)
            else:
                assert instruction.result is not None
                self._write_temp(
                    frame,
                    instruction.result,
                    instruction.result_type or "",
                    value,
                )
            frame.pc += 1
            return None

        if op == "UNARY":
            value_type = self._operand_type(frame, instruction.operands[0])
            value = self._read_operand(frame, instruction.operands[0])
            if instruction.operator == "NEG":
                if value_type == "int":
                    result = _checked_int(-value)
                else:
                    result = value ^ SIGN_BIT64
            else:
                result = 0 if _truth(value_type, value) else 1
            assert instruction.result is not None
            self._write_temp(
                frame,
                instruction.result,
                instruction.result_type or "",
                result,
            )
            frame.pc += 1
            return None

        if op == "BINARY":
            value_type = self._operand_type(frame, instruction.operands[0])
            left = self._read_operand(frame, instruction.operands[0])
            right = self._read_operand(frame, instruction.operands[1])
            result = _binary_scalar(
                value_type,
                instruction.operator or "",
                left,
                right,
            )
            assert instruction.result is not None
            self._write_temp(
                frame,
                instruction.result,
                instruction.result_type or "",
                result,
            )
            frame.pc += 1
            return None

        if op == "COMPARE":
            value_type = self._operand_type(frame, instruction.operands[0])
            left = self._read_operand(frame, instruction.operands[0])
            right = self._read_operand(frame, instruction.operands[1])
            result = _compare_scalar(
                value_type,
                instruction.operator or "",
                left,
                right,
            )
            assert instruction.result is not None
            self._write_temp(frame, instruction.result, "int", result)
            frame.pc += 1
            return None

        if op == "CAST":
            value = self._read_operand(frame, instruction.operands[0])
            result = _cast_scalar(instruction.operator or "", value)
            assert instruction.result is not None
            self._write_temp(
                frame,
                instruction.result,
                instruction.result_type or "",
                result,
            )
            frame.pc += 1
            return None

        if op == "JUMP":
            frame.block_id = instruction.targets[0]
            frame.pc = 0
            return None

        if op == "BRANCH":
            value_type = self._operand_type(frame, instruction.operands[0])
            value = self._read_operand(frame, instruction.operands[0])
            frame.block_id = (
                instruction.targets[0]
                if _truth(value_type, value)
                else instruction.targets[1]
            )
            frame.pc = 0
            return None

        if op == "CALL":
            self._execute_call(frame, instruction)
            return None

        if op == "RETURN":
            return self._execute_return(frame, instruction)

        if op == "ARRAY_ZERO":
            assert instruction.array_symbol is not None
            array = self._local_array(frame, instruction.array_symbol)
            array.data = [0] * array.length
            array.initialized = True
            frame.pc += 1
            return None

        if op == "ARRAY_LOAD":
            assert instruction.array_symbol is not None
            assert instruction.result is not None
            index_type = self._operand_type(frame, instruction.operands[0])
            if index_type != "int":
                raise TacExecutionError("ARRAY_LOAD index is not int")
            index = self._read_operand(frame, instruction.operands[0])
            array = self._array_for_access(
                frame,
                instruction.array_symbol,
                index,
            )
            assert array.data is not None
            value = array.data[index]
            self._write_temp(
                frame,
                instruction.result,
                instruction.result_type or "",
                value,
            )
            frame.pc += 1
            return None

        if op == "ARRAY_STORE":
            assert instruction.array_symbol is not None
            index_type = self._operand_type(frame, instruction.operands[0])
            if index_type != "int":
                raise TacExecutionError("ARRAY_STORE index is not int")
            index = self._read_operand(frame, instruction.operands[0])
            array = self._array_for_access(
                frame,
                instruction.array_symbol,
                index,
            )
            value = self._read_operand(frame, instruction.operands[1])
            assert array.data is not None
            array.data[index] = value
            frame.pc += 1
            return None

        raise TacExecutionError(f"unsupported opcode {op!r}")

    def _execute_call(
        self,
        frame: _Frame,
        instruction: Instruction,
    ) -> None:
        if len(self.frames) >= self.call_depth_limit:
            raise TacExecutionError(
                f"call depth limit {self.call_depth_limit} exceeded"
            )
        arguments = [
            self._read_operand(frame, operand)
            for operand in instruction.operands
        ]
        assert instruction.call_target is not None
        callee = self.program.functions[instruction.call_target]
        frame.pc += 1
        self.frames.append(
            self._make_frame(
                callee,
                arguments,
                return_temp=instruction.result,
            )
        )

    def _execute_return(
        self,
        frame: _Frame,
        instruction: Instruction,
    ) -> Optional[ExecutionResult]:
        if frame.function.return_type == "void":
            return_value: Optional[int] = None
        else:
            return_value = self._read_operand(frame, instruction.operands[0])

        completed = self._snapshot_frame(frame, active=False)
        self.completed_frames.append(completed)
        child = self.frames.pop()

        if self.frames:
            parent = self.frames[-1]
            if frame.function.return_type != "void":
                if child.return_temp is None or return_value is None:
                    raise TacExecutionError(
                        "non-void call is missing its result Temp"
                    )
                result_type = self.program.symbols[
                    child.function.symbol_id
                ].value_type
                self._write_temp(
                    parent,
                    child.return_temp,
                    result_type,
                    return_value,
                )
            elif child.return_temp is not None:
                raise TacExecutionError(
                    "void call unexpectedly requested a result Temp"
                )
            return None

        return ExecutionResult(
            status="returned",
            return_value=return_value,
            steps=self.steps,
            snapshot=self.snapshot(),
        )

    def _operand_type(self, frame: _Frame, operand: Operand) -> str:
        if operand.kind == "constant":
            assert operand.constant_type is not None
            return operand.constant_type
        if operand.kind == "symbol":
            symbol = self.program.symbols[operand.value]
            return symbol.value_type
        if operand.kind == "temp":
            return frame.function.temp_types[operand.value]
        raise TacExecutionError(f"unsupported operand kind {operand.kind}")

    def _read_operand(self, frame: _Frame, operand: Operand) -> int:
        if operand.kind == "constant":
            return operand.value
        if operand.kind == "temp":
            if operand.value not in frame.temps:
                raise TacExecutionError(
                    f"function {frame.function.name}: TempId "
                    f"%t{operand.value} used before definition"
                )
            return frame.temps[operand.value]
        if operand.kind == "symbol":
            symbol = self.program.symbols[operand.value]
            if symbol.kind == "GLOBAL":
                if operand.value not in self.globals:
                    raise TacExecutionError(
                        f"global symbol s{operand.value} is not a scalar"
                    )
                return self.globals[operand.value]
            if operand.value not in frame.symbols:
                raise TacExecutionError(
                    f"function {frame.function.name}: symbol "
                    f"s{operand.value} read before assignment"
                )
            return frame.symbols[operand.value]
        raise TacExecutionError(f"unsupported operand kind {operand.kind}")

    def _write_symbol(self, frame: _Frame, symbol_id: int, value: int) -> None:
        symbol = self.program.symbols[symbol_id]
        if not _value_in_range(symbol.value_type, value):
            raise TacExecutionError(
                f"value is out of range for {symbol.value_type}"
            )
        if symbol.kind == "GLOBAL":
            self.globals[symbol_id] = value
        else:
            frame.symbols[symbol_id] = value

    def _write_temp(
        self,
        frame: _Frame,
        temp_id: int,
        value_type: str,
        value: int,
    ) -> None:
        if frame.function.temp_types.get(temp_id) != value_type:
            raise TacExecutionError(
                f"function {frame.function.name}: TempId %t{temp_id} "
                "definition type mismatch"
            )
        if not _value_in_range(value_type, value):
            raise TacExecutionError(
                f"value is out of range for TempId %t{temp_id}"
            )
        frame.temps[temp_id] = value

    def _local_array(self, frame: _Frame, symbol_id: int) -> _ArrayStorage:
        if symbol_id not in frame.arrays:
            raise TacExecutionError(
                f"function {frame.function.name}: ARRAY_ZERO target "
                f"s{symbol_id} is not an owned local array"
            )
        return frame.arrays[symbol_id]

    def _array_for_access(
        self,
        frame: _Frame,
        symbol_id: int,
        index: int,
    ) -> _ArrayStorage:
        symbol = self.program.symbols[symbol_id]
        if symbol.kind == "GLOBAL":
            array = self.global_arrays.get(symbol_id)
        else:
            array = frame.arrays.get(symbol_id)
        if array is None:
            raise TacExecutionError(
                f"function {frame.function.name}: array s{symbol_id} "
                "is not accessible from this frame"
            )
        if index < 0 or index >= array.length:
            raise _TrapSignal("ARRAY_INDEX_OUT_OF_BOUNDS")
        if not array.initialized or array.data is None:
            raise TacExecutionError(
                f"function {frame.function.name}: local array "
                f"s{symbol_id} used before ARRAY_ZERO"
            )
        return array

    def _snapshot_frame(
        self,
        frame: _Frame,
        *,
        active: bool,
    ) -> FrameSnapshot:
        arrays = {
            symbol_id: ArraySnapshot(
                array.element_type,
                array.length,
                array.initialized,
                tuple(array.data) if array.data is not None else None,
            )
            for symbol_id, array in frame.arrays.items()
        }
        return FrameSnapshot(
            function_symbol=frame.function.symbol_id,
            function_name=frame.function.name,
            block_id=frame.block_id,
            instruction_index=frame.pc,
            active=active,
            symbols=dict(frame.symbols),
            temps=dict(frame.temps),
            arrays=arrays,
        )

    def snapshot(self) -> VmSnapshot:
        global_arrays = {
            symbol_id: ArraySnapshot(
                array.element_type,
                array.length,
                array.initialized,
                tuple(array.data) if array.data is not None else None,
            )
            for symbol_id, array in self.global_arrays.items()
        }
        frames = tuple(
            [
                *self.completed_frames,
                *[
                    self._snapshot_frame(frame, active=True)
                    for frame in self.frames
                ],
            ]
        )
        return VmSnapshot(
            steps=self.steps,
            globals=dict(self.globals),
            global_arrays=global_arrays,
            frames=frames,
        )


def run_tac(
    text: str,
    *,
    entry: str = "main",
    arguments: Iterable[int] = (),
    step_limit: int = 100000,
    call_depth_limit: int = 256,
) -> ExecutionResult:
    vm = TacTestVm.from_text(
        text,
        step_limit=step_limit,
        call_depth_limit=call_depth_limit,
    )
    return vm.execute(entry=entry, arguments=arguments)
