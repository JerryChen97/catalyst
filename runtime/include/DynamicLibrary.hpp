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

#pragma once

/**
 * @file DynamicLibrary.hpp
 *
 * Portable helpers to load shared libraries at run time.
 *
 * The runtime opens device plugins and its Python callback module on demand. On Linux and macOS
 * the helpers below are thin wrappers around dlopen/dlsym/dlclose. On Windows they map the same
 * operations onto LoadLibraryExW/GetProcAddress/FreeLibrary, with the search rules that the
 * runtime relies on elsewhere:
 *
 *  - a library given with a directory is loaded from there, and its own dependencies are looked up
 *    next to it first (the equivalent of an `$ORIGIN` rpath);
 *  - a library given by file name only is looked up next to the module that asks for it first
 *    (where dlopen would consult the caller's rpath), then in the DLL directories of the process.
 *
 * Paths and messages are UTF-8 encoded on every platform.
 */

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Catalyst::Runtime::DynamicLibrary {

/// File name prefix of the shared libraries that CMake builds on the host platform.
#ifdef _WIN32
inline constexpr std::string_view SharedLibraryPrefix = "";
#else
inline constexpr std::string_view SharedLibraryPrefix = "lib";
#endif

/// File name extension of shared libraries on the host platform.
#if defined(_WIN32)
inline constexpr std::string_view SharedLibrarySuffix = ".dll";
#elif defined(__APPLE__)
inline constexpr std::string_view SharedLibrarySuffix = ".dylib";
#else
inline constexpr std::string_view SharedLibrarySuffix = ".so";
#endif

/// Load flags. They mirror the POSIX RTLD_* flags that the runtime uses.
enum Mode : int {
    Lazy = 1 << 0,     ///< RTLD_LAZY. No effect on Windows.
    Now = 1 << 1,      ///< RTLD_NOW. No effect on Windows.
    Global = 1 << 2,   ///< RTLD_GLOBAL. No effect on Windows, where imports are bound per module.
    NoDelete = 1 << 3, ///< RTLD_NODELETE. On Windows the module is pinned in the process.
    NoLoad = 1 << 4,   ///< RTLD_NOLOAD. Only succeeds if the library is already loaded.
};

/// Build a path from UTF-8 text, whatever the narrow encoding of the platform is.
inline std::filesystem::path pathFromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

/// Return a path as UTF-8 text.
inline std::string pathToUtf8(const std::filesystem::path &path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

#ifdef _WIN32
namespace detail {

/// Convert UTF-8 text to UTF-16. Text that is not valid UTF-8 is read in the ANSI code page, the
/// way the C runtime reads narrow file names.
inline std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    UINT codePage = CP_UTF8;
    int size = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (size <= 0) {
        codePage = CP_ACP;
        size = MultiByteToWideChar(codePage, 0, text.data(), length, nullptr, 0);
    }
    if (size <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(codePage, 0, text.data(), length, wide.data(), size);
    return wide;
}

/// Convert UTF-16 text to UTF-8.
inline std::string narrow(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

/// Describe a Windows error code, in the language of the system.
inline std::string describe(DWORD code) {
    LPWSTR buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string message = (length && buffer) ? narrow({buffer, length}) : "unknown error";
    if (buffer) {
        LocalFree(buffer);
    }
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r' ||
                                message.back() == ' ' || message.back() == '.')) {
        message.pop_back();
    }
    return message + " (Windows error " + std::to_string(code) + ")";
}

/// Directory of the module (DLL or executable) that this function was compiled into. Being inline,
/// each module that uses this header gets its own copy.
inline std::wstring callerModuleDirectory() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&callerModuleDirectory), &module)) {
        return {};
    }
    std::wstring buffer(MAX_PATH, L'\0');
    while (true) {
        const DWORD length =
            GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    const size_t separator = buffer.find_last_of(L"\\/");
    return separator == std::wstring::npos ? std::wstring{} : buffer.substr(0, separator);
}

inline bool hasDirectory(std::wstring_view path) {
    return path.find_first_of(L"\\/") != std::wstring_view::npos ||
           (path.size() > 1 && path[1] == L':');
}

/// Make a path absolute, with backslashes, as LoadLibraryExW requires for the flags used below.
inline std::wstring absolute(const std::wstring &path) {
    const DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (size == 0) {
        return path;
    }
    std::wstring full(size, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), size, full.data(), nullptr);
    if (length == 0 || length >= size) {
        return path;
    }
    full.resize(length);
    return full;
}

/// Load a library from an absolute path. Its dependencies are looked up in its own directory first,
/// then in the application directory, System32 and the directories added with AddDllDirectory
/// (such as those that Python's os.add_dll_directory adds).
inline HMODULE loadWithDependencies(const std::wstring &absolutePath) {
    return LoadLibraryExW(absolutePath.c_str(), nullptr,
                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

} // namespace detail
#endif // _WIN32

/**
 * @brief Load a shared library.
 *
 * @param path UTF-8 path or file name of the library.
 * @param mode A combination of `Mode` flags.
 * @param error Receives a description of the failure, if any.
 * @return An opaque handle, or nullptr on failure.
 */
inline void *open(std::string_view path, int mode, std::string &error) {
#ifdef _WIN32
    const std::wstring widePath = detail::widen(path);
    HMODULE module = nullptr;

    if (mode & NoLoad) {
        if (!GetModuleHandleExW(0, widePath.c_str(), &module)) {
            error = std::string(path) + " is not loaded: " + detail::describe(GetLastError());
            return nullptr;
        }
        return module;
    }

    if (detail::hasDirectory(widePath)) {
        module = detail::loadWithDependencies(detail::absolute(widePath));
    } else {
        const std::wstring directory = detail::callerModuleDirectory();
        if (!directory.empty()) {
            module = detail::loadWithDependencies(directory + L"\\" + widePath);
        }
        if (!module) {
            module = LoadLibraryExW(widePath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }
        if (!module) {
            // The standard search order, which includes the PATH.
            module = LoadLibraryW(widePath.c_str());
        }
    }

    if (!module) {
        error = "cannot load " + std::string(path) + ": " + detail::describe(GetLastError());
        return nullptr;
    }

    if (mode & NoDelete) {
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(module), &pinned);
    }
    return module;
#else
    int flags = (mode & Now) ? RTLD_NOW : RTLD_LAZY;
    if (mode & Global) {
        flags |= RTLD_GLOBAL;
    }
#ifdef RTLD_NODELETE
    if (mode & NoDelete) {
        flags |= RTLD_NODELETE;
    }
#endif
#ifdef RTLD_NOLOAD
    if (mode & NoLoad) {
        flags |= RTLD_NOLOAD;
    }
#endif

    dlerror(); // clear any stale error
    void *handle = dlopen(std::string(path).c_str(), flags);
    if (!handle) {
        const char *message = dlerror();
        error = message ? message : "cannot load " + std::string(path);
    }
    return handle;
#endif
}

/**
 * @brief Look up a symbol in a library loaded with `open`.
 *
 * @param handle A handle returned by `open`.
 * @param name The symbol name.
 * @param error Receives a description of the failure, if any.
 * @return The address of the symbol, or nullptr on failure.
 */
inline void *getSymbol(void *handle, const char *name, std::string &error) {
#ifdef _WIN32
    FARPROC address = GetProcAddress(static_cast<HMODULE>(handle), name);
    if (!address) {
        error = "cannot find symbol " + std::string(name) + ": " + detail::describe(GetLastError());
        return nullptr;
    }
    return reinterpret_cast<void *>(address);
#else
    dlerror(); // clear any stale error
    void *symbol = dlsym(handle, name);
    if (!symbol) {
        const char *message = dlerror();
        error = message ? message : "cannot find symbol " + std::string(name);
    }
    return symbol;
#endif
}

/**
 * @brief Release a handle returned by `open`.
 *
 * @return true on success.
 */
inline bool close(void *handle) {
#ifdef _WIN32
    return FreeLibrary(static_cast<HMODULE>(handle)) != 0;
#else
    return dlclose(handle) == 0;
#endif
}

} // namespace Catalyst::Runtime::DynamicLibrary
