// SPDX-License-Identifier: GPL-3.0-or-later
// Contours of values on a grid: Feusz' own tracer (marching squares), in
// place of the one Veusz takes from matplotlib (_nc_cntr). Its lines go
// through the same points, where the contour crosses the grid's edges
// (linearly interpolated), but may start elsewhere, run the other way or
// differ at saddles.
#pragma once

#include <QPointF>

#include <vector>

namespace feusz::render {

using ContourLine = std::vector<QPointF>;

class ContourTracer {
public:
    // `z` in rows (row 0 at y[0]), each as long as `x`; non-finite values
    // leave out the cells around them
    ContourTracer(std::vector<double> x, std::vector<double> y,
                  const std::vector<std::vector<double>>& z);

    // The lines where z is `level`: open lines end at the edges of the
    // grid or its missing cells; closed ones end at their start. Values
    // above `level` are on the left of each line (so that, as in Veusz,
    // a level that values only touch is drawn along them).
    std::vector<ContourLine> lines(double level) const;

    // The outlines of the regions where lower < z <= upper (or the other way
    // round if upper is less), as in Veusz and between the lines() of both
    // levels; holes are separate outlines, to be filled with the odd-even
    // rule. With `withLower` also where z is the lower one, which Veusz
    // leaves empty even for the lowest level.
    std::vector<ContourLine> band(double lower, double upper, bool withLower = false) const;

private:
    double z(size_t i, size_t j) const { return m_z[j * m_nx + i]; }
    QPointF at(size_t i, size_t j) const { return {m_x[i], m_y[j]}; }
    bool cellValid(size_t i, size_t j) const;
    // the point on the edge from grid point a to b where z is `level`
    QPointF cross(size_t ia, size_t ja, size_t ib, size_t jb, double level) const;

    size_t m_nx = 0, m_ny = 0;
    std::vector<double> m_x, m_y, m_z;
};

} // namespace feusz::render
