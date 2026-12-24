// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/bsp.h (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#pragma once

#include "render/threed/fragment.h"

#include <vector>

namespace feusz::threed {

typedef std::vector<unsigned> IdxVector;

#define EMPTY_BSP_IDX (std::numeric_limits<unsigned>::max())

struct BSPRecord {
    BSPRecord() : minfragidxidx(0), nfrags(0), frontidx(EMPTY_BSP_IDX), backidx(EMPTY_BSP_IDX) {}

    // fragments stored in this node, in terms of the index to an array
    // of indexes, frag_idxs
    unsigned minfragidxidx, nfrags;
    // indices in bsp_recs to the BSPRecord items in front and behind
    unsigned frontidx, backidx;
};

// This class defines a specialised Binary Space Paritioning (BSP)
// buliding routine. 3D space is split recursively by planes to
// separate objects into front and back entries. The idea is to only
// use the BSP tree _once_, which is unlike normal uses of BSP. It is
// used to create a robust back->front ordering for a particular
// viewing direction. To avoid lots of dynamic memory allocation and
// to reduce overheads, the nodes in the BSP tree are stored in a
// vector.

class BSPBuilder {
public:
    // construct the BSP tree from the fragments given and a particular
    // viewing direction. (Feusz) If the rendering is cancelled (see
    // CancelScope) the tree has only the fragments ordered by then.
    BSPBuilder(FragmentVector& fragvec, Vec3 viewdirn);

    // return a vector of fragment indexes in drawing order
    IdxVector getFragmentIdxs(const FragmentVector& fragvec) const;

    // the nodes in the tree
    std::vector<BSPRecord> bsp_recs;
    // vector of indices to the fragments vector
    IdxVector frag_idxs;
};

} // namespace feusz::threed
