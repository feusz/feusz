// SPDX-License-Identifier: GPL-3.0-or-later
// Feusz plots as OLE stores them (plan §7.5 stage 3), shared by the OLE
// server (feusz_ole) and Feusz, which puts plots on the clipboard as
// objects to embed. A plot's storage holds:
// - "FeuszDocument": the document (Veusz commands) with a header: the
//   format's version and the plot's size;
// - "FeuszPresentation" (optional): the plot as Feusz drew it, an EMF.
#pragma once
#include <QByteArray>
#include <QString>
#include <qt_windows.h>

#include <ole2.h>

namespace feusz::ole {

inline constexpr CLSID plotClassId = {
    0x070e864c, 0x12a9, 0x4515, {0x83, 0x8f, 0x45, 0x5f, 0xc4, 0x02, 0xf8, 0x87}};
inline constexpr DWORD plotMiscStatus = OLEMISC_SETCLIENTSITEFIRST | OLEMISC_CANTLINKINSIDE;
// The version of the document stream's format: a new one is one that
// earlier versions cannot read (what they may ignore goes in streams of its
// own). Plots stored before there were versions are read as well.
inline constexpr quint32 plotFormatVersion = 2;
// the largest stream read or written
inline constexpr qsizetype maxStreamBytes = 64 * 1024 * 1024;

struct StoredPlot {
    QString document;
    QByteArray presentation; // (empty: none)
    SIZEL extent{};          // (HIMETRIC)
};

// (STG_E_OLDDLL: a newer format; STG_E_INVALIDHEADER: not a plot's. The
// document is not checked, only its header.)
HRESULT readPlot(IStorage* storage, StoredPlot& plot);
HRESULT writePlot(IStorage* storage, const StoredPlot& plot);
// A storage in memory holding `plot` (as the clipboard's "Embed Source")
HRESULT newPlotStorage(const StoredPlot& plot, IStorage** storage);
// The clipboard's "Object Descriptor" of a plot of `extent`
HGLOBAL newPlotObjectDescriptor(const SIZEL& extent);

// Whether `bytes` are an EMF that can be presented
bool isPresentableMetafile(const QByteArray& bytes);
// The size of an EMF that can be presented (its frame), in HIMETRIC
SIZEL metafileExtent(const QByteArray& emf);

} // namespace feusz::ole
