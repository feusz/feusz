// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/readhdf5.h"

#include "core/dataset.h"
#include "core/datapath.h"
#include "core/error.h"

#ifdef FEUSZ_HAVE_HDF5
#include "core/hdf5util.h"

#include <QDateTime>
#include <QTemporaryDir>
#include <QFileInfo>

#include <functional>
#include <map>

namespace feusz {
namespace {

using hdf5::Id;

void check(bool ok) {
    if (!ok)
        throw Error(QStringLiteral("Cannot write HDF5 document"));
}

QByteArray key(const QString& name) {
    if (name.isEmpty() || name == QLatin1String(".") || name.contains(QLatin1Char('/')) ||
        name.contains(QChar::Null))
        throw Error(QStringLiteral("Invalid HDF5 name or tag '%1'").arg(name));
    return name.toUtf8();
}

Id group(hid_t parent, const char* name) {
    Id g(H5Gcreate2(parent, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT), H5Gclose);
    check(bool(g));
    return g;
}

void attribute(hid_t parent, const char* name, hid_t type, const void* value) {
    Id space(H5Screate(H5S_SCALAR), H5Sclose);
    Id attr(H5Acreate2(parent, name, type, space.get(), H5P_DEFAULT, H5P_DEFAULT), H5Aclose);
    check(attr && H5Awrite(attr.get(), type, value) >= 0);
}

void attribute(hid_t parent, const char* name, const Column& values) {
    const hsize_t n = values.size();
    Id space(H5Screate_simple(1, &n, nullptr), H5Sclose);
    Id attr(H5Acreate2(parent, name, H5T_NATIVE_DOUBLE, space.get(), H5P_DEFAULT, H5P_DEFAULT),
            H5Aclose);
    check(attr && H5Awrite(attr.get(), H5T_NATIVE_DOUBLE, values.data()) >= 0);
}

void attribute(hid_t parent, const char* name, const QByteArray& value) {
    Id type(H5Tcopy(H5T_C_S1), H5Tclose);
    check(type && H5Tset_size(type.get(), H5T_VARIABLE) >= 0 &&
          H5Tset_cset(type.get(), H5T_CSET_UTF8) >= 0);
    const char* bytes = value.constData();
    attribute(parent, name, type.get(), &bytes);
}

Id array(hid_t parent, const char* name, hid_t type, const std::vector<hsize_t>& shape,
         const void* values) {
    Id space(H5Screate_simple(int(shape.size()), shape.data(), nullptr), H5Sclose);
    check(bool(space));
    Id ds(H5Dcreate2(parent, name, type, space.get(), H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT),
          H5Dclose);
    check(ds && (!values || H5Dwrite(ds.get(), type, H5S_ALL, H5S_ALL, H5P_DEFAULT, values) >= 0));
    return ds;
}

void strings(hid_t parent, const char* name, const QStringList& values) {
    // Veusz decodes these byte strings explicitly as UTF-8.
    Id type(H5Tcopy(H5T_C_S1), H5Tclose);
    check(type && H5Tset_size(type.get(), H5T_VARIABLE) >= 0);
    std::vector<QByteArray> storage;
    storage.reserve(size_t(values.size()));
    std::vector<const char*> bytes;
    for (const QString& value : values) {
        if (value.contains(QChar::Null))
            throw Error(QStringLiteral("HDF5 strings cannot contain a NUL character"));
        storage.push_back(value.toUtf8());
        bytes.push_back(storage.back().constData());
    }
    array(parent, name, type.get(), {hsize_t(values.size())}, bytes.data());
}

void numbers(hid_t parent, const char* name, const Column& data) {
    array(parent, name, H5T_NATIVE_DOUBLE, {data.size()}, data.data());
}

void axis(hid_t parent, const QByteArray& prefix, const Dataset2D::Axis& a) {
    if (a.range)
        numbers(parent, (prefix + "range").constData(), {a.range->first, a.range->second});
    if (a.edge)
        numbers(parent, (prefix + "edge").constData(), *a.edge);
    if (a.cent)
        numbers(parent, (prefix + "cent").constData(), *a.cent);
}

void checkTexts(const QString& name, const QStringList& texts) {
    for (const QString& t : texts)
        if (t.contains(QChar::Null))
            throw Error(QStringLiteral("A text of dataset '%1' has a NUL character, which HDF5 "
                                       "cannot keep")
                            .arg(name));
}

void writeData(hid_t parent, QString name, const Dataset& dataset) {
    name.replace(QLatin1String("`"), QLatin1String("`BT"));
    name.replace(QLatin1String("/"), QLatin1String("`SL"));
    const QByteArray escaped = key(name);
    if (const auto* nd = dynamic_cast<const DatasetND*>(&dataset)) {
        const std::vector<hsize_t> dims(nd->shape().begin(), nd->shape().end());
        const Id ds = array(parent, escaped.constData(), H5T_NATIVE_DOUBLE, dims, nd->data().data());
        attribute(ds.get(), "vsz_datatype", "nd");
        return;
    }
    const Id g = group(parent, escaped.constData());
    const hid_t id = g.get();
    if (const auto* one = dynamic_cast<const Dataset1D*>(&dataset)) {
        attribute(id, "vsz_datatype", "1d");
        numbers(id, "data", one->data());
        if (one->serr())
            numbers(id, "serr", *one->serr());
        if (one->nerr())
            numbers(id, "nerr", *one->nerr());
        if (one->perr())
            numbers(id, "perr", *one->perr());
    } else if (const auto* two = dynamic_cast<const Dataset2D*>(&dataset)) {
        attribute(id, "vsz_datatype", "2d");
        axis(id, "x", two->xAxis());
        axis(id, "y", two->yAxis());
        const hsize_t cols = hsize_t(two->columnCount());
        const Id ds = array(id, "data", H5T_NATIVE_DOUBLE, {hsize_t(two->rowCount()), cols}, nullptr);
        if (!cols)
            return;
        // Stream rows without allocating a second copy of the image.
        Id space(H5Dget_space(ds.get()), H5Sclose);
        Id row(H5Screate_simple(1, &cols, nullptr), H5Sclose);
        hsize_t start[] = {0, 0};
        const hsize_t count[] = {1, cols};
        for (const Column& values : two->rows()) {
            check(H5Sselect_hyperslab(space.get(), H5S_SELECT_SET, start, nullptr, count, nullptr) >= 0);
            check(H5Dwrite(ds.get(), H5T_NATIVE_DOUBLE, row.get(), space.get(), H5P_DEFAULT,
                           values.data()) >= 0);
            ++start[0];
        }
    } else if (const auto* date = dynamic_cast<const DatasetDateTime*>(&dataset)) {
        attribute(id, "vsz_datatype", "date");
        numbers(id, "data", date->data());
    } else if (const auto* text = dynamic_cast<const DatasetText*>(&dataset)) {
        attribute(id, "vsz_datatype", "text");
        checkTexts(name, text->data());
        strings(id, "data", text->data());
    } else {
        throw Error(QStringLiteral("Cannot store dataset '%1' in HDF5").arg(name));
    }
}

void writeContents(hid_t file, const Vszh5Document& doc) {
    const Id root = group(file, "Veusz");
    const int version = 1;
    attribute(root.get(), "vsz_format", H5T_NATIVE_INT, &version);
    attribute(root.get(), "vsz_version", doc.veuszVersion.toUtf8());
    attribute(root.get(), "vsz_saved_at",
              QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toUtf8());
    const Id data = group(root.get(), "Data");
    for (const auto& [name, dataset] : doc.datasets)
        writeData(data.get(), name, *dataset);
    const Id document = group(root.get(), "Document");
    strings(document.get(), "document", {doc.script});
    const Id tags = group(document.get(), "Tags");
    for (const auto& [tag, names] : doc.tags)
        strings(tags.get(), key(tag).constData(), names);
}

// (Feusz, dataset hierarchy H5) one dataset of a plain file, as
// ImportFileHDF5 reads it
void writePlain(hid_t parent, const QString& leaf, const Dataset& dataset) {
    const QByteArray name = key(leaf);
    if (const auto* nd = dynamic_cast<const DatasetND*>(&dataset)) {
        const std::vector<hsize_t> dims(nd->shape().begin(), nd->shape().end());
        array(parent, name.constData(), H5T_NATIVE_DOUBLE, dims, nd->data().data());
    } else if (const auto* date = dynamic_cast<const DatasetDateTime*>(&dataset)) {
        numbers(parent, name.constData(), date->data());
        Id ds(H5Dopen2(parent, name.constData(), H5P_DEFAULT), H5Dclose);
        check(bool(ds));
        attribute(ds.get(), "vsz_convert_datetime", "veusz");
    } else if (const auto* one = dynamic_cast<const Dataset1D*>(&dataset)) {
        numbers(parent, name.constData(), one->data());
        const std::pair<const char*, const std::optional<Column>*> errors[] = {
            {" (+-)", &one->serr()}, {" (-)", &one->nerr()}, {" (+)", &one->perr()}};
        for (const auto& [suffix, err] : errors)
            if (*err)
                numbers(parent, (name + suffix).constData(), **err);
    } else if (const auto* two = dynamic_cast<const Dataset2D*>(&dataset)) {
        Column values;
        for (const Column& row : two->rows())
            values.insert(values.end(), row.begin(), row.end());
        const Id ds = array(parent, name.constData(), H5T_NATIVE_DOUBLE,
                            {hsize_t(two->rowCount()), hsize_t(two->columnCount())},
                            values.data());
        for (const auto& [prefix, a] : {std::pair{"vsz_x", &two->xAxis()},
                                        std::pair{"vsz_y", &two->yAxis()}}) {
            const QByteArray p(prefix);
            if (a->range)
                attribute(ds.get(), (p + "range").constData(),
                          Column{a->range->first, a->range->second});
            if (a->edge)
                attribute(ds.get(), (p + "edge").constData(), *a->edge);
            if (a->cent)
                attribute(ds.get(), (p + "cent").constData(), *a->cent);
        }
    } else if (const auto* text = dynamic_cast<const DatasetText*>(&dataset)) {
        strings(parent, name.constData(), text->data());
    } else {
        throw Error(QStringLiteral("Cannot write dataset '%1' to HDF5").arg(leaf));
    }
}

// HDF5 requires a seekable path. Only publish the finished file after
// flushing and closing HDF5, keeping memory use independent of file size.
// Stage on the destination volume when writing a file. A small system
// temporary partition must not limit the size of a scientific document.
void staged(QIODevice& output, const std::function<void(hid_t)>& contents) {
    const auto* target = qobject_cast<QFileDevice*>(&output);
    const QString base = target ? QFileInfo(target->fileName()).absolutePath() : QDir::tempPath();
    QTemporaryDir dir(QDir(base).filePath(QStringLiteral(".feusz-XXXXXX")));
    if (!dir.isValid())
        throw Error(dir.errorString());
    QFile source(dir.filePath(QStringLiteral("document.h5")));
    const QByteArray path = hdf5::filePath(source.fileName());
    hdf5::quietErrors(); // (a full disk is an error to report, not to print)
    Id file(H5Fcreate(path.constData(), H5F_ACC_EXCL, H5P_DEFAULT, H5P_DEFAULT), H5Fclose);
    check(bool(file));
    contents(file.get());
    check(H5Fflush(file.get(), H5F_SCOPE_GLOBAL) >= 0);
    check(file.reset() >= 0);
    if (!source.open(QIODevice::ReadOnly))
        throw Error(source.errorString());
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    while (!source.atEnd()) {
        const qint64 n = source.read(buffer.data(), buffer.size());
        if (n <= 0)
            throw Error(source.errorString());
        if (output.write(buffer.constData(), n) != n)
            throw Error(output.errorString());
    }
}

} // namespace

void writeDatasetsHdf5(const std::map<QString, std::shared_ptr<const Dataset>>& datasets,
                       QIODevice& output) {
    staged(output, [&](hid_t file) {
        // the groups made, by folder
        std::map<QString, Id> groups;
        std::function<hid_t(const QString&)> groupOf = [&](const QString& folder) -> hid_t {
            if (folder.isEmpty())
                return file;
            if (auto it = groups.find(folder); it != groups.end())
                return it->second.get();
            const hid_t parent = groupOf(datapath::folderOf(folder));
            return groups.emplace(folder, group(parent, key(datapath::leafOf(folder)).constData()))
                .first->second.get();
        };
        for (const auto& [name, dataset] : datasets) {
            for (QString f = datapath::folderOf(name); !f.isEmpty(); f = datapath::folderOf(f))
                if (datasets.count(f))
                    throw Error(QStringLiteral("'%1' is both a dataset and a folder: an HDF5 file "
                                               "cannot have the two")
                                    .arg(f));
            if (const auto* text = dynamic_cast<const DatasetText*>(dataset.get()))
                checkTexts(name, text->data());
            writePlain(groupOf(datapath::folderOf(name)), datapath::leafOf(name), *dataset);
        }
    });
}

void writeVszh5Document(const Vszh5Document& doc, QIODevice& output) {
    staged(output, [&](hid_t file) { writeContents(file, doc); });
}

} // namespace feusz
#else
namespace feusz {
void writeDatasetsHdf5(const std::map<QString, std::shared_ptr<const Dataset>>&, QIODevice&) {
    throw Error(QStringLiteral("Feusz was built without HDF5 support"));
}
void writeVszh5Document(const Vszh5Document&, QIODevice&) {
    throw Error(QStringLiteral("Feusz was built without HDF5 support"));
}
} // namespace feusz
#endif
