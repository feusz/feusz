// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' interactive tutorial (veusz/windows/tutorial.py): a dock of
// steps, each explaining part of the window (flashing it) and going on
// when the user has done what it asks.
#pragma once

#include <QDockWidget>
#include <QPointer>

#include <functional>
#include <vector>

class QLabel;
class QPushButton;
class QTextEdit;
class QTimer;

namespace feusz::app {

class MainWindow;

class TutorialDock : public QDockWidget {
    Q_OBJECT

public:
    // Veusz TutorialDock: shown with its first step
    explicit TutorialDock(MainWindow* window);
    ~TutorialDock() override;

    // the step shown (counted from 0) and their number
    int step() const { return m_step; }
    static int stepCount();
    // the button going to the next step
    QPushButton* nextButton() const { return m_next; }
    // the widget flashing (null if none)
    QWidget* flashing() const { return m_flash; }
    // Veusz slotNext(): the next step, if any
    void next();

private:
    void changeStep(int step);
    void flashTimeout();

    MainWindow* m_window;
    QTextEdit* m_text;
    QPushButton* m_next;
    QPushButton* m_close = nullptr;
    QLabel* m_stepLabel = nullptr; // (Feusz) "Step n of N"
    int m_step = -1;
    // the connections of the step shown, removed with it
    QObject* m_stepContext = nullptr;
    QPointer<QWidget> m_flash, m_oldFlash;
    QString m_oldStyle; // of m_oldFlash, put back
    bool m_flashOn = false;
    int m_flashCount = 0;
};

} // namespace feusz::app
