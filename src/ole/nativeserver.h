// SPDX-License-Identifier: GPL-3.0-or-later
// A local OLE server of Feusz plots (plan §7.5 stage 3), for Word,
// PowerPoint and other OLE containers: plots are embedded (never linked
// or activated in place), presented as the first page's EMF at the
// page's size, and edited in Feusz, linked to it by a local socket
// (olelink/editlink.h).
#pragma once
#include "olestorage/plotstorage.h"

#include <QSettings>
#include <QStringList>
#include <qt_windows.h>

#include <ole2.h>

namespace feusz::ole {
// Creates an STA object; callers must initialize OLE and run a Qt event loop.
HRESULT createPlotObject(REFIID iid, void** object);
// Registration in `settings` (the registry's Software\Classes), removing
// what the ActiveQt prototype registered as well
void registerNativeServer(QSettings& settings, const QString& executable);
void unregisterNativeServer(QSettings& settings);
HRESULT registerPlotFactory(DWORD* cookie);
// The program (and its first arguments) that opening a plot starts, with
// the document's file last; by default the feusz beside this program
void setEditor(const QString& program, const QStringList& arguments = {});
// (for tests) the process taken as the container opening a plot, instead
// of the caller's; 0: the caller's again
void setContainerProcess(DWORD processId);
} // namespace feusz::ole
