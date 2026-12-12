// SPDX-License-Identifier: GPL-3.0-or-later
// Raw DEFLATE decompression (RFC 1951) and CRC-32, for the compressed
// members of ZIP files such as numpy.savez_compressed()'s NPZ files
// (Veusz reads them with numpy.load()). Feusz' core has no zlib.
#pragma once

#include <QByteArray>

#include <cstdint>

namespace feusz {

// The data of the raw DEFLATE stream `in`. Throws feusz::Error if it is
// not valid or would be larger than `maxSize` bytes.
QByteArray inflateRaw(const QByteArray& in, qsizetype maxSize);

// The CRC-32 of `data` (as ZIP and zlib compute it)
std::uint32_t crc32(const QByteArray& data);

} // namespace feusz
