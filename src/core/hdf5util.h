// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QFile>
#include <hdf5.h>
#include <utility>

namespace feusz::hdf5 {

// An HDF5 identifier, closed when it goes.
class Id {
public:
    Id() = default;
    Id(hid_t id, herr_t (*close)(hid_t)) : m_id(id), m_close(close) {}
    Id(Id&& o) noexcept : m_id(std::exchange(o.m_id, H5I_INVALID_HID)), m_close(o.m_close) {}
    Id& operator=(Id&& o) noexcept {
        if (this != &o) {
            reset();
            m_id = std::exchange(o.m_id, H5I_INVALID_HID);
            m_close = o.m_close;
        }
        return *this;
    }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;
    ~Id() { reset(); }

    herr_t reset() {
        const hid_t id = std::exchange(m_id, H5I_INVALID_HID);
        return id >= 0 && m_close ? m_close(id) : 0;
    }
    hid_t get() const { return m_id; }
    explicit operator bool() const { return m_id >= 0; }

private:
    hid_t m_id = H5I_INVALID_HID;
    herr_t (*m_close)(hid_t) = nullptr;
};

// Errors reported as exceptions, not printed by the library (its error
// stack on stderr), on this thread
inline void quietErrors() { H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr); }

inline QByteArray filePath(const QString& filename) {
#ifdef Q_OS_WIN
    return filename.toUtf8();
#else
    return QFile::encodeName(filename);
#endif
}

} // namespace feusz::hdf5
