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

"""Write linker options that let the Enzyme static library link against LLVM with the MSVC ABI.

Enzyme reaches into private members of LLVM classes by including some LLVM headers with
``#define private public``. With the Itanium C++ ABI of Linux and macOS this is invisible to the
linker. The MSVC ABI, however, encodes the access of a class member in its decorated name, so
Enzyme refers to those members by names that LLVM never defines: ``?f@C@llvm@@QEAAXXZ`` (public)
for ``?f@C@llvm@@AEAAXXZ`` (private).

For every symbol that the Enzyme library needs and that no LLVM library defines, this script looks
for the same name with a private or protected access code in its place among the symbols that the
LLVM libraries define, and writes an ``/ALTERNATENAME:<Enzyme's name>=<LLVM's name>`` option for
it into a linker response file. The linker only uses an alternate name for a symbol that is
otherwise undefined, so the options change nothing else.

Usage: enzyme_msvc_alternatenames.py <llvm-nm> <EnzymeStatic.lib> <LLVM lib dir> <output .rsp>
"""

import glob
import os
import subprocess
import sys

# Access codes of the MSVC decorated names (x64), from public to private and protected:
# member functions Q (public), A (private), I (protected); static ones S, C, K; virtual ones U, E,
# M; and static data members 2, 0, 1.
ALTERNATIVES = {"Q": "AI", "S": "CK", "U": "EM", "2": "01"}


def symbols(llvm_nm, paths, undefined):
    """Return the external symbols that the given object files or libraries define or need."""
    mode = "--undefined-only" if undefined else "--defined-only"
    result = set()
    # Keep the command lines short: Windows limits them to 32767 characters.
    for start in range(0, len(paths), 50):
        output = subprocess.run(
            [llvm_nm, mode, "--extern-only", "--just-symbol-name", "--no-sort", "--quiet"]
            + paths[start : start + 50],
            check=True,
            capture_output=True,
            text=True,
        ).stdout
        result.update(
            line.strip() for line in output.splitlines() if line.strip() and not line.endswith(":")
        )
    return result


def candidates(name):
    """Yield the names that differ from a public member's name only in its access code."""
    if not name.startswith("?"):
        return
    for index, code in enumerate(name):
        for alternative in ALTERNATIVES.get(code, ""):
            yield name[:index] + alternative + name[index + 1 :]


def main(llvm_nm, enzyme_library, llvm_library_dir, output):
    """Write the response file."""
    needed = symbols(llvm_nm, [enzyme_library], undefined=True)
    defined_in_enzyme = symbols(llvm_nm, [enzyme_library], undefined=False)
    llvm_libraries = sorted(glob.glob(os.path.join(llvm_library_dir, "LLVM*.lib")))
    defined = symbols(llvm_nm, llvm_libraries, undefined=False)

    options = []
    for name in sorted(needed - defined - defined_in_enzyme):
        match = next((c for c in candidates(name) if c in defined), None)
        if match:
            options.append(f'"/ALTERNATENAME:{name}={match}"')

    with open(output, "w", encoding="utf-8") as file:
        file.write("\n".join(options) + "\n")
    print(f"{len(options)} alternate names for Enzyme written to {output}")


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    main(*sys.argv[1:])
