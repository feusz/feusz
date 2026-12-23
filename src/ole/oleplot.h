// SPDX-License-Identifier: GPL-3.0-or-later
// A Feusz plot embedded in another program's document by OLE (plan §7.5
// stage 3; a technical prototype, Windows only): the plot's document as
// text, its first page drawn to fit, and editing in Feusz.
//
// The text comes from the containing file (a Word or PowerPoint document
// anyone may have made), so it is read as a command script only: calls
// with literal arguments, never Python (plan §6).
#pragma once

#include "core/document.h"
#include "olelink/editlink.h"
#include "olestorage/plotstorage.h"

#include <QWidget>

#include <functional>
#include <memory>

class QLocalServer;

namespace feusz::ole {

class OlePlot : public QWidget {
    Q_OBJECT

public:
    explicit OlePlot(QWidget* parent = nullptr);
    ~OlePlot() override;

    // the document as Feusz saves it; empty: a new plot (a page and a
    // graph)
    QString document() const { return m_text; }
    // (with `presentation`, the first page as drawn by the Feusz that saved
    // the document, if it is an EMF: see presentation())
    void setDocument(const QString& text, const QByteArray& presentation = {});
    // why the document could not be read, or empty
    QString error() const { return m_error; }

    // Listens for the Feusz that is to edit the plot (started with
    // editorArguments()); what it saves becomes the plot. False if it
    // cannot listen.
    bool edit();
    // What Feusz is started with to edit the plot: where it connects and
    // the key it proves itself with (--ole-edit, --ole-key; see
    // olelink/editlink.h); empty once it is linked
    QStringList editorArguments() const;
    // whether the Feusz editing the plot is linked to it
    bool isLinked() const;
    // Takes what Feusz saved that has not been handled yet (as when the
    // container closes the plot before the event loop runs)
    void readPendingEdits();
    // Ends the edit: the link is closed, and Feusz is told
    void endEdit();
    // what the plot is in, told to Feusz (IOleObject::SetHostNames)
    void setHostName(const QString& name) { m_hostName = name; }
    // Called even for an unchanged retry after a failed host save.
    void setHostSave(std::function<bool()> save) { m_hostSave = std::move(save); }

    // Draws the first page, scaled to fit `area` and centred.
    void paintPlot(QPainter& painter, const QRectF& area) const;
    QSize sizeHint() const override;
    // The first page as EMF: the presentation if there is one, else drawn
    // here (as Feusz exports it, but with no expressions evaluated: this
    // program evaluates none)
    QByteArray enhancedMetafile() const;
    // The first page as drawn by the Feusz that last saved the document,
    // with its expressions evaluated as there (as the plan's option A,
    // 2026-12-08), or empty
    QByteArray presentation() const { return m_presentation; }
    // The first page's size in 1/100 mm (OLE's HIMETRIC): the EMF's frame,
    // and the object's size in its container (10 cm by 7.5 cm when the
    // plot has no page or cannot be read)
    QSize pageExtent() const;

signals:
    void documentEdited();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    // Hooks for hosts observing an edit saved in Feusz.
    virtual void documentChanged() {}

private:
    void accept();
    void receive(EditChannel* link, const EditMessage& message);

    QString m_text;
    QByteArray m_presentation;
    QString m_error;
    std::unique_ptr<Document> m_doc;
    std::unique_ptr<QLocalServer> m_server; // (until Feusz is linked)
    QString m_key;
    EditChannel* m_link = nullptr;
    QString m_hostName;
    std::function<bool()> m_hostSave;
};

// the text of a new plot: a page with a graph
QString newPlotText();

// A record of what containers ask and of the edits read, for finding out
// how they behave: kept only if a file feusz_ole.log is beside this
// program (create it to start)
void trace(const QString& text);

} // namespace feusz::ole
