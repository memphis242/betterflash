"""Emit native scheduling arithmetic from the server's bounded numeric function."""

import ast
from pathlib import Path
import sys

OPERATORS = {ast.Add: "+", ast.Sub: "-", ast.Mult: "*", ast.Div: "/", ast.Eq: "==",
             ast.NotEq: "!=", ast.GtE: ">=", ast.LtE: "<=", ast.Or: "||"}


def expression(node):
    match node:
        case ast.Name(id=name):
            return name
        case ast.Constant(value=value) if type(value) in (int, float, bool):
            return str(value).lower()
        case ast.BinOp(left, op, right) | ast.Compare(left, [op], [right]):
            return f"({expression(left)} {OPERATORS[type(op)]} {expression(right)})"
        case ast.BoolOp(op, values):
            return "(" + f" {OPERATORS[type(op)]} ".join(map(expression, values)) + ")"
        case ast.Call(ast.Name(id=name), args, []) if name in ("min", "max", "floor"):
            return f"std::{name}({', '.join(map(expression, args))})"
        case ast.IfExp(test, yes, no):
            return f"({expression(test)} ? {expression(yes)} : {expression(no)})"
        case _:
            raise ValueError(f"Unsupported scheduling expression: {ast.dump(node)}")


def block(nodes, indent="    "):
    for node in nodes:
        match node:
            case ast.Assign([ast.Name(id=name)], value):
                yield f"{indent}{name} = {expression(value)};"
            case ast.If(test, yes, no):
                yield f"{indent}if ({expression(test)}) {{"
                yield from block(yes, indent + "    ")
                if no:
                    yield indent + "} else {"
                    yield from block(no, indent + "    ")
                yield indent + "}"
            case ast.Return(ast.Tuple([days, difficulty, seconds, daily])):
                yield (f"{indent}return {{{expression(days)}, {expression(difficulty)}, "
                       f"std::chrono::seconds{{static_cast<int>({expression(seconds)})}}, {expression(daily)}}};")
            case _:
                raise ValueError(f"Unsupported scheduling statement: {ast.dump(node)}")


source = ast.parse(Path(sys.argv[1]).read_text())
function, = [f for f in source.body if isinstance(f, ast.FunctionDef) and f.name == "schedule"]
params = ", ".join(f"const auto {arg.arg}" for arg in function.args.args)
locals_ = sorted({n.id for n in ast.walk(function) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)})
lines = [f"static ReviewResult adaptive({params}) {{"]
lines.extend(f"    double {name}{{}};" for name in locals_)
lines.extend(block(function.body))
Path(sys.argv[2]).write_text("\n".join([*lines, "}", ""]))
