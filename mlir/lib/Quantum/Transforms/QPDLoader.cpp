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

#include "Quantum/Transforms/QPDLoader.h"

#include <atomic>
#include <string>

#include "llvm/ADT/SmallString.h"
#include "llvm/Support/DebugLog.h"
#include "llvm/Support/DynamicLibrary.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/raw_ostream.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace catalyst::quantum {

// TODO: genericize this
PythonRuleLoweringFn pythonRuleLowering = nullptr;

namespace {

// Cache the resolution attempt so
// repeated calls don't keep paying
// the symbol lookup cost.
std::atomic<bool> resolutionAttempted{false};

#ifdef _WIN32
static const std::string pluginName = "QuantumPythonDecompositions.dll";
#else
static const std::string pluginName = "libQuantumPythonDecompositions.so";
#endif

// Resolve the plugin path. Search order:
// 1. $CATALYST_QPD (explicit override).
// 2. function parameter
// 3. <exe_dir>/../lib/<pluginName> (build & install)
// 4. <exe_dir>/<pluginName> (alongside)
std::string resolvePluginPath(std::string libQPDPath) {
    if (auto override_ = llvm::sys::Process::GetEnv("CATALYST_QPD")) {
        return *override_;
    }

    auto checkCandidate = [](llvm::SmallString<256> &path) -> std::string {
        if (!llvm::sys::fs::exists(path)) {
            return {};
        }

        if (llvm::sys::fs::is_directory(path)) {
            llvm::SmallString<256> candidate(path);
            llvm::sys::path::append(candidate, pluginName);
            if (llvm::sys::fs::exists(candidate)) {
                return std::string(candidate);
            }
            return {};
        }
        return std::string(path);
    };

    llvm::SmallString<256> inputPath(libQPDPath);
    std::string result = checkCandidate(inputPath);
    if (!result.empty()) {
        LDBG(2) << "Found libQuantumPythonDecompositions path from function parameter:" << result
                << "\n";
        return result;
    }

    std::string exe = llvm::sys::fs::getMainExecutable(nullptr, nullptr);
    if (exe.empty()) {
        return {};
    }
    llvm::SmallString<256> exeDir(exe);
    llvm::sys::path::remove_filename(exeDir);

    for (llvm::StringRef rel : {"../lib", "."}) {
        llvm::SmallString<256> base(exeDir);
        llvm::sys::path::append(base, rel);
        result = checkCandidate(base);
        if (!result.empty()) {
            return result;
        }
    }
    return {};
}

// Ensure libpython is loaded into the process before the plugin is opened. Libraries are loaded
// with llvm::sys::DynamicLibrary, which uses dlopen(RTLD_LAZY | RTLD_GLOBAL) on Linux and macOS,
// and LoadLibraryW on Windows.
bool tryLoadLibpython(llvm::StringRef where) {
    if (where.empty()) {
        return false;
    }

    std::string error;
    auto library = llvm::sys::DynamicLibrary::getPermanentLibrary(where.str().c_str(), &error);
    if (!library.isValid()) {
        llvm::errs() << "[QPD-loader] libpython could not be loaded: " << error << "\n";
        return false;
    }
    LDBG() << "[QPD-loader] libpython loaded from: " << where << "\n";

#ifdef _WIN32
    // The plugin is built against the stable ABI of Python, so on Windows it imports python3.dll,
    // which forwards to the versioned DLL (python3XY.dll) loaded above. The Python installation is
    // not on the DLL search path of the `catalyst` process, but the loader reuses a DLL of the same
    // name that is already loaded, so load python3.dll from the same directory now.
    llvm::SmallString<256> stableAbiLibrary(where);
    llvm::sys::path::remove_filename(stableAbiLibrary);
    llvm::sys::path::append(stableAbiLibrary, "python3.dll");
    if (llvm::sys::fs::exists(stableAbiLibrary)) {
        auto stableAbi =
            llvm::sys::DynamicLibrary::getPermanentLibrary(stableAbiLibrary.c_str(), &error);
        if (!stableAbi.isValid()) {
            llvm::errs() << "[QPD-loader] python3.dll could not be loaded: " << error << "\n";
        }
    }
#endif
    return true;
}

// Try, in order:
//   1. $CATALYST_LIBPYTHON: explicit user override (any deployment)
//   2. function parameter
void ensureLibpythonLoaded(std::string libpythonPath) {
    if (auto over = llvm::sys::Process::GetEnv("CATALYST_LIBPYTHON")) {
        if (tryLoadLibpython(*over)) {
            LDBG() << "Found python from CATALYST_LIBPYTHON environment variable:" << over;
        }
        return;
    }

    if (tryLoadLibpython(libpythonPath)) {
        LDBG() << "Found python from input path: " << libpythonPath;
        return;
    }

    llvm::errs() << "[QPD-loader] libpython could not be resolved, the plugin will likely fail "
                    "with undefined symbols.\n"
                    "Set the `CATALYST_LIBPYTHON` environment variable to your libpython shared "
                    "library path to prevent this.\n";
}

PythonRuleLoweringFn loadAndResolve(std::string libQPDPath, std::string libpythonPath) {
#ifdef _WIN32
    // On Windows, the plugin is linked into the `catalyst` executable: a DLL could not use the MLIR
    // and LLVM code that the executable links statically. The executable exports the plugin's entry
    // point, and loads python3.dll when the plugin first calls into Python (/DELAYLOAD). Load the
    // Python of the frontend first, so that python3.dll resolves to it: if it cannot be loaded, the
    // first call into Python would end the process.
    (void)libQPDPath;
    ensureLibpythonLoaded(libpythonPath);
    if (GetModuleHandleW(L"python3.dll") == nullptr) {
        llvm::errs() << "[QPD-loader] python3.dll is not loaded: set the `CATALYST_LIBPYTHON` "
                        "environment variable to the python3XY.dll of your Python installation.\n";
        return nullptr;
    }
    auto *getLoweringFunction = reinterpret_cast<void *(*)()>(
        GetProcAddress(GetModuleHandleW(nullptr), "getPythonRuleLoweringFunction"));
    if (!getLoweringFunction) {
        llvm::errs() << "[QPD-loader] this executable does not include the plugin: symbol "
                        "'getPythonRuleLoweringFunction' not found\n";
        return nullptr;
    }
    auto *sym = reinterpret_cast<PythonRuleLoweringFn>(getLoweringFunction());
    if (!sym) {
        llvm::errs() << "[QPD-loader] the plugin could not find the data it uses in python3.dll\n";
    }
    return sym;
#else
    std::string path = resolvePluginPath(libQPDPath);
    if (path.empty()) {
        llvm::errs() << "[QPD-loader] The plugin path could not be resolved.\n";
        return nullptr;
    }
    LDBG() << "[QPD-loader] plugin resolved at: " << path << "\n";

    ensureLibpythonLoaded(libpythonPath);

    // Open with RTLD_GLOBAL (on Linux and macOS) so nanobind's internals map to Python's runtime
    // memory space
    std::string error;
    auto library = llvm::sys::DynamicLibrary::getPermanentLibrary(path.c_str(), &error);
    if (!library.isValid()) {
        llvm::errs() << "[QPD-loader] loading '" << path << "' failed: " << error << "\n";
        return nullptr;
    }

    // use a c-safe function for getting the lowering function to allow cpp types in the python
    // caller
    auto *getLoweringFunction =
        reinterpret_cast<void *(*)()>(library.getAddressOfSymbol("getPythonRuleLoweringFunction"));
    if (!getLoweringFunction) {
        llvm::errs() << "[QPD-loader] loading succeeded but symbol "
                        "'getPythonRuleLoweringFunction' not found in '"
                     << path << "'\n";
        return nullptr;
    }

    // resolve the proper python-decomposition lowering function via the getter
    auto *sym = reinterpret_cast<PythonRuleLoweringFn>(getLoweringFunction());
    if (!sym) {
        llvm::errs() << "[QPD-loader] loading succeeded but symbol "
                        "'pythonRuleLoweringFunction' not found in '"
                     << path << "'\n";
    }
    return sym;
#endif
}

} // namespace

bool loadQPD(std::string libQPDPath, std::string libpythonPath) {
    if (pythonRuleLowering) {
        return true;
    }

    // Avoid additional lookups
    if (resolutionAttempted.exchange(true)) {
        // explicit check in case of thread race conditions
        return pythonRuleLowering != nullptr;
    }

    pythonRuleLowering = loadAndResolve(libQPDPath, libpythonPath);

    return pythonRuleLowering != nullptr;
}

} // namespace catalyst::quantum
