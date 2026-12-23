// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/contourtrace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace feusz::render {

ContourTracer::ContourTracer(std::vector<double> x, std::vector<double> y,
                             const std::vector<std::vector<double>>& z)
    : m_nx(x.size()), m_ny(y.size()), m_x(std::move(x)), m_y(std::move(y)) {
    m_z.assign(m_nx * m_ny, std::numeric_limits<double>::quiet_NaN());
    for (size_t j = 0; j < std::min(m_ny, z.size()); ++j)
        for (size_t i = 0; i < std::min(m_nx, z[j].size()); ++i)
            m_z[j * m_nx + i] = z[j][i];
}

bool ContourTracer::cellValid(size_t i, size_t j) const {
    return std::isfinite(z(i, j)) && std::isfinite(z(i + 1, j)) &&
           std::isfinite(z(i + 1, j + 1)) && std::isfinite(z(i, j + 1));
}

QPointF ContourTracer::cross(size_t ia, size_t ja, size_t ib, size_t jb, double level) const {
    // always from the same end, so the cells either side agree exactly
    if (std::pair(jb, ib) < std::pair(ja, ia)) {
        std::swap(ia, ib);
        std::swap(ja, jb);
    }
    const double za = z(ia, ja), zb = z(ib, jb);
    const double t = za == zb ? 0.5 : (level - za) / (zb - za);
    const QPointF a = at(ia, ja), b = at(ib, jb);
    return a + (b - a) * t;
}

namespace {

// the corners of cell (i, j) anticlockwise from its lowest x and y, and
// edge k from corner k to corner k + 1
constexpr std::array<std::array<int, 2>, 4> kCorner{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};

} // namespace

std::vector<ContourLine> ContourTracer::lines(double level) const {
    std::vector<ContourLine> out;
    if (m_nx < 2 || m_ny < 2)
        return out;
    // edges: horizontal (i, j)-(i + 1, j), then vertical (i, j)-(i, j + 1)
    const size_t nh = m_ny * (m_nx - 1);
    auto edgeId = [&](size_t i, size_t j, int k) -> size_t {
        switch (k) {
        case 0: return j * (m_nx - 1) + i;
        case 1: return nh + j * m_nx + i + 1;
        case 2: return (j + 1) * (m_nx - 1) + i;
        default: return nh + j * m_nx + i;
        }
    };
    auto edgePoint = [&](size_t id) {
        if (id < nh) {
            const size_t j = id / (m_nx - 1), i = id % (m_nx - 1);
            return cross(i, j, i + 1, j, level);
        }
        const size_t j = (id - nh) / m_nx, i = (id - nh) % m_nx;
        return cross(i, j, i, j + 1, level);
    };

    // each crossed edge leads to the next across its cell, with the
    // values of at least `level` on the left
    constexpr size_t none = size_t(-1);
    std::vector<size_t> next(nh + m_nx * (m_ny - 1), none);
    std::vector<bool> incoming(next.size(), false);
    auto link = [&](size_t from, size_t to) {
        next[from] = to;
        incoming[to] = true;
    };
    for (size_t j = 0; j + 1 < m_ny; ++j)
        for (size_t i = 0; i + 1 < m_nx; ++i) {
            if (!cellValid(i, j))
                continue;
            std::array<bool, 4> above;
            double sum = 0;
            for (int k = 0; k < 4; ++k) {
                const auto& c = kCorner[size_t(k)];
                const double v = z(i + size_t(c[0]), j + size_t(c[1]));
                above[size_t(k)] = v > level;
                sum += v;
            }
            // exits (above to below going anticlockwise) and entries
            std::vector<int> exits, entries;
            for (int k = 0; k < 4; ++k) {
                const bool a = above[size_t(k)], b = above[size_t((k + 1) % 4)];
                if (a && !b)
                    exits.push_back(k);
                else if (!a && b)
                    entries.push_back(k);
            }
            if (exits.size() == 1) {
                link(edgeId(i, j, exits[0]), edgeId(i, j, entries[0]));
            } else if (exits.size() == 2) {
                // a saddle: the mean value says which corners are joined
                const bool centreAbove = sum / 4 >= level;
                for (int k = 0; k < 4; ++k) {
                    const int prev = (k + 3) % 4;
                    if (centreAbove && !above[size_t(k)])
                        link(edgeId(i, j, prev), edgeId(i, j, k)); // around a low corner
                    else if (!centreAbove && above[size_t(k)])
                        link(edgeId(i, j, k), edgeId(i, j, prev)); // around a high corner
                }
            }
        }

    std::vector<bool> used(next.size(), false);
    auto follow = [&](size_t start) {
        ContourLine line;
        size_t e = start;
        while (e != none && !used[e]) {
            used[e] = true;
            line.push_back(edgePoint(e));
            e = next[e];
        }
        if (e == start)
            line.push_back(line.front()); // closed
        if (line.size() >= 2)
            out.push_back(std::move(line));
    };
    // lines ending at edges, then closed ones
    for (size_t e = 0; e < next.size(); ++e)
        if (next[e] != none && !incoming[e] && !used[e])
            follow(e);
    // (from the crossing after the first found, which more often puts
    // labels where Veusz' tracer does)
    for (size_t e = 0; e < next.size(); ++e)
        if (next[e] != none && !used[e])
            follow(next[e]);
    return out;
}

std::vector<ContourLine> ContourTracer::band(double lower, double upper, bool withLower) const {
    if (upper < lower)
        std::swap(lower, upper);
    if (!(lower < upper))
        return {};
    const auto aboveLower = [&](double v) { return withLower ? v >= lower : v > lower; };
    const auto aboveUpper = [&](double v) { return v > upper; };
    using Key = std::pair<double, double>;
    auto key = [](const QPointF& p) { return Key{p.x(), p.y()}; };
    // the outline edges of the region in each cell; those between cells
    // cancel out
    std::map<std::pair<Key, Key>, int> edges;
    auto addEdge = [&](const QPointF& a, const QPointF& b) {
        const Key ka = key(a), kb = key(b);
        if (ka == kb)
            return;
        auto rev = edges.find({kb, ka});
        if (rev != edges.end() && rev->second > 0) {
            if (--rev->second == 0)
                edges.erase(rev);
        } else {
            ++edges[{ka, kb}];
        }
    };
    for (size_t j = 0; j + 1 < m_ny; ++j)
        for (size_t i = 0; i + 1 < m_nx; ++i) {
            if (!cellValid(i, j))
                continue;
            // saddles, as in lines(): if the mean value is outside the band,
            // the region is in two pieces. They end where the outline leaves
            // the band through the level at the saddle.
            const double z0 = z(i, j), z1 = z(i + 1, j), z2 = z(i + 1, j + 1), z3 = z(i, j + 1);
            const auto saddle = [&](const auto& above) {
                return above(z0) == above(z2) && above(z1) == above(z3) && above(z0) != above(z1);
            };
            const double mean = (z0 + z1 + z2 + z3) / 4;
            const bool splitLower = mean < lower && saddle(aboveLower);
            const bool splitUpper = mean >= upper && saddle(aboveUpper);
            std::vector<std::vector<QPointF>> pieces(1);
            for (size_t k = 0; k < 4; ++k) {
                const size_t ia = i + size_t(kCorner[k][0]), ja = j + size_t(kCorner[k][1]);
                const size_t ib = i + size_t(kCorner[(k + 1) % 4][0]);
                const size_t jb = j + size_t(kCorner[(k + 1) % 4][1]);
                const double za = z(ia, ja), zb = z(ib, jb);
                if (aboveLower(za) && !aboveUpper(za))
                    pieces.back().push_back(at(ia, ja));
                const bool crossLower = aboveLower(za) != aboveLower(zb);
                const bool crossUpper = aboveUpper(za) != aboveUpper(zb);
                if (za <= zb) {
                    if (crossLower)
                        pieces.back().push_back(cross(ia, ja, ib, jb, lower));
                    if (crossUpper) {
                        pieces.back().push_back(cross(ia, ja, ib, jb, upper));
                        if (splitUpper)
                            pieces.emplace_back();
                    }
                } else {
                    if (crossUpper)
                        pieces.back().push_back(cross(ia, ja, ib, jb, upper));
                    if (crossLower) {
                        pieces.back().push_back(cross(ia, ja, ib, jb, lower));
                        if (splitLower)
                            pieces.emplace_back();
                    }
                }
            }
            if (pieces.size() > 1) {
                // (the last goes on in the first)
                pieces.front().insert(pieces.front().begin(), pieces.back().begin(),
                                      pieces.back().end());
                pieces.pop_back();
            }
            for (const std::vector<QPointF>& poly : pieces)
                if (poly.size() >= 3)
                    for (size_t k = 0; k < poly.size(); ++k)
                        addEdge(poly[k], poly[(k + 1) % poly.size()]);
        }

    // join the remaining edges into closed outlines
    std::multimap<Key, Key> from;
    for (const auto& [e, count] : edges)
        for (int c = 0; c < count; ++c)
            from.emplace(e.first, e.second);
    std::vector<ContourLine> out;
    while (!from.empty()) {
        auto it = from.begin();
        const Key start = it->first;
        ContourLine line{QPointF(start.first, start.second)};
        Key cur = it->second;
        from.erase(it);
        while (cur != start) {
            line.emplace_back(cur.first, cur.second);
            auto n = from.find(cur);
            if (n == from.end())
                break;
            cur = n->second;
            from.erase(n);
        }
        line.push_back(line.front());
        if (line.size() >= 4)
            out.push_back(std::move(line));
    }
    return out;
}

} // namespace feusz::render
