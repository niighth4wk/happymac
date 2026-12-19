// console_window.hpp - tools > console, the program's log window
// references: none (host-side)

#pragma once

// the log, kept in memory and shown on demand; log.hpp's budget still applies

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QStringList>
#include <QTextStream>
#include <QCoreApplication>
#include <QThread>

#include <cstdio>
#include <algorithm>
#include <functional>
#include <string>

#include "happymac/core/log.hpp"

#include "emulation_thread.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

// every log line so far, oldest first, capped
class LogBook {
public:
    static constexpr int kMaxLines = 50000;

    static LogBook& instance() {
        static LogBook book;
        return book;
    }

    void append(const QString& line) {
        lines_.append(line);
        if (lines_.size() > kMaxLines) lines_.removeFirst();
        if (listener_) listener_(line);
    }
    const QStringList& lines() const { return lines_; }
    void setListener(std::function<void(const QString&)> l) {
        listener_ = std::move(l);
    }

    // whether a host console is attached, to echo lines to
    bool echo = false;

private:
    QStringList lines_;
    std::function<void(const QString&)> listener_;
};

// route the log into the book, and to a host console if any
inline void installLogBook() {
    happymac::Log::sink() = [](const std::string& line) {
        LogBook& book = LogBook::instance();
        if (book.echo) {
            std::printf("%s\n", line.c_str());
            std::fflush(stdout);
        }
        // a line from the emulation thread joins the book on the gui thread
        QCoreApplication* app = QCoreApplication::instance();
        if (app && QThread::currentThread() != app->thread()) {
            QMetaObject::invokeMethod(app, [text = QString::fromStdString(line)] {
                LogBook::instance().append(text);
            }, Qt::QueuedConnection);
            return;
        }
        book.append(QString::fromStdString(line));
    };
}

// --console: attach the parent's console, or open a new one
inline bool attachHostConsole() {
#ifdef _WIN32
    if (!AttachConsole(ATTACH_PARENT_PROCESS) && !AllocConsole()) return false;
    std::FILE* ignored = nullptr;
    freopen_s(&ignored, "CONOUT$", "w", stdout);
    freopen_s(&ignored, "CONOUT$", "w", stderr);
    return true;
#else
    return true;  // elsewhere stdout is already where it was started from
#endif
}

class ConsoleWindow : public QMainWindow {
public:
    explicit ConsoleWindow(const QString& machineName, QWidget* parent = nullptr)
        : QMainWindow(parent, Qt::Window), machineName_(machineName) {
        setWindowTitle(QString("Console - %1").arg(machineName));
        text_ = new QPlainTextEdit(this);
        text_->setReadOnly(true);
        // wrapped, so one long line does not scroll the view sideways
        text_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        text_->setMaximumBlockCount(LogBook::kMaxLines);
        text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        setCentralWidget(text_);

        auto* file = menuBar()->addMenu("&File");
        auto* save = file->addAction("&Save Log...");
        save->setShortcut(QKeySequence::Save);
        connect(save, &QAction::triggered, this, &ConsoleWindow::saveLog);
        file->addSeparator();
        auto* close = file->addAction("&Close");
        close->setShortcut(QKeySequence::Close);
        connect(close, &QAction::triggered, this, &QWidget::close);

        // filter: one "[kind]" of line at a time, gathered when the menu opens
        filterMenu_ = menuBar()->addMenu("F&ilter");
        connect(filterMenu_, &QMenu::aboutToShow, this, &ConsoleWindow::buildFilterMenu);
        filterLabel_ = new QLabel(this);
        statusBar()->addWidget(filterLabel_);

        LogBook::instance().setListener([this](const QString& line) {
            if (matches(line)) text_->appendPlainText(line);
        });
        showLines();
        resize(760, 420);
    }

    ~ConsoleWindow() override { LogBook::instance().setListener(nullptr); }

private:
    // "[scsi]" from "[scsi] Disk at ID 0 ...", or empty
    static QString kindOf(const QString& line) {
        if (!line.startsWith('[')) return QString();
        const int end = line.indexOf(']');
        return end > 1 ? line.left(end + 1) : QString();
    }

    bool matches(const QString& line) const {
        return filter_.isEmpty() || kindOf(line) == filter_;
    }

    void showLines() {
        QStringList shown;
        for (const QString& line : LogBook::instance().lines())
            if (matches(line)) shown << line;
        text_->setPlainText(shown.join("\n"));
        text_->moveCursor(QTextCursor::End);
        filterLabel_->setText(QString("Filtered by: %1")
                                  .arg(filter_.isEmpty() ? QString("All") : filter_));
    }

    void buildFilterMenu() {
        filterMenu_->clear();
        QStringList kinds;
        for (const QString& line : LogBook::instance().lines()) {
            const QString k = kindOf(line);
            if (!k.isEmpty() && !kinds.contains(k)) kinds << k;
        }
        if (!filter_.isEmpty() && !kinds.contains(filter_)) kinds << filter_;
        std::sort(kinds.begin(), kinds.end());
        auto* group = new QActionGroup(filterMenu_);
        auto add = [&](const QString& label, const QString& kind) {
            QAction* a = filterMenu_->addAction(label);
            a->setCheckable(true);
            a->setChecked(kind == filter_);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, kind] {
                filter_ = kind;
                showLines();
            });
        };
        add("&All", QString());
        filterMenu_->addSeparator();
        for (const QString& k : kinds) add(k, k);
    }

    void saveLog() {
        const QString path = whileMachineRuns([&] { return QFileDialog::getSaveFileName(
            this, "Save the log",
            QString("%1 log.txt").arg(machineName_),
            "Text files (*.txt);;All files (*)"); });
        if (path.isEmpty()) return;
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be written.")
                                     .arg(QFileInfo(path).fileName()));
            return;
        }
        QTextStream stream(&out);
        for (const QString& line : LogBook::instance().lines())
            stream << line << "\n";
        happymac::Log::info("console", "Saved the log to " +
                                           QFileInfo(path).fileName().toStdString());
    }

    QString machineName_;
    QPlainTextEdit* text_ = nullptr;
    QMenu* filterMenu_ = nullptr;
    QLabel* filterLabel_ = nullptr;
    QString filter_;  // "[kind]", or empty for every line
};

}  // namespace
