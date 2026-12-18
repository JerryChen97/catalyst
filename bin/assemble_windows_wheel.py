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

When ``catalyst.exe`` includes LLD's COFF linker, this also builds what it links compiled programs
with, in ``catalyst/lib/windows-link``. It needs ``llvm-lib`` and ``clang-cl`` on the ``PATH``.

Usage::

    python bin/assemble_windows_wheel.py --llvm-build <dir> --runtime-build <dir> \\
        --dialects-build <dir>
"""

import argparse
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
FRONTEND = os.path.join(ROOT, "frontend")
CATALYST = os.path.join(FRONTEND, "catalyst")

# Sources of the files that Catalyst's built-in linker links compiled programs with.
WINDOWS_LINK_SOURCES = os.path.join(ROOT, "mlir", "tools", "catalyst-cli", "windows-link")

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


def has_builtin_linker(catalyst_exe):
    """Whether ``catalyst.exe`` was built with LLD's COFF linker (``catalyst lld-link``)."""
    result = subprocess.run(
        [catalyst_exe, "lld-link", "--version"], capture_output=True, text=True, check=False
    )
    return result.returncode == 0 and "LLD" in result.stdout


def build_windows_link_files(destination):
    """Build what ``catalyst lld-link`` links compiled programs with, in ``destination``.

    These replace the MSVC runtime and Windows SDK libraries, so that users need no Visual Studio
    installation (see ``LinkerDriver._get_builtin_linker_windows`` in ``catalyst/compiler.py``):
    the import libraries of the system DLLs that compiled programs call, made from the .def files
    of ``WINDOWS_LINK_SOURCES`` with ``llvm-lib``, and ``dll_stub.obj``, built with ``clang-cl``.
    Both tools come from the LLVM installation of the build machine.
    """
    os.makedirs(destination, exist_ok=True)
    for tool in ("llvm-lib", "clang-cl"):
        if shutil.which(tool) is None:
            raise FileNotFoundError(f"Cannot find {tool}, needed to build {destination}")

    for definition in sorted(glob.glob(os.path.join(WINDOWS_LINK_SOURCES, "*.def"))):
        name = os.path.splitext(os.path.basename(definition))[0]
        output = os.path.join(destination, name + ".lib")
        print(f"{definition} -> {output}")
        subprocess.run(
            ["llvm-lib", f"/def:{definition}", "/machine:x64", f"/out:{output}"], check=True
        )

    stub = os.path.join(destination, "dll_stub.obj")
    print(f"dll_stub.c -> {stub}")
    subprocess.run(
        [
            "clang-cl",
            "/c",
            "/nologo",
            "/O2",
            "/Zl",  # no default libraries
            "/GS-",  # no stack protector, which needs the static runtime
            os.path.join(WINDOWS_LINK_SOURCES, "dll_stub.c"),
            f"/Fo{stub}",
        ],
        check=True,
    )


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
    catalyst_exe = os.path.join(dialects_bin, "catalyst.exe")
    copy([catalyst_exe], os.path.join(CATALYST, "bin"))
    windows_link = os.path.join(lib, "windows-link")
    shutil.rmtree(windows_link, ignore_errors=True)
    if has_builtin_linker(catalyst_exe):
        build_windows_link_files(windows_link)
    else:
        print("catalyst.exe has no built-in linker: compiled programs will be linked with clang")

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
