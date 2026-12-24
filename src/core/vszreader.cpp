// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/vszreader.h"

#include "core/linkedfile.h"
#include "core/pngembed.h"

#include "core/commandinterface.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/importplugins.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/readhdf5.h"
#include "core/reload.h"
#include "core/widget.h"

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace feusz {

namespace {

int checkedInt(const QVariant& value, const QString& argument) {
    if (const auto n = scriptInt(value))
        return *n;
    throw Error(QStringLiteral("%1: integer out of range").arg(argument));
}

// --------------------------------------------------------------------------
// Tokeniser for the subset of Python used by command scripts.

enum class Tok { Name, Number, String, Op, Newline, End };

struct Token {
    Tok kind;
    QString text;      // name / operator / raw number text
    QVariant value;    // decoded string or number
    QString problem;   // a literal Feusz cannot represent (bytes, complex, ...)
    int line = 0;
    qsizetype start = 0; // offset in source
    qsizetype end = 0;
};

bool isIdentStart(QChar c) { return c.isLetter() || c == QLatin1Char('_'); }
bool isIdentChar(QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); }

class Tokenizer {
public:
    explicit Tokenizer(const QString& text) : m_s(text) {}

    std::vector<Token> run() {
        std::vector<Token> out;
        while (true) {
            skipSpaceAndComments();
            if (m_i >= m_s.size()) {
                if (m_depth > 0)
                    fail(QStringLiteral("Unclosed bracket at end of file"));
                pushNewline(out);
                out.push_back({Tok::End, {}, {}, {}, m_line, m_i, m_i});
                return out;
            }
            const QChar c = m_s[m_i];
            if (c == QLatin1Char('\n')) {
                ++m_i;
                ++m_line;
                if (m_depth == 0)
                    pushNewline(out);
                continue;
            }
            if (c == QLatin1Char(';') && m_depth == 0) {
                ++m_i;
                pushNewline(out);
                continue;
            }
            if (isStringStart())
                out.push_back(readString());
            else if (c.isDigit() || (c == QLatin1Char('.') && m_i + 1 < m_s.size() && m_s[m_i + 1].isDigit()))
                out.push_back(readNumber());
            else if (isIdentStart(c))
                out.push_back(readName());
            else
                out.push_back(readOp());
        }
    }

private:
    void pushNewline(std::vector<Token>& out) {
        if (!out.empty() && out.back().kind != Tok::Newline)
            out.push_back({Tok::Newline, {}, {}, {}, m_line, m_i, m_i});
    }

    [[noreturn]] void fail(const QString& msg) const { throw ScriptSyntaxError(msg, m_line); }

    void skipSpaceAndComments() {
        while (m_i < m_s.size()) {
            const QChar c = m_s[m_i];
            if (c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\r') ||
                c == QLatin1Char('\f')) {
                ++m_i;
            } else if (c == QLatin1Char('#')) {
                while (m_i < m_s.size() && m_s[m_i] != QLatin1Char('\n'))
                    ++m_i;
            } else if (c == QLatin1Char('\\') && m_i + 1 < m_s.size() &&
                       (m_s[m_i + 1] == QLatin1Char('\n') ||
                        (m_s[m_i + 1] == QLatin1Char('\r') && m_i + 2 < m_s.size() &&
                         m_s[m_i + 2] == QLatin1Char('\n')))) {
                // explicit line continuation
                m_i += m_s[m_i + 1] == QLatin1Char('\n') ? 2 : 3;
                ++m_line;
            } else if (c == QLatin1Char('\n') && m_depth > 0) {
                ++m_i; // implicit continuation inside brackets
                ++m_line;
            } else {
                return;
            }
        }
    }

    bool isStringStart() const {
        qsizetype j = m_i;
        int n = 0;
        while (j < m_s.size() && n < 2 && QStringLiteral("rRuUbBfF").contains(m_s[j])) {
            ++j;
            ++n;
        }
        return j < m_s.size() && (m_s[j] == QLatin1Char('\'') || m_s[j] == QLatin1Char('"'));
    }

    Token readString() {
        Token t{Tok::String, {}, {}, {}, m_line, m_i, 0};
        bool raw = false;
        while (m_s[m_i] != QLatin1Char('\'') && m_s[m_i] != QLatin1Char('"')) {
            const QChar p = m_s[m_i].toLower();
            if (p == QLatin1Char('r'))
                raw = true;
            else if (p == QLatin1Char('b'))
                t.problem = QStringLiteral("bytes literals are not supported");
            else if (p == QLatin1Char('f'))
                t.problem = QStringLiteral("f-strings need Python execution");
            ++m_i;
        }
        const QChar q = m_s[m_i];
        const bool triple = m_i + 2 < m_s.size() && m_s[m_i + 1] == q && m_s[m_i + 2] == q;
        m_i += triple ? 3 : 1;

        QString out;
        while (true) {
            if (m_i >= m_s.size())
                fail(QStringLiteral("Unterminated string"));
            const QChar c = m_s[m_i];
            if (c == q) {
                if (!triple) {
                    ++m_i;
                    break;
                }
                if (m_i + 2 < m_s.size() && m_s[m_i + 1] == q && m_s[m_i + 2] == q) {
                    m_i += 3;
                    break;
                }
            }
            if (c == QLatin1Char('\n')) {
                if (!triple)
                    fail(QStringLiteral("Unterminated string"));
                ++m_line;
            }
            if (c == QLatin1Char('\\') && m_i + 1 < m_s.size()) {
                if (raw) {
                    // raw strings keep the backslash but it still escapes quotes
                    out += c;
                    out += m_s[m_i + 1];
                    if (m_s[m_i + 1] == QLatin1Char('\n'))
                        ++m_line;
                    m_i += 2;
                    continue;
                }
                ++m_i;
                out += readEscape();
                continue;
            }
            if (c != QLatin1Char('\r') || !triple) // normalise CRLF in triple strings
                out += c;
            ++m_i;
        }
        t.value = out;
        t.end = m_i;
        return t;
    }

    QString readEscape() {
        const QChar e = m_s[m_i++];
        switch (e.unicode()) {
        case '\n':
            ++m_line;
            return {};
        case '\r':
            if (m_i < m_s.size() && m_s[m_i] == QLatin1Char('\n')) {
                ++m_i;
                ++m_line;
            }
            return {};
        case '\\': return QStringLiteral("\\");
        case '\'': return QStringLiteral("'");
        case '"': return QStringLiteral("\"");
        case 'a': return QStringLiteral("\a");
        case 'b': return QStringLiteral("\b");
        case 'f': return QStringLiteral("\f");
        case 'n': return QStringLiteral("\n");
        case 'r': return QStringLiteral("\r");
        case 't': return QStringLiteral("\t");
        case 'v': return QStringLiteral("\v");
        case 'x': return hexEscape(2);
        case 'u': return hexEscape(4);
        case 'U': return hexEscape(8);
        case 'N': fail(QStringLiteral("\\N{...} escapes are not supported"));
        default:
            break;
        }
        if (e >= QLatin1Char('0') && e <= QLatin1Char('7')) {
            uint v = uint(e.unicode() - '0');
            for (int k = 0; k < 2 && m_i < m_s.size() && m_s[m_i] >= QLatin1Char('0') &&
                            m_s[m_i] <= QLatin1Char('7');
                 ++k)
                v = v * 8 + uint(m_s[m_i++].unicode() - '0');
            return QString(QChar(char16_t(v)));
        }
        return QStringLiteral("\\") + e; // unknown escapes are kept
    }

    QString hexEscape(int digits) {
        if (m_i + digits > m_s.size())
            fail(QStringLiteral("Truncated escape in string"));
        bool ok = false;
        const uint cp = m_s.mid(m_i, digits).toUInt(&ok, 16);
        if (!ok || cp > 0x10FFFF)
            fail(QStringLiteral("Invalid escape in string"));
        m_i += digits;
        const char32_t c = cp;
        return QString::fromUcs4(&c, 1);
    }

    Token readNumber() {
        Token t{Tok::Number, {}, {}, {}, m_line, m_i, 0};
        const qsizetype b = m_i;
        auto digits = [&](auto pred) {
            while (m_i < m_s.size() && (pred(m_s[m_i]) || m_s[m_i] == QLatin1Char('_')))
                ++m_i;
        };
        auto dec = [](QChar c) { return c.isDigit(); };
        if (m_s[m_i] == QLatin1Char('0') && m_i + 1 < m_s.size() &&
            QStringLiteral("xXoObB").contains(m_s[m_i + 1])) {
            const QChar base = m_s[m_i + 1].toLower();
            m_i += 2;
            digits([](QChar c) { return c.isLetterOrNumber(); });
            QString txt = m_s.mid(b + 2, m_i - b - 2).remove(QLatin1Char('_'));
            bool ok = false;
            const int radix = base == QLatin1Char('x') ? 16 : base == QLatin1Char('o') ? 8 : 2;
            t.value = txt.toLongLong(&ok, radix);
            if (!ok)
                fail(QStringLiteral("Invalid number literal"));
        } else {
            bool isFloat = false;
            digits(dec);
            if (m_i < m_s.size() && m_s[m_i] == QLatin1Char('.')) {
                isFloat = true;
                ++m_i;
                digits(dec);
            }
            if (m_i < m_s.size() && (m_s[m_i] == QLatin1Char('e') || m_s[m_i] == QLatin1Char('E'))) {
                isFloat = true;
                ++m_i;
                if (m_i < m_s.size() && (m_s[m_i] == QLatin1Char('+') || m_s[m_i] == QLatin1Char('-')))
                    ++m_i;
                digits(dec);
            }
            const QString txt = m_s.mid(b, m_i - b).remove(QLatin1Char('_'));
            bool ok = false;
            if (isFloat) {
                t.value = txt.toDouble(&ok);
            } else {
                const qlonglong v = txt.toLongLong(&ok);
                if (ok)
                    t.value = v;
                else
                    t.problem = QStringLiteral("integer literal too large");
                ok = true;
            }
            if (!ok)
                fail(QStringLiteral("Invalid number literal '%1'").arg(txt));
            if (m_i < m_s.size() && (m_s[m_i] == QLatin1Char('j') || m_s[m_i] == QLatin1Char('J'))) {
                ++m_i;
                t.problem = QStringLiteral("complex numbers are not supported");
            }
        }
        if (m_i < m_s.size() && isIdentChar(m_s[m_i]))
            fail(QStringLiteral("Invalid number literal"));
        t.text = m_s.mid(b, m_i - b);
        t.end = m_i;
        return t;
    }

    Token readName() {
        Token t{Tok::Name, {}, {}, {}, m_line, m_i, 0};
        while (m_i < m_s.size() && isIdentChar(m_s[m_i]))
            ++m_i;
        t.text = m_s.mid(t.start, m_i - t.start);
        t.end = m_i;
        return t;
    }

    Token readOp() {
        Token t{Tok::Op, {}, {}, {}, m_line, m_i, 0};
        static const QStringList multi = {QStringLiteral("**="), QStringLiteral("//="),
                                          QStringLiteral(">>="), QStringLiteral("<<="),
                                          QStringLiteral("**"),  QStringLiteral("//"),
                                          QStringLiteral("=="),  QStringLiteral("!="),
                                          QStringLiteral("<="),  QStringLiteral(">="),
                                          QStringLiteral("+="),  QStringLiteral("-="),
                                          QStringLiteral("*="),  QStringLiteral("/="),
                                          QStringLiteral("->"),  QStringLiteral(":=")};
        for (const QString& op : multi) {
            if (QStringView(m_s).mid(m_i).startsWith(op)) {
                t.text = op;
                m_i += op.size();
                t.end = m_i;
                return t;
            }
        }
        const QChar c = m_s[m_i++];
        if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) {
            // Python's own limit (tokenizer MAXLEVEL): the values are
            // parsed, and used later, by recursion
            if (++m_depth > 200)
                fail(QStringLiteral("Too many nested brackets"));
        } else if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) {
            if (--m_depth < 0)
                fail(QStringLiteral("Unbalanced '%1'").arg(c));
        }
        t.text = c;
        t.end = m_i;
        return t;
    }

    const QString& m_s;
    qsizetype m_i = 0;
    int m_line = 1;
    int m_depth = 0;
};

// --------------------------------------------------------------------------
// Parser for literal calls.

struct NotLiteral {
    QString why;
};

class StatementParser {
public:
    StatementParser(const std::vector<Token>& toks, size_t begin, size_t end)
        : m_t(toks), m_i(begin), m_end(end) {}

    // Parse `name(args)`; throws NotLiteral for anything else.
    void parseCall(ScriptStatement& st) {
        const Token& name = next();
        if (name.kind != Tok::Name)
            throw NotLiteral{QStringLiteral("statement is not a command call")};
        if (!isOp("("))
            throw NotLiteral{QStringLiteral("'%1' is not called as a command").arg(name.text)};
        ++m_i;
        st.function = name.text;
        bool seenKeyword = false;
        while (!isOp(")")) {
            ScriptArg a;
            if (peek().kind == Tok::Name && m_i + 1 < m_end && m_t[m_i + 1].kind == Tok::Op &&
                m_t[m_i + 1].text == QLatin1String("=")) {
                a.keyword = next().text;
                ++m_i;
                seenKeyword = true;
            } else if (seenKeyword) {
                throw NotLiteral{QStringLiteral("positional argument after keyword argument")};
            }
            a.value = parseExpr();
            st.args.push_back(std::move(a));
            if (isOp(","))
                ++m_i;
            else if (!isOp(")"))
                throw NotLiteral{QStringLiteral("unexpected '%1' in arguments").arg(peek().text)};
        }
        ++m_i; // ')'
        if (m_i != m_end)
            throw NotLiteral{QStringLiteral("unexpected '%1' after command").arg(peek().text)};
    }

private:
    const Token& peek() const {
        static const Token end{Tok::End, {}, {}, {}, 0, 0, 0};
        return m_i < m_end ? m_t[m_i] : end;
    }
    const Token& next() {
        const Token& t = peek();
        if (m_i < m_end)
            ++m_i;
        return t;
    }
    bool isOp(const char* op) const {
        return peek().kind == Tok::Op && peek().text == QLatin1String(op);
    }

    QVariant parseExpr() {
        if (isOp("-") || isOp("+")) {
            // (all the signs at once: a call for each could overflow the stack)
            bool neg = false;
            while (isOp("-") || isOp("+"))
                neg = (next().text == QLatin1String("-")) != neg;
            const QVariant v = parseExpr();
            switch (v.metaType().id()) {
            case QMetaType::LongLong:
                return neg ? QVariant(-v.toLongLong()) : v;
            case QMetaType::Double:
                return neg ? QVariant(-v.toDouble()) : v;
            case QMetaType::Bool: // Python: -True == -1
                return QVariant(qlonglong(neg ? -int(v.toBool()) : int(v.toBool())));
            default:
                throw NotLiteral{QStringLiteral("unary minus applied to a non-number")};
            }
        }
        QVariant v = parseAtom();
        if (peek().kind == Tok::Op && !isOp(",") && !isOp(")") && !isOp("]") && !isOp("}") &&
            !isOp(":"))
            throw NotLiteral{QStringLiteral("expression with operator '%1'").arg(peek().text)};
        if (peek().kind == Tok::Name || peek().kind == Tok::Number)
            throw NotLiteral{QStringLiteral("unexpected '%1'").arg(peek().text)};
        return v;
    }

    QVariant parseAtom() {
        const Token& t = next();
        switch (t.kind) {
        case Tok::String: {
            if (!t.problem.isEmpty())
                throw NotLiteral{t.problem};
            QString s = t.value.toString();
            while (peek().kind == Tok::String) { // implicit concatenation
                const Token& u = next();
                if (!u.problem.isEmpty())
                    throw NotLiteral{u.problem};
                s += u.value.toString();
            }
            return s;
        }
        case Tok::Number:
            if (!t.problem.isEmpty())
                throw NotLiteral{t.problem};
            return t.value;
        case Tok::Name:
            if (t.text == QLatin1String("True"))
                return true;
            if (t.text == QLatin1String("False"))
                return false;
            if (t.text == QLatin1String("None"))
                return {};
            // numpy constants available in the Veusz script namespace
            if (t.text == QLatin1String("nan") || t.text == QLatin1String("NaN"))
                return std::numeric_limits<double>::quiet_NaN();
            if (t.text == QLatin1String("inf") || t.text == QLatin1String("Inf"))
                return std::numeric_limits<double>::infinity();
            // set() and set([...]) or set((...)), as Veusz rrepr() writes sets
            if (t.text == QLatin1String("set") && isOp("(")) {
                ++m_i;
                QVariantList items;
                if (!isOp(")") && !pySequence(parseExpr(), &items))
                    throw NotLiteral{QStringLiteral("set() of a value that is not a sequence")};
                if (!isOp(")"))
                    throw NotLiteral{QStringLiteral("unexpected '%1' in set()").arg(peek().text)};
                ++m_i;
                PySet set;
                for (const QVariant& i : items)
                    if (std::none_of(set.items.begin(), set.items.end(),
                                     [&](const QVariant& x) { return pyEqual(x, i); }))
                        set.items << i;
                return QVariant::fromValue(set);
            }
            throw NotLiteral{QStringLiteral("uses the name '%1'").arg(t.text)};
        case Tok::Op:
            if (t.text == QLatin1String("("))
                return parseParen();
            if (t.text == QLatin1String("["))
                return parseSequence("]");
            if (t.text == QLatin1String("{"))
                return parseDict();
            throw NotLiteral{QStringLiteral("unexpected '%1'").arg(t.text)};
        default:
            throw NotLiteral{QStringLiteral("incomplete expression")};
        }
    }

    QVariant parseParen() {
        if (isOp(")")) {
            ++m_i;
            return QVariant::fromValue(PyTuple{});
        }
        const QVariant first = parseExpr();
        if (isOp(")")) {
            ++m_i;
            return first; // parenthesised expression
        }
        if (!isOp(","))
            throw NotLiteral{QStringLiteral("unexpected '%1'").arg(peek().text)};
        ++m_i;
        QVariantList items{first};
        const QVariant rest = parseSequence(")");
        items += rest.toList();
        return QVariant::fromValue(PyTuple{items});
    }

    QVariant parseSequence(const char* close) {
        QVariantList items;
        while (!isOp(close)) {
            if (peek().kind == Tok::End)
                throw NotLiteral{QStringLiteral("unterminated sequence")};
            items << parseExpr();
            if (isOp(","))
                ++m_i;
            else if (!isOp(close))
                throw NotLiteral{QStringLiteral("unexpected '%1' in sequence").arg(peek().text)};
        }
        ++m_i;
        return items;
    }

    QVariant parseDict() {
        QVariantMap m;
        while (!isOp("}")) {
            const QVariant k = parseExpr();
            if (k.metaType().id() != QMetaType::QString)
                throw NotLiteral{QStringLiteral("dictionary keys must be strings")};
            if (!isOp(":"))
                throw NotLiteral{QStringLiteral("expected ':' in dictionary")};
            ++m_i;
            m.insert(k.toString(), parseExpr());
            if (isOp(","))
                ++m_i;
            else if (!isOp("}"))
                throw NotLiteral{QStringLiteral("unexpected '%1' in dictionary").arg(peek().text)};
        }
        ++m_i;
        return m;
    }

    const std::vector<Token>& m_t;
    size_t m_i;
    size_t m_end;
};

// --------------------------------------------------------------------------
// Command execution

// Skip: document commands Feusz does not support yet, and Veusz'
// unsafe commands, which are never run while loading.
enum class CommandClass { Apply, Preserve, Ignore, Skip, Unknown };

CommandClass classify(const QString& f) {
    static const QStringList apply = {
        QStringLiteral("SetCompatLevel"), QStringLiteral("Add"),    QStringLiteral("To"),
        QStringLiteral("Set"),            QStringLiteral("SetToReference"),
        QStringLiteral("Remove"),         QStringLiteral("Rename"),
        QStringLiteral("CloneWidget"),    QStringLiteral("MoveWidget"),
        // (Feusz, dataset hierarchy H5)
        QStringLiteral("RenameFolder"),   QStringLiteral("MoveDatasets"),
        QStringLiteral("DeleteFolder"),
        // (Feusz, plan §7.6)
        QStringLiteral("SetVariable"),    QStringLiteral("RemovePart"),
        QStringLiteral("SetToExpression"),
        QStringLiteral("SetFunction"),    QStringLiteral("AddOperation"),
        QStringLiteral("RenamePart"),
        QStringLiteral("SetData"),        QStringLiteral("SetDataText"),
        QStringLiteral("SetDataRange"),   QStringLiteral("ImportString"),
        QStringLiteral("SetData2D"),      QStringLiteral("ImportString2D"),
        QStringLiteral("SetDataND"),      QStringLiteral("SetDataDateTime"),
        QStringLiteral("TagDatasets"),    QStringLiteral("ImportFile"),
        QStringLiteral("ImportFileCSV"),  QStringLiteral("ImportFile2D"),
        QStringLiteral("ImportFileND"),   QStringLiteral("ImportStringND"),
        QStringLiteral("AddImportPath"),  QStringLiteral("Action"),
        QStringLiteral("AddCustom"),      QStringLiteral("RemoveCustom"),
        QStringLiteral("SetDataExpression"), QStringLiteral("SetData2DXYFunc"),
        QStringLiteral("SetData2DExpression"), QStringLiteral("SetData2DExpressionXYZ"),
        QStringLiteral("CreateHistogram"), QStringLiteral("FilterDatasets"),
        QStringLiteral("DatasetPlugin"), QStringLiteral("ImportFilePlugin"),
        QStringLiteral("ImportFileFITS"), QStringLiteral("ImportFITSFile"),
        QStringLiteral("ImportFileHDF5")};
    // Data commands not modelled yet, kept verbatim for saving.
    static const QStringList preserve = {
        QStringLiteral("AddCustom"),     QStringLiteral("RemoveCustom"),
        QStringLiteral("TagDatasets")};
    // Commands without effect on a loaded document.
    static const QStringList ignore = {
        QStringLiteral("SetVerbose"),
        QStringLiteral("CurrentPath"),   QStringLiteral("Get"),
        QStringLiteral("GetChildren"),   QStringLiteral("GetColormap"),
        QStringLiteral("GetData"),       QStringLiteral("GetDataType"),
        QStringLiteral("GetDatasets"),   QStringLiteral("List"),
        QStringLiteral("GetFolders"),    QStringLiteral("DatasetReference"),
        QStringLiteral("GetVariable"),   QStringLiteral("GetParts"),
        // (gives what it calculated)
        QStringLiteral("RunOperation"),
        QStringLiteral("NodeChildren"),  QStringLiteral("NodeType"),
        QStringLiteral("ResolveReference"), QStringLiteral("SettingType"),
        QStringLiteral("WidgetType"),    QStringLiteral("ReloadData")};
    static const QStringList skip = {
        // Veusz CommandInterface.unsafe_commands
        QStringLiteral("Export"), QStringLiteral("Print"), QStringLiteral("Save")};
    if (apply.contains(f))
        return CommandClass::Apply;
    if (preserve.contains(f) || f.startsWith(QLatin1String("Import")) ||
        f.startsWith(QLatin1String("SetData")))
        return CommandClass::Preserve;
    if (ignore.contains(f))
        return CommandClass::Ignore;
    if (skip.contains(f))
        return CommandClass::Skip;
    return CommandClass::Unknown;
}

// Bind call arguments to parameter names (positional, then keywords).
class Args {
public:
    Args(const ScriptStatement& st, QStringList params) : m_st(st), m_params(std::move(params)) {
        size_t pos = 0;
        for (const ScriptArg& a : st.args) {
            if (a.keyword.isEmpty()) {
                if (pos >= size_t(m_params.size()))
                    throw Error(QStringLiteral("%1() takes at most %2 arguments")
                                    .arg(st.function)
                                    .arg(m_params.size()));
                m_values.insert(m_params[qsizetype(pos++)], a.value);
            } else {
                m_extra.append({a.keyword, a.value});
            }
        }
        for (const auto& [k, v] : std::as_const(m_extra)) {
            if (m_params.contains(k)) {
                if (m_values.contains(k))
                    throw Error(QStringLiteral("%1() got multiple values for '%2'").arg(st.function, k));
                m_values.insert(k, v);
            }
        }
    }

    // None if the argument is absent
    QVariant optional(const QString& p) const { return m_values.value(p); }
    bool optionalBool(const QString& p, bool def) const {
        if (!m_values.contains(p))
            return def;
        const QVariant v = m_values.value(p);
        if (!v.isValid()) // None
            return def;
        if (v.metaType().id() != QMetaType::Bool && v.metaType().id() != QMetaType::LongLong)
            throw Error(QStringLiteral("%1(): '%2' must be True or False").arg(m_st.function, p));
        return v.toBool();
    }

    QString optionalString(const QString& p, const QString& def = {}) const {
        const QVariant v = m_values.value(p);
        if (!v.isValid())
            return def;
        if (v.metaType().id() != QMetaType::QString)
            throw Error(QStringLiteral("%1(): '%2' must be a string").arg(m_st.function, p));
        return v.toString();
    }
    int optionalInt(const QString& p, int def) const {
        const QVariant v = m_values.value(p);
        if (!v.isValid())
            return def;
        if (v.metaType().id() != QMetaType::LongLong && v.metaType().id() != QMetaType::Bool)
            throw Error(QStringLiteral("%1(): '%2' must be an integer").arg(m_st.function, p));
        return checkedInt(v, p);
    }
    QVariantMap optionalDict(const QString& p) const {
        const QVariant v = m_values.value(p);
        if (!v.isValid())
            return {};
        if (v.metaType().id() != QMetaType::QVariantMap)
            throw Error(QStringLiteral("%1(): '%2' must be a dict").arg(m_st.function, p));
        return v.toMap();
    }

    QVariant required(const QString& p) const {
        if (!m_values.contains(p))
            throw Error(QStringLiteral("%1() missing argument '%2'").arg(m_st.function, p));
        return m_values.value(p);
    }
    QString requiredString(const QString& p) const {
        const QVariant v = required(p);
        if (v.metaType().id() != QMetaType::QString)
            throw Error(QStringLiteral("%1(): '%2' must be a string").arg(m_st.function, p));
        return v.toString();
    }
    // keyword arguments that are not named parameters
    KwArgs extra() const {
        KwArgs out;
        for (const auto& kv : m_extra)
            if (!m_params.contains(kv.first))
                out.append(kv);
        return out;
    }
    bool hasUnknownKeywords() const { return !extra().isEmpty(); }

private:
    const ScriptStatement& m_st;
    QStringList m_params;
    QHash<QString, QVariant> m_values;
    KwArgs m_extra;
};

QVariant apply(Document& doc, CommandInterface& ci, const ScriptStatement& st) {
    const QString& f = st.function;
    auto strict = [&](const Args& a) {
        if (a.hasUnknownKeywords())
            throw Error(QStringLiteral("%1() got an unexpected keyword argument '%2'")
                            .arg(f, a.extra().front().first));
    };
    if (f == QLatin1String("SetCompatLevel")) {
        Args a(st, {QStringLiteral("level")});
        strict(a);
        const QVariant v = a.required(QStringLiteral("level"));
        if (v.metaType().id() != QMetaType::LongLong)
            throw Error(QStringLiteral("SetCompatLevel() needs an integer"));
        doc.setCompatLevel(checkedInt(v, f));
    } else if (f == QLatin1String("Add")) {
        Args a(st, {QStringLiteral("widgettype")});
        return ci.Add(a.requiredString(QStringLiteral("widgettype")), a.extra());
    } else if (f == QLatin1String("Action")) {
        Args a(st, {QStringLiteral("action"), QStringLiteral("widget")});
        strict(a);
        ci.Action(a.requiredString(QStringLiteral("action")),
                  a.optionalString(QStringLiteral("widget"), QStringLiteral(".")));
    } else if (f == QLatin1String("To")) {
        Args a(st, {QStringLiteral("where")});
        strict(a);
        ci.To(a.requiredString(QStringLiteral("where")));
    } else if (f == QLatin1String("Set")) {
        Args a(st, {QStringLiteral("setting_path"), QStringLiteral("val")});
        strict(a);
        ci.Set(a.requiredString(QStringLiteral("setting_path")), a.required(QStringLiteral("val")));
    } else if (f == QLatin1String("SetToReference")) {
        Args a(st, {QStringLiteral("setting_path"), QStringLiteral("val")});
        strict(a);
        ci.SetToReference(a.requiredString(QStringLiteral("setting_path")),
                          a.requiredString(QStringLiteral("val")));
    } else if (f == QLatin1String("SetToExpression")) {
        Args a(st, {QStringLiteral("setting_path"), QStringLiteral("expression")});
        strict(a);
        ci.SetToExpression(a.requiredString(QStringLiteral("setting_path")),
                           a.requiredString(QStringLiteral("expression")));
    } else if (f == QLatin1String("Remove")) {
        Args a(st, {QStringLiteral("name")});
        strict(a);
        ci.Remove(a.requiredString(QStringLiteral("name")));
    } else if (f == QLatin1String("CloneWidget")) {
        Args a(st, {QStringLiteral("widget"), QStringLiteral("newparent"),
                    QStringLiteral("newname")});
        strict(a);
        return ci.CloneWidget(a.requiredString(QStringLiteral("widget")),
                              a.requiredString(QStringLiteral("newparent")),
                              a.optionalString(QStringLiteral("newname")));
    } else if (f == QLatin1String("MoveWidget")) {
        // (later Veusz; Veusz #432) the widget moved to place newindex
        // of newparent's children, -1 for the end
        Args a(st, {QStringLiteral("widget"), QStringLiteral("newparent"),
                    QStringLiteral("newindex")});
        strict(a);
        ci.MoveWidget(a.requiredString(QStringLiteral("widget")),
                      a.requiredString(QStringLiteral("newparent")),
                      a.optionalInt(QStringLiteral("newindex"), -1));
    } else if (f == QLatin1String("Rename")) {
        Args a(st, {QStringLiteral("widget"), QStringLiteral("newname")});
        strict(a);
        ci.Rename(a.requiredString(QStringLiteral("widget")),
                  a.requiredString(QStringLiteral("newname")));
    } else if (f == QLatin1String("SetData")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("val"), QStringLiteral("symerr"),
                    QStringLiteral("negerr"), QStringLiteral("poserr")});
        strict(a);
        ci.SetData(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("val")),
                   a.optional(QStringLiteral("symerr")), a.optional(QStringLiteral("negerr")),
                   a.optional(QStringLiteral("poserr")));
    } else if (f == QLatin1String("SetDataText")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("val")});
        strict(a);
        ci.SetDataText(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("val")));
    } else if (f == QLatin1String("SetDataRange")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("numsteps"), QStringLiteral("val"),
                    QStringLiteral("symerr"), QStringLiteral("negerr"), QStringLiteral("poserr"),
                    QStringLiteral("linked")});
        strict(a);
        const QVariant n = a.required(QStringLiteral("numsteps"));
        if (n.metaType().id() != QMetaType::LongLong)
            throw Error(QStringLiteral("SetDataRange(): numsteps must be an integer"));
        ci.SetDataRange(a.requiredString(QStringLiteral("name")),
                        checkedInt(n, QStringLiteral("numsteps")),
                        a.required(QStringLiteral("val")), a.optional(QStringLiteral("symerr")),
                        a.optional(QStringLiteral("negerr")), a.optional(QStringLiteral("poserr")),
                        a.optionalBool(QStringLiteral("linked"), false));
    } else if (f == QLatin1String("SetDataExpression")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("val"), QStringLiteral("symerr"),
                    QStringLiteral("negerr"), QStringLiteral("poserr"), QStringLiteral("linked"),
                    QStringLiteral("parametric")});
        strict(a);
        ci.SetDataExpression(a.requiredString(QStringLiteral("name")),
                             a.requiredString(QStringLiteral("val")),
                             a.optionalString(QStringLiteral("symerr")),
                             a.optionalString(QStringLiteral("negerr")),
                             a.optionalString(QStringLiteral("poserr")),
                             a.optionalBool(QStringLiteral("linked"), false),
                             a.optional(QStringLiteral("parametric")));
    } else if (f == QLatin1String("DatasetPlugin")) {
        Args a(st, {QStringLiteral("pluginname"), QStringLiteral("fields"),
                    QStringLiteral("datasetnames")});
        strict(a);
        a.required(QStringLiteral("fields"));
        ci.DatasetPlugin(a.requiredString(QStringLiteral("pluginname")),
                         a.optionalDict(QStringLiteral("fields")),
                         a.optionalDict(QStringLiteral("datasetnames")));
    } else if (f == QLatin1String("CreateHistogram")) {
        Args a(st, {QStringLiteral("inexpr"), QStringLiteral("outbinsds"),
                    QStringLiteral("outvalsds"), QStringLiteral("binparams"),
                    QStringLiteral("binmanual"), QStringLiteral("method"),
                    QStringLiteral("cumulative"), QStringLiteral("errors")});
        strict(a);
        ci.CreateHistogram(a.requiredString(QStringLiteral("inexpr")),
                           a.requiredString(QStringLiteral("outbinsds")),
                           a.requiredString(QStringLiteral("outvalsds")),
                           a.optional(QStringLiteral("binparams")),
                           a.optional(QStringLiteral("binmanual")),
                           a.optionalString(QStringLiteral("method"), QStringLiteral("counts")),
                           a.optionalString(QStringLiteral("cumulative"), QStringLiteral("none")),
                           a.optionalBool(QStringLiteral("errors"), false));
    } else if (f == QLatin1String("FilterDatasets")) {
        Args a(st, {QStringLiteral("filterexpr"), QStringLiteral("dataset_list"),
                    QStringLiteral("prefix"), QStringLiteral("suffix"), QStringLiteral("invert"),
                    QStringLiteral("replaceblanks")});
        strict(a);
        QVariantList items;
        QStringList names;
        if (!pySequence(a.required(QStringLiteral("dataset_list")), &items))
            throw Error(QStringLiteral("FilterDatasets(): 'dataset_list' must be a list"));
        for (const QVariant& v : items) {
            if (v.metaType().id() != QMetaType::QString)
                throw Error(QStringLiteral("FilterDatasets(): dataset names must be strings"));
            names << v.toString();
        }
        ci.FilterDatasets(a.requiredString(QStringLiteral("filterexpr")), names,
                          a.optionalString(QStringLiteral("prefix")),
                          a.optionalString(QStringLiteral("suffix")),
                          a.optionalBool(QStringLiteral("invert"), false),
                          a.optionalBool(QStringLiteral("replaceblanks"), false));
    } else if (f == QLatin1String("SetData2DXYFunc")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("xstep"), QStringLiteral("ystep"),
                    QStringLiteral("expr"), QStringLiteral("linked")});
        strict(a);
        ci.SetData2DXYFunc(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("xstep")),
                           a.required(QStringLiteral("ystep")), a.requiredString(QStringLiteral("expr")),
                           a.optionalBool(QStringLiteral("linked"), false));
    } else if (f == QLatin1String("SetData2DExpression")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("expr"), QStringLiteral("linked")});
        strict(a);
        ci.SetData2DExpression(a.requiredString(QStringLiteral("name")),
                               a.requiredString(QStringLiteral("expr")),
                               a.optionalBool(QStringLiteral("linked"), false));
    } else if (f == QLatin1String("SetData2DExpressionXYZ")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("xexpr"), QStringLiteral("yexpr"),
                    QStringLiteral("zexpr"), QStringLiteral("linked")});
        strict(a);
        ci.SetData2DExpressionXYZ(a.requiredString(QStringLiteral("name")),
                                  a.requiredString(QStringLiteral("xexpr")),
                                  a.requiredString(QStringLiteral("yexpr")),
                                  a.requiredString(QStringLiteral("zexpr")),
                                  a.optionalBool(QStringLiteral("linked"), false));
    } else if (f == QLatin1String("AddCustom")) {
        Args a(st, {QStringLiteral("ctype"), QStringLiteral("name"), QStringLiteral("val"),
                    QStringLiteral("mode")});
        strict(a);
        ci.AddCustom(a.requiredString(QStringLiteral("ctype")),
                     a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("val")),
                     a.optionalString(QStringLiteral("mode"), QStringLiteral("appendalways")));
    } else if (f == QLatin1String("RemoveCustom")) {
        Args a(st, {QStringLiteral("name")});
        strict(a);
        ci.RemoveCustom(a.requiredString(QStringLiteral("name")));
    } else if (f == QLatin1String("ImportString")) {
        Args a(st, {QStringLiteral("descriptor"), QStringLiteral("dstring"),
                    QStringLiteral("useblocks")});
        strict(a);
        ci.ImportString(a.requiredString(QStringLiteral("descriptor")),
                        a.requiredString(QStringLiteral("dstring")),
                        a.optionalBool(QStringLiteral("useblocks"), false));
    } else if (f == QLatin1String("SetData2D")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("data"), QStringLiteral("xrange"),
                    QStringLiteral("yrange"), QStringLiteral("xedge"), QStringLiteral("yedge"),
                    QStringLiteral("xcent"), QStringLiteral("ycent")});
        strict(a);
        ci.SetData2D(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("data")),
                     a.optional(QStringLiteral("xrange")), a.optional(QStringLiteral("yrange")),
                     a.optional(QStringLiteral("xedge")), a.optional(QStringLiteral("yedge")),
                     a.optional(QStringLiteral("xcent")), a.optional(QStringLiteral("ycent")));
    } else if (f == QLatin1String("SetDataND")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("val")});
        strict(a);
        ci.SetDataND(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("val")));
    } else if (f == QLatin1String("SetDataDateTime")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("vals")});
        strict(a);
        ci.SetDataDateTime(a.requiredString(QStringLiteral("name")),
                           a.required(QStringLiteral("vals")));
    } else if (f == QLatin1String("ImportString2D")) {
        Args a(st, {QStringLiteral("datasetnames"), QStringLiteral("dstring"),
                    QStringLiteral("xrange"), QStringLiteral("yrange"),
                    QStringLiteral("invertrows"), QStringLiteral("invertcols"),
                    QStringLiteral("transpose")});
        strict(a);
        ci.ImportString2D(a.required(QStringLiteral("datasetnames")),
                          a.requiredString(QStringLiteral("dstring")),
                          a.optional(QStringLiteral("xrange")), a.optional(QStringLiteral("yrange")),
                          a.optionalBool(QStringLiteral("invertrows"), false),
                          a.optionalBool(QStringLiteral("invertcols"), false),
                          a.optionalBool(QStringLiteral("transpose"), false));
    } else if (f == QLatin1String("ImportFile")) {
        Args a(st, {QStringLiteral("filename"), QStringLiteral("descriptor"),
                    QStringLiteral("useblocks"), QStringLiteral("linked"), QStringLiteral("prefix"),
                    QStringLiteral("suffix"), QStringLiteral("ignoretext"),
                    QStringLiteral("encoding"), QStringLiteral("renames"),
                    QStringLiteral("blockfolders")});
        strict(a);
        ci.ImportFile(a.requiredString(QStringLiteral("filename")),
                      a.requiredString(QStringLiteral("descriptor")),
                      a.optionalBool(QStringLiteral("useblocks"), false),
                      a.optionalBool(QStringLiteral("linked"), false),
                      a.optionalString(QStringLiteral("prefix")),
                      a.optionalString(QStringLiteral("suffix")),
                      a.optionalBool(QStringLiteral("ignoretext"), false),
                      a.optionalString(QStringLiteral("encoding"), QStringLiteral("utf_8")),
                      a.optionalDict(QStringLiteral("renames")),
                      a.optionalBool(QStringLiteral("blockfolders"), false));
    } else if (f == QLatin1String("ImportFileCSV")) {
        Args a(st, {QStringLiteral("filename"), QStringLiteral("readrows"),
                    QStringLiteral("delimiter"), QStringLiteral("skipwhitespace"),
                    QStringLiteral("textdelimiter"), QStringLiteral("encoding"),
                    QStringLiteral("headerignore"), QStringLiteral("rowsignore"),
                    QStringLiteral("blanksaredata"), QStringLiteral("numericlocale"),
                    QStringLiteral("dateformat"), QStringLiteral("headermode"),
                    QStringLiteral("dsprefix"), QStringLiteral("dssuffix"),
                    QStringLiteral("prefix"), QStringLiteral("renames"),
                    QStringLiteral("linked"),
                    // (Feusz, dataset hierarchy H5)
                    QStringLiteral("splitcolumn")});
        strict(a);
        CommandInterface::CsvImport c;
        CsvOptions& o = c.csv;
        o.readRows = a.optionalBool(QStringLiteral("readrows"), false);
        o.delimiter = a.optionalString(QStringLiteral("delimiter"), QStringLiteral(","));
        o.skipWhitespace = a.optionalBool(QStringLiteral("skipwhitespace"), false);
        o.textDelimiter = a.optionalString(QStringLiteral("textdelimiter"), QStringLiteral("\""));
        c.encoding = a.optionalString(QStringLiteral("encoding"), QStringLiteral("utf_8"));
        o.headerIgnore = a.optionalInt(QStringLiteral("headerignore"), 0);
        o.rowsIgnore = a.optionalInt(QStringLiteral("rowsignore"), 0);
        o.blanksAreData = a.optionalBool(QStringLiteral("blanksaredata"), false);
        o.numericLocale = a.optionalString(QStringLiteral("numericlocale"), QStringLiteral("en_US"));
        o.dateFormat =
            a.optionalString(QStringLiteral("dateformat"), QStringLiteral("YYYY-MM-DD|T|hh:mm:ss"));
        o.headerMode = a.optionalString(QStringLiteral("headermode"), QStringLiteral("multi"));
        o.prefix = a.optionalString(QStringLiteral("dsprefix"));
        o.suffix = a.optionalString(QStringLiteral("dssuffix"));
        // backward compatibility: prefix adds an underscore
        const QString prefix = a.optionalString(QStringLiteral("prefix"));
        if (!prefix.isEmpty())
            o.prefix = prefix + QLatin1Char('_');
        c.renames = a.optionalDict(QStringLiteral("renames"));
        c.linked = a.optionalBool(QStringLiteral("linked"), false);
        o.splitColumn = a.optionalString(QStringLiteral("splitcolumn"));
        ci.ImportFileCSV(a.requiredString(QStringLiteral("filename")), c);
    } else if (f == QLatin1String("ImportStringND")) {
        Args a(st, {QStringLiteral("dataset"), QStringLiteral("dstring"), QStringLiteral("shape"),
                    QStringLiteral("transpose")});
        strict(a);
        ci.ImportStringND(a.requiredString(QStringLiteral("dataset")),
                          a.requiredString(QStringLiteral("dstring")),
                          a.optional(QStringLiteral("shape")),
                          a.optionalBool(QStringLiteral("transpose"), false));
    } else if (f == QLatin1String("ImportFile2D") || f == QLatin1String("ImportFileND")) {
        const bool is2D = f == QLatin1String("ImportFile2D");
        const QStringList params =
            is2D ? QStringList{QStringLiteral("filename"), QStringLiteral("datasetnames"),
                               QStringLiteral("xrange"), QStringLiteral("yrange"),
                               QStringLiteral("invertrows"), QStringLiteral("invertcols"),
                               QStringLiteral("transpose"), QStringLiteral("gridatedge"),
                               QStringLiteral("mode"), QStringLiteral("csvdelimiter"),
                               QStringLiteral("csvtextdelimiter"), QStringLiteral("csvlocale"),
                               QStringLiteral("prefix"), QStringLiteral("suffix"),
                               QStringLiteral("encoding"), QStringLiteral("renames"),
                               QStringLiteral("linked")}
                 : QStringList{QStringLiteral("filename"), QStringLiteral("dataset"),
                               QStringLiteral("shape"), QStringLiteral("transpose"),
                               QStringLiteral("mode"), QStringLiteral("csvdelimiter"),
                               QStringLiteral("csvtextdelimiter"), QStringLiteral("csvlocale"),
                               QStringLiteral("prefix"), QStringLiteral("suffix"),
                               QStringLiteral("encoding"), QStringLiteral("linked")};
        Args a(st, params);
        strict(a);
        CommandInterface::File2DImport m;
        m.transpose = a.optionalBool(QStringLiteral("transpose"), false);
        m.mode = a.optionalString(QStringLiteral("mode"), QStringLiteral("text"));
        m.csvdelimiter = a.optionalString(QStringLiteral("csvdelimiter"), QStringLiteral(","));
        m.csvtextdelimiter =
            a.optionalString(QStringLiteral("csvtextdelimiter"), QStringLiteral("\""));
        m.csvlocale = a.optionalString(QStringLiteral("csvlocale"), QStringLiteral("en_US"));
        m.prefix = a.optionalString(QStringLiteral("prefix"));
        m.suffix = a.optionalString(QStringLiteral("suffix"));
        m.encoding = a.optionalString(QStringLiteral("encoding"), QStringLiteral("utf_8"));
        m.linked = a.optionalBool(QStringLiteral("linked"), false);
        const QString filename = a.requiredString(QStringLiteral("filename"));
        if (is2D) {
            m.xrange = a.optional(QStringLiteral("xrange"));
            m.yrange = a.optional(QStringLiteral("yrange"));
            m.invertrows = a.optionalBool(QStringLiteral("invertrows"), false);
            m.invertcols = a.optionalBool(QStringLiteral("invertcols"), false);
            m.gridatedge = a.optionalBool(QStringLiteral("gridatedge"), false);
            m.renames = a.optionalDict(QStringLiteral("renames"));
            ci.ImportFile2D(filename, a.required(QStringLiteral("datasetnames")), m);
        } else {
            CommandInterface::FileNDImport nd;
            static_cast<CommandInterface::FileMatrixImport&>(nd) = m;
            nd.shape = a.optional(QStringLiteral("shape"));
            ci.ImportFileND(filename, a.requiredString(QStringLiteral("dataset")), nd);
        }
    } else if (f == QLatin1String("ImportFilePlugin")) {
        const QStringList params{QStringLiteral("plugin"),   QStringLiteral("filename"),
                                 QStringLiteral("linked"),   QStringLiteral("encoding"),
                                 QStringLiteral("prefix"),   QStringLiteral("suffix"),
                                 QStringLiteral("renames"),  QStringLiteral("tags")};
        Args a(st, params);
        CommandInterface::FilePluginImport m;
        m.linked = a.optionalBool(QStringLiteral("linked"), false);
        m.encoding = a.optionalString(QStringLiteral("encoding"), QStringLiteral("utf_8"));
        m.prefix = a.optionalString(QStringLiteral("prefix"));
        m.suffix = a.optionalString(QStringLiteral("suffix"));
        m.renames = a.optionalDict(QStringLiteral("renames"));
        // the other keywords are the plugin's fields
        for (const auto& [k, v] : a.extra())
            if (!params.contains(k))
                m.fields.insert(k, v);
        ci.ImportFilePlugin(a.requiredString(QStringLiteral("plugin")),
                            a.requiredString(QStringLiteral("filename")), m);
    } else if (f == QLatin1String("ImportFileFITS")) {
        Args a(st, {QStringLiteral("filename"), QStringLiteral("items"),
                    QStringLiteral("namemap"), QStringLiteral("slices"),
                    QStringLiteral("twodranges"), QStringLiteral("twod_as_oned"),
                    QStringLiteral("wcsmodes"), QStringLiteral("prefix"),
                    QStringLiteral("suffix"), QStringLiteral("renames"),
                    QStringLiteral("linked")});
        strict(a);
        CommandInterface::FitsImport m;
        m.items = a.required(QStringLiteral("items"));
        m.namemap = a.optional(QStringLiteral("namemap"));
        m.slices = a.optional(QStringLiteral("slices"));
        m.twodranges = a.optional(QStringLiteral("twodranges"));
        m.twodAsOned = a.optional(QStringLiteral("twod_as_oned"));
        m.wcsmodes = a.optional(QStringLiteral("wcsmodes"));
        m.prefix = a.optionalString(QStringLiteral("prefix"));
        m.suffix = a.optionalString(QStringLiteral("suffix"));
        m.renames = a.optionalDict(QStringLiteral("renames"));
        m.linked = a.optionalBool(QStringLiteral("linked"), false);
        ci.ImportFileFITS(a.requiredString(QStringLiteral("filename")), m);
    } else if (f == QLatin1String("ImportFileHDF5")) {
        Args a(st, {QStringLiteral("filename"), QStringLiteral("items"),
                    QStringLiteral("namemap"), QStringLiteral("slices"),
                    QStringLiteral("twodranges"), QStringLiteral("twod_as_oned"),
                    QStringLiteral("convert_datetime"), QStringLiteral("prefix"),
                    QStringLiteral("suffix"), QStringLiteral("renames"),
                    QStringLiteral("linked"), QStringLiteral("groupfolders")});
        strict(a);
        CommandInterface::Hdf5Import m;
        m.groupFolders = a.optionalBool(QStringLiteral("groupfolders"), false);
        m.items = a.required(QStringLiteral("items"));
        m.namemap = a.optional(QStringLiteral("namemap"));
        m.slices = a.optional(QStringLiteral("slices"));
        m.twodranges = a.optional(QStringLiteral("twodranges"));
        m.twodAsOned = a.optional(QStringLiteral("twod_as_oned"));
        m.convertDatetime = a.optional(QStringLiteral("convert_datetime"));
        m.prefix = a.optionalString(QStringLiteral("prefix"));
        m.suffix = a.optionalString(QStringLiteral("suffix"));
        m.renames = a.optionalDict(QStringLiteral("renames"));
        m.linked = a.optionalBool(QStringLiteral("linked"), false);
        ci.ImportFileHDF5(a.requiredString(QStringLiteral("filename")), m);
    } else if (f == QLatin1String("ImportFITSFile")) {
        const QStringList params{QStringLiteral("dsname"),    QStringLiteral("filename"),
                                 QStringLiteral("hdu"),       QStringLiteral("datacol"),
                                 QStringLiteral("symerrcol"), QStringLiteral("poserrcol"),
                                 QStringLiteral("negerrcol"), QStringLiteral("wcsmode"),
                                 QStringLiteral("renames"),   QStringLiteral("linked")};
        Args a(st, params);
        strict(a);
        QVariantMap m;
        for (const QString& p : params.mid(3))
            if (a.optional(p).isValid())
                m.insert(p, a.optional(p));
        ci.ImportFITSFile(a.requiredString(QStringLiteral("dsname")),
                          a.requiredString(QStringLiteral("filename")),
                          a.required(QStringLiteral("hdu")), m);
    } else if (f == QLatin1String("AddImportPath")) {
        Args a(st, {QStringLiteral("directory")});
        strict(a);
        ci.AddImportPath(a.requiredString(QStringLiteral("directory")));
    } else if (f == QLatin1String("TagDatasets")) {
        Args a(st, {QStringLiteral("tag"), QStringLiteral("datasets")});
        strict(a);
        ci.TagDatasets(a.requiredString(QStringLiteral("tag")), a.required(QStringLiteral("datasets")));
    } else if (f == QLatin1String("RenameFolder")) {
        // (Feusz, dataset hierarchy H5)
        Args a(st, {QStringLiteral("oldname"), QStringLiteral("newname")});
        strict(a);
        ci.RenameFolder(a.requiredString(QStringLiteral("oldname")),
                        a.requiredString(QStringLiteral("newname")));
    } else if (f == QLatin1String("MoveDatasets")) {
        Args a(st, {QStringLiteral("names"), QStringLiteral("folder")});
        strict(a);
        const QVariant v = a.required(QStringLiteral("names"));
        QStringList names;
        QVariantList items;
        if (v.typeId() == QMetaType::QString)
            names << v.toString();
        else if (pySequence(v, &items))
            for (const QVariant& n : items)
                names << n.toString();
        else
            throw Error(QStringLiteral("MoveDatasets() needs a list of dataset names"));
        ci.MoveDatasets(names, a.requiredString(QStringLiteral("folder")));
    } else if (f == QLatin1String("DeleteFolder")) {
        Args a(st, {QStringLiteral("folder")});
        strict(a);
        ci.DeleteFolder(a.requiredString(QStringLiteral("folder")));
    } else if (f == QLatin1String("SetVariable")) {
        // (Feusz, plan §7.6)
        Args a(st, {QStringLiteral("name"), QStringLiteral("value"), QStringLiteral("error"),
                    QStringLiteral("kind"), QStringLiteral("format")});
        strict(a);
        ci.SetVariable(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("value")),
                       a.optional(QStringLiteral("error")),
                       a.optionalString(QStringLiteral("kind"), QStringLiteral("number")),
                       a.optionalString(QStringLiteral("format")));
    } else if (f == QLatin1String("SetFunction")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("expr"), QStringLiteral("over"),
                    QStringLiteral("params"), QStringLiteral("domain"), QStringLiteral("implicit"),
                    QStringLiteral("format")});
        strict(a);
        const auto map = [&](const char* arg) {
            const QVariant v = a.optional(QLatin1String(arg));
            if (!v.isNull() && v.typeId() != QMetaType::QVariantMap)
                throw Error(QStringLiteral("%1 must be a dictionary").arg(QLatin1String(arg)));
            return v.toMap();
        };
        ci.SetFunction(a.requiredString(QStringLiteral("name")), a.required(QStringLiteral("expr")),
                       a.optional(QStringLiteral("over")), map("params"), map("domain"),
                       a.optionalBool(QStringLiteral("implicit"), false),
                       a.optionalString(QStringLiteral("format")));
    } else if (f == QLatin1String("AddOperation")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("kind"), QStringLiteral("settings"),
                    QStringLiteral("update"), QStringLiteral("formats"), QStringLiteral("results"),
                    QStringLiteral("inputs")});
        strict(a);
        const QVariant results = a.optional(QStringLiteral("results"));
        ci.AddOperation(a.requiredString(QStringLiteral("name")),
                        a.requiredString(QStringLiteral("kind")),
                        a.optionalDict(QStringLiteral("settings")),
                        a.optionalString(QStringLiteral("update")),
                        a.optionalDict(QStringLiteral("formats")),
                        results.isNull() ? std::nullopt : std::optional(results.toMap()),
                        a.optionalDict(QStringLiteral("inputs")));
    } else if (f == QLatin1String("RemovePart")) {
        Args a(st, {QStringLiteral("name")});
        strict(a);
        ci.RemovePart(a.requiredString(QStringLiteral("name")));
    } else if (f == QLatin1String("RenamePart")) {
        Args a(st, {QStringLiteral("oldname"), QStringLiteral("newname")});
        strict(a);
        ci.RenamePart(a.requiredString(QStringLiteral("oldname")),
                      a.requiredString(QStringLiteral("newname")));
    }
    return {};
}

// Veusz Dataset2DBase.xrange: the edges of pixels with these centres
Dataset2D::Range centresRange(const Column& c) {
    if (c.size() < 2)
        return {c.front() - 0.5, c.front() + 0.5};
    const size_t n = c.size();
    return {c[0] - 0.5 * (c[1] - c[0]), c[n - 1] + 0.5 * (c[n - 1] - c[n - 2])};
}

// an n-dimensional array as lists in lists, as numpy's tolist()
QVariantList nestedLists(const Column& data, const std::vector<qsizetype>& shape, size_t axis,
                         qsizetype& at) {
    QVariantList l;
    if (axis >= shape.size())
        return l;
    for (qsizetype i = 0; i < shape[axis]; ++i) {
        if (axis + 1 == shape.size())
            l << data[size_t(at++)];
        else
            l << QVariant(nestedLists(data, shape, axis + 1, at));
    }
    return l;
}

QVariant columnOrNone(const std::optional<Column>& c) {
    if (!c)
        return {};
    QVariantList l;
    for (double v : *c)
        l << v;
    return l;
}

// Commands that only return information (Veusz' query commands). Those
// Feusz cannot answer yet return None, or throw if `strictMode`.
QVariant query(Document& doc, CommandInterface& ci, const ScriptStatement& st, bool strictMode) {
    const QString& f = st.function;
    if (f == QLatin1String("Get")) {
        Args a(st, {QStringLiteral("var")});
        return ci.Get(a.requiredString(QStringLiteral("var")));
    }
    if (f == QLatin1String("GetChildren")) {
        Args a(st, {QStringLiteral("where")});
        return ci.GetChildren(a.optionalString(QStringLiteral("where"), QStringLiteral(".")));
    }
    if (f == QLatin1String("DatasetReference")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("widget")});
        return ci.DatasetReference(a.requiredString(QStringLiteral("name")),
                                   a.optionalString(QStringLiteral("widget"), QStringLiteral(".")));
    }
    if (f == QLatin1String("GetDatasets") || f == QLatin1String("GetFolders")) {
        // ((Feusz, dataset hierarchy H5) a folder, recursive)
        Args a(st, {QStringLiteral("folder"), QStringLiteral("recursive")});
        const QString folder = a.optionalString(QStringLiteral("folder"), QString());
        const bool recursive = a.optionalBool(QStringLiteral("recursive"), true);
        return f == QLatin1String("GetDatasets") ? ci.GetDatasets(folder, recursive)
                                                 : ci.GetFolders(folder, recursive);
    }
    if (f == QLatin1String("GetVariable")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("part")});
        return ci.GetVariable(a.requiredString(QStringLiteral("name")),
                              a.optionalString(QStringLiteral("part"), QStringLiteral("value")));
    }
    if (f == QLatin1String("RunOperation")) {
        Args a(st, {QStringLiteral("name")});
        return ci.RunOperation(a.optionalString(QStringLiteral("name")));
    }
    if (f == QLatin1String("GetParts")) {
        Args a(st, {QStringLiteral("kind")});
        return ci.GetParts(a.optionalString(QStringLiteral("kind")));
    }
    if (f == QLatin1String("SettingType")) {
        Args a(st, {QStringLiteral("setting_path")});
        return ci.SettingType(a.requiredString(QStringLiteral("setting_path")));
    }
    if (f == QLatin1String("ResolveReference")) {
        Args a(st, {QStringLiteral("setn")});
        return ci.ResolveReference(a.requiredString(QStringLiteral("setn")));
    }
    if (f == QLatin1String("GetColormap")) {
        Args a(st, {QStringLiteral("name"), QStringLiteral("invert"), QStringLiteral("nvals")});
        return ci.GetColormap(a.requiredString(QStringLiteral("name")),
                              a.optionalBool(QStringLiteral("invert"), false),
                              a.optionalInt(QStringLiteral("nvals"), 256));
    }
    if (f == QLatin1String("CurrentPath"))
        return ci.CurrentPath();
    if (f == QLatin1String("WidgetType")) {
        Args a(st, {QStringLiteral("path")});
        return ci.WidgetType(a.requiredString(QStringLiteral("path")));
    }
    if (f == QLatin1String("NodeType")) {
        Args a(st, {QStringLiteral("path")});
        return ci.NodeType(a.requiredString(QStringLiteral("path")));
    }
    if (f == QLatin1String("NodeChildren")) {
        Args a(st, {QStringLiteral("path"), QStringLiteral("types")});
        return ci.NodeChildren(a.requiredString(QStringLiteral("path")),
                               a.optionalString(QStringLiteral("types"), QStringLiteral("all")));
    }
    if (f == QLatin1String("GetData")) {
        Args a(st, {QStringLiteral("name")});
        const QString name = a.requiredString(QStringLiteral("name"));
        const auto ds = doc.evaluated(name);
        if (!ds)
            throw Error(QStringLiteral("No dataset '%1'").arg(name));
        // (a linked dataset may be defined before the data it needs, so its
        // problems are told when it is used)
        if (const QString problem = doc.evaluationProblem(name); !problem.isEmpty())
            ci.warn(problem);
        if (const auto* d1 = dynamic_cast<const Dataset1D*>(ds.get()))
            return QVariant::fromValue(PyTuple{{columnOrNone(d1->data()), columnOrNone(d1->serr()),
                                                columnOrNone(d1->nerr()),
                                                columnOrNone(d1->perr())}});
        if (const auto* dt = dynamic_cast<const DatasetText*>(ds.get())) {
            QVariantList l;
            for (const QString& s : dt->data())
                l << s;
            return l;
        }
        if (const auto* dd = dynamic_cast<const DatasetDateTime*>(ds.get()))
            return columnOrNone(dd->data());
        if (const auto* d2 = dynamic_cast<const Dataset2D*>(ds.get())) {
            // (data, xrange, yrange)
            QVariantList rows;
            for (const Column& row : d2->rows())
                rows << QVariant(columnOrNone(row));
            const auto range = [](const Dataset2D::Axis& a, qsizetype n) {
                Dataset2D::Range r{0, double(n)};
                if (a.range)
                    r = *a.range;
                else if (a.edge && !a.edge->empty())
                    r = {a.edge->front(), a.edge->back()};
                else if (a.cent && !a.cent->empty())
                    r = centresRange(*a.cent);
                return QVariant::fromValue(PyTuple{{r.first, r.second}});
            };
            return QVariant::fromValue(PyTuple{{QVariant(rows), range(d2->xAxis(), d2->columnCount()),
                                                range(d2->yAxis(), d2->rowCount())}});
        }
        if (const auto* nd = dynamic_cast<const DatasetND*>(ds.get())) {
            qsizetype at = 0;
            return nestedLists(nd->data(), nd->shape(), 0, at);
        }
    }
    if (f == QLatin1String("GetDataType")) {
        Args a(st, {QStringLiteral("name")});
        const auto ds = doc.evaluated(a.requiredString(QStringLiteral("name")));
        if (!ds)
            return {};
        if (ds->dataType() == QLatin1String("text"))
            return QStringLiteral("text");
        if (ds->dataType() == QLatin1String("date"))
            return QStringLiteral("datetime");
        return ds->dimensions() == 2 ? QStringLiteral("2d") : QStringLiteral("1d");
    }
    // (Python programs and callers only: a document's own command to read
    // its files again adds nothing to reading them)
    if (f == QLatin1String("ReloadData") && strictMode) {
        const ReloadResult r = reloadLinkedDatasets(doc);
        for (const QString& problem : r.problems)
            ci.warn(problem);
        QVariantMap errors;
        for (auto it = r.errors.cbegin(); it != r.errors.cend(); ++it)
            errors[it.key()] = it.value();
        QVariantList read;
        for (const QString& name : r.read)
            read << name;
        return QVariant::fromValue(PyTuple{{QVariant(read), QVariant(errors)}});
    }
    if (f == QLatin1String("SetVerbose") || f == QLatin1String("ReloadData"))
        return {};
    if (strictMode)
        throw Error(QStringLiteral("%1() is not supported by Feusz yet").arg(f));
    return {};
}

// Name of the dataset a preserved SetData* command defines, if obvious.
std::optional<QString> preservedDatasetName(const ScriptStatement& st) {
    if (!st.function.startsWith(QLatin1String("SetData")))
        return std::nullopt;
    for (const ScriptArg& a : st.args)
        if ((a.keyword.isEmpty() || a.keyword == QLatin1String("name")) &&
            a.value.metaType().id() == QMetaType::QString)
            return a.value.toString();
    return std::nullopt;
}

// TagDatasets for datasets Feusz models? Otherwise it is preserved.
bool tagsModelledDatasets(const Document& doc, const ScriptStatement& st) {
    for (const ScriptArg& a : st.args) {
        if (a.keyword == QLatin1String("datasets") || (a.keyword.isEmpty() && &a != &st.args[0])) {
            QVariantList names;
            if (!pySequence(a.value, &names))
                return false;
            for (const QVariant& n : names)
                if (doc.datasetKey(n.toString()).isEmpty())
                    return false;
            return true;
        }
    }
    return false;
}

void clearDocument(Document& doc) {
    while (!doc.root()->children().empty())
        doc.applyOperation(std::make_unique<OperationWidgetDelete>(
            doc.root()->children().back()->path()));
    while (!doc.datasets().empty())
        doc.replaceDatasetEntry(doc.datasets().begin()->first, std::nullopt);
    while (!doc.parts().empty())
        doc.replacePart(doc.parts().begin()->first, std::nullopt);
    for (auto kind : {Document::CustomKind::Import, Document::CustomKind::Definition,
                      Document::CustomKind::Color, Document::CustomKind::Colormap,
                      Document::CustomKind::Palette})
        doc.replaceCustoms(kind, {});
    doc.setPreservedStatements({});
    doc.resetSettings();
}

} // namespace

namespace {

// The lines (from 0) of a Python source at whose start a statement can
// begin: not those in a string or brackets, or after a backslash. (It may
// be a program with syntax the Tokenizer does not know.)
std::vector<bool> statementLines(const QString& s) {
    std::vector<bool> out{true};
    int depth = 0;
    QChar quote; // of the string being read, or null
    bool triple = false;
    const auto three = [&s](qsizetype i, QChar q) {
        return i + 2 < s.size() && s[i + 1] == q && s[i + 2] == q;
    };
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (c == QLatin1Char('\n')) {
            if (!triple)
                quote = QChar(); // (unterminated: a syntax error)
            out.push_back(quote.isNull() && depth == 0);
        } else if (c == QLatin1Char('\\')) {
            // the escaped character, or the line break, is skipped
            if (i + 2 < s.size() && s[i + 1] == QLatin1Char('\r') && s[i + 2] == QLatin1Char('\n'))
                ++i;
            if (++i < s.size() && s[i] == QLatin1Char('\n'))
                out.push_back(false);
        } else if (!quote.isNull()) {
            if (c == quote && (!triple || three(i, c))) {
                i += triple ? 2 : 0;
                quote = QChar();
                triple = false;
            }
        } else if (c == QLatin1Char('#')) {
            while (i + 1 < s.size() && s[i + 1] != QLatin1Char('\n'))
                ++i;
        } else if (c == QLatin1Char('\'') || c == QLatin1Char('"')) {
            quote = c;
            triple = three(i, c);
            i += triple ? 2 : 0;
        } else if (QStringLiteral("([{").contains(c)) {
            ++depth;
        } else if (QStringLiteral(")]}").contains(c)) {
            depth = std::max(0, depth - 1);
        }
    }
    return out;
}

// Is it one document command with literal arguments?
bool isDocumentCommand(const QString& line) {
    try {
        const std::vector<ScriptStatement> st = parseCommandScript(line);
        return st.size() == 1 && st[0].isLiteralCall &&
               classify(st[0].function) == CommandClass::Apply;
    } catch (const ScriptSyntaxError&) {
        return false;
    }
}

} // namespace

QString restoreFeuszStatements(const QString& text) {
    const QLatin1StringView prefix(kFeuszCommentPrefix);
    if (!text.contains(prefix))
        return text;
    const std::vector<bool> starts = statementLines(text);
    QStringList lines = text.split(QLatin1Char('\n'));
    // (from the end, to know whether the next statement is indented: a
    // line in a block of a program would end the block)
    bool inBlock = false;
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        QString& line = lines[i];
        if (!starts[size_t(i)])
            continue;
        if (line.startsWith(prefix)) {
            const QString command = line.mid(prefix.size());
            if (!inBlock && isDocumentCommand(command))
                line = command;
            continue;
        }
        const QString code = line.trimmed();
        if (!code.isEmpty() && !code.startsWith(QLatin1Char('#')))
            inBlock = line[0].isSpace();
    }
    return lines.join(QLatin1Char('\n'));
}

std::vector<ScriptStatement> parseCommandScript(const QString& text) {
    const std::vector<Token> toks = Tokenizer(text).run();
    std::vector<ScriptStatement> out;
    size_t i = 0;
    while (i < toks.size() && toks[i].kind != Tok::End) {
        size_t j = i;
        while (toks[j].kind != Tok::Newline && toks[j].kind != Tok::End)
            ++j;
        if (j > i) {
            ScriptStatement st;
            st.line = toks[i].line;
            st.source = text.mid(toks[i].start, toks[j - 1].end - toks[i].start);
            // an indented statement belongs to a block (for/if/def...)
            const qsizetype lineStart =
                toks[i].start == 0 ? 0
                                   : text.lastIndexOf(QLatin1Char('\n'), toks[i].start - 1) + 1;
            const bool indented = toks[i].start > lineStart &&
                                  text.mid(lineStart, toks[i].start - lineStart).trimmed().isEmpty();
            try {
                if (indented)
                    throw NotLiteral{QStringLiteral("indented block")};
                StatementParser(toks, i, j).parseCall(st);
                st.isLiteralCall = true;
            } catch (const NotLiteral& e) {
                st.isLiteralCall = false;
                st.function.clear();
                st.args.clear();
                st.problem = e.why;
            }
            out.push_back(std::move(st));
        }
        i = j + 1;
    }
    return out;
}

// --------------------------------------------------------------------------
// ScriptRunner

struct ScriptRunner::Impl {
    Document& doc;
    CommandInterface ci;
    bool python;
    bool live = false; // (a console)
    QStringList allowed; // (all if empty)
    // preserved statements, with the dataset each defines (if known)
    std::vector<std::pair<QString, std::optional<QString>>> preserved;
    QHash<QString, int> ignoredCounts;
    QStringList warnings;

    Impl(Document& d, bool py) : doc(d), ci(d), python(py) {}

    void preserve(const ScriptStatement& st) {
        if (live)
            throw Error(QStringLiteral("%1() is not supported by Feusz yet").arg(st.function));
        const std::optional<QString> name = preservedDatasetName(st);
        // a later definition replaces a modelled dataset of the same name
        if (name && !doc.datasetKey(*name).isEmpty())
            doc.applyOperation(OperationDatasetsSet::remove(*name));
        preserved.emplace_back(st.source, name);
    }
};

ScriptRunner::ScriptRunner(Document& doc, const QString& directory, bool python)
    : d(std::make_unique<Impl>(doc, python)) {
    clearDocument(doc);
    doc.setCompatLevel(0);
    doc.setTrusted(false);
    if (!directory.isEmpty())
        d->ci.AddImportPath(directory);
}

ScriptRunner::ScriptRunner(Document& doc, Live) : d(std::make_unique<Impl>(doc, true)) {
    d->live = true;
}

ScriptRunner::~ScriptRunner() = default;

void ScriptRunner::allowOnly(const QStringList& commands) { d->allowed = commands; }

void runCommandsOnDocument(Document& doc, const QString& text, const QString& descr,
                           const QStringList& allowed) {
    doc.beginBatch(descr);
    try {
        ScriptRunner runner(doc, ScriptRunner::Live{});
        runner.allowOnly(allowed);
        for (const ScriptStatement& st : parseCommandScript(restoreFeuszStatements(text))) {
            if (!st.isLiteralCall)
                throw Error(QStringLiteral("Line %1: %2").arg(st.line).arg(st.problem));
            runner.run(st);
        }
    } catch (const ScriptSyntaxError& e) {
        doc.abortBatch();
        throw Error(QStringLiteral("Line %1: %2").arg(e.line()).arg(e.message()));
    } catch (...) {
        doc.abortBatch();
        throw;
    }
    doc.endBatch();
}

QString runCommandFile(Document& doc, const QString& filename, const QString& descr) {
    const QString text = readTextFile(filename); // (without what is not UTF-8)
    QFile f(filename);
    const QString invalid = f.open(QIODevice::ReadOnly) ? invalidUtf8(f.readAll()) : QString();
    try {
        runCommandsOnDocument(doc, text, descr);
    } catch (const Error& e) {
        if (invalid.isEmpty())
            throw;
        throw Error(QStringLiteral("%1 (%2)").arg(e.message(), invalid));
    }
    return invalid.isEmpty() ? QString()
                             : invalid + QStringLiteral(": the characters that could not be read "
                                                        "were left out");
}

const QHash<QString, int>& ScriptRunner::invalidConversions() const {
    return d->ci.lastInvalidConversions();
}

QStringList ScriptRunner::takeWarnings() { return d->ci.takeWarnings(); }

QStringList ScriptRunner::knownCommands() {
    QStringList out;
    for (const char* c :
         {// Veusz CommandInterface.safe_commands
          "Action", "Add", "AddCustom", "AddImportPath", "CurrentPath", "CloneWidget",
          "SetCompatLevel", "CreateHistogram", "DatasetPlugin", "FilterDatasets", "Get",
          "GetChildren", "GetColormap", "GetData", "GetDataType", "GetDatasets",
          "ImportFITSFile", "List", "NodeChildren", "NodeType", "ReloadData", "Remove",
          "RemoveCustom", "Rename", "ResolveReference", "Set", "SetData", "SetData2D",
          "SetData2DExpression", "SetData2DExpressionXYZ", "SetData2DXYFunc", "SetDataDateTime",
          "SetDataExpression", "SetDataND", "SetDataRange", "SetDataText", "SetToReference",
          "SetVerbose", "SettingType", "TagDatasets", "To", "WidgetType",
          // import_commands (registered by the import plugins)
          "ImportFile", "ImportFile2D", "ImportFileCSV", "ImportFileFITS", "ImportFileHDF5",
          "ImportFileND", "ImportFilePlugin", "ImportString", "ImportString2D", "ImportStringND",
          // unsafe_commands
          "Export", "Print", "Save",
          // (later Veusz; Veusz #432)
          "MoveWidget",
          // (Feusz, dataset hierarchy H5)
          "GetFolders", "RenameFolder", "MoveDatasets", "DeleteFolder", "DatasetReference",
          // (Feusz, plan §7.6)
          "SetVariable", "SetFunction", "GetVariable", "GetParts", "RemovePart", "RenamePart",
          "AddOperation", "RunOperation", "SetToExpression"})
        out << QString::fromLatin1(c);
    return out;
}

QVariant ScriptRunner::run(const ScriptStatement& st) {
    Document& doc = d->doc;
    if (!d->allowed.isEmpty() && !d->allowed.contains(st.function))
        throw Error(QStringLiteral("%1() is not allowed here").arg(st.function));
    const auto keepWarnings = qScopeGuard([&] {
        if (!d->live)
            for (const QString& w : d->ci.takeWarnings())
                d->warnings << QStringLiteral("Line %1: %2").arg(st.line).arg(w);
    });
    switch (classify(st.function)) {
    case CommandClass::Apply: {
        if (st.function == QLatin1String("TagDatasets") && !tagsModelledDatasets(doc, st)) {
            d->preserve(st);
            return {};
        }
        // a plugin Feusz does not have (or no Python): keep the call
        if (st.function == QLatin1String("DatasetPlugin")) {
            QString plugin;
            for (const ScriptArg& arg : st.args)
                if (arg.keyword.isEmpty() || arg.keyword == QLatin1String("pluginname")) {
                    plugin = arg.value.toString();
                    break;
                }
            ExpressionEvaluator* evaluator = expressionEvaluator();
            if (!evaluator || !evaluator->hasDatasetPlugin(plugin)) {
                d->preserve(st);
                return {};
            }
        }
        // an import plugin Feusz does not read: keep the call
        if (st.function == QLatin1String("ImportFilePlugin")) {
            QString plugin;
            for (const ScriptArg& arg : st.args)
                if (arg.keyword.isEmpty() || arg.keyword == QLatin1String("plugin")) {
                    plugin = arg.value.toString();
                    break;
                }
            if (!hasImportPlugin(plugin)) {
                d->preserve(st);
                return {};
            }
        }
        QVariant result;
        if (st.function.startsWith(QLatin1String("ImportFile")) ||
            st.function == QLatin1String("ImportFITSFile")) {
            // a file that cannot be read keeps its command, so that
            // saving does not lose the link
            try {
                result = apply(doc, d->ci, st);
            } catch (const Error& e) {
                if (d->live)
                    throw;
                d->warnings << QStringLiteral("Line %1: data not imported: %2")
                                   .arg(st.line)
                                   .arg(e.message());
                d->preserve(st);
                return {};
            }
        } else {
            result = apply(doc, d->ci, st);
        }
        // preserve() removed any modelled value for these names. Only
        // those names can now have been superseded by this command.
        std::erase_if(d->preserved, [&](const auto& statement) {
            return statement.second && doc.datasets().contains(*statement.second);
        });
        return result;
    }
    case CommandClass::Preserve:
        d->preserve(st);
        return {};
    case CommandClass::Ignore:
        return query(doc, d->ci, st, d->python);
    case CommandClass::Unknown:
        if (d->python)
            throw Error(QStringLiteral("%1() is not supported by Feusz yet").arg(st.function));
        [[fallthrough]];
    case CommandClass::Skip:
        if (d->live)
            throw Error(QStringLiteral("%1() is not supported by Feusz yet").arg(st.function));
        ++d->ignoredCounts[st.function];
        return {};
    }
    return {};
}

void ScriptRunner::finish(LoadResult& r) {
    Document& doc = d->doc;
    QStringList preservedText;
    for (const auto& p : d->preserved)
        preservedText << p.first;
    doc.setPreservedStatements(preservedText);
    r.preservedCount = int(d->preserved.size());
    r.warnings << d->warnings;
    if (!d->preserved.empty())
        r.warnings << QStringLiteral("%1 data command(s) were kept but not applied: this kind "
                                     "of dataset is not supported yet")
                          .arg(qsizetype(d->preserved.size()));
    for (auto it = d->ignoredCounts.constBegin(); it != d->ignoredCounts.constEnd(); ++it)
        r.warnings << QStringLiteral("Command '%1' was ignored (%2 time(s))")
                          .arg(it.key())
                          .arg(it.value());
    doc.clearHistory();
    doc.setModified(false);
    r.ok = true;
}

void ScriptRunner::abort() {
    try {
        clearDocument(d->doc);
    } catch (const Error&) {
    }
    d->doc.setFileName({}); // (nothing of the file is in it)
    d->doc.clearHistory();
    d->doc.setModified(false);
}

LoadResult loadCommandScript(Document& doc, const QString& text, const QString& directory,
                             bool trusted) {
    LoadResult r;
    std::vector<ScriptStatement> stmts;
    try {
        stmts = parseCommandScript(restoreFeuszStatements(text));
    } catch (const ScriptSyntaxError& e) {
        r.error = QStringLiteral("Syntax error: %1").arg(e.message());
        r.errorLine = e.line();
        return r;
    }

    // Check the whole file before changing the document.
    for (const ScriptStatement& st : stmts) {
        const bool known = st.isLiteralCall && classify(st.function) != CommandClass::Unknown;
        if (!known) {
            r.needsTrustedPython = true;
            r.errorLine = st.line;
            r.error = st.isLiteralCall
                          ? QStringLiteral("Line %1 calls '%2', which is not a document command; "
                                           "this file is a Python program")
                                .arg(st.line)
                                .arg(st.function)
                          : QStringLiteral("Line %1 is not a plain document command (%2); this "
                                           "file is a Python program")
                                .arg(st.line)
                                .arg(st.problem);
            return r;
        }
    }

    ScriptRunner runner(doc, directory);
    doc.setTrusted(trusted);
    try {
        for (const ScriptStatement& st : stmts) {
            r.errorLine = st.line;
            runner.run(st);
        }
    } catch (const Error& e) {
        r.error = QStringLiteral("Line %1: %2").arg(r.errorLine).arg(e.message());
        runner.abort();
        doc.setTrusted(false);
        return r;
    }
    r.errorLine = 0;
    runner.finish(r);
    return r;
}

namespace {

// Say what was not UTF-8 in the file loaded (nothing, if `invalid` is
// empty), in a warning or in the error
void reportInvalidUtf8(LoadResult& r, const QString& invalid) {
    if (invalid.isEmpty())
        return;
    if (r.ok)
        r.warnings.prepend(invalid + QStringLiteral(": the characters that could not be read "
                                                    "were replaced, and saving over this file "
                                                    "would lose them"));
    else
        r.error += QStringLiteral(" (%1)").arg(invalid);
}

// The name of the file being loaded, given to the document first (scripts
// may ask for it); taken back if the file is not loaded and the document
// still has it
class LoadedFileName {
public:
    LoadedFileName(Document& doc, const QString& path)
        : m_doc(doc), m_path(path), m_before(doc.fileName()) {
        doc.setFileName(path);
    }
    void finish(const LoadResult& r) {
        if (!r.ok && m_doc.fileName() == m_path)
            m_doc.setFileName(m_before);
    }

private:
    Document& m_doc;
    QString m_path, m_before;
};

// Veusz loadHDF5Doc(): the script, then the datasets' data and the tags
LoadResult loadVszh5File(Document& doc, const QString& filename, const LoadOptions& options) {
    LoadResult r;
    Vszh5Document h5;
    try {
        h5 = readVszh5Document(filename);
    } catch (const Error& e) {
        r.error = e.message();
        return r;
    }
    const QString path = QFileInfo(filename).absoluteFilePath();
    const QString dir = QFileInfo(filename).absolutePath();
    LoadedFileName name(doc, path);
    h5.script = restoreFeuszStatements(h5.script);
    r = loadCommandScript(doc, h5.script, dir, options.trusted);
    if (!r.ok && r.needsTrustedPython && options.runPython)
        r = options.runPython(doc, h5.script, path, dir);
    name.finish(r);
    const QString invalid = h5.invalidText.join(QStringLiteral("; "));
    if (!r.ok) {
        reportInvalidUtf8(r, invalid);
        return r;
    }
    try {
        if (!h5.datasets.empty())
            doc.applyOperation(std::make_unique<OperationDatasetsSet>(
                std::move(h5.datasets), QStringLiteral("load datasets")));
        for (const auto& [tag, names] : h5.tags)
            doc.applyOperation(std::make_unique<OperationDataTag>(tag, names));
    } catch (const Error& e) {
        r.ok = false;
        r.error = e.message();
        clearDocument(doc);
        doc.setFileName({});
        doc.setTrusted(false);
    }
    doc.clearHistory();
    doc.setModified(false);
    reportInvalidUtf8(r, invalid);
    return r;
}

} // namespace

LoadResult loadDocumentFile(Document& doc, const QString& filename,
                            const LoadOptions& options) {
    if (isHdf5File(filename))
        return loadVszh5File(doc, filename, options);
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly)) {
        LoadResult r;
        r.error = QStringLiteral("Cannot open '%1': %2").arg(filename, f.errorString());
        return r;
    }
    // (Feusz reads and saves only UTF-8, whatever encoding is declared)
    const QByteArray bytes = f.readAll();
    QString text, invalid;
    if (isPng(bytes)) {
        // (plan §7.4) the document embedded in an exported PNG
        const PngDocument embedded = documentFromPng(bytes);
        if (!embedded.error.isEmpty()) {
            LoadResult r;
            r.error = embedded.error;
            return r;
        }
        text = embedded.text;
    } else {
        text = QString::fromUtf8(bytes);
        invalid = invalidUtf8(bytes);
    }
    text = restoreFeuszStatements(text);
    const QString dir = QFileInfo(filename).absolutePath();
    LoadedFileName name(doc, QFileInfo(filename).absoluteFilePath());
    LoadResult r = loadCommandScript(doc, text, dir, options.trusted);
    if (!r.ok && r.needsTrustedPython && options.runPython)
        r = options.runPython(doc, text, QFileInfo(filename).absoluteFilePath(), dir);
    name.finish(r);
    reportInvalidUtf8(r, invalid);
    return r;
}

} // namespace feusz
