// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Python-compatible value model and repr().
//
// Veusz documents are Python command scripts, and Veusz writes setting
// values with Python's repr() (utils.rrepr: dict keys sorted). To save
// files that Veusz-era tooling and users recognise, and to round-trip
// values exactly, Feusz keeps Python's type distinctions inside QVariant:
//
//   None        -> invalid / null QVariant
//   bool        -> bool
//   int         -> qlonglong
//   float       -> double
//   str         -> QString
//   list        -> QVariantList
//   tuple       -> feusz::PyTuple
//   dict        -> QVariantMap (keys are strings)

#include <QMetaType>
#include <QString>
#include <QVariant>
#include <QVariantList>

namespace feusz {

struct PyTuple {
    QVariantList items;
    friend bool operator==(const PyTuple& a, const PyTuple& b) { return a.items == b.items; }
    friend bool operator!=(const PyTuple& a, const PyTuple& b) { return !(a == b); }
};

// A Python set (Veusz writes them as "set([...])", e.g. the twod_as_oned
// of HDF5 and FITS imports); the items in the order given
struct PySet {
    QVariantList items;
    friend bool operator==(const PySet& a, const PySet& b) { return a.items == b.items; }
    friend bool operator!=(const PySet& a, const PySet& b) { return !(a == b); }
};

// Python repr() of a float, e.g. 1.0, 0.1, 1e-05, 1e+16, nan, -inf.
QString pyReprFloat(double v);

// Python repr() of a str, choosing quotes and escapes as CPython does.
QString pyReprString(const QString& s);

// Veusz settingdb.ui_floattostring(): compact float text for editors,
// e.g. 0.5, 12345, 1e-06, 1.5e+20 -> "1.5e20".
QString uiFloatToString(double v, int maxdp = 14);

// Veusz utils.rrepr(): Python repr() with dict keys and set items sorted.
QString pyRepr(const QVariant& v);

// Python `a == b`: numbers compare by value across bool/int/float,
// lists and tuples are never equal to each other, containers compare
// element-wise, None equals only None.
bool pyEqual(const QVariant& a, const QVariant& b);

// Is the QVariant a sequence (list or tuple) or a set? Returns its items.
bool pySequence(const QVariant& v, QVariantList* items = nullptr);

} // namespace feusz

Q_DECLARE_METATYPE(feusz::PyTuple)
Q_DECLARE_METATYPE(feusz::PySet)
