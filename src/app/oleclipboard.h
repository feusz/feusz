// SPDX-License-Identifier: GPL-3.0-or-later
// Plots put on the clipboard as OLE objects (plan §7.5 stage 3): copied
// in Feusz and pasted into Word or another OLE container, a plot is
// embedded, shown as Feusz drew it, and edited in Feusz (through the OLE
// server, feusz_ole, which must be registered for that). On Windows only:
// elsewhere nothing is added.
#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QtGlobal>

class QMimeData;
#ifdef Q_OS_WIN
struct tagFORMATETC;
struct tagSTGMEDIUM;
#endif

namespace feusz::app {

// The mime type holding the plot (Feusz' own; the formats OLE reads are
// made from it)
inline constexpr char kOlePlotMimeType[] = "application/x-feusz-ole-plot";

// Adds the plot of `document` (Veusz commands of a one-page document),
// presented as `presentation` (its page as an EMF), to `mime`. False if
// not added: larger than OLE plots may be (olePlotMaxBytes()), or not on
// Windows.
bool addOlePlot(QMimeData* mime, const QString& document, const QByteArray& presentation);
// The most bytes a plot's document, or its picture, may have
qsizetype olePlotMaxBytes();

// What keeps a plot pasted elsewhere from being edited: the OLE server
// is not registered, or is gone (then a message saying so), or is that of
// another Feusz (`other` set to its folder); empty if nothing. It only
// reads the registry (no waiting). Always empty elsewhere than Windows.
QString olePlotServerProblem(QString* other = nullptr);
// (that of the server command `registered`, empty if none is registered)
QString olePlotServerProblem(const QString& registered, QString* other);
// Makes the clipboard offer what addOlePlot adds as OLE's "Embed Source"
// and "Object Descriptor" (with the Windows platform)
void registerOlePlotClipboardFormats();
// Makes Windows keep what Feusz copied when it exits, also when another
// program has the clipboard open at that moment (with the Windows platform;
// both registerOlePlotClipboardFormats() and registerEmfClipboardFormat()
// call it)
void keepClipboardOnExit();

#ifdef Q_OS_WIN
// (for the converter and tests) the formats OLE reads, and one of them
// made from `mime`, owned by the caller
QList<tagFORMATETC> olePlotFormats();
bool renderOlePlot(const QMimeData* mime, const tagFORMATETC& format, tagSTGMEDIUM* medium);
#endif

} // namespace feusz::app
