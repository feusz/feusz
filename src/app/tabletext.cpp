// SPDX-License-Identifier: GPL-3.0-or-later
#include "tabletext.h"

#include <algorithm>

namespace feusz::app {

TableCells tableFromText(const QString& text, QChar decimalPoint) {
    QString t = text;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
        .replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QStringList lines = t.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    TableCells rows;
    if (t.contains(QLatin1Char('\t'))) {
        for (const QString& line : lines)
            rows << line.split(QLatin1Char('\t'));
        return rows;
    }
    bool csv = decimalPoint != QLatin1Char(',') && !lines.isEmpty();
    const qsizetype commas = lines.isEmpty() ? 0 : lines.first().count(QLatin1Char(','));
    for (const QString& line : lines)
        csv = csv && commas > 0 && line.count(QLatin1Char(',')) == commas;
    for (const QString& line : lines) {
        QStringList cells = csv ? line.split(QLatin1Char(',')) : QStringList{line};
        for (QString& c : cells)
            c = c.trimmed();
        rows << cells;
    }
    return rows;
}

QString tableToText(const TableCells& rows) {
    QString out;
    for (const QStringList& row : rows)
        out += row.join(QLatin1Char('\t')) + QLatin1Char('\n');
    return out;
}

QString tableToHtml(const TableCells& rows) {
    QString out = QStringLiteral("<table>");
    for (const QStringList& row : rows) {
        out += QStringLiteral("<tr>");
        for (const QString& cell : row)
            out += QStringLiteral("<td>") + cell.toHtmlEscaped() + QStringLiteral("</td>");
        out += QStringLiteral("</tr>");
    }
    return out + QStringLiteral("</table>");
}

QString tableToCsv(const TableCells& rows) {
    // RFC 4180: cells with a comma, a quote or a line break quoted, quotes
    // doubled; lines ended by CRLF
    QString out;
    for (const QStringList& row : rows) {
        QStringList cells;
        for (QString cell : row) {
            if (cell.contains(QLatin1Char(',')) || cell.contains(QLatin1Char('"')) ||
                cell.contains(QLatin1Char('\n')) || cell.contains(QLatin1Char('\r')))
                cell = QLatin1Char('"') + cell.replace(QLatin1String("\""), QLatin1String("\"\"")) +
                       QLatin1Char('"');
            cells << cell;
        }
        out += cells.join(QLatin1Char(',')) + QLatin1String("\r\n");
    }
    return out;
}

namespace {

int columnsOf(const TableCells& rows) {
    qsizetype n = 0;
    for (const QStringList& row : rows)
        n = std::max(n, row.size());
    return int(n);
}

} // namespace

QString tableToMarkdown(const TableCells& rows, bool header) {
    // GitHub's tables: a header row (empty if there are no names), a rule,
    // then the rows; | and line breaks escaped
    const int n = columnsOf(rows);
    if (n == 0)
        return {};
    auto line = [&](const QStringList& row) {
        QString out = QStringLiteral("|");
        for (int c = 0; c < n; ++c) {
            QString cell = c < row.size() ? row[c] : QString();
            cell.replace(QLatin1String("|"), QLatin1String("\\|"));
            cell.replace(QLatin1Char('\n'), QLatin1Char(' '));
            out += QLatin1Char(' ') + cell + QStringLiteral(" |");
        }
        return out + QLatin1Char('\n');
    };
    QString out = line(header ? rows.front() : QStringList());
    out += QStringLiteral("|") + QStringLiteral(" --- |").repeated(n) + QLatin1Char('\n');
    for (qsizetype r = header ? 1 : 0; r < rows.size(); ++r)
        out += line(rows[r]);
    return out;
}

QString tableToLatex(const TableCells& rows, bool header) {
    // a tabular, columns right aligned, the names over a rule; LaTeX's
    // special characters escaped
    const int n = columnsOf(rows);
    if (n == 0)
        return {};
    auto escape = [](const QString& cell) {
        QString out;
        for (QChar ch : cell) {
            switch (ch.unicode()) {
            case '\\':
                out += QLatin1String("\\textbackslash{}");
                break;
            case '~':
                out += QLatin1String("\\textasciitilde{}");
                break;
            case '^':
                out += QLatin1String("\\textasciicircum{}");
                break;
            case '&':
            case '%':
            case '$':
            case '#':
            case '_':
            case '{':
            case '}':
                out += QLatin1Char('\\') + ch;
                break;
            default:
                out += ch;
            }
        }
        return out;
    };
    QString out = QStringLiteral("\\begin{tabular}{") + QString(n, QLatin1Char('r')) +
                  QStringLiteral("}\n\\hline\n");
    for (qsizetype r = 0; r < rows.size(); ++r) {
        QStringList cells;
        for (int c = 0; c < n; ++c)
            cells << (c < rows[r].size() ? escape(rows[r][c]) : QString());
        out += cells.join(QStringLiteral(" & ")) + QStringLiteral(" \\\\\n");
        if (header && r == 0)
            out += QStringLiteral("\\hline\n");
    }
    return out + QStringLiteral("\\hline\n\\end{tabular}\n");
}

} // namespace feusz::app
