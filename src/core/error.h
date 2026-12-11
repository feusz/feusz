// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <stdexcept>

namespace feusz {

// Error raised by the document model and command interface.
// Mirrors the ValueError/KeyError raised by Veusz for invalid
// paths, names and values, so that callers (GUI, Python, CLI)
// can report the same diagnostics.
class Error : public std::runtime_error {
public:
    explicit Error(const QString& msg)
        : std::runtime_error(msg.toStdString()), m_msg(msg) {}
    const QString& message() const noexcept { return m_msg; }

private:
    QString m_msg;
};

} // namespace feusz
