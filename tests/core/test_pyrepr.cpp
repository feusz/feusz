// SPDX-License-Identifier: GPL-3.0-or-later
// Expected strings are CPython 3 repr() results.
#include "core/pyrepr.h"

#include <QTest>

#include <limits>

using feusz::PyTuple;
using feusz::pyRepr;
using feusz::pyReprFloat;
using feusz::pyReprString;

class TestPyRepr : public QObject {
    Q_OBJECT

private slots:
    void floats_data() {
        QTest::addColumn<double>("value");
        QTest::addColumn<QString>("expected");
        QTest::newRow("zero") << 0.0 << "0.0";
        QTest::newRow("negzero") << -0.0 << "-0.0";
        QTest::newRow("one") << 1.0 << "1.0";
        QTest::newRow("tenth") << 0.1 << "0.1";
        QTest::newRow("third") << 1.0 / 3.0 << "0.3333333333333333";
        QTest::newRow("1e-4") << 1e-4 << "0.0001";
        QTest::newRow("1e-5") << 1e-5 << "1e-05";
        QTest::newRow("1.5e-7") << 1.5e-7 << "1.5e-07";
        QTest::newRow("1e15") << 1e15 << "1000000000000000.0";
        QTest::newRow("1e16") << 1e16 << "1e+16";
        QTest::newRow("1.25e100") << 1.25e100 << "1.25e+100";
        QTest::newRow("123.456") << 123.456 << "123.456";
        QTest::newRow("neg") << -2.5 << "-2.5";
        QTest::newRow("big int-like") << 12345678.0 << "12345678.0";
        QTest::newRow("inf") << std::numeric_limits<double>::infinity() << "inf";
        QTest::newRow("-inf") << -std::numeric_limits<double>::infinity() << "-inf";
        QTest::newRow("nan") << std::numeric_limits<double>::quiet_NaN() << "nan";
    }
    void floats() {
        QFETCH(double, value);
        QFETCH(QString, expected);
        QCOMPARE(pyReprFloat(value), expected);
    }

    void strings_data() {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("expected");
        QTest::newRow("plain") << "abc" << "'abc'";
        QTest::newRow("empty") << "" << "''";
        QTest::newRow("single") << "it's" << "\"it's\"";
        QTest::newRow("double") << "say \"hi\"" << "'say \"hi\"'";
        QTest::newRow("both") << "it's \"x\"" << "'it\\'s \"x\"'";
        QTest::newRow("backslash") << "a\\b" << "'a\\\\b'";
        QTest::newRow("newline") << "a\nb\tc\r" << "'a\\nb\\tc\\r'";
        QTest::newRow("control") << QString(QChar(0x01)) << "'\\x01'";
        QTest::newRow("del") << QString(QChar(0x7f)) << "'\\x7f'";
        QTest::newRow("unicode") << QString::fromUtf8("μm °C 日本") << QString::fromUtf8("'μm °C 日本'");
        QTest::newRow("nbsp") << QString(QChar(0xa0)) << "'\\xa0'";
        QTest::newRow("zwsp") << QString(QChar(0x200b)) << "'\\u200b'";
    }
    void strings() {
        QFETCH(QString, value);
        QFETCH(QString, expected);
        QCOMPARE(pyReprString(value), expected);
    }

    void containers() {
        QCOMPARE(pyRepr(QVariant()), QStringLiteral("None"));
        QCOMPARE(pyRepr(true), QStringLiteral("True"));
        QCOMPARE(pyRepr(qlonglong(-3)), QStringLiteral("-3"));
        QCOMPARE(pyRepr(QVariantList{1LL, 2.0, QStringLiteral("x")}), QStringLiteral("[1, 2.0, 'x']"));
        QCOMPARE(pyRepr(QVariant::fromValue(PyTuple{{QStringLiteral("y")}})), QStringLiteral("('y',)"));
        QCOMPARE(pyRepr(QVariant::fromValue(PyTuple{{1LL, 2LL}})), QStringLiteral("(1, 2)"));
        QCOMPARE(pyRepr(QVariant::fromValue(PyTuple{})), QStringLiteral("()"));
        // Veusz rrepr() of a set: sorted
        QCOMPARE(pyRepr(QVariant::fromValue(
                     feusz::PySet{{QStringLiteral("b"), QStringLiteral("a")}})),
                 QStringLiteral("set(['a', 'b'])"));
        QCOMPARE(pyRepr(QVariant::fromValue(feusz::PySet{{3LL, 1.5}})),
                 QStringLiteral("set([1.5, 3])"));
        QVariantMap m{{QStringLiteral("b"), 1.0}, {QStringLiteral("a"), 0.0}};
        QCOMPARE(pyRepr(m), QStringLiteral("{'a': 0.0, 'b': 1.0}"));
    }
};

QTEST_GUILESS_MAIN(TestPyRepr)
#include "test_pyrepr.moc"
