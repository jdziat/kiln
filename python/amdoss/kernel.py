# SPDX-License-Identifier: MIT
"""Zero-dependency Python @amdoss.kernel JIT decorator lowering Python AST
directly into libamdoss_ir cleanroom .amdoss.k kernels for GFX11 GPU & AIE2P NPU."""

from __future__ import annotations

import ast
import inspect
import math
import textwrap
from dataclasses import dataclass
from typing import Any, Callable, Dict, Optional, Tuple, Union


class _Dim3Stub:
    """Compile-time sentinel for GPU/NPU built-in coordinate triples (.x, .y, .z)."""

    x: int = 0
    y: int = 0
    z: int = 0


workgroup_id = _Dim3Stub()
lane_id = _Dim3Stub()
workgroup_size = _Dim3Stub()


class _ScalarType:
    def __init__(self, name: str) -> None:
        self.name = name

    def __repr__(self) -> str:
        return self.name


u8 = _ScalarType("u8")
i8 = _ScalarType("i8")
i32 = _ScalarType("i32")
u32 = _ScalarType("u32")
u64 = _ScalarType("u64")
f16 = _ScalarType("f16")
bf16 = _ScalarType("bf16")
f32 = _ScalarType("f32")
f32x4 = _ScalarType("f32x4")
u32x4 = _ScalarType("u32x4")
f32x8 = _ScalarType("f32x8")
f16x16 = _ScalarType("f16x16")

_SCALAR_MAP = {
    "u8": "u8",
    "i8": "i8",
    "i32": "i32",
    "u32": "u32",
    "u64": "u64",
    "f16": "f16",
    "bf16": "bf16",
    "f32": "f32",
    "bool": "bool",
    "f32x4": "f32x4",
    "u32x4": "u32x4",
    "f32x8": "f32x8",
    "f16x16": "f16x16",
    "int": "i32",
    "float": "f32",
}

_BUILTIN_SENTINELS = frozenset({
    "workgroup_id",
    "lane_id",
    "workgroup_size",
    "Global",
    "ConstGlobal",
    "Uniform",
    "Lane",
    "shared",
    "unroll",
    "uniform_range",
    "range",
    "barrier",
    "npu_matvec_bf16",
})


def shared(elem_type: Any, count: int) -> Any:
    """Compile-time sentinel for declaring LDS shared memory inside @amdoss.kernel."""
    raise RuntimeError("shared() may only be called inside an @amdoss.kernel function")


def uniform_range(*args: Any) -> Any:
    """Compile-time sentinel for uniform wave-convergent loops inside @amdoss.kernel."""
    raise RuntimeError("uniform_range() may only be called inside an @amdoss.kernel function")


def barrier() -> None:
    """Compile-time sentinel for workgroup LDS barrier inside @amdoss.kernel."""
    raise RuntimeError("barrier() may only be called inside an @amdoss.kernel function")


def unroll(factor: int, iterable: Any) -> Any:
    """Compile-time sentinel for unrolled uniform loops inside @amdoss.kernel."""
    raise RuntimeError("unroll() may only be called inside an @amdoss.kernel function")


@dataclass(frozen=True)
class _ParamSpec:
    kind: str  # "global", "const_global", "uniform"
    elem_type: str
    buf_elems: int = 0
    tile_elems: int = 0
    fifo_depth: int = 0

    def to_dsl(self, name: str) -> str:
        if self.kind == "uniform":
            return f"uniform {self.elem_type} {name}"
        qual = "global const" if self.kind == "const_global" else "global"
        shape = ""
        if self.buf_elems > 0:
            if self.fifo_depth > 0:
                shape = f"[{self.buf_elems} : tile {self.tile_elems} : depth {self.fifo_depth}]"
            else:
                shape = f"[{self.buf_elems} : tile {self.tile_elems}]"
        return f"{qual} {self.elem_type}* {name}{shape}"


class _GlobalFactory:
    def __init__(self, is_const: bool) -> None:
        self._const = is_const

    def __getitem__(self, item: Any) -> _ParamSpec:
        kind = "const_global" if self._const else "global"
        if isinstance(item, tuple):
            et = _resolve_type_obj(item[0])
            buf = int(item[1]) if len(item) >= 2 else 0
            tile = int(item[2]) if len(item) >= 3 else buf
            depth = int(item[3]) if len(item) >= 4 else 0
            return _ParamSpec(kind, et, buf, tile, depth)
        return _ParamSpec(kind, _resolve_type_obj(item))


class _UniformFactory:
    def __getitem__(self, item: Any) -> _ParamSpec:
        return _ParamSpec("uniform", _resolve_type_obj(item))


class _ScopeAnnot:
    def __init__(self, scope: str) -> None:
        self.scope = scope

    def __getitem__(self, item: Any) -> Tuple[str, str]:
        return (self.scope, _resolve_type_obj(item))


Global = _GlobalFactory(is_const=False)
ConstGlobal = _GlobalFactory(is_const=True)
Uniform = _UniformFactory()
Lane = _ScopeAnnot("lane")


def _resolve_type_obj(obj: Any) -> str:
    if isinstance(obj, _ScalarType):
        return obj.name
    if isinstance(obj, str) and obj in _SCALAR_MAP:
        return _SCALAR_MAP[obj]
    if obj is int:
        return "i32"
    if obj is float:
        return "f32"
    if obj is bool:
        return "bool"
    raise TypeError(f"unsupported kernel type annotation: {obj!r}")


def _resolve_ast_type(node: ast.AST, env: Dict[str, Any]) -> str:
    if isinstance(node, ast.Name):
        if node.id in _SCALAR_MAP:
            return _SCALAR_MAP[node.id]
        if node.id in env:
            return _resolve_type_obj(env[node.id])
    raise TypeError(f"unsupported type expression: {ast.dump(node)}")


def _eval_annotation(node: ast.AST, env: Dict[str, Any]) -> Any:
    """Safely evaluate kernel type annotations from AST without eval()."""
    local_ns: Dict[str, Any] = {
        "Global": Global,
        "ConstGlobal": ConstGlobal,
        "Uniform": Uniform,
        "Lane": Lane,
        "u8": u8,
        "i8": i8,
        "i32": i32,
        "u32": u32,
        "u64": u64,
        "f16": f16,
        "bf16": bf16,
        "f32": f32,
        "f32x4": f32x4,
        "u32x4": u32x4,
        "f32x8": f32x8,
        "f16x16": f16x16,
        "int": int,
        "float": float,
        "bool": bool,
    }
    local_ns.update(env)

    def _walk(n: ast.AST) -> Any:
        if isinstance(n, ast.Constant):
            return n.value
        if isinstance(n, ast.Name):
            if n.id in local_ns:
                return local_ns[n.id]
            raise NameError(f"unknown kernel annotation name: {n.id}")
        if isinstance(n, ast.Attribute):
            return getattr(_walk(n.value), n.attr)
        if isinstance(n, ast.Tuple):
            return tuple(_walk(e) for e in n.elts)
        if isinstance(n, ast.Subscript):
            return _walk(n.value)[_walk(n.slice)]
        raise TypeError(f"unsupported kernel annotation expression: {ast.dump(n)}")

    return _walk(node)


class _AstToDsl:
    """Lower a restricted Python function AST into cleanroom .amdoss.k DSL."""

    def __init__(
        self,
        func: Callable[..., Any],
        workgroup: Tuple[int, int, int],
        env: Dict[str, Any],
        columns: int = 1,
    ) -> None:
        self.func = func
        self.workgroup = workgroup
        self.columns = columns
        self.env = env
        self.declared: set[str] = set()
        self.var_types: Dict[str, str] = {}
        self.lines: list[str] = []
        self.indent = 1

    def _emit(self, text: str) -> None:
        self.lines.append(("  " * self.indent) + text)

    def _eval_const_int(self, node: ast.AST, what: str) -> int:
        if isinstance(node, ast.Constant) and isinstance(node.value, int) and not isinstance(node.value, bool):
            return int(node.value)
        if isinstance(node, ast.Name) and node.id in self.env:
            v = self.env[node.id]
            if isinstance(v, int) and not isinstance(v, bool):
                return int(v)
        raise TypeError(f"{what} must be a compile-time integer constant")

    def lower(self) -> str:
        raw_src = inspect.getsource(self.func)
        tree = ast.parse(textwrap.dedent(raw_src))
        fn = next((n for n in tree.body if isinstance(n, ast.FunctionDef)), None)
        if fn is None:
            raise ValueError("@amdoss.kernel requires a Python function definition")

        params_dsl = []
        for arg in fn.args.args:
            if arg.annotation is None:
                raise TypeError(f"kernel parameter '{arg.arg}' requires a type annotation")
            spec = _eval_annotation(arg.annotation, self.env)
            if not isinstance(spec, _ParamSpec):
                raise TypeError(
                    f"parameter '{arg.arg}' must be annotated with Global[T], ConstGlobal[T], or Uniform[T]"
                )
            params_dsl.append(spec.to_dsl(arg.arg))
            self.declared.add(arg.arg)
            self.var_types[arg.arg] = spec.elem_type

        wx, wy, wz = self.workgroup
        col_mod = f" columns({self.columns})" if self.columns > 1 else ""
        header = f"kernel {fn.name}({', '.join(params_dsl)}) workgroup({wx}, {wy}, {wz}){col_mod} {{"
        self.lines.append(header)
        for stmt in fn.body:
            self._stmt(stmt)
        self.lines.append("}")
        return "\n".join(self.lines) + "\n"

    def _stmt(self, node: ast.AST) -> None:
        if isinstance(node, ast.Expr):
            if isinstance(node.value, ast.Constant) and isinstance(node.value.value, str):
                return  # docstring
            self._emit(f"{self._expr(node.value)};")
            return

        if isinstance(node, ast.AnnAssign):
            if not isinstance(node.target, ast.Name):
                raise TypeError("annotated assignment target must be a variable name")
            name = node.target.id
            ann = _eval_annotation(node.annotation, self.env)
            if isinstance(ann, tuple) and len(ann) == 2:
                scope, ty = ann
            elif isinstance(ann, _ParamSpec) and ann.kind == "uniform":
                scope, ty = "uniform", ann.elem_type
            else:
                scope, ty = "lane", _resolve_type_obj(ann)
            init = f" = {self._expr(node.value)}" if node.value is not None else ""
            self.declared.add(name)
            self.var_types[name] = ty
            self._emit(f"{scope} {ty} {name}{init};")
            return

        if isinstance(node, ast.Assign):
            if len(node.targets) != 1:
                raise TypeError("chained assignments are not supported in @amdoss.kernel")
            tgt = node.targets[0]
            # Shared LDS declaration: buf = shared(f32, 256)
            if (
                isinstance(tgt, ast.Name)
                and isinstance(node.value, ast.Call)
                and isinstance(node.value.func, ast.Name)
                and node.value.func.id == "shared"
            ):
                if len(node.value.args) != 2:
                    raise TypeError("shared(elem_type, count) expects exactly 2 arguments")
                ety = _resolve_ast_type(node.value.args[0], self.env)
                cnt = self._eval_const_int(node.value.args[1], "shared() count")
                if cnt <= 0:
                    raise ValueError("shared() count must be positive")
                self.declared.add(tgt.id)
                self.var_types[tgt.id] = ety
                self._emit(f"shared {ety} {tgt.id}[{cnt}];")
                return
            rhs = self._expr(node.value)
            if isinstance(tgt, ast.Subscript):
                base = self._expr(tgt.value)
                idx = self._expr(tgt.slice)
                self._emit(f"{base}[{idx}] = {rhs};")
                return
            if isinstance(tgt, ast.Name):
                if tgt.id not in self.declared:
                    self.declared.add(tgt.id)
                    ty = self._infer_type(node.value)
                    self.var_types[tgt.id] = ty
                    self._emit(f"lane {ty} {tgt.id} = {rhs};")
                else:
                    self._emit(f"{tgt.id} = {rhs};")
                return
            raise TypeError(f"unsupported assignment target: {ast.dump(tgt)}")

        if isinstance(node, ast.AugAssign):
            if not isinstance(node.target, ast.Name):
                raise TypeError("augmented assignment target must be a variable name")
            op_map = {ast.Add: "+=", ast.Sub: "-=", ast.Mult: "*="}
            op = op_map.get(type(node.op))
            if op is None:
                raise TypeError(f"unsupported augmented op: {type(node.op).__name__}")
            self._emit(f"{node.target.id} {op} {self._expr(node.value)};")
            return

        if isinstance(node, ast.If):
            self._emit(f"if ({self._expr(node.test)}) {{")
            self.indent += 1
            for s in node.body:
                self._stmt(s)
            self.indent -= 1
            if node.orelse:
                self._emit("} else {")
                self.indent += 1
                for s in node.orelse:
                    self._stmt(s)
                self.indent -= 1
            self._emit("}")
            return

        if isinstance(node, ast.While):
            self._emit(f"while ({self._expr(node.test)}) {{")
            self.indent += 1
            for s in node.body:
                self._stmt(s)
            self.indent -= 1
            self._emit("}")
            return

        if isinstance(node, ast.For):
            unroll_prefix = ""
            iter_node = node.iter
            if (
                isinstance(iter_node, ast.Call)
                and isinstance(iter_node.func, ast.Name)
                and iter_node.func.id == "unroll"
            ):
                if len(iter_node.args) != 2:
                    raise TypeError("unroll(factor, uniform_range(...)) expects 2 arguments")
                factor = self._eval_const_int(iter_node.args[0], "unroll() factor")
                if factor < 1 or factor > 16:
                    raise ValueError("unroll() factor must be in 1..16")
                iter_node = iter_node.args[1]
                if (
                    not isinstance(iter_node, ast.Call)
                    or not isinstance(iter_node.func, ast.Name)
                    or iter_node.func.id != "uniform_range"
                ):
                    raise TypeError("unroll() requires uniform_range(...) as its second argument")
                unroll_prefix = f"unroll({factor}) "
            if (
                not isinstance(node.target, ast.Name)
                or not isinstance(iter_node, ast.Call)
                or not isinstance(iter_node.func, ast.Name)
                or iter_node.func.id not in ("range", "uniform_range")
            ):
                raise TypeError(
                    "@amdoss.kernel for loops only support 'for i in range(...)', "
                    "'uniform_range(...)', or 'unroll(N, uniform_range(...))'"
                )
            var = node.target.id
            scope = "uniform" if iter_node.func.id == "uniform_range" else "lane"
            rargs = iter_node.args
            if len(rargs) == 1:
                start_s, stop_s, step_s = "0u", self._expr(rargs[0]), "1u"
            elif len(rargs) == 2:
                start_s, stop_s, step_s = self._expr(rargs[0]), self._expr(rargs[1]), "1u"
            elif len(rargs) == 3:
                step_node = rargs[2]
                if isinstance(step_node, ast.UnaryOp) and isinstance(step_node.op, ast.USub):
                    raise ValueError("@amdoss.kernel range() does not support negative step")
                if isinstance(step_node, ast.Constant) and isinstance(step_node.value, int) and step_node.value <= 0:
                    raise ValueError("@amdoss.kernel range() step must be positive")
                start_s, stop_s, step_s = (
                    self._expr(rargs[0]),
                    self._expr(rargs[1]),
                    self._expr(step_node),
                )
            else:
                raise TypeError("range() expects 1..3 arguments")
            self.declared.add(var)
            self.var_types[var] = "u32"
            self._emit(
                f"{unroll_prefix}for ({scope} u32 {var} = {start_s}; {var} < {stop_s}; {var} += {step_s}) {{"
            )
            self.indent += 1
            for s in node.body:
                self._stmt(s)
            self.indent -= 1
            self._emit("}")
            return

        if isinstance(node, ast.Break):
            self._emit("break;")
            return
        if isinstance(node, ast.Continue):
            self._emit("continue;")
            return
        if isinstance(node, ast.Pass):
            return

        raise TypeError(f"unsupported Python statement in @amdoss.kernel: {type(node).__name__}")

    def _infer_type(self, node: ast.AST) -> str:
        if isinstance(node, ast.Constant):
            if isinstance(node.value, float):
                return "f32"
            if isinstance(node.value, bool):
                return "bool"
            return "i32"
        if isinstance(node, ast.Name):
            if node.id in self.var_types:
                return self.var_types[node.id]
            if (
                node.id not in self.declared
                and node.id not in _BUILTIN_SENTINELS
                and node.id not in _SCALAR_MAP
                and node.id in self.env
            ):
                val = self.env[node.id]
                if isinstance(val, bool):
                    return "bool"
                if isinstance(val, int):
                    if 2147483648 <= val <= 4294967295:
                        return "u32"
                    return "i32"
                if isinstance(val, float):
                    return "f32"
            return "f32"
        if isinstance(node, ast.Subscript) and isinstance(node.value, ast.Name):
            return self.var_types.get(node.value.id, "f32")
        if isinstance(node, ast.UnaryOp):
            if isinstance(node.op, ast.Not):
                return "bool"
            return self._infer_type(node.operand)
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name):
            if node.func.id in _SCALAR_MAP:
                return _SCALAR_MAP[node.func.id]
            if node.func.id in ("sqrt", "rsq", "exp2", "log2", "rcp", "fma",
                                "dot2_f32_f16", "dot2_f32_bf16",
                                "wave_reduce_sum", "wave_reduce_max", "frag_extract",
                                "frag_extract_f32"):
                return "f32"
            if node.func.id == "dot4_i32_i8":
                return "i32"
            if node.func.id == "dot4_u32_u8":
                return "u32"
            if node.func.id == "load4" and node.args:
                return "f32x4" if self._infer_type(node.args[0]) == "f32" else "u32x4"
            if node.func.id == "vec4" and node.args:
                return "f32x4" if self._infer_type(node.args[0]) == "f32" else "u32x4"
            if node.func.id == "vec4_get" and node.args:
                return "f32" if self._infer_type(node.args[0]) == "f32x4" else "u32"
            if node.func.id in (
                "frag_zero_f32x8", "wmma_f32_16x16x16", "wmma_f32_16x16x16_bf16",
                "mfma_f32_16x16x16_f16", "mfma_f32_16x16x16_bf16",
            ):
                return "f32x8"
            if node.func.id in ("frag_splat_f16x16", "frag_splat_bf16x16",
                                "frag_load_f16x16", "frag_load_shared_f16x16"):
                return "f16x16"
        if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name):
            if node.value.id in ("workgroup_id", "lane_id", "workgroup_size"):
                return "u32"
        if isinstance(node, ast.BinOp):
            lt = self._infer_type(node.left)
            if lt == "f32":
                return "f32"
            rt = self._infer_type(node.right)
            if rt == "f32":
                return "f32"
            return lt
        return "f32"

    def _expr(self, node: ast.AST) -> str:
        if isinstance(node, ast.Constant):
            if isinstance(node.value, bool):
                return "1u" if node.value else "0u"
            if isinstance(node.value, float):
                return f"{node.value!r}f"
            if isinstance(node.value, int):
                return str(node.value)
            raise TypeError(f"unsupported constant: {node.value!r}")

        if isinstance(node, ast.Name):
            # CTO Condition 8: substitute captured closure/global scalar constants safely.
            if (
                node.id not in self.declared
                and node.id not in _BUILTIN_SENTINELS
                and node.id not in _SCALAR_MAP
                and node.id in self.env
            ):
                val = self.env[node.id]
                if isinstance(val, bool):
                    return "1u" if val else "0u"
                if isinstance(val, int):
                    if -2147483648 <= val <= 2147483647:
                        return str(val)
                    if 2147483648 <= val <= 4294967295:
                        return f"{val}u"
                    raise OverflowError(
                        f"captured int constant {node.id}={val} exceeds 32-bit kernel literal range"
                    )
                if isinstance(val, float):
                    if not math.isfinite(val):
                        raise ValueError(f"captured float constant {node.id}={val!r} must be finite")
                    return f"{val!r}f"
            return node.id

        if isinstance(node, ast.Attribute):
            return f"{self._expr(node.value)}.{node.attr}"

        if isinstance(node, ast.Subscript):
            return f"{self._expr(node.value)}[{self._expr(node.slice)}]"

        if isinstance(node, ast.UnaryOp):
            if isinstance(node.op, ast.USub):
                return f"(-{self._expr(node.operand)})"
            if isinstance(node.op, ast.Not):
                return f"(!{self._expr(node.operand)})"
            if isinstance(node.op, ast.Invert):
                return f"(~{self._expr(node.operand)})"
            raise TypeError(f"unsupported unary op: {type(node.op).__name__}")

        if isinstance(node, ast.BinOp):
            op_map = {
                ast.Add: "+",
                ast.Sub: "-",
                ast.Mult: "*",
                ast.Div: "/",
                ast.FloorDiv: "/",
                ast.Mod: "%",
                ast.BitAnd: "&",
                ast.BitOr: "|",
                ast.BitXor: "^",
                ast.LShift: "<<",
                ast.RShift: ">>",
            }
            op = op_map.get(type(node.op))
            if op is None:
                raise TypeError(f"unsupported binary op: {type(node.op).__name__}")
            return f"({self._expr(node.left)} {op} {self._expr(node.right)})"

        if isinstance(node, ast.BoolOp):
            op = "&&" if isinstance(node.op, ast.And) else "||"
            parts = [self._expr(v) for v in node.values]
            return "(" + f" {op} ".join(parts) + ")"

        if isinstance(node, ast.Compare):
            if len(node.ops) != 1 or len(node.comparators) != 1:
                raise TypeError("chained comparisons are not supported in @amdoss.kernel")
            cmp_map = {
                ast.Eq: "==",
                ast.NotEq: "!=",
                ast.Lt: "<",
                ast.LtE: "<=",
                ast.Gt: ">",
                ast.GtE: ">=",
            }
            op = cmp_map.get(type(node.ops[0]))
            if op is None:
                raise TypeError(f"unsupported comparison: {type(node.ops[0]).__name__}")
            return f"({self._expr(node.left)} {op} {self._expr(node.comparators[0])})"

        if isinstance(node, ast.IfExp):
            return f"({self._expr(node.test)} ? {self._expr(node.body)} : {self._expr(node.orelse)})"

        if isinstance(node, ast.Call):
            if not isinstance(node.func, ast.Name):
                raise TypeError("only direct intrinsic/cast calls are supported")
            args = ", ".join(self._expr(a) for a in node.args)
            return f"{node.func.id}({args})"

        raise TypeError(f"unsupported expression in @amdoss.kernel: {type(node).__name__}")


class CompiledKernel:
    """Handle returned by @amdoss.kernel holding compiled GPU ELF64 or NPU PDI+insts."""

    def __init__(
        self,
        func: Callable[..., Any],
        target: str = "gfx1151",
        workgroup: Tuple[int, int, int] = (64, 1, 1),
        columns: int = 1,
        lib_dir: Optional[str] = None,
    ) -> None:
        from . import compile_gpu, compile_npu

        if columns not in (1, 2, 4, 8):
            raise ValueError(f"columns must be 1, 2, 4, or 8 (got {columns})")
        if columns != 1 and target != "aie2p":
            raise ValueError("columns != 1 is only valid when target='aie2p'")

        self.name = func.__name__
        self.target = target
        self.workgroup = workgroup
        self.columns = columns
        self.lib_dir = lib_dir
        # CTO Condition 8: capture globals + closure nonlocals (nonlocals shadow globals).
        env: Dict[str, Any] = dict(func.__globals__)
        try:
            cv = inspect.getclosurevars(func)
            env.update(cv.nonlocals)
        except (TypeError, ValueError):
            pass
        self.source = _AstToDsl(func, workgroup, env, columns=columns).lower()

        self.code_object: Optional[bytes] = None
        self.asm: str = ""
        self.pdi: Optional[bytes] = None
        self.insts: Optional[bytes] = None
        self.mlir: str = ""
        self.bundle_count: int = 0
        self.packed_bundles: int = 0

        if target == "aie2p":
            res = compile_npu(self.source, lib_dir=lib_dir)
            self.pdi = res["pdi"]
            self.insts = res["insts"]
            self.mlir = res["placed_mlir"]
            self.asm = res["core_asm"]
            self.bundle_count = res["bundle_count"]
            self.packed_bundles = res["packed_bundles"]
            self.columns = res["columns"]
        else:
            co, asm_text = compile_gpu(self.source, target=target, lib_dir=lib_dir)
            self.code_object = co
            self.asm = asm_text

    def launch(
        self,
        hetero: Any,
        *args: Any,
        grid: Tuple[int, int, int] = (1, 1, 1),
        columns: Optional[int] = None,
        timeout_ms: int = 10000,
    ) -> None:
        if self.target == "aie2p":
            assert self.pdi is not None and self.insts is not None
            if columns is not None and columns != self.columns:
                raise ValueError(
                    f"kernel {self.name!r} was compiled for {self.columns} columns, got columns={columns}"
                )
            hetero.run_npu(self.pdi, self.insts, list(args), columns=self.columns, timeout_ms=timeout_ms)
        else:
            assert self.code_object is not None
            hetero.run_gpu(
                self.code_object,
                self.name,
                list(args),
                grid=grid,
                workgroup=self.workgroup,
            )

    def launch_async(
        self,
        hetero: Any,
        *args: Any,
        grid: Tuple[int, int, int] = (1, 1, 1),
        with_barrier: bool = True,
    ) -> None:
        if self.target == "aie2p":
            raise RuntimeError("launch_async() is only supported for GFX11 GPU kernels")
        assert self.code_object is not None
        hetero.run_gpu_async(
            self.code_object,
            self.name,
            list(args),
            grid=grid,
            workgroup=self.workgroup,
            with_barrier=with_barrier,
        )


def kernel(
    func: Optional[Callable[..., Any]] = None,
    *,
    target: str = "gfx1151",
    workgroup: Tuple[int, int, int] = (64, 1, 1),
    columns: int = 1,
    lib_dir: Optional[str] = None,
) -> Union[CompiledKernel, Callable[[Callable[..., Any]], CompiledKernel]]:
    """Decorator that compiles a Python function to a native GFX11 or AIE2P kernel."""

    def decorator(fn: Callable[..., Any]) -> CompiledKernel:
        return CompiledKernel(fn, target=target, workgroup=workgroup, columns=columns, lib_dir=lib_dir)

    if func is not None:
        return decorator(func)
    return decorator
