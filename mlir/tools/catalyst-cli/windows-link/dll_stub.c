// Copyright 2026 Xanadu Quantum Technologies Inc.

// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at

//     http://www.apache.org/licenses/LICENSE-2.0

// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Linked into every program that `catalyst.exe lld-link` links on Windows, in place of the static
// part of the MSVC runtime (msvcrt.lib, vcruntime.lib), which comes with the Visual Studio Build
// Tools and is not redistributable. Compiled programs have no static constructors and do not use
// the runtime's per-module state, so they are linked without an entry point (/NOENTRY) and only
// need what the code generator refers to:
//
// - _fltused, which the MSVC ABI references from every object file that uses floating point, to
//   pull in the runtime's floating point support. Its value is never read.
//
// Built at wheel build time with `clang-cl /c /Zl /GS-` (see bin/assemble_windows_wheel.py).

int _fltused = 0x9875;
