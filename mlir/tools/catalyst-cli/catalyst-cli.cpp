// Copyright 2024 Xanadu Quantum Technologies Inc.

// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at

//     http://www.apache.org/licenses/LICENSE-2.0

// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "Driver/CompilerDriver.h"

#ifdef CATALYST_ENABLE_LLD
#include <cstring>
#include <vector>

#include "llvm/Support/raw_ostream.h"

#include "lld/Common/Driver.h"

LLD_HAS_DRIVER(coff)

// `catalyst lld-link <arguments>` runs LLD's COFF linker, which is linked into the compiler, with
// the arguments of `lld-link`. The frontend uses it to link compiled programs on Windows, without
// the clang driver and the linker of an LLVM or Visual Studio installation.
static int runLLDLink(int argc, char **argv) {
    // LLD picks the COFF flavor from the name of the program, the first argument.
    std::vector<const char *> args{"lld-link"};
    args.insert(args.end(), argv + 2, argv + argc);
    lld::Result result =
        lld::lldMain(args, llvm::outs(), llvm::errs(), {{lld::WinLink, &lld::coff::link}});
    return result.retCode;
}
#endif

int main(int argc, char **argv) {
#ifdef CATALYST_ENABLE_LLD
    if (argc > 1 && std::strcmp(argv[1], "lld-link") == 0) {
        return runLLDLink(argc, argv);
    }
#endif
    return QuantumDriverMainFromCL(argc, argv);
}
