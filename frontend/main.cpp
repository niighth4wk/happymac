// main.cpp - the qt6 frontend: the machine manager and a machine's window
// references: Inside Macintosh Vol I, III; Guide to the Macintosh Family Hardware 2e ch. 7, 8

#include <algorithm>
#include <limits>
#include "happymac/devices/expansion/hpv_card.hpp"
#include "happymac/devices/expansion/sram_card.hpp"
#include "happymac/devices/scsi/scsi_cdrom.hpp"
#include "happymac/devices/expansion/lc_ethernet_card.hpp"
#include "happymac/devices/network/host_router.hpp"
#include "happymac/devices/sound/cd_bay_audio.hpp"
#include "happymac/devices/serial/nub_host.hpp"
#include <vector>
#include <QActionGroup>
#include <QDialog>
#include <QCheckBox>
#include <QFrame>
#include <QDialogButtonBox>
#include <QIcon>
#include <QLayout>
#include <QScreen>
#include <QWindow>
#include <QVBoxLayout>
#include <QStandardPaths>
#include <QFile>
#include <QDateTime>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QStatusBar>
#include <QLabel>
#include <QKeyEvent>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QElapsedTimer>
#include <QCursor>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLockFile>
#include <QSignalBlocker>
#include <QImage>
#include <QMainWindow>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QStyleFactory>
#include <QRandomGenerator>
#include <QThread>
#include <QShowEvent>
#include <QTimer>
#include <QWidget>
#include <QPointer>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>

#include "happymac/devices/system/real_time_clock.hpp"
#include "emulation_thread.hpp"
#include "busy_window.hpp"
#include "microphone.hpp"
#include "speaker.hpp"
#include "happymac/core/log.hpp"
#include "happymac/media/disk_image.hpp"
#include "happymac/media/gcr_disk.hpp"
#include "happymac/media/mfm_disk.hpp"
#include "happymac/devices/scsi/scsi_cable.hpp"
#include "happymac/devices/serial/serial_cable.hpp"
#include "happymac/devices/scsi/scsi_disk.hpp"
#include "happymac/machines/experimental.hpp"
#include "happymac/machines/processor_pace.hpp"
#include "happymac/hfs/hfs_disk.hpp"
#include "happymac/machines/compact/macintosh_plus.hpp"
#include "happymac/devices/video/host_video.hpp"
#include "happymac/machines/machine_host.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/machines/startup_device.hpp"
#include "happymac/core/version.hpp"

// written by tools/build_timestamp.cmake on every build
#include "happymac_build_info.h"

using namespace happymac;

#include "frontend_common.hpp"
#include "machine_config.hpp"
#include "console_window.hpp"
#include "settings_dialog.hpp"
#include "manager.hpp"
#include "screen_widget.hpp"
#include "main_window.hpp"

namespace {

bool& commandLineDebug() {
    static bool on = false;
    return on;
}

}  // namespace

// two programs in one: the manager, or with --machine-dir a machine
// --machine-dir FOLDER, --console, --debug, --browse-disk FILE
int main(int argc, char** argv) {
    QString machineDir;
    bool console = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--debug") == 0) commandLineDebug() = true;
        else if (std::strcmp(argv[i], "--console") == 0) console = true;
        else if (std::strcmp(argv[i], "--machine-dir") == 0 && i + 1 < argc)
            machineDir = QString::fromLocal8Bit(argv[++i]);
    }
    Log::debugEnabled() = commandLineDebug();
    installLogBook();
    if (console) LogBook::instance().echo = attachHostConsole();

#ifdef Q_OS_LINUX
    // capturing the mouse moves the pointer, which wayland forbids an application;
    // x11 (xwayland on a wayland desktop) first, unless the user chose
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "xcb;wayland");
#endif

    // the scale's rounding is fixed before the application exists; the
    // settings' folder is named after the application, so ask a plain one first
    bool wholePixels = false;
    {
        QCoreApplication probe(argc, argv);
        wholePixels = wholePixelsPreference();
    }
    if (wholePixels)
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::Round);
    LockingApplication app(argc, argv);
    // the program's icon, compiled in
    app.setWindowIcon(QIcon(":/happymac_icon.ico"));
    Log::info("happymac", std::string(happymac::versionString()) + ", compiled " +
                              HAPPYMAC_BUILD_TIMESTAMP);
    if (Log::debugEnabled())
        Log::info("happymac", "Debug logging on");
    applyTheme();

    const QStringList args = QApplication::arguments();
    if (const int at = int(args.indexOf("--browse-disk")); at >= 0 && at + 1 < args.size()) {
        browser::DiskBrowser::open(nullptr, args[at + 1], [](const QString& path) {
            return machineUsingDisk(path);
        });
        if (QApplication::topLevelWidgets().isEmpty()) return 1;
        const int result = app.exec();
        Log::flush();
        return result;
    }

    if (machineDir.isEmpty()) {
        ManagerWindow manager;
        manager.show();
        const int result = app.exec();
        Log::flush();
        return result;
    }

    MachineConfig config;
    QString why;
    if (!config.load(machineDir, &why)) {
        QMessageBox::critical(nullptr, "HappyMac",
                              QString("This machine cannot be opened: %1.").arg(why));
        return 1;
    }
    // one process per machine folder, held by the lock
    QLockFile lock(config.lockPath());
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        QMessageBox::information(nullptr, "HappyMac",
                                 QString("%1 is already running.").arg(config.name));
        return 0;
    }
    if (config.debugLogging) Log::debugEnabled() = true;
    Log::info("happymac", "Machine " + config.name.toStdString() + " in " +
                              QDir::toNativeSeparators(config.folder).toStdString());

    MainWindow window(config);
    window.show();
    const int result = app.exec();
    Log::info("happymac", "Exit");
    Log::flush();
    return result;
}
