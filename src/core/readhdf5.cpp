// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/readhdf5.h"

#include "core/arrayshape.h"
#include "core/error.h"

#include <QScopeGuard>
#include <QFile>

namespace feusz {

bool isHdf5File(const QString& filename) {
    // at the start, or after a user block of 512, 1024, 2048, ... bytes
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray signature("\x89HDF\r\n\x1a\n", 8);
    for (qint64 at = 0; at + 8 <= f.size(); at = at == 0 ? 512 : at * 2)
        if (f.seek(at) && f.read(8) == signature)
            return true;
    return false;
}

} // namespace feusz

#ifdef FEUSZ_HAVE_HDF5

#include "core/hdf5util.h"
#include "core/linkedfile.h"

#include <QFile>

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace feusz {

namespace {

using hdf5::Id;

Id typeId(hid_t id) { return Id(id, H5Tclose); }

// h5py's name of an object (its path in the file)
QString objectName(hid_t obj) {
    const ssize_t n = H5Iget_name(obj, nullptr, 0);
    if (n <= 0)
        return QString();
    QByteArray buf(qsizetype(n) + 1, '\0');
    H5Iget_name(obj, buf.data(), size_t(n) + 1);
    return QString::fromUtf8(buf.constData(), qsizetype(n));
}

// The way down the groups of a file. Links can make a group its own
// descendant, or lead to the same groups in very many ways.
class GroupPath {
public:
    // Go into `group`: false if already in it
    bool enter(hid_t group) {
        const QByteArray id = identity(group);
        if (std::find(m_groups.begin(), m_groups.end(), id) != m_groups.end())
            return false;
        if (m_groups.size() >= maxDepth)
            throw Error(QStringLiteral("The groups of the HDF5 file are nested more than %1 deep")
                            .arg(maxDepth));
        m_groups.push_back(id);
        return true;
    }
    void leave() { m_groups.pop_back(); }
    void countObject() {
        if (++m_objects > maxObjects)
            throw Error(QStringLiteral("The HDF5 file has more than %1 objects").arg(maxObjects));
    }

private:
    static constexpr size_t maxDepth = 100;
    static constexpr int maxObjects = 200000;

    // the file and the place in it
    static QByteArray identity(hid_t obj) {
#if H5_VERSION_GE(1, 12, 0)
        H5O_info2_t info;
        if (H5Oget_info3(obj, &info, H5O_INFO_BASIC) < 0)
            throw Error(QStringLiteral("Cannot read a group of the HDF5 file"));
        const auto& place = info.token;
#else
        H5O_info_t info;
        if (H5Oget_info(obj, &info) < 0)
            throw Error(QStringLiteral("Cannot read a group of the HDF5 file"));
        const auto& place = info.addr;
#endif
        return QByteArray(reinterpret_cast<const char*>(&info.fileno), sizeof info.fileno) +
               QByteArray(reinterpret_cast<const char*>(&place), sizeof place);
    }

    std::vector<QByteArray> m_groups;
    int m_objects = 0;
};

// --------------------------------------------------------------------------
// Values (Veusz convertDatasetToObject(): numbers or text)

enum class Kind { Number, Integer, Text, VarText, Invalid };

// How the elements of an HDF5 type are read into memory
struct ElementType {
    Kind kind = Kind::Invalid;
    Id mem;                         // the memory type to read them as
    std::vector<qsizetype> subdims; // of an array type, the dimensions it adds
    bool isSigned = false;          // Integer: the raw integers' sign
};

ElementType elementType(hid_t type) {
    ElementType e;
    switch (H5Tget_class(type)) {
    case H5T_INTEGER:
    case H5T_FLOAT:
        // numpy kinds b, i, u and f: converted to float64 by the library
        e.kind = Kind::Number;
        e.mem = typeId(H5Tcopy(H5T_NATIVE_DOUBLE));
        break;
    case H5T_ENUM: {
        // h5py: the enumeration's integers (numpy bool for FALSE/TRUE)
        const Id base = typeId(H5Tget_super(type));
        e.kind = Kind::Integer;
        e.isSigned = H5Tget_sign(base.get()) == H5T_SGN_2;
        e.mem = typeId(H5Tget_native_type(type, H5T_DIR_ASCEND));
        break;
    }
    case H5T_BITFIELD:
        e.kind = Kind::Integer;
        e.mem = typeId(H5Tget_native_type(type, H5T_DIR_ASCEND));
        break;
    case H5T_STRING:
        if (H5Tis_variable_str(type) > 0) {
            e.kind = Kind::VarText;
            e.mem = typeId(H5Tcopy(H5T_C_S1));
            H5Tset_size(e.mem.get(), H5T_VARIABLE);
            H5Tset_cset(e.mem.get(), H5Tget_cset(type));
        } else {
            e.kind = Kind::Text;
            e.mem = typeId(H5Tcopy(type));
        }
        break;
    case H5T_ARRAY: {
        // numbers with more dimensions (only in compound datasets here)
        const Id base = typeId(H5Tget_super(type));
        const H5T_class_t c = H5Tget_class(base.get());
        if (c != H5T_INTEGER && c != H5T_FLOAT)
            break;
        const int n = H5Tget_array_ndims(type);
        if (n <= 0)
            break;
        std::vector<hsize_t> dims(size_t(n), 0);
        H5Tget_array_dims2(type, dims.data());
        e.kind = Kind::Number;
        e.mem = typeId(H5Tarray_create2(H5T_NATIVE_DOUBLE, unsigned(n), dims.data()));
        for (hsize_t d : dims)
            e.subdims.push_back(qsizetype(d));
        break;
    }
    default:
        break; // compound, reference, opaque, variable length sequences
    }
    if (!e.mem)
        e.kind = Kind::Invalid;
    return e;
}

// A dataset or an attribute to read
struct Source {
    hid_t id;
    bool attribute;
    Id type() const { return typeId(attribute ? H5Aget_type(id) : H5Dget_type(id)); }
    Id space() const { return Id(attribute ? H5Aget_space(id) : H5Dget_space(id), H5Sclose); }
    herr_t read(hid_t mem, void* buf) const {
        return attribute ? H5Aread(id, mem, buf)
                         : H5Dread(id, mem, H5S_ALL, H5S_ALL, H5P_DEFAULT, buf);
    }
};

// Refuse a dataset that claims to be large but holds next to nothing: a
// small file could otherwise use up the memory. Deflate, the strongest usual
// filter, makes data at most 1032 times smaller.
void checkStoredSize(hid_t dataset, size_t count, size_t elementSize) {
    constexpr double alwaysAllowed = 512.0 * 1024 * 1024;
    constexpr double maxRatio = 1100;
    const double size = double(count) * double(elementSize);
    if (size <= alwaysAllowed || size <= maxRatio * double(H5Dget_storage_size(dataset)))
        return;
    // (the data of a virtual dataset are in other files)
    const Id plist(H5Dget_create_plist(dataset), H5Pclose);
    if (H5Pget_layout(plist.get()) != H5D_VIRTUAL)
        throw Error(QStringLiteral("HDF5 array is too large for the data stored"));
}

double rawInteger(const char* p, size_t size, bool isSigned) {
    auto get = [&](auto v) {
        std::memcpy(&v, p, sizeof v);
        return double(v);
    };
    switch (size) {
    case 1: return isSigned ? get(qint8()) : get(quint8());
    case 2: return isSigned ? get(qint16()) : get(quint16());
    case 4: return isSigned ? get(qint32()) : get(quint32());
    case 8: return isSigned ? get(qint64()) : get(quint64());
    default: return std::numeric_limits<double>::quiet_NaN();
    }
}

// The texts read that are not UTF-8
struct InvalidTexts {
    qsizetype count = 0;
    qsizetype first = 0; // (from 0)
    QString problem;     // of the first (invalidUtf8())

    QString read(const char* p, size_t n, qsizetype index) {
        const auto bytes = QByteArray::fromRawData(p, qsizetype(n));
        if (!bytes.isValidUtf8() && ++count == 1) {
            first = index;
            problem = invalidUtf8(bytes);
        }
        return QString::fromUtf8(bytes);
    }
};

// The values of a dataset or attribute, or of one member of a compound
// dataset, as h5py reads them; nullopt where Veusz' convertDatasetToObject()
// raises ConvertError (types that are not numbers or text).
std::optional<ImportArray> readValuesUnguarded(const Source& src, const char* member,
                                               InvalidTexts* invalid) {
    InvalidTexts unused;
    InvalidTexts& texts = invalid ? *invalid : unused;
    const Id fileType = src.type();
    if (!fileType)
        return std::nullopt;
    Id type;
    if (member) {
        const int i = H5Tget_member_index(fileType.get(), member);
        if (i < 0)
            throw Error(QStringLiteral("No column '%1' in HDF5 dataset")
                            .arg(QString::fromUtf8(member)));
        type = typeId(H5Tget_member_type(fileType.get(), unsigned(i)));
    } else {
        type = typeId(H5Tcopy(fileType.get()));
    }
    const ElementType e = elementType(type.get());
    if (e.kind == Kind::Invalid)
        return std::nullopt;

    const Id space = src.space();
    if (H5Sget_simple_extent_type(space.get()) == H5S_NULL)
        return std::nullopt; // (h5py Empty)
    const int rank = H5Sget_simple_extent_ndims(space.get());
    if (rank < 0)
        return std::nullopt;
    std::vector<hsize_t> dims(size_t(rank), 0);
    if (H5Sget_simple_extent_dims(space.get(), dims.data(), nullptr) < 0)
        throw Error(QStringLiteral("Cannot determine HDF5 array dimensions"));
    size_t count = 1;
    ImportArray out;
    for (hsize_t d : dims) {
        if (d > hsize_t(std::numeric_limits<qsizetype>::max()) ||
            (d && count > std::numeric_limits<size_t>::max() / d))
            throw Error(QStringLiteral("HDF5 array dimensions are too large"));
        count *= size_t(d);
        out.shape.push_back(qsizetype(d));
    }
    out.shape.insert(out.shape.end(), e.subdims.begin(), e.subdims.end());
    if (!arraySize(out.shape))
        throw Error(QStringLiteral("HDF5 array dimensions are too large"));

    // a member is read through a compound type holding only it
    Id mem;
    const size_t elemSize = H5Tget_size(e.mem.get());
    if (member) {
        mem = typeId(H5Tcreate(H5T_COMPOUND, elemSize));
        H5Tinsert(mem.get(), member, 0, e.mem.get());
    } else {
        mem = typeId(H5Tcopy(e.mem.get()));
    }
    if (!elemSize || count > size_t(std::numeric_limits<qsizetype>::max()) / elemSize)
        throw Error(QStringLiteral("HDF5 array is too large"));
    if (!src.attribute)
        checkStoredSize(src.id, count, H5Tget_size(fileType.get()));
    if (e.kind == Kind::Number) {
        // The conversion type is double or an array of doubles. HDF5 can
        // populate the final vector directly, including compound members.
        out.values.resize(count * elemSize / sizeof(double));
        if (count && src.read(mem.get(), out.values.data()) < 0)
            throw Error(QStringLiteral("Cannot read HDF5 numeric data"));
        return out;
    }
    std::vector<char> buf(std::max<size_t>(count * elemSize, 1));
    // (texts of any length: HDF5 allocated each, whatever happens next)
    const auto reclaim = qScopeGuard([&] {
        if (e.kind != Kind::VarText)
            return;
#if H5_VERSION_GE(1, 12, 0)
        H5Treclaim(mem.get(), space.get(), H5P_DEFAULT, buf.data());
#else
        H5Dvlen_reclaim(mem.get(), space.get(), H5P_DEFAULT, buf.data());
#endif
    });
    if (src.read(mem.get(), buf.data()) < 0)
        throw Error(QStringLiteral("Cannot read HDF5 data"));

    switch (e.kind) {
    case Kind::Number:
        break; // handled above
    case Kind::Integer:
        for (size_t i = 0; i < count; ++i)
            out.values.push_back(rawInteger(buf.data() + i * elemSize, elemSize, e.isSigned));
        break;
    case Kind::Text:
        // numpy bytes: without the trailing NULs; Veusz bconv() decodes them
        out.texts = QStringList();
        for (size_t i = 0; i < count; ++i) {
            const char* p = buf.data() + i * elemSize;
            size_t n = elemSize;
            while (n > 0 && p[n - 1] == '\0')
                --n;
            *out.texts << texts.read(p, n, qsizetype(i));
        }
        break;
    case Kind::VarText: {
        out.texts = QStringList();
        for (size_t i = 0; i < count; ++i) {
            char* p = nullptr;
            std::memcpy(&p, buf.data() + i * elemSize, sizeof p);
            *out.texts << (p ? texts.read(p, std::strlen(p), qsizetype(i)) : QString());
        }
        break;
    }
    case Kind::Invalid:
        break;
    }
    return out;
}

std::optional<ImportArray> readValues(const Source& src, const char* member = nullptr,
                                      InvalidTexts* invalid = nullptr) {
    const auto tooLarge = [] {
        return Error(QStringLiteral("There is not enough memory for the HDF5 array"));
    };
    try {
        return readValuesUnguarded(src, member, invalid);
    } catch (const std::bad_alloc&) {
        throw tooLarge();
    } catch (const std::length_error&) {
        throw tooLarge();
    }
}

// numpy array.tolist(), or the item of a 0-dimensional array
QVariant toVariant(const ImportArray& a) {
    std::function<QVariant(size_t, size_t)> build = [&](size_t d, size_t flat) -> QVariant {
        if (d == a.ndim())
            return a.texts ? QVariant((*a.texts)[qsizetype(flat)]) : QVariant(a.values[flat]);
        size_t stride = 1;
        for (size_t k = d + 1; k < a.ndim(); ++k)
            stride *= size_t(a.shape[k]);
        QVariantList l;
        for (qsizetype i = 0; i < a.shape[d]; ++i)
            l << build(d + 1, flat + size_t(i) * stride);
        return l;
    };
    return build(0, 0);
}

// Veusz auto_deref_attr(): an attribute's value, reading the dataset an
// object reference refers to; invalid if it cannot be read
QVariant attributeValue(hid_t obj, const QString& name) {
    const Id attr(H5Aopen(obj, name.toUtf8().constData(), H5P_DEFAULT), H5Aclose);
    if (!attr)
        return QVariant();
    const Id type = typeId(H5Aget_type(attr.get()));
    try {
        if (H5Tget_class(type.get()) != H5T_REFERENCE) {
            const auto v = readValues(Source{attr.get(), true});
            return v ? toVariant(*v) : QVariant();
        }
        // a reference to a dataset: its data (only single references)
        const Id space(H5Aget_space(attr.get()), H5Sclose);
        if (H5Sget_simple_extent_npoints(space.get()) != 1)
            return QVariant();
#if H5_VERSION_GE(1, 12, 0)
        H5R_ref_t ref;
        if (H5Aread(attr.get(), H5T_STD_REF, &ref) < 0)
            return QVariant();
        const Id target(H5Ropen_object(&ref, H5P_DEFAULT, H5P_DEFAULT), H5Oclose);
        H5Rdestroy(&ref);
#else
        hobj_ref_t ref;
        if (H5Aread(attr.get(), H5T_STD_REF_OBJ, &ref) < 0)
            return QVariant();
        const Id target(H5Rdereference2(attr.get(), H5P_DEFAULT, H5R_OBJECT, &ref), H5Oclose);
#endif
        if (!target || H5Iget_type(target.get()) != H5I_DATASET)
            return QVariant();
        const auto v = readValues(Source{target.get(), false});
        return v ? toVariant(*v) : QVariant();
    } catch (const Error&) {
        return QVariant();
    }
}

QStringList attributeNames(hid_t obj) {
    QStringList names;
    H5Aiterate2(
        obj, H5_INDEX_NAME, H5_ITER_INC, nullptr,
        [](hid_t, const char* name, const H5A_info_t*, void* data) -> herr_t {
            static_cast<QStringList*>(data)->append(QString::fromUtf8(name));
            return 0;
        },
        &names);
    return names;
}

// Python float(): a number, a one-element array, or text
std::optional<double> pyFloat(const QVariant& v) {
    if (v.metaType().id() == QMetaType::QVariantList) {
        const QVariantList l = v.toList();
        return l.size() == 1 ? pyFloat(l[0]) : std::nullopt;
    }
    bool ok = false;
    const double d = v.metaType().id() == QMetaType::QString
                         ? v.toString().trimmed().toDouble(&ok)
                         : v.toDouble(&ok);
    return ok ? std::optional(d) : std::nullopt;
}

// An HDF5 file, opened to read
Id openFile(const QString& filename) {
    hdf5::quietErrors();
    const QByteArray path = hdf5::filePath(filename);
    Id file(H5Fopen(path.constData(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    if (!file)
        throw Error(QStringLiteral("Cannot open HDF5 file '%1'").arg(filename));
    return file;
}

// The names of the links in a group, in name order
QByteArrayList rawLinkNames(hid_t group) {
    QByteArrayList names;
    H5Literate(
        group, H5_INDEX_NAME, H5_ITER_INC, nullptr,
        [](hid_t, const char* n, const H5L_info_t*, void* data) -> herr_t {
            static_cast<QByteArrayList*>(data)->append(n);
            return 0;
        },
        &names);
    return names;
}

QStringList linkNames(hid_t group) {
    QStringList names;
    for (const QByteArray& n : rawLinkNames(group))
        names << QString::fromUtf8(n);
    return names;
}

// --------------------------------------------------------------------------
// Veusz OperationDataImportHDF5

class Hdf5Import {
public:
    explicit Hdf5Import(const Hdf5ImportParams& params)
        : m_params(params), m_import(params.array) {}

    ImportedDatasets run(const QString& filename) {
        const Id file = openFile(filename);
        for (const QString& item : m_params.items) {
            QStringList names;
            for (const QString& p : item.split(QLatin1Char('/')))
                if (!p.isEmpty())
                    names << p;
            // down to a dataset; a name after it is a column of it
            Id node(H5Oopen(file.get(), "/", H5P_DEFAULT), H5Oclose);
            while (!names.isEmpty() && H5Iget_type(node.get()) != H5I_DATASET) {
                Id child(H5Oopen(node.get(), names.front().toUtf8().constData(), H5P_DEFAULT),
                         H5Oclose);
                if (!child)
                    throw Error(QStringLiteral("Cannot find '%1' in HDF5 file").arg(item));
                node = std::move(child);
                names.pop_front();
            }
            walkFile(node.get(), names);
        }
        return m_import.finish();
    }

private:
    // Veusz readDataset(): `attrs` are the attributes of the dataset or
    // column (names without the column suffix) and their objects
    void readDataset(const Source& src, const char* member,
                     const std::vector<std::pair<QString, QString>>& attrs, hid_t attrObj,
                     const QString& dsname) {
        QVariantMap options;
        std::optional<double> fillValue;
        for (const auto& [key, attrName] : attrs) {
            if (key.startsWith(QLatin1String("vsz_"))) {
                options[key.mid(4)] = attributeValue(attrObj, attrName);
            } else if (key == QLatin1String("_FillValue") ||
                       key == QLatin1String("missing_data")) {
                if (const auto f = pyFloat(attributeValue(attrObj, attrName)))
                    fillValue = f;
            }
        }
        auto data = readValues(src, member);
        if (data)
            m_import.add(std::move(*data), options, dsname, fillValue);
    }

    // Veusz walkFile()
    void walkFile(hid_t item, const QStringList& names) {
        m_path.countObject();
        const QString name = objectName(item);
        if (H5Iget_type(item) == H5I_DATASET) {
            const Id type = typeId(H5Dget_type(item));
            const H5T_class_t cls = H5Tget_class(type.get());
            if (cls == H5T_COMPOUND) {
                // a table: its columns, with the attributes for them
                QStringList columns = names;
                if (columns.isEmpty()) {
                    const int n = H5Tget_nmembers(type.get());
                    for (int i = 0; i < n; ++i) {
                        char* m = H5Tget_member_name(type.get(), unsigned(i));
                        columns << QString::fromUtf8(m);
                        H5free_memory(m);
                    }
                }
                const QStringList attrNames = attributeNames(item);
                for (const QString& col : columns) {
                    // Veusz filterAttrsByName(): vsz_KEY_COLUMN as vsz_KEY
                    const QString suffix = QLatin1Char('_') + col.trimmed();
                    std::vector<std::pair<QString, QString>> attrs;
                    for (const QString& a : attrNames)
                        if (a.startsWith(QLatin1String("vsz_")) && a.endsWith(suffix))
                            attrs.emplace_back(a.chopped(suffix.size()), a);
                    readDataset(Source{item, false}, col.toUtf8().constData(), attrs, item,
                                name + QLatin1Char('/') + col);
                }
            } else if (cls == H5T_ARRAY || cls == H5T_OPAQUE) {
                // numpy kind 'V' without fields: Veusz fails
                throw Error(QStringLiteral("Cannot import HDF5 dataset '%1'").arg(name));
            } else {
                std::vector<std::pair<QString, QString>> attrs;
                for (const QString& a : attributeNames(item))
                    attrs.emplace_back(a, a);
                readDataset(Source{item, false}, nullptr, attrs, item, name);
            }
        } else if (H5Iget_type(item) == H5I_GROUP) {
            if (!m_path.enter(item))
                return; // (its data are being read)
            QStringList children = linkNames(item);
            std::sort(children.begin(), children.end()); // Python sorted()
            for (const QString& c : children) {
                const Id child(H5Oopen(item, c.toUtf8().constData(), H5P_DEFAULT), H5Oclose);
                if (child) // (dangling links: "this does happen!")
                    walkFile(child.get(), {});
            }
            m_path.leave();
        }
    }

    const Hdf5ImportParams& m_params;
    ArrayImport m_import;
    GroupPath m_path;
};

} // namespace

bool hdf5Supported() {
    return true;
}

namespace {

// numpy's name of an HDF5 type, as h5py gives it (for tool tips)
QString rawTypeName(hid_t type) {
    const size_t size = H5Tget_size(type);
    switch (H5Tget_class(type)) {
    case H5T_INTEGER:
        return QStringLiteral("%1int%2")
            .arg(H5Tget_sign(type) == H5T_SGN_2 ? QString() : QStringLiteral("u"))
            .arg(size * 8);
    case H5T_FLOAT:
        return QStringLiteral("float%1").arg(size * 8);
    case H5T_STRING:
        return H5Tis_variable_str(type) > 0 ? QStringLiteral("object")
                                             : QStringLiteral("|S%1").arg(size);
    case H5T_ENUM:
        return QStringLiteral("enum");
    case H5T_ARRAY: {
        const Id base = typeId(H5Tget_super(type));
        return QStringLiteral("array of %1").arg(rawTypeName(base.get()));
    }
    default:
        return QStringLiteral("void");
    }
}

// Veusz computedatatype() of an HDF5 type, and the dimensions an array
// type adds to its dataset's
QString simpleType(hid_t type, std::vector<qsizetype>& subdims) {
    switch (H5Tget_class(type)) {
    case H5T_INTEGER:
    case H5T_FLOAT:
    case H5T_ENUM:
    case H5T_BITFIELD:
        return QStringLiteral("numeric");
    case H5T_STRING:
        return QStringLiteral("text");
    case H5T_ARRAY: {
        const int n = H5Tget_array_ndims(type);
        if (n > 0) {
            std::vector<hsize_t> dims(size_t(n), 0);
            H5Tget_array_dims2(type, dims.data());
            for (hsize_t d : dims)
                subdims.push_back(qsizetype(d));
        }
        const Id base = typeId(H5Tget_super(type));
        std::vector<qsizetype> unused;
        return simpleType(base.get(), unused);
    }
    default:
        return QStringLiteral("invalid");
    }
}

std::vector<qsizetype> spaceShape(hid_t dataset) {
    const Id space(H5Dget_space(dataset), H5Sclose);
    const int n = H5Sget_simple_extent_ndims(space.get());
    std::vector<hsize_t> dims(size_t(std::max(n, 0)), 0);
    if (n > 0)
        H5Sget_simple_extent_dims(space.get(), dims.data(), nullptr);
    return std::vector<qsizetype>(dims.begin(), dims.end());
}

// Veusz addsub(): the children of a group, by name
void addTreeChildren(ImportTreeNode& parent, hid_t group, GroupPath& path) {
    if (!path.enter(group))
        return;
    QStringList names = linkNames(group);
    std::sort(names.begin(), names.end());
    for (const QString& n : names) {
        const Id child(H5Oopen(group, n.toUtf8().constData(), H5P_DEFAULT), H5Oclose);
        if (!child)
            continue;
        path.countObject();
        ImportTreeNode node;
        node.fullName = objectName(child.get());
        node.name = node.fullName.section(QLatin1Char('/'), -1);
        if (H5Iget_type(child.get()) == H5I_GROUP) {
            node.type = ImportTreeNode::Type::Group;
            addTreeChildren(node, child.get(), path);
        } else if (H5Iget_type(child.get()) == H5I_DATASET) {
            const Id type = typeId(H5Dget_type(child.get()));
            const std::vector<qsizetype> shape = spaceShape(child.get());
            const H5T_class_t cls = H5Tget_class(type.get());
            if (cls == H5T_OPAQUE || cls == H5T_REFERENCE || cls == H5T_VLEN)
                continue; // (types h5py or Veusz cannot use)
            if (cls == H5T_COMPOUND) {
                // a table, and its columns (with their own vsz_ attributes)
                node.type = ImportTreeNode::Type::Table;
                node.shape = shape;
                const QStringList attrNames = attributeNames(child.get());
                QStringList columns;
                const int count = H5Tget_nmembers(type.get());
                for (int i = 0; i < count; ++i) {
                    char* m = H5Tget_member_name(type.get(), unsigned(i));
                    columns << QString::fromUtf8(m);
                    H5free_memory(m);
                }
                std::vector<std::pair<QString, ImportTreeNode>> sorted;
                for (int i = 0; i < count; ++i) {
                    const Id mtype = typeId(H5Tget_member_type(type.get(), unsigned(i)));
                    ImportTreeNode col;
                    col.type = ImportTreeNode::Type::Data;
                    col.name = columns[i];
                    col.fullName = node.fullName + QLatin1Char('/') + columns[i];
                    col.shape = shape;
                    col.dataType = simpleType(mtype.get(), col.shape);
                    col.rawType = rawTypeName(mtype.get());
                    const QString suffix = QLatin1Char('_') + columns[i].trimmed();
                    for (const QString& a : attrNames)
                        if (a.startsWith(QLatin1String("vsz_")) && a.endsWith(suffix))
                            col.attrs.insert(a.chopped(suffix.size()),
                                             attributeValue(child.get(), a));
                    sorted.emplace_back(columns[i], std::move(col));
                }
                std::sort(sorted.begin(), sorted.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                for (auto& [name, col] : sorted)
                    node.children.push_back(std::move(col));
            } else {
                node.type = ImportTreeNode::Type::Data;
                node.shape = shape;
                node.dataType = simpleType(type.get(), node.shape);
                node.rawType = rawTypeName(type.get());
                for (const QString& a : attributeNames(child.get()))
                    if (a.startsWith(QLatin1String("vsz_")))
                        node.attrs.insert(a, attributeValue(child.get(), a));
            }
        } else {
            continue;
        }
        parent.children.push_back(std::move(node));
    }
    path.leave();
}

} // namespace

ImportTreeNode hdf5Tree(const QString& filename) {
    // Veusz constructTree()
    const Id file = openFile(filename);
    const Id root(H5Oopen(file.get(), "/", H5P_DEFAULT), H5Oclose);
    ImportTreeNode tree;
    tree.name = QStringLiteral("/");
    GroupPath path;
    addTreeChildren(tree, root.get(), path);
    return tree;
}

ImportedDatasets importHdf5(const QString& filename, const Hdf5ImportParams& params) {
    return Hdf5Import(params).run(filename);
}

Vszh5Document readVszh5Document(const QString& filename) {
    const Id file = openFile(filename);
    const QString notVeusz =
        QStringLiteral("HDF5 file '%1' is not a Veusz saved document").arg(filename);
    const Id veusz(H5Oopen(file.get(), "Veusz", H5P_DEFAULT), H5Oclose);
    if (!veusz || H5Aexists(veusz.get(), "vsz_format") <= 0 ||
        H5Aexists(veusz.get(), "vsz_version") <= 0)
        throw Error(notVeusz);
    Vszh5Document out;
    out.veuszVersion = attributeValue(veusz.get(), QStringLiteral("vsz_version")).toString();
    const int format = attributeValue(veusz.get(), QStringLiteral("vsz_format")).toInt();
    if (format > 1)
        throw Error(QStringLiteral("This document version (%1) is not supported. It was "
                                   "written by Veusz %2. Feusz supports document version 1.")
                        .arg(format)
                        .arg(out.veuszVersion));

    // the children of a group that are there (h5py group[name])
    auto open = [](hid_t group, const QByteArray& name) {
        if (H5Lexists(group, name.constData(), H5P_DEFAULT) <= 0)
            return Id();
        return Id(H5Oopen(group, name.constData(), H5P_DEFAULT), H5Oclose);
    };
    auto values = [&](hid_t group, const QByteArray& name,
                      InvalidTexts* invalid = nullptr) -> std::optional<ImportArray> {
        const Id ds = open(group, name);
        if (!ds || H5Iget_type(ds.get()) != H5I_DATASET)
            return std::nullopt;
        return readValues(Source{ds.get(), false}, nullptr, invalid);
    };
    // the name of a dataset or tag that is not in `used`; what is not UTF-8
    // is replaced, which may give a name that is there
    auto readName = [&](const QByteArray& raw, const QString& kind, const auto& used) {
        QString name = QString::fromUtf8(raw);
        if (!raw.isValidUtf8()) {
            while (used.contains(name))
                name += QLatin1Char('_');
            out.invalidText << QStringLiteral("The name of %1 '%2' is not valid UTF-8")
                                   .arg(kind, name);
        }
        return name;
    };
    auto report = [&](const InvalidTexts& bad, const QString& kind, const QString& name) {
        if (bad.count == 1)
            out.invalidText << QStringLiteral("Text %1 of %2 '%3' is not valid UTF-8")
                                   .arg(bad.first + 1)
                                   .arg(kind, name);
        else if (bad.count > 1)
            out.invalidText << QStringLiteral("%1 texts of %2 '%3' are not valid UTF-8, the "
                                              "first is text %4")
                                   .arg(bad.count)
                                   .arg(kind, name)
                                   .arg(bad.first + 1);
    };
    auto column = [&](hid_t group, const char* name) -> std::optional<Column> {
        auto v = values(group, name);
        if (!v || v->texts)
            return std::nullopt;
        return std::move(v->values);
    };

    // the script, as text (Veusz: document[0])
    const Id docgrp = open(veusz.get(), "Document");
    InvalidTexts badScript;
    const auto script =
        docgrp ? values(docgrp.get(), "document", &badScript) : std::nullopt;
    if (!script || !script->texts || script->texts->isEmpty())
        throw Error(notVeusz);
    out.script = script->texts->front();
    if (badScript.count && badScript.first == 0)
        out.invalidText << badScript.problem;

    // Veusz loadHDF5Datasets(): the data of each dataset by its type
    if (const Id data = open(veusz.get(), "Data")) {
        for (const QByteArray& escaped : rawLinkNames(data.get())) {
            const Id grp = open(data.get(), escaped);
            if (!grp)
                continue;
            // Veusz unescapeHDFDataName()
            QByteArray unescaped = escaped;
            unescaped.replace("`SL", "/");
            unescaped.replace("`BT", "`");
            const QString name = readName(unescaped, QStringLiteral("dataset"), out.datasets);
            const QString type =
                attributeValue(grp.get(), QStringLiteral("vsz_datatype")).toString();
            std::shared_ptr<const Dataset> ds;
            if (type == QLatin1String("1d")) {
                auto d = column(grp.get(), "data");
                if (d)
                    ds = std::make_shared<Dataset1D>(std::move(*d), column(grp.get(), "serr"),
                                                     column(grp.get(), "nerr"),
                                                     column(grp.get(), "perr"));
            } else if (type == QLatin1String("2d")) {
                const auto d = values(grp.get(), "data");
                if (d && !d->texts && d->ndim() == 2) {
                    std::vector<Column> rows;
                    for (qsizetype r = 0; r < d->shape[0]; ++r)
                        rows.emplace_back(d->values.begin() + r * d->shape[1],
                                          d->values.begin() + (r + 1) * d->shape[1]);
                    auto range = [&](const char* n) -> std::optional<Dataset2D::Range> {
                        const auto c = column(grp.get(), n);
                        if (!c || c->size() != 2)
                            return std::nullopt;
                        return Dataset2D::Range((*c)[0], (*c)[1]);
                    };
                    ds = std::make_shared<Dataset2D>(
                        std::move(rows), range("xrange"), range("yrange"),
                        column(grp.get(), "xedge"), column(grp.get(), "yedge"),
                        column(grp.get(), "xcent"), column(grp.get(), "ycent"));
                }
            } else if (type == QLatin1String("date")) {
                if (auto d = column(grp.get(), "data"))
                    ds = std::make_shared<DatasetDateTime>(std::move(*d));
            } else if (type == QLatin1String("text")) {
                InvalidTexts bad;
                const auto d = values(grp.get(), "data", &bad);
                if (d && d->texts)
                    ds = std::make_shared<DatasetText>(*d->texts);
                report(bad, QStringLiteral("dataset"), name);
            } else if (type == QLatin1String("nd")) {
                // a dataset, not a group (Veusz writes these but cannot
                // read them back)
                if (H5Iget_type(grp.get()) == H5I_DATASET) {
                    auto d = readValues(Source{grp.get(), false});
                    if (d && !d->texts)
                        ds = std::make_shared<DatasetND>(std::move(d->shape), std::move(d->values));
                }
            } else {
                throw Error(QStringLiteral("Dataset '%1' has an unknown type '%2'")
                                .arg(name, type));
            }
            if (!ds)
                throw Error(QStringLiteral("Cannot read dataset '%1'").arg(name));
            out.datasets[name] = std::move(ds);
        }
    }

    // Veusz tagHDF5Datasets()
    if (const Id tags = docgrp ? open(docgrp.get(), "Tags") : Id()) {
        for (const QByteArray& raw : rawLinkNames(tags.get())) {
            InvalidTexts bad;
            const auto names = values(tags.get(), raw, &bad);
            if (!names || !names->texts)
                continue;
            const QString tag = readName(raw, QStringLiteral("tag"), out.tags);
            out.tags[tag] = *names->texts;
            report(bad, QStringLiteral("tag"), tag);
        }
    }
    return out;
}

} // namespace feusz

#else // FEUSZ_HAVE_HDF5

namespace feusz {

bool hdf5Supported() {
    return false;
}

ImportTreeNode hdf5Tree(const QString&) {
    throw Error(QStringLiteral("Feusz was built without HDF5 support"));
}

ImportedDatasets importHdf5(const QString&, const Hdf5ImportParams&) {
    throw Error(QStringLiteral("Feusz was built without HDF5 support"));
}

Vszh5Document readVszh5Document(const QString&) {
    throw Error(QStringLiteral("Feusz was built without HDF5 support, which documents saved "
                               "as HDF5 need"));
}

} // namespace feusz

#endif // FEUSZ_HAVE_HDF5
