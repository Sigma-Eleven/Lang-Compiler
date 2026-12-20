"""Test-only structural validator and small executor for Lang TAC.

This module is not part of the compiler executable. It validates the textual
IR emitted by --emit-ir and can execute numeric/string/boolean TAC programs
that do not contain unsupported object-related nodes.
"""

import json
import math
import re


class ValidationError(Exception):
    pass


LABEL_RE = re.compile(r"^(L\d+):$")
GOTO_RE = re.compile(r"^GOTO (L\d+)$")
IF_FALSE_RE = re.compile(r"^IF_FALSE (.+?) GOTO (L\d+)$")
EVAL_RE = re.compile(r"^EVAL (.+)$")
LOOP_RE = re.compile(
    r"^([A-Za-z_][A-Za-z0-9_]*) = LOOP_(TEST|VALUE) "
    r"(\S+) (\S+) (\S+) (\S+)$"
)
ASSIGN_RE = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*) = (.+)$")
TEMP_RE = re.compile(r"\bt\d+\b")
INT_RE = re.compile(r"^[+-]?\d+$")
FLOAT_RE = re.compile(
    r"^[+-]?(?:(?:\d+\.\d*|\d*\.\d+)(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)$"
)
MAX_LOOP_ITERATIONS = 100000
MIN_SAFE_LOOP_INTEGER = -(1 << 53)
MAX_SAFE_LOOP_INTEGER = (1 << 53) - 1
MIN_INTEGER = -(1 << 63)
MAX_INTEGER = (1 << 63) - 1
MATH_FMA_REQUIRED = (
    "TAC floating-point loop validation requires Python 3.13+ with math.fma"
)


def _split_binary(rhs):
    """Split a generated binary instruction without looking inside strings."""
    operators = ("==", "!=", "<=", ">=", "&&", "||",
                 "+", "-", "*", "/", "%", "<", ">")
    in_string = False
    escaped = False
    for index, char in enumerate(rhs):
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            continue
        if char != " ":
            continue
        for op in operators:
            marker = " " + op + " "
            if rhs.startswith(marker, index):
                lhs = rhs[:index]
                right = rhs[index + len(marker):]
                if lhs and right:
                    return lhs, op, right
    return None


def _referenced_temps(operand):
    """Return temporary names outside quoted string literals."""
    outside = []
    in_string = False
    escaped = False
    for char in operand:
        if in_string:
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == '"':
                in_string = False
            continue
        if char == '"':
            in_string = True
            continue
        outside.append(char)
    return TEMP_RE.findall("".join(outside))


def _decode(raw):
    match = LABEL_RE.fullmatch(raw)
    if match:
        return ("label", match.group(1))
    match = GOTO_RE.fullmatch(raw)
    if match:
        return ("goto", match.group(1))
    match = IF_FALSE_RE.fullmatch(raw)
    if match:
        return ("if_false", match.group(1), match.group(2))
    match = EVAL_RE.fullmatch(raw)
    if match:
        return ("eval", match.group(1))
    match = LOOP_RE.fullmatch(raw)
    if match:
        result, kind, start, end, step, index = match.groups()
        return ("loop_" + kind.lower(), result, start, end, step, index)
    match = ASSIGN_RE.fullmatch(raw)
    if not match:
        raise ValidationError("unrecognized TAC instruction: " + raw)
    result, rhs = match.groups()
    binary = _split_binary(rhs)
    if binary:
        lhs, op, right = binary
        return ("binary", result, lhs, op, right)
    if rhs.startswith("!") and len(rhs) > 1:
        return ("unary", result, "!", rhs[1:])
    if rhs.startswith("-") and not INT_RE.fullmatch(rhs) and not FLOAT_RE.fullmatch(rhs):
        return ("unary", result, "-", rhs[1:])
    return ("assign", result, rhs)


def validate_ir(instructions):
    decoded = []
    labels = {}
    defined_temps = set()
    targets = []

    for index, raw in enumerate(instructions):
        instruction = _decode(raw)
        decoded.append(instruction)
        kind = instruction[0]
        if kind == "label":
            label = instruction[1]
            if label in labels:
                raise ValidationError("duplicate label " + label)
            labels[label] = index
            continue
        if kind == "goto":
            targets.append(instruction[1])
            continue
        if kind == "if_false":
            targets.append(instruction[2])
        elif kind == "eval":
            pass
        if kind == "binary":
            operands = [instruction[2], instruction[4]]
        elif kind == "unary":
            operands = [instruction[3]]
        elif kind == "assign":
            operands = [instruction[2]]
        elif kind == "if_false":
            operands = [instruction[1]]
        elif kind == "eval":
            operands = [instruction[1]]
        elif kind in ("loop_test", "loop_value"):
            operands = list(instruction[2:6])
        else:
            operands = []
        for operand in operands:
            for temp in _referenced_temps(operand):
                if temp not in defined_temps:
                    raise ValidationError("temporary used before definition: " + temp)

        if kind in ("assign", "binary", "unary", "loop_test", "loop_value"):
            result = instruction[1]
            if TEMP_RE.fullmatch(result):
                defined_temps.add(result)

    for target in targets:
        if target not in labels:
            raise ValidationError("jump target does not exist: " + target)
    return decoded


def _literal_or_value(text, env):
    text = text.strip()
    if text == "true":
        return True
    if text == "false":
        return False
    if text.startswith('"') and text.endswith('"'):
        return json.loads(text)
    if INT_RE.fullmatch(text):
        value = int(text)
        if value < MIN_INTEGER or value > MAX_INTEGER:
            raise ValidationError("integer literal out of range: " + text)
        return value
    if FLOAT_RE.fullmatch(text):
        value = float(text)
        if not math.isfinite(value):
            raise ValidationError("floating-point literal out of range: " + text)
        return value
    if text not in env:
        raise ValidationError("undefined operand: " + text)
    return env[text]


def _truthy(value):
    if isinstance(value, str):
        return len(value) != 0
    return bool(value)


def _checked_integer(value):
    if value < MIN_INTEGER or value > MAX_INTEGER:
        raise ValidationError("Integer overflow")
    return value


def _lang_to_int(value):
    if type(value) is int:
        return value
    if type(value) is float:
        if (not math.isfinite(value) or value < float(MIN_INTEGER)
                or value >= float(1 << 63)):
            raise ValidationError("Cannot convert number to integer")
        return int(value)
    if type(value) is bool:
        return 1 if value else 0
    if type(value) is str:
        match = re.match(r"^[ \t\r\n\f\v]*([+-]?\d+)", value)
        if not match:
            return 0
        parsed = int(match.group(1))
        if parsed < MIN_INTEGER or parsed > MAX_INTEGER:
            return 0
        return parsed
    return 0


def _lang_to_num(value):
    if type(value) in (int, float):
        try:
            return float(value)
        except OverflowError:
            return math.inf if value > 0 else -math.inf
    if type(value) is bool:
        return 1.0 if value else 0.0
    if type(value) is str:
        text = value.lstrip(" \t\r\n\f\v")
        sign = 1.0
        if text.startswith(("+", "-")):
            if text[0] == "-":
                sign = -1.0
            text = text[1:]

        lowered = text.lower()
        if lowered.startswith("inf"):
            return sign * math.inf
        if lowered.startswith("nan"):
            return math.copysign(math.nan, sign)

        hex_match = re.match(
            r"0[xX](?:[0-9A-Fa-f]+(?:\.[0-9A-Fa-f]*)?|\.[0-9A-Fa-f]+)"
            r"(?:[pP][+-]?\d+)?",
            text,
        )
        if hex_match:
            try:
                parsed = float.fromhex(hex_match.group(0))
            except (OverflowError, ValueError):
                return 0.0
            return sign * parsed if math.isfinite(parsed) else 0.0

        decimal_match = re.match(
            r"(?:(?:\d+(?:\.\d*)?)|(?:\.\d+))(?:[eE][+-]?\d+)?",
            text,
        )
        if not decimal_match:
            return 0.0
        try:
            parsed = float(decimal_match.group(0))
        except ValueError:
            return 0.0
        return sign * parsed if math.isfinite(parsed) else 0.0
    return 0.0


def _lang_to_str(value):
    if type(value) is str:
        return value
    if type(value) is bool:
        return "true" if value else "false"
    if type(value) is int:
        return str(value)
    if type(value) is float:
        return format(value, ".6f")
    return ""


def _is_numeric(value):
    return type(value) in (int, float)


def _equal(lhs, rhs):
    if _is_numeric(lhs) and _is_numeric(rhs):
        if type(lhs) is int and type(rhs) is int:
            return lhs == rhs
        return float(lhs) == float(rhs)
    if type(lhs) is str and type(rhs) is str:
        return lhs == rhs
    if type(lhs) is bool and type(rhs) is bool:
        return lhs == rhs
    return False


def _binary(lhs, op, rhs):
    if op == "+":
        if type(lhs) is str or type(rhs) is str:
            return _lang_to_str(lhs) + _lang_to_str(rhs)
        if type(lhs) is int and type(rhs) is int:
            return _checked_integer(lhs + rhs)
        return _lang_to_num(lhs) + _lang_to_num(rhs)
    if op == "-":
        if type(lhs) is int and type(rhs) is int:
            return _checked_integer(lhs - rhs)
        return _lang_to_num(lhs) - _lang_to_num(rhs)
    if op == "*":
        if type(lhs) is int and type(rhs) is int:
            return _checked_integer(lhs * rhs)
        return _lang_to_num(lhs) * _lang_to_num(rhs)
    if op == "/":
        left = _lang_to_num(lhs)
        right = _lang_to_num(rhs)
        if right == 0.0:
            raise ValidationError("division by zero")
        return left / right
    if op == "%":
        left = _lang_to_int(lhs)
        right = _lang_to_int(rhs)
        if right == 0:
            raise ValidationError("modulo by zero")
        if left == MIN_INTEGER and right == -1:
            raise ValidationError("Integer overflow")
        remainder = abs(left) % abs(right)
        if left < 0:
            remainder = -remainder
        if type(lhs) is int and type(rhs) is int:
            return remainder
        return float(remainder)
    if op == "==":
        return _equal(lhs, rhs)
    if op == "!=":
        return not _equal(lhs, rhs)
    if op == "<":
        if type(lhs) is int and type(rhs) is int:
            return lhs < rhs
        return _lang_to_num(lhs) < _lang_to_num(rhs)
    if op == ">":
        if type(lhs) is int and type(rhs) is int:
            return lhs > rhs
        return _lang_to_num(lhs) > _lang_to_num(rhs)
    if op == "<=":
        if type(lhs) is int and type(rhs) is int:
            return lhs <= rhs
        return _lang_to_num(lhs) <= _lang_to_num(rhs)
    if op == ">=":
        if type(lhs) is int and type(rhs) is int:
            return lhs >= rhs
        return _lang_to_num(lhs) >= _lang_to_num(rhs)
    if op == "&&":
        return _truthy(lhs) and _truthy(rhs)
    if op == "||":
        return _truthy(lhs) or _truthy(rhs)
    raise ValidationError("unknown binary operator: " + op)


def _loop_plan(start, end, step):
    values = (start, end, step)
    if any(type(value) not in (int, float) for value in values):
        raise ValidationError("Loop parameters must be numeric")

    if all(type(value) is int for value in values):
        if any(value < MIN_SAFE_LOOP_INTEGER or value > MAX_SAFE_LOOP_INTEGER
               for value in values):
            raise ValidationError("Loop integer parameter is out of range")
        if step == 0:
            raise ValidationError("Loop step must not be zero")
        return True, start, end, step

    try:
        start_float, end_float, step_float = (float(value) for value in values)
    except OverflowError:
        raise ValidationError("Loop parameters must be finite numbers")
    if not all(math.isfinite(value) for value in (start_float, end_float, step_float)):
        raise ValidationError("Loop parameters must be finite numbers")
    if step_float == 0.0:
        raise ValidationError("Loop step must not be zero")
    return False, start_float, end_float, step_float


def _loop_candidate(is_integer, start, step, index):
    if is_integer:
        return start + index * step
    fma = getattr(math, "fma", None)
    if fma is None:
        raise ValidationError(MATH_FMA_REQUIRED)
    try:
        candidate = fma(float(index), step, start)
    except OverflowError:
        raise ValidationError("Loop iteration value is not finite")
    if not math.isfinite(candidate):
        raise ValidationError("Loop iteration value is not finite")
    return candidate


def _loop_has_next(start, end, step, index):
    if type(index) is not int or index < 0:
        raise ValidationError("Loop index must be a non-negative integer")
    is_integer, start_v, end_v, step_v = _loop_plan(start, end, step)
    candidate = _loop_candidate(is_integer, start_v, step_v, index)
    if is_integer and not (MIN_SAFE_LOOP_INTEGER <= candidate <= MAX_SAFE_LOOP_INTEGER):
        return False

    if index > 0:
        previous = _loop_candidate(is_integer, start_v, step_v, index - 1)
        if ((step_v > 0 and candidate <= previous) or
                (step_v < 0 and candidate >= previous)):
            raise ValidationError("Loop iteration made no progress")

    inside = candidate <= end_v if step_v > 0 else candidate >= end_v
    if inside and index >= MAX_LOOP_ITERATIONS:
        raise ValidationError("Loop iteration limit exceeded")
    return inside


def _loop_value(start, end, step, index):
    if type(index) is not int or index < 0:
        raise ValidationError("Loop index must be a non-negative integer")
    is_integer, start_v, end_v, step_v = _loop_plan(start, end, step)
    candidate = _loop_candidate(is_integer, start_v, step_v, index)
    if is_integer and not (MIN_SAFE_LOOP_INTEGER <= candidate <= MAX_SAFE_LOOP_INTEGER):
        raise ValidationError("Loop integer parameter is out of range")
    return candidate


def execute_ir(instructions, max_steps=10000000):
    validate_ir(instructions)
    decoded = [_decode(raw) for raw in instructions]
    labels = {
        instruction[1]: index
        for index, instruction in enumerate(decoded)
        if instruction[0] == "label"
    }
    env = {}
    pc = 0
    steps = 0
    while pc < len(decoded):
        steps += 1
        if steps > max_steps:
            raise ValidationError("TAC execution exceeded step limit")
        instruction = decoded[pc]
        kind = instruction[0]
        if kind == "label":
            pc += 1
        elif kind == "goto":
            pc = labels[instruction[1]]
        elif kind == "if_false":
            operand = _literal_or_value(instruction[1], env)
            pc = pc + 1 if _truthy(operand) else labels[instruction[2]]
        elif kind == "eval":
            _literal_or_value(instruction[1], env)
            pc += 1
        elif kind == "loop_test":
            _, result, start_text, end_text, step_text, index_text = instruction
            start = _literal_or_value(start_text, env)
            end = _literal_or_value(end_text, env)
            step = _literal_or_value(step_text, env)
            index = _literal_or_value(index_text, env)
            env[result] = _loop_has_next(start, end, step, index)
            pc += 1
        elif kind == "loop_value":
            _, result, start_text, end_text, step_text, index_text = instruction
            start = _literal_or_value(start_text, env)
            end = _literal_or_value(end_text, env)
            step = _literal_or_value(step_text, env)
            index = _literal_or_value(index_text, env)
            env[result] = _loop_value(start, end, step, index)
            pc += 1
        elif kind == "assign":
            env[instruction[1]] = _literal_or_value(instruction[2], env)
            pc += 1
        elif kind == "unary":
            _, result, op, rhs_text = instruction
            rhs = _literal_or_value(rhs_text, env)
            if op == "!":
                env[result] = not _truthy(rhs)
            elif type(rhs) is int:
                env[result] = _checked_integer(-rhs)
            else:
                env[result] = -_lang_to_num(rhs)
            pc += 1
        elif kind == "binary":
            _, result, lhs_text, op, rhs_text = instruction
            lhs = _literal_or_value(lhs_text, env)
            rhs = _literal_or_value(rhs_text, env)
            env[result] = _binary(lhs, op, rhs)
            pc += 1
        else:
            raise ValidationError("unsupported decoded instruction: " + kind)
    return env
