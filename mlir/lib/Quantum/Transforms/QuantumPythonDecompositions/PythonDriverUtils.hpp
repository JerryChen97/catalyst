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

#include "nanobind/eval.h"
#include "nanobind/nanobind.h"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

constexpr const char sitePackagesScript[] = R"(
import os
import sys
import site

venv_path = os.environ.get('VIRTUAL_ENV')
if venv_path:
    py_version = f"{sys.version_info.major}.{sys.version_info.minor}"
    if sys.platform == "win32":
        site_packages = os.path.join(venv_path, "Lib", "site-packages")
    else:
        site_packages = os.path.join(venv_path, "lib", f"python{py_version}", "site-packages")

    if os.path.exists(site_packages):
        site.addsitedir(site_packages)
)";

namespace nb = nanobind;

namespace QuantumPythonDecompositions {

class QPDError : public std::runtime_error {
  public:
    explicit QPDError(std::string message) : std::runtime_error(std::move(message)) {}
};

class TracingError : public QPDError {
  public:
    TracingError(std::string moduleName, std::string functionName, std::string args,
                 std::string error)
        : QPDError("An error occurred while tracing " + functionName + " from module " +
                   moduleName + " with args " + args + ": " + error) {}
};

/**
 * @brief The message of an error, with the traceback of a Python error. The GIL must be held.
 *
 * With the limited Python API (the plugin of Windows, linked against python3.dll), nanobind's
 * python_error::what() formats the traceback with Python's traceback module, and ends the process
 * if that fails: what() cannot throw. Format Python errors here instead, where a failure can be
 * reported.
 */
inline std::string describeError(const std::exception &error) {
#ifdef Py_LIMITED_API
    if (const auto *pythonError = dynamic_cast<const nb::python_error *>(&error)) {
        try {
            nb::object lines =
                nb::module_::import_("traceback").attr("format_exception")(pythonError->value());
            return nb::cast<std::string>(nb::str("").attr("join")(lines));
        } catch (const std::exception &) {
            PyErr_Clear();
            try {
                return nb::cast<std::string>(nb::str(pythonError->value()));
            } catch (const std::exception &) {
                PyErr_Clear();
                return "a Python error that could not be formatted";
            }
        }
    }
#endif
    return error.what();
}

class PyInterpreterGuard {
  public:
    PyInterpreterGuard(const PyInterpreterGuard &) = delete;
    PyInterpreterGuard &operator=(const PyInterpreterGuard &) = delete;

    PyInterpreterGuard() {
        if (!Py_IsInitialized()) {
            Py_Initialize();
            PyEval_SaveThread(); // release the GIL
        }

        nb::gil_scoped_acquire acquire;
        syncSitePackages();
    };

    template <class T> decltype(auto) withGil(T &&func) {
        nb::gil_scoped_acquire acquire;
        try {
            return std::invoke(std::forward<T>(func));
        } catch (const nb::python_error &e) {
            throw QPDError(describeError(e));
        }
    }

  private:
    /**
     * @brief Ensure that site-packages are synced for the spawned interpreter.
     */
    void syncSitePackages() {
        try {
            nb::object scope = nb::module_::import_("__main__").attr("__dict__");

            nb::exec(sitePackagesScript, scope);
        } catch (const nb::python_error &e) {
            std::cerr << "Failed to load site-packages: " << describeError(e);
            return;
        }
    }
};

} // namespace QuantumPythonDecompositions
