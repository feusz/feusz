// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, knowledge.md §3.1) "Plot the chosen": which of the datasets chosen are x
// and y, and the graph they are plotted in, asked before they are plotted
#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QComboBox;
class QListWidget;
class QPushButton;

namespace feusz {
class Document;
}

namespace feusz::app {

class PlotDataDialog : public QDialog {
    Q_OBJECT

public:
    // `chosen`: the datasets to start from (the first as x if there are
    // several); `graphs`: the paths to offer, `graph` the one to start from
    // (empty: a new page)
    PlotDataDialog(Document* doc, const QStringList& chosen, const QStringList& graphs,
                   const QString& graph, QWidget* parent = nullptr);

    QString x() const;      // (empty: the number of the row)
    QStringList y() const;
    QString graph() const; // (empty: a new page)

private:
    void update();

    Document* m_doc;
    QComboBox *m_x, *m_graph;
    QListWidget* m_y;
    QPushButton* m_ok;
};

} // namespace feusz::app
