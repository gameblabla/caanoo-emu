#!/usr/bin/env python3
"""Probe gles1vk against VK-GL-CTS EGL get-proc-address tables.

Usage:
  python3 tools/cts_getproc_probe.py /path/to/VK-GL-CTS-main ./build
  python3 tools/cts_getproc_probe.py /path/to/VK-GL-CTS-main.zip ./build
"""
import ctypes
import os
import re
import sys
import zipfile
from pathlib import Path

CTS_TABLE_PATH = "modules/egl/teglGetProcAddressTests.inl"

def read_cts_table_source(cts_root: Path) -> str:
    if cts_root.is_file() and cts_root.suffix.lower() == ".zip":
        with zipfile.ZipFile(cts_root) as zf:
            candidates = [name for name in zf.namelist() if name.endswith(CTS_TABLE_PATH)]
            if not candidates:
                raise SystemExit(f"CTS table not found in zip: {CTS_TABLE_PATH}")
            with zf.open(candidates[0]) as f:
                return f.read().decode("utf-8")
    src = cts_root / CTS_TABLE_PATH
    return src.read_text(encoding="utf-8")

def extract_funcs(cts_root: Path, table: str):
    text = read_cts_table_source(cts_root)
    m = re.search(r"static const char\* " + re.escape(table) + r"\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not m:
        raise SystemExit(f"table not found: {table}")
    return re.findall(r'"([^"]+)"', m.group(1))

def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    cts_root = Path(sys.argv[1]).resolve()
    build = Path(sys.argv[2]).resolve()
    ctypes.CDLL(str(build / "libGLESv1_CM.so.1"), mode=os.RTLD_GLOBAL | os.RTLD_NOW)
    egl = ctypes.CDLL(str(build / "libEGL.so.1"), mode=os.RTLD_GLOBAL | os.RTLD_NOW)
    egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
    egl.eglGetProcAddress.restype = ctypes.c_void_p
    failed = False
    for table in ("s_EGL14", "s_GLES10"):
        funcs = extract_funcs(cts_root, table)
        missing = [f for f in funcs if not egl.eglGetProcAddress(f.encode("ascii"))]
        print(f"{table}: {len(funcs)} functions, missing {len(missing)}")
        if missing:
            failed = True
            for f in missing:
                print(f"  MISSING {f}")
    return 1 if failed else 0

if __name__ == "__main__":
    raise SystemExit(main())
