#!/usr/bin/env python3
"""
CI ABI Gate: Verifies exact C <-> Rust Direct FFI ABI parity between
`engine/runtime/include/gsr/runtime/engine_ffi.h` and
`platform/windows/launcher/src/ffi.rs`.

Checks:
1. Every `GSR_FFI_API` function in `engine_ffi.h` has a matching `extern "C"` declaration
   in `ffi.rs` with identical name, return type, parameter count, and parameter types.
2. Every `typedef struct Gsr*` in `engine_ffi.h` has a matching `#[repr(C)] pub struct`
   in `ffi.rs` with identical field names, order, and types.
"""

from __future__ import annotations

import pathlib
import re
import sys
from typing import Dict, List, Tuple


ROOT = pathlib.Path(__file__).resolve().parent.parent
HEADER_PATH = ROOT / "engine" / "runtime" / "include" / "gsr" / "runtime" / "engine_ffi.h"
RUST_FFI_PATH = ROOT / "platform" / "windows" / "launcher" / "src" / "ffi.rs"


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def normalize_c_type(raw: str) -> str:
    t = " ".join(raw.strip().split())
    t = re.sub(r"\s*\*\s*", "*", t)
    mapping = {
        "void": "void",
        "int": "c_int",
        "size_t": "usize",
        "uint8_t": "u8",
        "uint16_t": "u16",
        "uint32_t": "u32",
        "uint64_t": "u64",
        "int8_t": "i8",
        "int16_t": "i16",
        "int32_t": "i32",
        "int64_t": "i64",
        "float": "f32",
        "double": "f64",
        "char": "c_char",
        "const char*": "*const c_char",
        "char*": "*mut c_char",
        "const void*": "*const c_void",
        "void*": "*mut c_void",
    }
    if t in mapping:
        return mapping[t]
    m_const_ptr = re.fullmatch(r"const\s+([A-Za-z_][A-Za-z0-9_]*)\*", t)
    if m_const_ptr:
        return f"*const {m_const_ptr.group(1)}"
    m_mut_ptr = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)\*", t)
    if m_mut_ptr:
        return f"*mut {m_mut_ptr.group(1)}"
    return t


def normalize_rust_type(raw: str) -> str:
    t = " ".join(raw.strip().split())
    t = t.replace("std::os::raw::", "").replace("std::ffi::", "").replace("core::ffi::", "")
    if t in ("", "()"):
        return "void"
    t = re.sub(r"^\*\s*const\s+", "*const ", t)
    t = re.sub(r"^\*\s*mut\s+", "*mut ", t)
    m_arr = re.fullmatch(r"\[\s*([^;]+?)\s*;\s*(\d+)\s*\]", t)
    if m_arr:
        elem = normalize_rust_type(m_arr.group(1))
        return f"[{elem}; {m_arr.group(2)}]"
    return t


def parse_c_header(text: str) -> Tuple[Dict[str, Tuple[str, List[str]]], Dict[str, List[Tuple[str, str]]]]:
    clean = strip_comments(text)
    funcs: Dict[str, Tuple[str, List[str]]] = {}
    structs: Dict[str, List[Tuple[str, str]]] = {}

    for m in re.finditer(
        r"typedef\s+struct\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{(.*?)\}\s*([A-Za-z_][A-Za-z0-9_]*)\s*;",
        clean,
        flags=re.S,
    ):
        sname = m.group(3)
        body = m.group(2)
        fields: List[Tuple[str, str]] = []
        for stmt in body.split(";"):
            stmt = stmt.strip()
            if not stmt:
                continue
            m_arr = re.fullmatch(r"(.+?)\s+([A-Za-z_][A-Za-z0-9_]*)\s*\[\s*(\d+)\s*\]", stmt)
            if m_arr:
                base_ty = normalize_c_type(m_arr.group(1))
                fields.append((m_arr.group(2), f"[{base_ty}; {m_arr.group(3)}]"))
                continue
            m_field = re.fullmatch(r"(.+?[\s\*])([A-Za-z_][A-Za-z0-9_]*)", stmt)
            if not m_field:
                raise ValueError(f"Could not parse C struct field in {sname}: {stmt!r}")
            fields.append((m_field.group(2), normalize_c_type(m_field.group(1))))
        structs[sname] = fields

    for m in re.finditer(
        r"GSR_FFI_API\s+([A-Za-z0-9_\s\*]+?)\s+(gsr_ffi_[A-Za-z0-9_]+)\s*\(([^)]*)\)\s*;",
        clean,
        flags=re.S,
    ):
        ret = normalize_c_type(m.group(1))
        name = m.group(2).strip()
        params_raw = m.group(3).strip()
        params: List[str] = []
        if params_raw and params_raw != "void":
            for p in params_raw.split(","):
                p = p.strip()
                m_param = re.fullmatch(r"(.+?[\s\*])([A-Za-z_][A-Za-z0-9_]*)", p)
                if m_param:
                    params.append(normalize_c_type(m_param.group(1)))
                else:
                    params.append(normalize_c_type(p))
        funcs[name] = (ret, params)

    return funcs, structs


def parse_rust_ffi(text: str) -> Tuple[Dict[str, Tuple[str, List[str]]], Dict[str, List[Tuple[str, str]]]]:
    clean = strip_comments(text)
    funcs: Dict[str, Tuple[str, List[str]]] = {}
    structs: Dict[str, List[Tuple[str, str]]] = {}

    for m in re.finditer(
        r"#\[repr\(C\)\](?:\s*#\[[^\]]+\])*\s*pub\s+struct\s+(Gsr[A-Za-z0-9_]*)\s*\{(.*?)\}",
        clean,
        flags=re.S,
    ):
        sname = m.group(1)
        body = m.group(2)
        fields: List[Tuple[str, str]] = []
        for entry in body.split(","):
            entry = entry.strip()
            if not entry:
                continue
            m_field = re.fullmatch(r"(?:pub\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(.+)", entry)
            if not m_field:
                raise ValueError(f"Could not parse Rust struct field in {sname}: {entry!r}")
            fields.append((m_field.group(1), normalize_rust_type(m_field.group(2))))
        structs[sname] = fields

    for m_ext in re.finditer(r'extern\s+"C"\s*\{(.*?)\}', clean, flags=re.S):
        block = m_ext.group(1)
        for m in re.finditer(
            r"(?:pub\s+)?fn\s+(gsr_ffi_[A-Za-z0-9_]+)\s*\(([^)]*)\)\s*(?:->\s*([^;]+))?;",
            block,
            flags=re.S,
        ):
            name = m.group(1).strip()
            params_raw = m.group(2).strip()
            ret_raw = (m.group(3) or "").strip()
            ret = normalize_rust_type(ret_raw)
            params: List[str] = []
            if params_raw:
                for p in params_raw.split(","):
                    p = p.strip()
                    if not p:
                        continue
                    if ":" not in p:
                        raise ValueError(f"Could not parse Rust extern param in {name}: {p!r}")
                    _, ptype = p.split(":", 1)
                    params.append(normalize_rust_type(ptype))
            funcs[name] = (ret, params)

    return funcs, structs


def main() -> int:
    if not HEADER_PATH.is_file():
        print(f"[FAIL] Missing C header: {HEADER_PATH}", file=sys.stderr)
        return 1
    if not RUST_FFI_PATH.is_file():
        print(f"[FAIL] Missing Rust FFI file: {RUST_FFI_PATH}", file=sys.stderr)
        return 1

    c_funcs, c_structs = parse_c_header(HEADER_PATH.read_text(encoding="utf-8"))
    rs_funcs, rs_structs = parse_rust_ffi(RUST_FFI_PATH.read_text(encoding="utf-8"))

    errors: List[str] = []

    if not c_funcs:
        errors.append("No GSR_FFI_API functions parsed from engine_ffi.h")
    if not rs_funcs:
        errors.append('No extern "C" gsr_ffi_* functions parsed from ffi.rs')

    for name, (c_ret, c_params) in sorted(c_funcs.items()):
        if name not in rs_funcs:
            errors.append(f"Function {name}: missing in ffi.rs")
            continue
        rs_ret, rs_params = rs_funcs[name]
        if c_ret != rs_ret:
            errors.append(f"Function {name}: return type mismatch (C={c_ret}, Rust={rs_ret})")
        if c_params != rs_params:
            errors.append(
                f"Function {name}: parameter mismatch\n"
                f"  C   : ({', '.join(c_params)})\n"
                f"  Rust: ({', '.join(rs_params)})"
            )

    for name in sorted(rs_funcs):
        if name not in c_funcs:
            errors.append(f"Function {name}: declared in ffi.rs but missing in engine_ffi.h")

    for sname, c_fields in sorted(c_structs.items()):
        if sname not in rs_structs:
            errors.append(f"Struct {sname}: missing #[repr(C)] pub struct in ffi.rs")
            continue
        rs_fields = rs_structs[sname]
        if c_fields != rs_fields:
            errors.append(
                f"Struct {sname}: layout mismatch\n"
                f"  C   : {c_fields}\n"
                f"  Rust: {rs_fields}"
            )

    if errors:
        print("[FAIL] FFI ABI mismatch detected between engine_ffi.h and ffi.rs:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"[PASS] FFI ABI verified: {len(c_funcs)} function(s) and {len(c_structs)} struct(s) "
        f"match exactly between engine_ffi.h and ffi.rs."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
