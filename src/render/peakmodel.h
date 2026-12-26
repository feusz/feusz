// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) What the operation "Fit peaks" fits: a sum of peaks of
// one shape on a baseline, and where such a fit starts from.
//
// Peak k (from 1) is at xk, of height hk over the baseline, and wk wide at
// half its height; a pseudo-Voigt peak is a part mk of a Lorentzian and 1 - mk
// of a Gaussian of that height and width. With one width for all, these are w
// and m. The baseline is b0 + b1*x.
#pragma once

#include "render/fit.h"

#include <QVariantMap>

#include <vector>

namespace feusz::render {

struct PeakModel {
    enum class Shape { Gaussian, Lorentzian, PseudoVoigt };
    Shape shape = Shape::Gaussian;
    int peaks = 0;
    int baseline = 0; // the number of its coefficients
    bool oneWidth = false;

    // the parameters, peak by peak, and then those of the baseline
    QStringList names() const;
    QString position(int k) const { return QStringLiteral("x%1").arg(k); }
    QString height(int k) const { return QStringLiteral("h%1").arg(k); }
    QString width(int k) const;
    QString mix(int k) const;                 // (empty: the shape has none)
    QString peakText(int k) const;            // as an expression of x
    QString baselineText() const;             // (empty: none)
    QString text() const;
    // the same, for parameters in the order of `names`
    FitFunction function(const QStringList& names) const;
    // the area of a peak of height and width 1, and its slope by `mix`
    double area(double mix) const;
    double areaSlope() const;
};

// How many peaks stand out of the baseline and the noise, upwards for `sign`
// 1 and downwards for -1: at least a tenth of the range of the data, and at
// least one
int countPeaks(const PeakModel& model, const std::vector<double>& x, const std::vector<double>& y,
               double sign);

// The values the parameters start from: those `given`, and the others found
// from the data. Peaks that make no top of their own are looked for where the
// others leave the most. `lower` and `upper` are the bounds of parameters.
QVariantMap peakStarts(const PeakModel& model, const std::vector<double>& x,
                       const std::vector<double>& y, const std::vector<double>& errors, double sign,
                       const QVariantMap& given, const QVariantMap& lower, const QVariantMap& upper);

} // namespace feusz::render
