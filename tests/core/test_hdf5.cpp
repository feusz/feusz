// SPDX-License-Identifier: GPL-3.0-or-later
// HDF5 import (Veusz ImportFileHDF5), read with the HDF5 library: Veusz'
// self-test file, and a file written here with what that one lacks.

#include "core/commandinterface.h"
#include "core/dataset.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/linkedfile.h"
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/readhdf5.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"

#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <functional>

#include <hdf5.h>

using namespace feusz;

namespace {

template <typename T>
const T* data(const Document& doc, const QString& name) {
    return dynamic_cast<const T*>(doc.dataset(name).get());
}

const Dataset1D* oneD(const Document& doc, const QString& name) {
    return data<Dataset1D>(doc, name);
}

Column floats(std::initializer_list<float> values) {
    Column c;
    for (float v : values)
        c.push_back(double(v));
    return c;
}

// a one-dimensional dataset in `loc` (closed again)
void write1d(hid_t loc, const char* name, hid_t type, const void* values, hsize_t n) {
    const hid_t space = H5Screate_simple(1, &n, nullptr);
    const hid_t ds = H5Dcreate2(loc, name, type, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    H5Dwrite(ds, type, H5S_ALL, H5S_ALL, H5P_DEFAULT, values);
    H5Dclose(ds);
    H5Sclose(space);
}

// a scalar attribute of `obj`
void writeAttr(hid_t obj, const char* name, hid_t type, const void* value) {
    const hid_t space = H5Screate(H5S_SCALAR);
    const hid_t attr = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    H5Awrite(attr, type, value);
    H5Aclose(attr);
    H5Sclose(space);
}

} // namespace

class TestHdf5 : public QObject {
    Q_OBJECT

private slots:
    void supported() { QVERIFY(hdf5Supported()); }

    // What the import dialog shows of Veusz' self-test file: as Veusz'
    // dialog_hdf5.constructTree() makes it (recorded with Veusz 4.2.1 and
    // h5py; numpy's "|S16" for fixed text, Veusz' attribute values as
    // text)
    void treeOfSelfTestFile() {
        const ImportTreeNode root =
            hdf5Tree(QStringLiteral(FEUSZ_SELFTEST_DIR) + QStringLiteral("/hdftest.hdf5"));
        QStringList lines;
        const std::function<void(const ImportTreeNode&, int)> walk = [&](const ImportTreeNode& n,
                                                                         int depth) {
            static const char* const kinds[] = {"Group", "Table", "Data", "Empty"};
            QString line = QString(depth * 2, QLatin1Char(' ')) +
                           QStringLiteral("%1 %2 [%3]")
                               .arg(QLatin1String(kinds[int(n.type)]), n.name, n.fullName);
            QStringList shape;
            for (qsizetype s : n.shape)
                shape << QString::number(s);
            if (n.type == ImportTreeNode::Type::Data)
                line += QStringLiteral(" %1 %2").arg(n.dataType, n.rawType);
            if (!shape.isEmpty())
                line += QStringLiteral(" (%1)").arg(shape.join(QLatin1Char(',')));
            for (auto it = n.attrs.constBegin(); it != n.attrs.constEnd(); ++it)
                line += QStringLiteral(" %1=%2").arg(it.key(), it.value().toString());
            lines << line;
            for (const ImportTreeNode& c : n.children)
                walk(c, depth + 1);
        };
        walk(root, 0);
        const QStringList expected = {
            QStringLiteral("Group / []"),
            QStringLiteral("  Table compound [/compound] (3)"),
            QStringLiteral("    Data text [/compound/text] text |S16 (3)"),
            QStringLiteral("    Data xval [/compound/xval] numeric float32 (3)"),
            QStringLiteral("    Data yval [/compound/yval] numeric float32 (3) vsz_slice=::-1"),
            QStringLiteral("  Group dategrp [/dategrp]"),
            QStringLiteral("    Data idxdate [/dategrp/idxdate] numeric int64 (3)"),
            QStringLiteral("    Data numdate [/dategrp/numdate] numeric float64 (3)"),
            QStringLiteral("    Data txtdate [/dategrp/txtdate] text |S19 (3) "
                           "vsz_convert_datetime=iso"),
            QStringLiteral("  Group group [/group]"),
            QStringLiteral("    Data a [/group/a] numeric int64 (10)"),
            QStringLiteral("    Data b [/group/b] numeric int64 (10)"),
            QStringLiteral("    Data c [/group/c] numeric float64 (10) vsz_name=b (+-)"),
            QStringLiteral("  Data nd [/nd] numeric float64 (4,4,4)"),
            QStringLiteral("  Group text [/text]"),
            QStringLiteral("    Data text [/text/text] text |S1 (3)"),
            QStringLiteral("    Data x [/text/x] numeric int64 (3)"),
            QStringLiteral("    Data y [/text/y] numeric int64 (3)"),
            QStringLiteral("  Data threed_slice_1 [/threed_slice_1] numeric float64 (5,5,5) "
                           "vsz_range= vsz_slice=1,:4,:"),
            QStringLiteral("  Data threed_slice_2 [/threed_slice_2] numeric float64 (5,5,5)"),
            QStringLiteral("  Group twod_as_1d [/twod_as_1d]"),
            QStringLiteral("    Group grp [/twod_as_1d/grp]"),
            QStringLiteral("      Data twod_as_1d_1 [/twod_as_1d/grp/twod_as_1d_1] numeric "
                           "float64 (3,3) vsz_twod_as_oned=1"),
            QStringLiteral("      Data twod_as_1d_2 [/twod_as_1d/grp/twod_as_1d_2] numeric "
                           "float64 (3,2)"),
        };
        QCOMPARE(lines, expected);
    }

    // The commands of Veusz' HDF5 self-test documents
    void veuszSelfTestFile() {
        const QString dir = QStringLiteral(FEUSZ_SELFTEST_DIR);
        Document doc;
        const LoadResult r = loadCommandScript(doc, QStringLiteral(
            "ImportFileHDF5('hdftest.hdf5', ['/compound'], slices={'/compound/xval': "
            "((None, None, -1),)}, linked=True)\n"
            "ImportFileHDF5('hdftest.hdf5', ['dategrp'], convert_datetime={'/dategrp/numdate': "
            "'veusz'}, linked=True)\n"
            "ImportFileHDF5('hdftest.hdf5', ['group'], namemap={'/group/a': 'z'}, linked=True)\n"
            "ImportFileHDF5('hdftest.hdf5', ['/nd', '/threed_slice_1', '/threed_slice_2'], "
            "slices={'/threed_slice_2': ((None, None, None), (None, None, -1), 3)}, "
            "twodranges={'/threed_slice_2': (0.0, 0.0, 1.0, 2.0)})\n"
            "ImportFileHDF5('hdftest.hdf5', ['/twod_as_1d/grp/twod_as_1d_1', "
            "'/twod_as_1d/grp/twod_as_1d_2'], twod_as_oned=set(['/twod_as_1d/grp/twod_as_1d_2']), "
            "linked=True)\n"), dir);
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));

        // compound: a column reversed by the slices given, one by its
        // vsz_slice_yval attribute, and a text column
        QCOMPARE(oneD(doc, QStringLiteral("xval"))->data(), floats({1.4f, 1.2f, 1.0f}));
        QCOMPARE(oneD(doc, QStringLiteral("yval"))->data(), floats({1.6f, 1.4f, 1.0f}));
        QCOMPARE(data<DatasetText>(doc, QStringLiteral("text"))->data(),
                 (QStringList{QStringLiteral("hi"), QStringLiteral("ho"),
                              QStringLiteral("silver")}));

        // dates: as Veusz' seconds, and ISO text (the vsz_convert_datetime
        // attribute); integers that are not dates
        QCOMPARE(data<DatasetDateTime>(doc, QStringLiteral("numdate"))->data(),
                 (Column{0, 3600, 5400}));
        QCOMPARE(data<DatasetDateTime>(doc, QStringLiteral("txtdate"))->data(),
                 (Column{*makeDate(2001, 1, 1), *makeDate(2002, 2, 2),
                         *makeDate(2003, 3, 3, 12, 12)}));
        QCOMPARE(oneD(doc, QStringLiteral("idxdate"))->data(), (Column{2, 3, 1}));

        // a group: renamed, and c is "b (+-)", the errors of b
        QCOMPARE(oneD(doc, QStringLiteral("z"))->data()[9], 9.0);
        QVERIFY(!doc.dataset(QStringLiteral("a")) && !doc.dataset(QStringLiteral("c")));
        QCOMPARE(oneD(doc, QStringLiteral("b"))->data()[3], 9.0);
        QVERIFY(std::abs((*oneD(doc, QStringLiteral("b"))->serr())[2] - 2.143547) < 1e-6);

        // n dimensions; a 3D dataset sliced to 2D by its vsz_slice
        // attribute (with its vsz_range) and by the slices given
        const auto* nd = data<DatasetND>(doc, QStringLiteral("nd"));
        QVERIFY(nd);
        QCOMPARE(nd->shape(), (std::vector<qsizetype>{4, 4, 4}));
        QCOMPARE(nd->data()[5], 6.0);
        const auto* s1 = data<Dataset2D>(doc, QStringLiteral("threed_slice_1"));
        QVERIFY(s1);
        QCOMPARE(s1->rowCount(), qsizetype(4));
        QCOMPARE(s1->rows()[0], (Column{8, 9, 10, 11, 12}));
        QCOMPARE(s1->xAxis().range, std::optional(Dataset2D::Range(0, 1)));
        const auto* s2 = data<Dataset2D>(doc, QStringLiteral("threed_slice_2"));
        QVERIFY(s2);
        QCOMPARE(s2->rowCount(), qsizetype(5));
        QCOMPARE(s2->rows()[0], (Column{5.5, 4.5, 3.5, 2.5, 1.5}));
        QCOMPARE(s2->yAxis().range, std::optional(Dataset2D::Range(0, 2)));

        // 2D datasets as 1D with errors: by attribute (3 columns: + and -)
        // and by twod_as_oned (2 columns: symmetric)
        const Dataset1D* t1 = oneD(doc, QStringLiteral("twod_as_1d_1"));
        QCOMPARE(t1->data(), (Column{1, 2, 3}));
        QCOMPARE(*t1->perr(), (Column{0.1, 0.2, 0.2}));
        QCOMPARE(*t1->nerr(), (Column{-0.1, -0.2, -0.2}));
        QCOMPARE(*oneD(doc, QStringLiteral("twod_as_1d_2"))->serr(), (Column{0.1, 0.2, 0.4}));

        // saved as Veusz LinkedFileHDF5 does (a set as "set([...])")
        const QString saved = dataSaveText(doc, dir);
        QVERIFY2(saved.contains(QStringLiteral(
                     "ImportFileHDF5('hdftest.hdf5', ['/compound'], linked=True, slices="
                     "{'/compound/xval': ((None, None, -1),)})\n")),
                 qPrintable(saved));
        QVERIFY(saved.contains(QStringLiteral(
            "ImportFileHDF5('hdftest.hdf5', ['dategrp'], convert_datetime={'/dategrp/numdate': "
            "'veusz'}, linked=True)\n")));
        QVERIFY(saved.contains(QStringLiteral(
            "ImportFileHDF5('hdftest.hdf5', ['/twod_as_1d/grp/twod_as_1d_1', "
            "'/twod_as_1d/grp/twod_as_1d_2'], linked=True, twod_as_oned="
            "set(['/twod_as_1d/grp/twod_as_1d_2']))\n")));
        Document again;
        QVERIFY(loadCommandScript(again, saved, dir).ok);
        QVERIFY(oneD(again, QStringLiteral("twod_as_1d_2"))->serr());
    }

    // What h5py files can have beyond Veusz' test file
    void writtenFile() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QByteArray path = tmp.filePath(QStringLiteral("m.h5")).toUtf8();
        const hid_t f = H5Fcreate(path.constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
        QVERIFY(f >= 0);

        // a NetCDF _FillValue
        const double fv[] = {1, -999, 3};
        write1d(f, "f", H5T_NATIVE_DOUBLE, fv, 3);
        const hid_t fds = H5Dopen2(f, "f", H5P_DEFAULT);
        const double fill = -999;
        writeAttr(fds, "_FillValue", H5T_NATIVE_DOUBLE, &fill);
        H5Dclose(fds);

        // variable length UTF-8 text
        const hid_t vstr = H5Tcopy(H5T_C_S1);
        H5Tset_size(vstr, H5T_VARIABLE);
        H5Tset_cset(vstr, H5T_CSET_UTF8);
        const char* texts[] = {"\xce\xb1", "b"};
        write1d(f, "s", vstr, texts, 2);
        H5Tclose(vstr);

        // numpy bools (h5py's FALSE/TRUE enumeration)
        const hid_t boolean = H5Tenum_create(H5T_NATIVE_INT8);
        const qint8 no = 0, yes = 1;
        H5Tenum_insert(boolean, "FALSE", &no);
        H5Tenum_insert(boolean, "TRUE", &yes);
        const qint8 flags[] = {1, 0, 1};
        write1d(f, "flags", boolean, flags, 3);
        H5Tclose(boolean);

        // Unix times (convert_datetime 'unix')
        const qint64 times[] = {1230768000, 1230854400};
        write1d(f, "t", H5T_NATIVE_INT64, times, 2);

        // the same name in two groups: the second has its path
        const double x1[] = {1, 2}, x2[] = {3, 4};
        const hid_t g1 = H5Gcreate2(f, "g1", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        write1d(g1, "x", H5T_NATIVE_DOUBLE, x1, 2);
        H5Gclose(g1);
        const hid_t g2 = H5Gcreate2(f, "g2", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        write1d(g2, "x", H5T_NATIVE_DOUBLE, x2, 2);
        H5Gclose(g2);

        // a table with a 2-element column, and per-column attributes
        struct Row {
            double v;
            double e[2];
        };
        const hsize_t two = 2;
        const hid_t pair = H5Tarray_create2(H5T_NATIVE_DOUBLE, 1, &two);
        const hid_t row = H5Tcreate(H5T_COMPOUND, sizeof(Row));
        H5Tinsert(row, "v", HOFFSET(Row, v), H5T_NATIVE_DOUBLE);
        H5Tinsert(row, "e", HOFFSET(Row, e), pair);
        const Row rows[] = {{10, {1, 0.5}}, {20, {2, 0.25}}};
        write1d(f, "tab", row, rows, 2);
        H5Tclose(row);
        H5Tclose(pair);
        const hid_t tab = H5Dopen2(f, "tab", H5P_DEFAULT);
        const qint32 one = 1;
        writeAttr(tab, "vsz_twod_as_oned_e", H5T_NATIVE_INT32, &one);
        const hid_t name = H5Tcopy(H5T_C_S1);
        H5Tset_size(name, 3);
        writeAttr(tab, "vsz_name_v", name, "vee");
        H5Tclose(name);
        H5Dclose(tab);

        // an image whose pixel centres are a dataset it refers to
        const double cx[] = {0, 1, 3};
        write1d(f, "cx", H5T_NATIVE_DOUBLE, cx, 3);
        const hsize_t dims[] = {2, 3};
        const double pix[] = {1, 2, 3, 4, 5, 6};
        const hid_t ispace = H5Screate_simple(2, dims, nullptr);
        const hid_t img =
            H5Dcreate2(f, "img", H5T_NATIVE_DOUBLE, ispace, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(img, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, pix);
        hobj_ref_t ref;
        H5Rcreate(&ref, f, "cx", H5R_OBJECT, -1);
        writeAttr(img, "vsz_xcent", H5T_STD_REF_OBJ, &ref);
        H5Dclose(img);
        H5Sclose(ispace);

        // a scalar: not imported
        const double scalar = 5;
        const hid_t sspace = H5Screate(H5S_SCALAR);
        const hid_t sds = H5Dcreate2(f, "scalar", H5T_NATIVE_DOUBLE, sspace, H5P_DEFAULT,
                                     H5P_DEFAULT, H5P_DEFAULT);
        H5Dwrite(sds, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, &scalar);
        H5Dclose(sds);
        H5Sclose(sspace);
        H5Fclose(f);

        Document doc;
        LoadResult r = loadCommandScript(
            doc, QStringLiteral("ImportFileHDF5('m.h5', ['/'], convert_datetime={'/t': 'unix'})\n"),
            tmp.path());
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));
        QStringList names;
        for (const auto& kv : doc.datasets())
            names << kv.first;
        // (Veusz names the second "x" by its path, "/g2/x": Feusz keeps it
        // as "g2/x", the dataset "x" in the folder "g2")
        QCOMPARE(names, (QStringList{QStringLiteral("cx"), QStringLiteral("e"),
                                     QStringLiteral("f"), QStringLiteral("flags"),
                                     QStringLiteral("g2/x"), QStringLiteral("img"),
                                     QStringLiteral("s"), QStringLiteral("t"),
                                     QStringLiteral("vee"), QStringLiteral("x")}));
        QVERIFY(std::isnan(oneD(doc, QStringLiteral("f"))->data()[1]));
        QCOMPARE(data<DatasetText>(doc, QStringLiteral("s"))->data(),
                 (QStringList{QString(QChar(0x3b1)), QStringLiteral("b")}));
        QCOMPARE(oneD(doc, QStringLiteral("flags"))->data(), (Column{1, 0, 1}));
        QCOMPARE(data<DatasetDateTime>(doc, QStringLiteral("t"))->data(), (Column{0, 86400}));
        QCOMPARE(oneD(doc, QStringLiteral("x"))->data(), (Column{1, 2}));
        QCOMPARE(oneD(doc, QStringLiteral("/g2/x"))->data(), (Column{3, 4}));
        QCOMPARE(oneD(doc, QStringLiteral("vee"))->data(), (Column{10, 20}));
        QCOMPARE(oneD(doc, QStringLiteral("e"))->data(), (Column{1, 2}));
        QCOMPARE(*oneD(doc, QStringLiteral("e"))->serr(), (Column{0.5, 0.25}));
        const auto* image = data<Dataset2D>(doc, QStringLiteral("img"));
        QVERIFY(image);
        QCOMPARE(image->rows()[1], (Column{4, 5, 6}));
        QCOMPARE(image->xAxis().cent, std::optional(Column{0, 1, 3}));

        // (Feusz, dataset hierarchy H2) groups as folders: by their paths,
        // into the folder of the prefix; linked so, and read again so
        {
            Document grouped;
            LoadResult g = loadCommandScript(
                grouped,
                QStringLiteral("ImportFileHDF5('m.h5', ['/'], prefix='run/', linked=True, "
                               "groupfolders=True)\n"),
                tmp.path());
            QVERIFY2(g.ok, qPrintable(g.error));
            QVERIFY(grouped.dataset(QStringLiteral("run/g1/x")));
            QCOMPARE(oneD(grouped, QStringLiteral("run/g2/x"))->data(), (Column{3, 4}));
            QVERIFY(grouped.dataset(QStringLiteral("run/img")));
            QVERIFY(!grouped.dataset(QStringLiteral("run/x")));
            const auto link = grouped.datasets().at(QStringLiteral("run/g1/x")).link;
            QVERIFY(link);
            QCOMPARE(link->params().value(QStringLiteral("groupfolders")), QVariant(true));
        }

        // one column of a table
        Document column;
        QVERIFY(loadCommandScript(column, QStringLiteral("ImportFileHDF5('m.h5', ['/tab/v'])\n"),
                                  tmp.path())
                    .ok);
        QCOMPARE(column.datasets().size(), size_t(1));
        QVERIFY(oneD(column, QStringLiteral("vee")));

        // an item that is not there: the command is kept, with a warning
        Document missing;
        r = loadCommandScript(missing, QStringLiteral("ImportFileHDF5('m.h5', ['/nothing'])\n"),
                              tmp.path());
        QVERIFY(r.ok);
        QCOMPARE(r.preservedCount, 1);
        QVERIFY(!r.warnings.isEmpty());
    }

    // Files that would use up the stack or the memory
    void hostileFiles() {
        QTemporaryDir dir;
        const auto path = [&](const char* name) { return dir.filePath(QLatin1String(name)); };
        const auto create = [&](const char* name) {
            return H5Fcreate(path(name).toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT,
                             H5P_DEFAULT);
        };
        const auto group = [](hid_t loc, const char* name) {
            return H5Gcreate2(loc, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
        };
        const auto import = [&](const char* name) {
            Document doc;
            CommandInterface ci(doc);
            CommandInterface::Hdf5Import m;
            m.items = QVariantList{QStringLiteral("/")};
            ci.ImportFileHDF5(path(name), m);
            QStringList names;
            for (const auto& [n, d] : doc.datasets())
                names << n;
            return names;
        };
        const double x[] = {1, 2};
        // a group inside itself: its data are read once
        hid_t f = create("cycle.h5");
        hid_t a = group(f, "a");
        write1d(a, "x", H5T_NATIVE_DOUBLE, x, 2);
        const hid_t b = group(a, "b");
        H5Lcreate_hard(f, "a", b, "up", H5P_DEFAULT, H5P_DEFAULT);
        H5Gclose(b);
        H5Gclose(a);
        H5Fclose(f);
        QCOMPARE(import("cycle.h5"), QStringList{QStringLiteral("x")});
        QCOMPARE(hdf5Tree(path("cycle.h5")).children.size(), size_t(1));
        // groups nested in one another
        for (int depth : {90, 3000}) {
            f = create("deep.h5");
            hid_t g = H5Gopen2(f, "/", H5P_DEFAULT);
            for (int i = 0; i < depth; ++i) {
                const hid_t next = group(g, "g");
                H5Gclose(g);
                g = next;
            }
            write1d(g, "x", H5T_NATIVE_DOUBLE, x, 2);
            H5Gclose(g);
            H5Fclose(f);
            if (depth == 90) {
                QCOMPARE(import("deep.h5"), QStringList{QStringLiteral("x")});
            } else {
                QVERIFY_THROWS_EXCEPTION(Error, import("deep.h5"));
                QVERIFY_THROWS_EXCEPTION(Error, hdf5Tree(path("deep.h5")));
            }
        }
        // large datasets of which nothing is stored
        for (hsize_t n : {hsize_t(1) << 27, hsize_t(1) << 40}) {
            f = create("huge.h5");
            const hid_t space = H5Screate_simple(1, &n, nullptr);
            const hid_t plist = H5Pcreate(H5P_DATASET_CREATE);
            const hsize_t chunk = 65536;
            H5Pset_chunk(plist, 1, &chunk);
            H5Dclose(H5Dcreate2(f, "x", H5T_NATIVE_DOUBLE, space, H5P_DEFAULT, plist,
                                H5P_DEFAULT));
            H5Pclose(plist);
            H5Sclose(space);
            H5Fclose(f);
            QVERIFY_THROWS_EXCEPTION(Error, import("huge.h5"));
        }
    }

    // (Feusz, dataset hierarchy H5) datasets written as a plain file, the
    // folders as groups, read back the same with groupfolders
    void exportedDatasets() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        std::map<QString, std::shared_ptr<const Dataset>> out;
        out[QStringLiteral("run1/x")] = std::make_shared<Dataset1D>(
            Column{1, 2, 3}, Column{0.1, 0.2, 0.3}, std::nullopt, std::nullopt);
        out[QStringLiteral("run1/sub/y")] = std::make_shared<Dataset1D>(
            Column{4, 5}, std::nullopt, Column{-1, -2}, Column{1, 2});
        out[QStringLiteral("run2/name")] =
            std::make_shared<DatasetText>(QStringList{QStringLiteral("a"), QStringLiteral("b")});
        out[QStringLiteral("when")] = std::make_shared<DatasetDateTime>(Column{0, 86400});
        out[QStringLiteral("run2/img")] = std::make_shared<Dataset2D>(
            std::vector<Column>{{1, 2}, {3, 4}, {5, 6}}, Dataset2D::Range(0, 2),
            Dataset2D::Range(10, 13), std::nullopt, std::nullopt, std::nullopt, std::nullopt);
        {
            QFile f(tmp.filePath(QStringLiteral("out.h5")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            writeDatasetsHdf5(out, f);
        }
        Document doc;
        LoadResult r = loadCommandScript(
            doc, QStringLiteral("ImportFileHDF5('out.h5', ['/'], groupfolders=True)\n"),
            tmp.path());
        QVERIFY2(r.ok, qPrintable(r.error));
        QStringList names;
        for (const auto& kv : doc.datasets())
            names << kv.first;
        QCOMPARE(names, (QStringList{QStringLiteral("run1/sub/y"), QStringLiteral("run1/x"),
                                     QStringLiteral("run2/img"), QStringLiteral("run2/name"),
                                     QStringLiteral("when")}));
        QCOMPARE(oneD(doc, QStringLiteral("run1/x"))->data(), (Column{1, 2, 3}));
        QCOMPARE(*oneD(doc, QStringLiteral("run1/x"))->serr(), (Column{0.1, 0.2, 0.3}));
        QCOMPARE(*oneD(doc, QStringLiteral("run1/sub/y"))->nerr(), (Column{-1, -2}));
        QCOMPARE(*oneD(doc, QStringLiteral("run1/sub/y"))->perr(), (Column{1, 2}));
        QCOMPARE(data<DatasetText>(doc, QStringLiteral("run2/name"))->data(),
                 (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(data<DatasetDateTime>(doc, QStringLiteral("when"))->data(), (Column{0, 86400}));
        const auto* img = data<Dataset2D>(doc, QStringLiteral("run2/img"));
        QVERIFY(img);
        QCOMPARE(img->rows()[2], (Column{5, 6}));
        QCOMPARE(img->xAxis().range, std::optional(Dataset2D::Range(0, 2)));
        QCOMPARE(img->yAxis().range, std::optional(Dataset2D::Range(10, 13)));
    }

    void documentRoundTrip() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        Document original;
        const auto loaded = loadDocumentFile(
            original, QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"));
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        for (const auto& ext : {QStringLiteral(".fszh5"), QStringLiteral(".vszh5")}) {
            const QString path = tmp.filePath(QStringLiteral("図") + ext);
            saveDocumentFile(original, path);
            QVERIFY(isHdf5File(path));
            const auto h5 = readVszh5Document(path);
            QVERIFY(h5.datasets.contains(QStringLiteral("x")));
            QVERIFY(h5.datasets.contains(QStringLiteral("2d")));
            QVERIFY(h5.datasets.contains(QStringLiteral("date")));
            QVERIFY(h5.datasets.contains(QStringLiteral("text")));
            Document back;
            const auto result = loadDocumentFile(back, path);
            QVERIFY2(result.ok, qPrintable(result.error));
            QCOMPARE(widgetSaveText(*back.root()), widgetSaveText(*original.root()));
            QCOMPARE(dataSaveText(back), dataSaveText(original));
            QVERIFY(!back.isModified());
        }
    }

    void linkedAndFailedSave() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QFile source(tmp.filePath(QStringLiteral("source.dat")));
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.write("1 2\n3 4\n");
        source.close();
        Document doc;
        CommandInterface ci(doc);
        ci.ImportFile(source.fileName(), QStringLiteral("x y"), false, true);
        const QString path = tmp.filePath(QStringLiteral("linked.fszh5"));
        saveDocumentFile(doc, path);
        const auto h5 = readVszh5Document(path);
        QVERIFY(h5.datasets.empty());
        QCOMPARE(h5.script.count(QLatin1String("ImportFile(")), 1);
        QVERIFY(!h5.script.contains(tmp.path()));

        // A failed replacement must leave the last complete document readable.
        ci.SetDataText(QStringLiteral("invalid"), QVariantList{QString(QChar::Null)});
        QVERIFY_THROWS_EXCEPTION(Error, saveDocumentFile(doc, path));
        Document back;
        const auto loaded = loadDocumentFile(back, path);
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(!back.dataset(QStringLiteral("invalid")));
        QVERIFY(back.datasets().at(QStringLiteral("x")).link);
        QCOMPARE(oneD(back, QStringLiteral("y"))->data(), (Column{2, 4}));
    }

    void scriptAndArrays() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        Document original;
        const auto result = loadCommandScript(original, QStringLiteral(
            "SetData('x', [1,2], symerr=[0.5, 0.25])\n"
            "SetData('a/`b', [1,2], negerr=[-1,-2], poserr=[3,4])\n"
            "SetDataRange('r', 3, (1,3), linked=True)\n"
            "SetDataExpression('e', 'x*2', linked=True)\n"
            "SetDataText('labels', ['', '日本語'])\n"
            "SetData('other', [1,2])\n"
            "TagDatasets('group/subgroup', ['other'])\n"
            "TagDatasets('α', ['a/`b', 'e'])\n"));
        QVERIFY2(result.ok, qPrintable(result.error));
        for (const auto& ext : {QStringLiteral(".FSZH5"), QStringLiteral(".vszh5")}) {
            const QString path = tmp.filePath(QStringLiteral("arrays") + ext);
            saveDocumentFile(original, path);
            const auto h5 = readVszh5Document(path);
            QVERIFY(h5.datasets.contains(QStringLiteral("a/`b")));
            QVERIFY(h5.script.contains(QStringLiteral("SetDataExpression")));
            QVERIFY(h5.script.contains(QStringLiteral("SetDataRange")));
            QCOMPARE(h5.tags.at(QStringLiteral("α")).size(), 2);
            Document back;
            const auto loaded = loadDocumentFile(back, path);
            QVERIFY2(loaded.ok, qPrintable(loaded.error));
            QCOMPARE(dataSaveText(back), dataSaveText(original));
        }
    }

    // Veusz' self-test document saved as HDF5 (Veusz 1.20.1)
    void veuszHdf5Document() {
        const QString path = QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5");
        QVERIFY(isHdf5File(path));
        QVERIFY(!isHdf5File(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_nd.vsz")));
        Document doc;
        const LoadResult r = loadDocumentFile(doc, path);
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));
        QVERIFY(doc.root()->child(QStringLiteral("page1")));
        QCOMPARE(oneD(doc, QStringLiteral("x"))->size(), qsizetype(16));
        QCOMPARE(oneD(doc, QStringLiteral("y"))->data()[0], 0.0);
        const auto* twod = data<Dataset2D>(doc, QStringLiteral("2d"));
        QVERIFY(twod);
        QCOMPARE(twod->rows()[4][4], 10.0);
        QCOMPARE(twod->xAxis().range, std::optional(Dataset2D::Range(0.5, 5.5)));
        QCOMPARE(data<DatasetDateTime>(doc, QStringLiteral("date"))->data()[1], 41904000.0);
        QCOMPARE(data<DatasetText>(doc, QStringLiteral("text"))->data()[4], QStringLiteral("é"));
        QVERIFY(!doc.isModified());
        QVERIFY(!doc.canUndo());
    }

    // What is not UTF-8 in a document is replaced, with a warning; its
    // datasets are all read
    void invalidUtf8Document() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("d.vszh5"));
        const auto write = [&](const char* script, const std::vector<const char*>& texts,
                               const QList<QByteArray>& names, const char* tag) {
            const hid_t f = H5Fcreate(file.toUtf8().constData(), H5F_ACC_TRUNC, H5P_DEFAULT,
                                      H5P_DEFAULT);
            const auto group = [](hid_t loc, const char* name) {
                return H5Gcreate2(loc, name, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            };
            const hid_t text = H5Tcopy(H5T_C_S1);
            H5Tset_size(text, H5T_VARIABLE);
            const hid_t type = H5Tcopy(H5T_C_S1);
            H5Tset_size(type, 5);
            const hid_t veusz = group(f, "Veusz");
            const qint64 format = 1;
            writeAttr(veusz, "vsz_format", H5T_NATIVE_INT64, &format);
            writeAttr(veusz, "vsz_version", type, "4.2.1");
            const hid_t docgrp = group(veusz, "Document");
            write1d(docgrp, "document", text, &script, 1);
            const hid_t tags = group(docgrp, "Tags");
            const char* const tagged = "t";
            write1d(tags, tag, text, &tagged, 1);
            const hid_t data = group(veusz, "Data");
            const hid_t t = group(data, "t");
            writeAttr(t, "vsz_datatype", type, "text\0");
            write1d(t, "data", text, texts.data(), texts.size());
            H5Gclose(t);
            double value = 1;
            for (const QByteArray& name : names) {
                const hid_t g = group(data, name.constData());
                writeAttr(g, "vsz_datatype", type, "1d\0\0\0");
                write1d(g, "data", H5T_NATIVE_DOUBLE, &value, 1);
                H5Gclose(g);
                ++value;
            }
            for (hid_t g : {data, tags, docgrp, veusz})
                H5Gclose(g);
            H5Tclose(type);
            H5Tclose(text);
            H5Fclose(f);
        };

        write("Add('page')\nSet('page1/notes', 'caf\xe9')\n", {"ok", "\xe9", "\xe9"},
              {"x\xe8", "x\xe9"}, "g\xe9");
        Document doc;
        LoadResult r = loadDocumentFile(doc, file);
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.warnings.size(), 1);
        for (const char* part :
             {"Line 2 is not valid UTF-8 text; ", "2 texts of dataset 't' are not valid UTF-8, "
              "the first is text 2; ", "The name of dataset 'x\xef\xbf\xbd' is not",
              "The name of dataset 'x\xef\xbf\xbd_' is not", "The name of tag 'g\xef\xbf\xbd'",
              ": the characters that could not be read were replaced"})
            QVERIFY2(r.warnings[0].contains(QString::fromUtf8(part)), qPrintable(r.warnings[0]));
        QCOMPARE(oneD(doc, QStringLiteral("x\uFFFD"))->data(), (Column{1}));
        QCOMPARE(oneD(doc, QStringLiteral("x\uFFFD_"))->data(), (Column{2}));
        QCOMPARE(data<DatasetText>(doc, QStringLiteral("t"))->data()[0], QStringLiteral("ok"));
        QCOMPARE(doc.datasets().at(QStringLiteral("t")).tags,
                 QStringList{QStringLiteral("g\uFFFD")});

        // a script that does not load: the error says it too
        write("Add('page\xe9')\n", {"ok"}, {}, "g");
        r = loadDocumentFile(doc, file);
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains(QLatin1String("Line 1 is not valid UTF-8")),
                 qPrintable(r.error));
        // valid text in other alphabets
        write("Add('page')\n# \xc3\xa9\n", {"\xe8\xaa\x9e"}, {"\xc3\xa9"}, "\xc3\xa9");
        r = loadDocumentFile(doc, file);
        QVERIFY2(r.ok && r.warnings.isEmpty(), qPrintable(r.error + r.warnings.join(u' ')));
        QVERIFY(oneD(doc, QStringLiteral("\u00e9")));
    }

    // A document written here: escaped names, errors, nD data (which
    // Veusz writes but cannot read), tags, and data replacing what the
    // script defines
    void writtenHdf5Document() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto fixedText = [](qsizetype size) {
            const hid_t t = H5Tcopy(H5T_C_S1);
            H5Tset_size(t, size_t(size));
            return t;
        };
        // a dataset of fixed length strings
        auto writeTexts = [&](hid_t loc, const char* name, const QList<QByteArray>& texts) {
            qsizetype size = 1;
            for (const QByteArray& t : texts)
                size = std::max(size, t.size());
            QByteArray buf;
            for (const QByteArray& t : texts)
                buf += t.leftJustified(size, '\0');
            const hid_t type = fixedText(size);
            write1d(loc, name, type, buf.constData(), hsize_t(texts.size()));
            H5Tclose(type);
        };
        auto writeFile = [&](const QString& name, qint64 format, const QByteArray& script) {
            const QByteArray path = tmp.filePath(name).toUtf8();
            const hid_t f = H5Fcreate(path.constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
            const hid_t veusz = H5Gcreate2(f, "Veusz", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            writeAttr(veusz, "vsz_format", H5T_NATIVE_INT64, &format);
            const hid_t version = fixedText(5);
            writeAttr(veusz, "vsz_version", version, "4.2.1");
            H5Tclose(version);
            const hid_t docgrp =
                H5Gcreate2(veusz, "Document", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            writeTexts(docgrp, "document", {script});
            const hid_t tags = H5Gcreate2(docgrp, "Tags", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            writeTexts(tags, "t", {"a/b", "n"});
            H5Gclose(tags);
            H5Gclose(docgrp);

            const hid_t data = H5Gcreate2(veusz, "Data", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            const hid_t type = fixedText(2);
            // "a/b" escaped (Veusz escapeHDFDataName())
            const hid_t one = H5Gcreate2(data, "a`SLb", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
            writeAttr(one, "vsz_datatype", type, "1d");
            const double values[] = {1, 2}, errors[] = {0.1, 0.2};
            write1d(one, "data", H5T_NATIVE_DOUBLE, values, 2);
            write1d(one, "serr", H5T_NATIVE_DOUBLE, errors, 2);
            H5Gclose(one);
            const hsize_t dims[] = {2, 2};
            const double nd[] = {1, 2, 3, 4};
            const hid_t space = H5Screate_simple(2, dims, nullptr);
            const hid_t n = H5Dcreate2(data, "n", H5T_NATIVE_DOUBLE, space, H5P_DEFAULT,
                                       H5P_DEFAULT, H5P_DEFAULT);
            H5Dwrite(n, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, nd);
            writeAttr(n, "vsz_datatype", type, "nd");
            H5Dclose(n);
            H5Sclose(space);
            H5Tclose(type);
            H5Gclose(data);
            H5Gclose(veusz);
            H5Fclose(f);
        };

        writeFile(QStringLiteral("d.vszh5"), 1,
                  "Add('page', name='p')\nSetData('a/b', [9])\nSetData('c', [5])\n");
        Document doc;
        LoadResult r = loadDocumentFile(doc, tmp.filePath(QStringLiteral("d.vszh5")));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(doc.root()->child(QStringLiteral("p")));
        QCOMPARE(oneD(doc, QStringLiteral("a/b"))->data(), (Column{1, 2}));
        QCOMPARE(*oneD(doc, QStringLiteral("a/b"))->serr(), (Column{0.1, 0.2}));
        QCOMPARE(oneD(doc, QStringLiteral("c"))->data(), (Column{5}));
        const auto* n = data<DatasetND>(doc, QStringLiteral("n"));
        QVERIFY(n);
        QCOMPARE(n->shape(), (std::vector<qsizetype>{2, 2}));
        QCOMPARE(doc.datasets().at(QStringLiteral("a/b")).tags, QStringList{QStringLiteral("t")});
        QCOMPARE(doc.datasets().at(QStringLiteral("n")).tags, QStringList{QStringLiteral("t")});
        QVERIFY(!doc.isModified());
        QVERIFY(!doc.canUndo());

        for (const auto& ext : {QStringLiteral(".fszh5"), QStringLiteral(".vszh5")}) {
            const QString path = tmp.filePath(QStringLiteral("nd") + ext);
            saveDocumentFile(doc, path);
            const auto h5 = readVszh5Document(path);
            QCOMPARE(h5.datasets.contains(QStringLiteral("n")), ext == QLatin1String(".fszh5"));
            Document back;
            const auto loaded = loadDocumentFile(back, path);
            QVERIFY2(loaded.ok, qPrintable(loaded.error));
            QCOMPARE(dataSaveText(back), dataSaveText(doc));
        }

        // a newer format, and an HDF5 file that is not a Veusz document
        writeFile(QStringLiteral("new.vszh5"), 2, "Add('page')\n");
        Document newer;
        r = loadDocumentFile(newer, tmp.filePath(QStringLiteral("new.vszh5")));
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains(QLatin1String("version (2)")), qPrintable(r.error));
        const QByteArray other = tmp.filePath(QStringLiteral("other.h5")).toUtf8();
        H5Fclose(H5Fcreate(other.constData(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT));
        Document plain;
        r = loadDocumentFile(plain, QString::fromUtf8(other));
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains(QLatin1String("not a Veusz saved document")),
                 qPrintable(r.error));
    }

    // A dataset and a folder of the same name cannot both be in the file,
    // and a text HDF5 cannot keep: said of which
    void namesNotExported() {
        const auto problem = [](const std::map<QString, std::shared_ptr<const Dataset>>& data) {
            QTemporaryDir tmp;
            QFile f(tmp.filePath(QStringLiteral("out.h5")));
            if (!f.open(QIODevice::WriteOnly))
                return QStringLiteral("cannot write");
            try {
                writeDatasetsHdf5(data, f);
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        const auto one = std::make_shared<Dataset1D>(Column{1});
        QString p = problem({{QStringLiteral("a"), one}, {QStringLiteral("a/b"), one}});
        QVERIFY2(p.contains(QLatin1String("'a'")) && p.contains(QLatin1String("folder")),
                 qPrintable(p));
        p = problem({{QStringLiteral("t"), std::make_shared<DatasetText>(
                                               QStringList{QStringLiteral("x") + QChar(0)})}});
        QVERIFY2(p.contains(QLatin1String("'t'")) && p.contains(QLatin1String("NUL")), qPrintable(p));
        QCOMPARE(problem({{QStringLiteral("ab"), one}, {QStringLiteral("a/b"), one}}), QString());
    }
};

QTEST_GUILESS_MAIN(TestHdf5)
#include "test_hdf5.moc"
