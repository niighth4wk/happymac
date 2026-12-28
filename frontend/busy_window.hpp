// busy_window.hpp - a window that says what is taking a while
// references: none (host user interface)

#pragma once

#include <QCloseEvent>
#include <QDialog>
#include <QFileInfo>
#include <QLabel>
#include <QProgressBar>
#include <QTimer>
#include <QVBoxLayout>

#include <chrono>
#include <cstdio>
#include <future>
#include <thread>
#include <utility>

#include "emulation_thread.hpp"
#include "frontend_common.hpp"

namespace {

// work done sooner than this shows no window
inline constexpr std::chrono::milliseconds kBusyDelay{250};

// has no cancel, and stays until its work is done
class BusyWindow : public QDialog {
public:
    BusyWindow(QWidget* parent, const QString& text) : QDialog(parent) {
        setWindowTitle("HappyMac");
        setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
        setWindowModality(Qt::ApplicationModal);
        // hidden before the main window is shown, it must not end the program
        setAttribute(Qt::WA_QuitOnClose, false);
        auto* column = new QVBoxLayout(this);
        auto* label = new QLabel(text, this);
        label->setTextFormat(Qt::PlainText);
        column->addWidget(label);
        auto* bar = new QProgressBar(this);
        bar->setRange(0, 0);
        bar->setTextVisible(false);
        column->addWidget(bar);
        setMinimumWidth(360);
    }
    void reject() override {}

protected:
    void closeEvent(QCloseEvent* event) override { event->ignore(); }
};

// run work on a thread of its own and return what it returns
// work must touch no widget, and nothing the machine may be using
template <class Work>
auto whileShowing(QWidget* parent, const QString& text, Work work) {
    std::packaged_task<decltype(work())()> task(std::move(work));
    auto result = task.get_future();
    BusyWindow window(parent, text);
    std::thread worker([&] {
        task();
        QMetaObject::invokeMethod(&window, [&window] { window.done(0); }, Qt::QueuedConnection);
    });
    const bool quick =
        whileMachineRuns([&] { return result.wait_for(kBusyDelay) == std::future_status::ready; });
    // HAPPYMAC_BUSY_SHOT=FILE.png: picture the window, and count how often it was served
    const QString shot = developerText("HAPPYMAC_BUSY_SHOT");
    QTimer served;
    int turns = 0;
    if (!quick && !shot.isEmpty()) {
        QObject::connect(&served, &QTimer::timeout, &window, [&] {
            if (++turns == 2) window.grab().save(shot);
        });
        served.start(50);
    }
    if (!quick) window.exec();
    if (!shot.isEmpty())
        std::printf("busy: %s %s, served %d times\n", qPrintable(text), quick ? "no window" : "window", turns);
    worker.join();
    return result.get();
}

// "Loading "disk.img" (250 MB)..."
inline QString busyText(const QString& verb, const QString& path) {
    const QFileInfo file(path);
    return QString("%1 \"%2\" (%3 MB)...").arg(verb, file.fileName()).arg((file.size() + (1 << 19)) >> 20);
}

}  // namespace
