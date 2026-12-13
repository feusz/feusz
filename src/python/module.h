// SPDX-License-Identifier: GPL-3.0-or-later
// Feusz used from a Python that is already running (`import feusz`, plan
// D4 ②; a Phase B prototype of the wheel): instead of embedding an
// interpreter, Feusz' Python support starts in the importing one.
#pragma once

// Python's headers come first: they use "slots", a Qt keyword, as a name.
// clang-format off
#include <nanobind/nanobind.h>
// clang-format on

#include "core/document.h"
#include "core/vszreader.h"

#include <QString>

#include <memory>

namespace feusz::python {

// A document driven from Python by Veusz' commands.
struct ScriptedDocument {
    ScriptedDocument();
    std::unique_ptr<Document> doc;
    std::unique_ptr<ScriptRunner> runner;
};

// Feusz' Python support in the running interpreter (its internal module
// and driver, as when embedded); with the GIL held. Once.
bool initializeInProcess(QString* error = nullptr);

// The class "Document": call(name, args, kwargs) for Veusz' commands,
// save(filename) and load(filename). Throws RuntimeError on failures.
nanobind::class_<ScriptedDocument> bindDocument(nanobind::module_& m);

} // namespace feusz::python
