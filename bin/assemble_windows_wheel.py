#!/usr/bin/env python3

# Copyright 2026 Xanadu Quantum Technologies Inc.

# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at

#     http://www.apache.org/licenses/LICENSE-2.0

# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Copy the built Catalyst binaries into the frontend tree before building a Windows wheel.

This is the Windows counterpart of the copy steps of ``make wheel``. The Windows build places files
differently than the Linux and macOS ones:

- DLLs go next to the executables (``<llvm-build>/bin``), with their import libraries (``.lib``) in
  ``<llvm-build>/lib``. Compiled programs link against the import libraries, and load the DLLs at
  run time, so the wheel ships both, in ``catalyst/lib``.
- Libraries have no ``lib`` prefix, Python extension modules end in ``.pyd``, and the compiler is
  ``catalyst.exe``.

The Linux-only parts of the Linux and macOS wheels (OpenQASM and OQC devices, the transport and
executor libraries) are not built on Windows.

Usage::

    python bin/assemble_windows_wheel.py --llvm-build <dir> --runtime-build <dir> \\
        --dialects-build <dir>
"""

import argparse
import glob
import os
import shutil
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
FRONTEND = os.path.join(ROOT, "frontend")
CATALYST = os.path.join(FRONTEND, "catalyst")

# Runtime libraries, with their import libraries.
RUNTIME_LIBRARIES = ["rt_capi", "rtd_null_qubit", "rt_rsdecomp", "rt_decoder"]

# MLIR's runner libraries. mlir_c_runner_utils provides memrefCopy to compiled programs and to the
# callback registry; mlir_async_runtime is linked by every program; mlir_float16_utils is a
# dependency of mlir_c_runner_utils.
MLIR_LIBRARIES = ["mlir_c_runner_utils", "mlir_async_runtime", "mlir_float16_utils"]

# The Python dialect bindings that the frontend uses (see `make wheel`).
DIALECT_BINDINGS = [
    "gradient",
    "qref",
    "quantum",
    "_ods_common",
    "catalyst",
    "mbqc",
    "mitigation",
    "pbc",
    "_transform",
]


def copy(sources, destination, required=True):
    """Copy files matching the glob patterns ``sources`` to the directory ``destination``."""
    os.makedirs(destination, exist_ok=True)
    files = sorted({f for pattern in sources for f in glob.glob(pattern)})
    if not files and required:
        raise FileNotFoundError(f"Nothing matches {sources}")
    for file in files:
        print(f"{file} -> {destination}")
        shutil.copy2(file, destination)


def copy_dll_and_import_library(name, dll_dirs, lib_dirs, destination):
    """Copy ``name.dll`` and its import library ``name.lib`` to ``destination``."""
    for extension, dirs in ((".dll", dll_dirs), (".lib", lib_dirs)):
        candidates = [os.path.join(d, name + extension) for d in dirs]
        found = [c for c in candidates if os.path.isfile(c)]
        if not found:
            raise FileNotFoundError(f"Cannot find {name}{extension} in {dirs}")
        copy([found[0]], destination)


def main():
    """Assemble the binaries of the Windows wheel in the frontend tree."""
    parser = argparse.ArgumentParser(description=__doc__.split("\n", maxsplit=1)[0])
    parser.add_argument("--llvm-build", required=True, help="LLVM/MLIR build directory")
    parser.add_argument("--runtime-build", required=True, help="Catalyst runtime build directory")
    parser.add_argument("--dialects-build", required=True, help="Catalyst MLIR build directory")
    args = parser.parse_args()

    llvm_bin = os.path.join(args.llvm_build, "bin")
    llvm_lib = os.path.join(args.llvm_build, "lib")
    runtime_lib = os.path.join(args.runtime_build, "lib")
    dialects_lib = os.path.join(args.dialects_build, "lib")
    dialects_bin = os.path.join(args.dialects_build, "bin")

    lib = os.path.join(CATALYST, "lib")
    with open(os.path.join(CATALYST, "_configuration.py"), "w", encoding="utf-8") as f:
        f.write("INSTALLED = True\n")

    # Runtime
    for name in RUNTIME_LIBRARIES:
        copy_dll_and_import_library(name, [runtime_lib], [runtime_lib], lib)
    copy([os.path.join(runtime_lib, "catalyst_callback_registry.pyd")], lib)
    copy([os.path.join(runtime_lib, "backend", "*.toml")], os.path.join(lib, "backend"))

    # MLIR runner libraries
    for name in MLIR_LIBRARIES:
        copy_dll_and_import_library(name, [llvm_bin, llvm_lib], [llvm_lib], lib)

    # Compiler
    copy([os.path.join(dialects_lib, "default_pipelines*.pyd")], lib)
    copy([os.path.join(dialects_lib, "QuantumPythonDecompositions.dll")], lib)
    copy([os.path.join(dialects_bin, "catalyst.exe")], os.path.join(CATALYST, "bin"))

    # MLIR Python bindings
    bindings = os.path.join(args.dialects_build, "python_packages", "quantum", "mlir_quantum")
    mlir_quantum = os.path.join(FRONTEND, "mlir_quantum")
    shutil.copytree(
        os.path.join(bindings, "runtime"),
        os.path.join(mlir_quantum, "runtime"),
        dirs_exist_ok=True,
    )
    copy(
        [os.path.join(bindings, "dialects", f"*{name}*") for name in DIALECT_BINDINGS],
        os.path.join(mlir_quantum, "dialects"),
    )

    # Headers of the Quantum, Gradient and Mitigation dialects
    include = os.path.join(CATALYST, "include")
    for base in (
        os.path.join(ROOT, "mlir", "include"),
        os.path.join(args.dialects_build, "include"),
    ):
        for dialect in ("Quantum", "Gradient", "Mitigation"):
            for header in glob.glob(os.path.join(base, dialect, "**", "*.h*"), recursive=True):
                if not header.endswith((".h", ".h.inc")):
                    continue
                relative = os.path.relpath(os.path.dirname(header), base)
                copy([header], os.path.join(include, relative))

    for cache in glob.glob(os.path.join(FRONTEND, "**", "__pycache__"), recursive=True):
        shutil.rmtree(cache, ignore_errors=True)

    return 0


if __name__ == "__main__":
    sys.exit(main())
