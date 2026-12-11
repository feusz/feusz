// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz utils/formatting.py formatNumber(): C formats ("%g", "%.2f") and
// Veusz' own: %Vg (switches to scientific outside 1e-2..1e4), %Ve
// (x10^{y} notation), %VE (SI suffixes). Minus signs are U+2212.
#pragma once

#include <QChar>
#include <QString>

namespace feusz::render {

// `decimalPoint` replaces "." in numbers (the document's locale).
QString formatNumber(double num, const QString& format, QChar decimalPoint = QLatin1Char('.'));

} // namespace feusz::render
