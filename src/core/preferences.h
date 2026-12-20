// SPDX-License-Identifier: GPL-3.0-or-later
// The user's preferences (Veusz setting/settingdb.py), kept as versioned
// JSON (plan §6): Veusz writes each value with repr() and reads it back
// with eval(); Feusz reads only JSON, checks every value's type against
// the known keys (others are dropped) and bounds lists, removing
// duplicates (Veusz' secure_dirs and recent lists grew without end).
#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>

namespace feusz {

class Preferences {
public:
    // The preferences in `filename` (none if it is missing or unreadable).
    explicit Preferences(QString filename);

    // The application's preferences, in its configuration directory
    static Preferences& instance();

    // The value of a known key (its default if unset); unknown keys
    // throw feusz::Error.
    QVariant value(const QString& key) const;
    // whether a known key has a value of its own (not its default)
    bool isSet(const QString& key) const { return m_values.contains(key); }
    // Set a known key to a value of its type (a list is deduplicated and
    // bounded); throws feusz::Error for an unknown key or a wrong type.
    // Saved at once.
    void setValue(const QString& key, const QVariant& value);
    // Several at once, saved once (all checked first: none is set if one
    // is wrong)
    void setValues(const QVariantMap& values);
    // Back to the default
    void reset(const QString& key);
    // Every key back to its default
    void resetAll();

    // Veusz addRecentFile(): `filename` (made absolute) first in
    // main_recentfiles, at most 10 kept
    void addRecentFile(const QString& filename);
    void removeRecentFile(const QString& filename);
    QStringList recentFiles() const;

    QString fileName() const { return m_filename; }
    // the problem with the last save ("" if none)
    QString saveError() const { return m_saveError; }

private:
    void load();
    void save();

    QString m_filename;
    QVariantMap m_values;
    QString m_saveError;
};

} // namespace feusz
