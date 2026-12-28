// main_window.hpp - a machine's window: its menus, media and thread
// references: Inside Macintosh Vol III; Guide to the Macintosh Family Hardware 2e ch. 7, 8

#pragma once

namespace {

bool& commandLineDebug();

class MainWindow : public QMainWindow {
public:
    // one window, one machine: the one in config's folder
    explicit MainWindow(MachineConfig config) : config_(std::move(config)) {
        // the machine is shared with its thread from here on
        static_cast<LockingApplication*>(qApp)->lockMachine();
        // idle until run()
        emulation_ = std::make_unique<EmulationThread>([this] { return emulateSlice(); });
        profile_ = config_.profile();
        experimental_ = config_.experimental();
        loadFloppyTabs();
        screen_ = new ScreenWidget(this);
        setCentralWidget(screen_);
        // a disk image dropped on the window goes in
        setAcceptDrops(true);
        // the view this machine's window had last time
        screen_->setScale(config_.viewScale);
        screen_->setSmooth(config_.viewSmooth);
        // queued as they arrive; the machine takes them before each frame
        screen_->onMotion([this](int dx, int dy) { pointer_.move(dx, dy); });
        screen_->onButton([this](bool down) { pointer_.button(down); });
        screen_->onSecondaryButton([this](bool down) {
            if (keySetOf(profile_) == KeySet::Plus) return;  // no control key
            if (down) ++controlClicks_;
            controlClickHeld_ = down;
        });
        screen_->onCaptureChanged([this](bool) { updateInputStatus(); });
        // the frame's size can change; relayout at the chosen scale
        screen_->onSizeChanged([this] {
            setScale(screen_->scale());
            syncScaleActions();
        });

        // the status bar: how to give and take the mouse, and the speed
        inputStatus_ = new QLabel(this);
        speedStatus_ = new QLabel(this);
        statusBar()->addWidget(inputStatus_, 1);
        statusBar()->addPermanentWidget(speedStatus_);
        statusBar()->setSizeGripEnabled(false);
        updateInputStatus();
        speedStatus_->setText("--");

        // the manager's settings request; one left from a past run is not this run's
        if (!config_.folder.isEmpty()) {
            QFile::remove(config_.folder + "/" + MachineConfig::kSettingsRequestName);
            QFile::remove(config_.folder + "/" + MachineConfig::kFrontRequestName);
            auto* watcher = new QFileSystemWatcher(QStringList{config_.folder}, this);
            connect(watcher, &QFileSystemWatcher::directoryChanged, this,
                    [this] {
                        takeFrontRequest();
                        takeSettingsRequest();
                    });
        }

        auto* machine = menuBar()->addMenu("&Machine");
        runAction_ = machine->addAction("&Run");
        runAction_->setShortcut(Qt::Key_F5);
        connect(runAction_, &QAction::triggered, this, &MainWindow::run);
        stopAction_ = machine->addAction("&Stop");
        stopAction_->setShortcut(Qt::Key_F6);
        connect(stopAction_, &QAction::triggered, this, &MainWindow::stop);
        resetAction_ = machine->addAction("Re&set");
        connect(resetAction_, &QAction::triggered, this,
                &MainWindow::resetRequested);
        // the power key or button: pressed and let go
        powerButtonAction_ = machine->addAction("Press the &Power Button");
        connect(powerButtonAction_, &QAction::triggered, this, [this] {
            if (!mac_ || powerKeyHeld_ || powerButtonUntil_) return;
            mac_->powerKey(true);
            powerButtonUntil_ = mac_->machine().scheduler().now() +
                Tick(double(mac_->machine().clock().masterRate()) * MachineHost::kPowerKeyPressSeconds);
        });
        // the case's buttons: one press each, held as long as a person's
        frontPanelMenu_ = machine->addMenu("&Buttons");
        // the keys and chords this window keeps for itself
        sendKeysMenu_ = machine->addMenu("Send &Keys");
        const struct { const char* name; std::vector<uint8_t> raw; } kKept[] = {
            {"Control-Option-Delete (Ctrl+Alt+Del)", {0x36, 0x3A, 0x75}},
            {"F5", {0x60}}, {"F6", {0x61}}, {"F11", {0x67}},
        };
        for (const auto& k : kKept)
            connect(sendKeysMenu_->addAction(k.name), &QAction::triggered, this,
                    [this, raw = k.raw] { pressKeys(raw); });

        // the hardware is the settings window's; changing it restarts
        machine->addSeparator();
        auto* settings = machine->addAction("S&ettings...");
        settings->setShortcut(QKeySequence("Ctrl+,"));
        connect(settings, &QAction::triggered, this,
                [this] { openSettings(SettingsDialog::kMachine); });
        machine->addSeparator();
        connect(machine->addAction("E&xit"), &QAction::triggered,
                this, &QWidget::close);

        // media is its own menu: disks go in while the machine runs
        mediaMenu_ = menuBar()->addMenu("Me&dia");
        buildMediaMenu();

        // view is about the window, never the machine
        auto* view = menuBar()->addMenu("&View");
        auto* scaleMenu = view->addMenu("&Scale window...");
        // what fits is decided when the menu opens
        connect(scaleMenu, &QMenu::aboutToShow, this,
                &MainWindow::syncScaleActions);
        auto* scales = new QActionGroup(this);
        scales->setExclusive(true);
        // half steps: 2x to 3x is a large jump
        for (double factor : {1.0, 1.5, 2.0, 2.5, 3.0, 3.5, 4.0, 4.5, 5.0}) {
            QString label = (factor == int(factor))
                                ? QString("%1x").arg(int(factor))
                                : QString("%1x").arg(factor, 0, 'f', 1);
            QAction* item = scaleMenu->addAction(label);
            item->setCheckable(true);
            item->setChecked(factor == config_.viewScale);
            item->setData(factor);
            scales->addAction(item);
            connect(item, &QAction::triggered, this,
                    [this, factor] { setScale(factor); });
            scaleActions_.push_back(item);
        }

        // above: how big; below: how it is enlarged
        scaleMenu->addSeparator();
        auto* filters = new QActionGroup(this);
        filters->setExclusive(true);
        nearestAction_ = scaleMenu->addAction("&Nearest Neighbor");
        nearestAction_->setCheckable(true);
        nearestAction_->setChecked(!config_.viewSmooth);
        filters->addAction(nearestAction_);
        connect(nearestAction_, &QAction::triggered, this,
                [this] { setSmooth(false); });

        linearAction_ = scaleMenu->addAction("&Linear");
        linearAction_->setCheckable(true);
        linearAction_->setChecked(config_.viewSmooth);
        filters->addAction(linearAction_);
        connect(linearAction_, &QAction::triggered, this,
                [this] { setSmooth(true); });

        view->addSeparator();
        // bring back a closed second screen's window
        showCardsAction_ = view->addAction("Show &external monitor window");
        connect(showCardsAction_, &QAction::triggered, this, [this] {
            for (CardWindow* w : cardWindows_) {
                w->show();
                w->raise();
            }
        });
        connect(view, &QMenu::aboutToShow, this, [this] {
            const bool external = profile_.nuBusCardSlotCount == 0 && !profile_.pciSlotCount;
            showCardsAction_->setText(external ? "Show &external monitor window"
                                               : "Show &video card windows");
            showCardsAction_->setEnabled(!cardWindows_.empty());
        });
        view->addSeparator();
        fullScreenAction_ = view->addAction("&Full Screen");
        fullScreenAction_->setCheckable(true);
        // f11 is the host's, on a keyboard with function keys too
        fullScreenAction_->setShortcut(Qt::Key_F11);
        connect(fullScreenAction_, &QAction::toggled, this,
                &MainWindow::setFullScreenMode);
        // the window owns F11, so it works with the menu bar hidden
        addAction(fullScreenAction_);
        fullScreenAction_->setShortcutContext(Qt::WindowShortcut);

        toolsMenu_ = menuBar()->addMenu("&Tools");
        auto* tools = toolsMenu_;
        muteAction_ = tools->addAction("&Mute Audio");
        muteAction_->setCheckable(true);
        muteAction_->setShortcut(QKeySequence("Ctrl+M"));
        // muting is the host's: samples are taken and dropped
        connect(muteAction_, &QAction::toggled, this, [this](bool muted) {
            applyMute();
            Log::info("sound", muted ? "Muted" : "Unmuted");
            updateInputStatus();
        });

        // the settings' turbo, a click away
        turboAction_ = tools->addAction("&Turbo Mode");
        turboAction_->setCheckable(true);
        turboAction_->setChecked(config_.turbo);
        connect(turboAction_, &QAction::triggered, this, [this](bool on) {
            if (on == config_.turbo) return;
            config_.turbo = on;
            config_.saveTurbo();
            turboChanged();
        });

        tools->addSeparator();
        // the log window
        auto* console = tools->addAction("&Console");
        console->setShortcut(QKeySequence("Ctrl+Shift+L"));
        connect(console, &QAction::triggered, this, &MainWindow::showConsole);

        // the experimental switches are in the settings window

        tools->addSeparator();
        // the faster processor switched while the machine runs: the settings give the
        // speed it starts at, so a rom that times its processor can see its own
        auto* experimental = tools->addMenu("&Experimental");
        fasterAction_ = experimental->addAction("Use a &faster processor");
        fasterAction_->setCheckable(true);
        connect(fasterAction_, &QAction::toggled, this, [this](bool on) { switchFasterProcessor(on); });
        estimatedAction_ = experimental->addAction("&Estimate the processor's timing");
        estimatedAction_->setCheckable(true);
        estimatedAction_->setVisible(false);
        connect(estimatedAction_, &QAction::toggled, this, [this](bool on) { switchEstimatedTiming(on); });
        // a powerpc's blocks switched while the machine runs, the same way
        jitAction_ = tools->addAction("Run with &JIT");
        jitAction_->setCheckable(true);
        jitAction_->setVisible(false);
        connect(jitAction_, &QAction::toggled, this, [this](bool on) {
            if (!mac_) return;
            mac_->setTranslatedBlocks(on);
            speedTimer_.invalidate();
            Log::info("processor", on ? "JIT on" : "JIT off");
        });
        auto* shot = tools->addAction("Take &Screenshot...");
        shot->setShortcut(QKeySequence("Ctrl+S"));
        connect(shot, &QAction::triggered, this, &MainWindow::takeScreenshot);

        // help is last
        auto* help = menuBar()->addMenu("&Help");
        connect(help->addAction("&About HappyMac..."), &QAction::triggered,
                this, &MainWindow::showAbout);

        // an application event filter takes keys before the menu bar can
        qApp->installEventFilter(this);

        // the window follows the machine's thread on a timer
        connect(&timer_, &QTimer::timeout, this, &MainWindow::followMachine);
        timer_.setInterval(kFollowMs);

        setTitle();
        if (config_.consoleOnStart) showConsole();
        // scsi disks before the machine is built; the floppy after
        loadConfiguredDisks();
        // the media menu again, now the cd drives are on the bus
        buildMediaMenu();
        for (QMenu* m : menuBar()->findChildren<QMenu*>()) m->setToolTipsVisible(true);
        startFromSettings();
        addMachineMedia();
        insertConfiguredFloppy();
        updateActions();

        // the window is the display plus the menu bar, and is not maximised
        setWindowFlag(Qt::WindowMaximizeButtonHint, false);
        fitWindow();

        // a machine with a rom starts running
        run();
    }

    // the Media menu's insert, for HAPPYMAC_DROP_CD
    void insertFirstCdDisc(const QString& path) { insertCdDisc(0, path, true); }
    void insertFirstPcCard(const QString& path, PcCardKind kind) { insertPcCard(0, path, kind); }

private:
    // the title names the build; machine state goes in the status bar

    // who owns a keystroke: alt chords are the host's, the rest the machine's
    // a filter, because the menu bar's filter runs before keyPressEvent
    bool ownedByTheHost(QKeyEvent* event) const {
        // alt alone is option; only a chord can be a mnemonic
        return (event->modifiers() & Qt::AltModifier) &&
               event->key() != Qt::Key_Alt;
    }

    // this window or one of its second screens
    bool isOneOfOurWindows(QWidget* w) const {
        if (w == this) return true;
        for (CardWindow* c : cardWindows_)
            if (c == w) return true;
        return false;
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if (type != QEvent::KeyPress && type != QEvent::KeyRelease &&
            type != QEvent::ShortcutOverride)
            return QMainWindow::eventFilter(watched, event);

        // only when this window has the keys and nothing is open over it
        if (QApplication::activePopupWidget() ||
            QApplication::activeModalWidget() ||
            !isOneOfOurWindows(QApplication::activeWindow())) {
            // let go of everything on the way out, or a key stays down
            releaseHeldKeys();
            return QMainWindow::eventFilter(watched, event);
        }

        auto* key = static_cast<QKeyEvent*>(event);
        const Qt::KeyboardModifiers held = key->modifiers();

        // ctrl+alt gives the pointer back, in either order
        if (type == QEvent::KeyPress && (held & Qt::ControlModifier) &&
            (held & Qt::AltModifier)) {
            screen_->setCaptured(false);
            releaseHeldKeys();
            return true;
        }

        if (ownedByTheHost(key)) {
            // release option before the menus take over
            releaseHeldKeys();
            // let the mnemonic through
            return QMainWindow::eventFilter(watched, event);
        }

        // claim the raw key, except ctrl chords and keys the machine lacks
        if (type == QEvent::ShortcutOverride) {
            const bool bare = (held & (Qt::ControlModifier | Qt::AltModifier |
                                       Qt::MetaModifier)) == 0;
            const bool machineHasIt =
                macKeyCode(key->key(), scanCodeOf(key), keySetOf(profile_)) != 0;
            if (!bare || !machineHasIt)
                return QMainWindow::eventFilter(watched, event);
            key->accept();
            return true;
        }

        // a key this keyboard lacks is the host's
        if (macKeyCode(key->key(), scanCodeOf(key), keySetOf(profile_)) == 0)
            return QMainWindow::eventFilter(watched, event);

        // host auto-repeats are dropped: the machine repeats its own
        if (!key->isAutoRepeat())
            sendKey(key->key(), scanCodeOf(key),
                    type == QEvent::KeyPress);
        return true;
    }

    // the same rule for events the filter did not see
    void keyPressEvent(QKeyEvent* event) override {
        if (ownedByTheHost(event)) {
            QMainWindow::keyPressEvent(event);
            return;
        }
        if (!event->isAutoRepeat())
            sendKey(event->key(), scanCodeOf(event), true);
        event->accept();
    }

    void keyReleaseEvent(QKeyEvent* event) override {
        if (ownedByTheHost(event)) {
            QMainWindow::keyReleaseEvent(event);
            return;
        }
        if (!event->isAutoRepeat())
            sendKey(event->key(), scanCodeOf(event), false);
        event->accept();
    }

    // press these raw codes together; let go after a person's press
    void pressKeys(const std::vector<uint8_t>& raw) {
        if (!mac_ || !sentKeys_.empty()) return;
        for (uint8_t code : raw) {
            sentKeys_.push_back(static_cast<uint8_t>(code << 1 | 1));
            mac_->key(sentKeys_.back(), true);
        }
        sentKeysUntil_ = mac_->machine().scheduler().now() +
            Tick(double(mac_->machine().clock().masterRate()) * kSentKeySeconds);
    }

    // apple's mouse has one button: the host's right one is control and a click.
    // the key goes down first and up last, a few adb polls apart
    void stepControlClick() {
        if (!controlClicks_ && controlClickStep_ == 0) return;
        const Tick now = mac_->machine().scheduler().now();
        if (now < controlClickNext_) return;
        const bool keyHeld = std::find(heldKeys_.begin(), heldKeys_.end(), kControlCode) != heldKeys_.end();
        switch (controlClickStep_) {
            case 0:
                --controlClicks_;
                if (!keyHeld) mac_->key(kControlCode, true);
                break;
            case 1: mac_->setMouseButton(true); break;
            case 2:
                if (controlClickHeld_ && !controlClicks_) return;
                mac_->setMouseButton(false);
                break;
            default:
                if (!keyHeld) mac_->key(kControlCode, false);
                break;
        }
        controlClickStep_ = (controlClickStep_ + 1) % 4;
        controlClickNext_ = now + Tick(double(mac_->machine().clock().masterRate()) * kControlClickSeconds);
    }

    void forgetControlClick() {
        controlClicks_ = controlClickStep_ = 0;
        controlClickHeld_ = false;
        controlClickNext_ = 0;
    }

    // let go of every held key
    void releaseHeldKeys() {
        for (uint8_t code : heldKeys_)
            if (mac_) mac_->key(code, false);
        heldKeys_.clear();
    }

    void focusInEvent(QFocusEvent* event) override {
        followHostCapsLock();
        QMainWindow::focusInEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override {
        releaseHeldKeys();
        controlClickHeld_ = false;
        QMainWindow::focusOutEvent(event);
    }

    // a fixed size, which not every window manager takes to forbid maximising
    void changeEvent(QEvent* event) override {
        QMainWindow::changeEvent(event);
        if (event->type() == QEvent::WindowStateChange && isMaximized() && !isFullScreen())
            QTimer::singleShot(0, this, [this] {
                if (!isMaximized()) return;
                showNormal();
                // fitted again once the window manager has restored it
                QTimer::singleShot(0, this, [this] { if (!isFullScreen()) fitWindow(); });
            });
    }

    // the bars take their real height when first shown (a taller system font)
    void showEvent(QShowEvent* event) override {
        QMainWindow::showEvent(event);
        if (fittedOnShow_ || isFullScreen()) return;
        fittedOnShow_ = true;
        QTimer::singleShot(0, this, [this] { if (!isFullScreen()) fitWindow(); });
    }

    // caps lock locks: down until the next press, following the host's state
    void setCapsLock(bool down) {
        if (!mac_ || down == capsLockDown_) return;
        capsLockDown_ = down;
        mac_->key(kCapsLockCode, down);
    }
    void followHostCapsLock() {
        if (const auto host = hostCapsLock()) setCapsLock(*host);
    }

    void sendKey(int qtKey, unsigned scanCode, bool down) {
        const uint8_t code = macKeyCode(qtKey, scanCode, keySetOf(profile_));
        if (!code || !mac_) return;
        if (code == kCapsLockCode) {
            // the host's release is not the key coming up
            if (!down) return;
            const auto host = hostCapsLock();
            setCapsLock(host ? *host : !capsLockDown_);
            return;
        }
        // a caps lock changed while another window had the keys
        if (down) followHostCapsLock();
        const auto at = std::find(heldKeys_.begin(), heldKeys_.end(), code);
        if (down) {
            if (at != heldKeys_.end()) return;  // already down; no transition
            heldKeys_.push_back(code);
        } else {
            if (at == heldKeys_.end()) return;
            heldKeys_.erase(at);
        }
        mac_->key(code, down);
    }

    // the loudspeaker's state to the log: on a change, and dropped samples
    // at most every kDroppedReportMs while they grow
    void updateSoundStatus() {
        std::string state;
        if (!speaker_.isOpen()) state = "none";
        else if (config_.turbo) state = "off (Turbo)";
        else if (speaker_.muted()) state = "muted";
        else state = std::to_string(speaker_.sampleRate()) + " Hz";
        if (state != loggedSoundState_) {
            loggedSoundState_ = state;
            Log::info("sound", "Sound: " + state);
        }
        const unsigned long long dropped = speaker_.isOpen() ? speaker_.dropped() : 0;
        if (dropped > droppedAtLastReport_ &&
            (!droppedReportTimer_.isValid() || droppedReportTimer_.elapsed() >= kDroppedReportMs)) {
            Log::info("sound", std::to_string(dropped - droppedAtLastReport_) +
                                   " samples dropped (" + std::to_string(dropped) + " in all)");
            droppedAtLastReport_ = dropped;
            droppedReportTimer_.start();
        }
    }

    void updateInputStatus() {
        if (mac_ && mac_->processorHalted()) {
            const std::string why = mac_->stopReason();
            if (!why.empty()) {
                inputStatus_->setText(QString("The machine has stopped: %1").arg(QString::fromStdString(why)));
                return;
            }
            // one ending per halt, chosen at random
            static constexpr const char* kHaltEndings[] = {
                "have you tried turning it off and on again?",
                "are you sure you're using the right configuration?",
                "maybe ask it to play nicely?",
                "have you tried restarting?",
            };
            if (haltEnding_ < 0)
                haltEnding_ = int(QRandomGenerator::global()->bounded(
                    quint32(std::size(kHaltEndings))));
            inputStatus_->setText(QString("The machine has halted due to a double bus fault, ") +
                                  kHaltEndings[haltEnding_]);
            return;
        }
        haltEnding_ = -1;
        inputStatus_->setText(screen_->captured()
                                  ? "Mouse captured - press Ctrl+Alt to release"
                                  : "Click the screen to capture the mouse");
    }

    void setTitle() {
        updateTitle();
    }

    // turbo is the host's: every device keeps emulated time
    void turboChanged() {
        // leaving turbo restarts the pacing clock from now
        if (mac_) {
            paceOriginTicks_ = mac_->machine().scheduler().now();
            pace_.restart();
        }
        speedTimer_.invalidate();
        applyMute();
        Log::info("machine", config_.turbo
                                 ? "Turbo on: running faster than real time"
                                 : "Turbo off: running at real time");
        updateSoundStatus();
        updateInputStatus();
        if (turboAction_) turboAction_->setChecked(config_.turbo);
    }

    void applyMute() {
        speaker_.setMuted((muteAction_ && muteAction_->isChecked()) || config_.turbo);
    }

    // the settings' choice of blocks, shown in the menu of a machine that has them
    void useBlocks(bool on) {
        mac_->setTranslatedBlocks(on);
        if (!jitAction_) return;
        const QSignalBlocker quiet(jitAction_);
        jitAction_->setChecked(on);
        jitAction_->setVisible(isPowerPc(profile_));
    }

    void switchEstimatedTiming(bool on) {
        if (!mac_ || experimental_.estimatedTiming == on) return;
        mac_->setEstimatedTiming(on);
        experimental_.estimatedTiming = on;
        updateTitle();
        speedTimer_.invalidate();
        Log::info("experimental", on ? "Estimated processor timing on" : "Estimated processor timing off");
    }

    void switchFasterProcessor(bool on) {
        const unsigned m = on ? std::max(config_.processorMultiplier, MachineConfig::kMinProcessorMultiplier) : 1u;
        if (!mac_ || processorPace_.multiplier() == m) return;
        processorPace_.setMultiplier(m);
        experimental_.fasterProcessor = on;
        updateTitle();
        speedTimer_.invalidate();
        Log::info("experimental", on ? QString("Faster processor on: %1x").arg(m).toStdString()
                                     : std::string("Faster processor off: the machine's own speed"));
    }

    void updateTitle() {
        // the machine's name, and its model when different
        QString title = QString("HappyMac Emulator - %1").arg(config_.name);
        if (config_.name != QString::fromLatin1(profile_.name))
            title += QString(" (%1)").arg(QString::fromLatin1(profile_.name));
        // an experimental machine or feature says so in the title
        if (experimental_.any() || experimentalMachine(profile_.kind))
            title += " [Experimental]";
        setWindowTitle(title);
    }

    void updateActions() {
        runAction_->setEnabled(mac_ && !timer_.isActive());
        // with its supply off, run is power on
        runAction_->setText(poweredOff_ ? QString("Power &On") : QString("&Run"));
        stopAction_->setEnabled(mac_ && timer_.isActive());
        resetAction_->setEnabled(static_cast<bool>(mac_));
        powerButtonAction_->setVisible(mac_ && mac_->hasPowerKey());
        powerButtonAction_->setEnabled(mac_ && !poweredOff_);
        const std::vector<std::string> buttons =
            mac_ ? mac_->frontPanelButtons() : std::vector<std::string>{};
        if (buttons != frontPanelButtons_) {
            frontPanelButtons_ = buttons;
            frontPanelMenu_->clear();
            for (size_t i = 0; i < buttons.size(); ++i) {
                auto* press = frontPanelMenu_->addAction(QString::fromStdString(buttons[i]));
                connect(press, &QAction::triggered, this, [this, i] {
                    if (!mac_ || frontPanelUntil_) return;
                    frontPanelPressed_ = unsigned(i);
                    mac_->frontPanelButton(frontPanelPressed_, true);
                    frontPanelUntil_ = mac_->machine().scheduler().now() +
                        Tick(double(mac_->machine().clock().masterRate()) * MachineHost::kPowerKeyPressSeconds);
                });
            }
        }
        frontPanelMenu_->menuAction()->setVisible(!buttons.empty());
        frontPanelMenu_->setEnabled(mac_ && !poweredOff_);
        sendKeysMenu_->menuAction()->setVisible(keySetOf(profile_) == KeySet::Extended);
        sendKeysMenu_->setEnabled(mac_ && !poweredOff_);

        // each menu group guarded by whether the machine has it
        if (detachMenu_) {
            bool any = false;
            for (const auto& d : disks_) any = any || d;
            detachMenu_->setEnabled(any);
        }
        for (size_t i = 0; i < cdEjects_.size() && i < cdroms_.size(); ++i) {
            const ScsiCdRom& drive = *cdroms_[i];
            cdEjects_[i]->setEnabled(drive.hasMedium());
            cdEjects_[i]->setText(drive.hasMedium() && !drive.mediumPath().empty()
                                      ? QString("&Eject Disc (%1)")
                                            .arg(QFileInfo(QString::fromStdString(drive.mediumPath()))
                                                     .fileName())
                                      : QString("&Eject Disc"));
        }

        for (size_t i = 0; i < floppies_.size(); ++i) {
            FloppySlot& f = floppies_[i];
            if (!f.eject) continue;
            FloppyDrive* drive = driveAt(i);
            f.eject->setText(f.path.isEmpty() ? QString("&Eject Floppy")
                                              : QString("&Eject %1...").arg(shortPath(f.path)));
            f.eject->setToolTip(f.path);
            f.insert->setEnabled(drive != nullptr);
            f.create->setEnabled(drive != nullptr);
            // with a disk in, the tab shows what the disk is
            const bool haveDisk = drive && drive->diskInserted();
            f.lock->setChecked(haveDisk ? drive->writeProtected() : f.readOnly);
            f.lock->setEnabled(!haveDisk);
            f.lock->setToolTip(
                haveDisk ? "Write-protection could not be enabled as a disk is inserted inside the drive"
                         : "Enables write protection for the next floppy disk image inserted");
            // the drive knows whether a disk is in it
            f.eject->setEnabled(haveDisk);
        }
    }

    void chooseDisk() {
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, "Attach a hard disk image", lastDirectory("disk"),
            "Hard disk images (*.img *.dsk *.image *.hda *.vhd *.bin);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("disk", path);
        attachDisk(path);
    }

    // put an image on the scsi bus at id or the first free; saved
    // running, the disk is a drive switched on; a powerbook's id 0 restarts
    void attachDisk(const QString& path, int id = -1, bool external = false) {
        // one image is one disk
        for (int i = 0; i < MachineConfig::kScsiIds; ++i)
            if (disks_[size_t(i)] && QFileInfo(diskPaths_[size_t(i)]).absoluteFilePath().compare(
                                         QFileInfo(path).absoluteFilePath(), Qt::CaseInsensitive) == 0) {
                QMessageBox::information(this, "HappyMac",
                                         QString("%1 is already on the SCSI bus at ID %2!")
                                             .arg(shortPath(path)).arg(i));
                return;
            }
        auto cdAt = [this](int i) {
            for (const auto& d : config_.cdromDrives)
                if (d.id == i && !config_.onIde(d)) return true;
            return false;
        };
        if (id < 0)
            for (int i = 0; i < MachineConfig::kScsiIds && id < 0; ++i)
                if (!disks_[size_t(i)] && !cdAt(i)) id = i;
        if (id < 0) {
            QMessageBox::warning(this, "HappyMac",
                                 "All SCSI IDs have been taken up, please detach a disk first before inserting another one.");
            return;
        }
        const bool hot = mac_ && !poweredOff_ && !machineKeepsInside(id);
        if (!hot && !confirmRestart(QString("Attach %1 to the SCSI bus at ID %2.")
                                        .arg(shortPath(path)).arg(id)))
            return;
        if (!loadDisk(path, id, true)) return;
        rememberMedium("disk", path);
        config_.hardDisks[size_t(id)] = path;
        config_.hardDiskExternal[size_t(id)] = external;
        config_.hardDiskReadOnly[size_t(id)] = false;
        saveConfig();
        if (!hot) {
            // the rom probes the bus at startup: restart with the disk on it
            resetMachine();
            return;
        }
        const bool outside = onExternalBus(id);
        if (ScsiBus* bus = outside ? mac_->scsiBusExternal() : mac_->scsiBus()) {
            // switched on now: it spins up from here
            disks_[size_t(id)]->setInstantReady(config_.instantDisks);
            disks_[size_t(id)]->poweredOnAt(bus->seconds());
            bus->attach(disks_[size_t(id)].get());
            if (!outside) mac_->scsiDiskAttached(*disks_[size_t(id)]);
        }
        Log::info("scsi", "Switched on at ID " + std::to_string(id) +
                              " while the machine runs");
        const auto answer = QMessageBox::question(
            this, "HappyMac",
            QString("%1 is on the SCSI bus at ID %2,\n\nalthough the machine does not know it is present as it loads disk drivers when it starts. Mount it with a hard disk utility like Drive Setup first, or restart the machine to have it mounted at startup.")
                .arg(shortPath(path)).arg(id),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes) resetMachine();
    }

    // whether id is the internal disk a powerbook powers itself
    bool machineKeepsInside(int id) const {
        if (!mac_) return false;
        if (const ScsiDisk* inside = mac_->internalDisk())
            return inside == disks_[size_t(id)].get() || inside->deviceId() == unsigned(id);
        return false;
    }

    // load one image onto the bus
    bool loadDisk(const QString& path, int id, bool complain) {
        std::string why;
        auto loaded = whileShowing(this, busyText("Loading", path), [&] {
            return ScsiDisk::load("disk", unsigned(id), path.toStdString(), &why);
        });
        if (!loaded) {
            Log::info("scsi", "Could not attach " +
                                  QFileInfo(path).fileName().toStdString() +
                                  " - " + why);
            if (complain)
                QMessageBox::warning(
                    this, "HappyMac",
                    QString("%1 could not be attached: %2.")
                        .arg(QFileInfo(path).fileName(), QString::fromStdString(why)));
            return false;
        }
        disks_[size_t(id)] = std::make_unique<ScsiDisk>(std::move(*loaded));
        diskPaths_[size_t(id)] = path;
        char detail[256];
        std::snprintf(detail, sizeof detail,
                      "Attached %s, %s, %zu blocks at ID %d",
                      QFileInfo(path).fileName().toStdString().c_str(),
                      DiskImage::formatName(disks_[size_t(id)]->format()),
                      disks_[size_t(id)]->blockCount(), id);
        Log::info("scsi", detail);
        return true;
    }

    // "CD-ROM drive at ID 3 (internal)"
    QString cdDriveName(size_t i) const {
        const auto& d = config_.cdromDrives[i];
        if (config_.onIde(d)) return QString("CD-ROM drive (internal)");
        return QString("CD-ROM drive at ID %1 (%2)").arg(d.id).arg(config_.inBay(d) ? "internal" : "external");
    }

    void chooseCdDisc(size_t i) {
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, "Insert a CD-ROM disc image", lastDirectory("cdrom"),
            "CD-ROM images (*.cue *.iso *.img *.dsk *.image *.bin *.cdr *.toast);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("cdrom", path);
        insertCdDisc(i, path, true);
    }

    // offer a locked drive's release hole; the machine runs on, so the drive is looked up again
    bool releaseByHand(const std::function<ScsiCdRom*()>& drive, const QString& name) {
        QMessageBox box(QMessageBox::Question, "HappyMac",
                        QString("The %1 has been locked by the machine, so ejecting it by ordinary means would not work.").arg(name),
                        QMessageBox::Cancel, this);
        box.setInformativeText("Do you still want to release it manually? Software that is still using the disc may stop working.");
        QPushButton* release = box.addButton("&Release Disc", QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        ScsiCdRom* cdrom = drive();
        if (box.clickedButton() != release || !cdrom) return false;
        cdrom->ejectByHand();
        Log::info("scsi", name.toStdString() + ": disc released by hand");
        return true;
    }

    // put a disc in drive i; the drive reports UNIT ATTENTION
    void insertCdDisc(size_t i, const QString& path, bool complain) {
        if (i >= cdroms_.size()) return;
        std::string why;
        auto image = whileShowing(this, busyText("Loading", path),
                                  [&] { return ScsiCdRom::readImage(path.toStdString(), &why); });
        // the machine ran on meanwhile
        if (i >= cdroms_.size()) return;
        ScsiCdRom* cdrom = cdroms_[i].get();
        if (!image) {
            Log::info("scsi", "Could not insert " +
                                  QFileInfo(path).fileName().toStdString() +
                                  " - " + why);
            if (complain)
                QMessageBox::warning(
                    this, "HappyMac",
                    QString("%1 could not be inserted: %2.")
                        .arg(QFileInfo(path).fileName(), QString::fromStdString(why)));
            return;
        }
        // one disc at a time; a locked drive keeps its disc
        if (cdrom->hasMedium() && !cdrom->ejectByButton()) {
            Log::info("scsi", "CD-ROM: the machine has locked the drive; the "
                              "disc stays");
            if (!complain || !releaseByHand([this, i] { return i < cdroms_.size() ? cdroms_[i].get() : nullptr; },
                                            cdDriveName(i)))
                return;
            cdrom = cdroms_[i].get();
        }
        cdrom->insertMedium(std::move(*image), path.toStdString());
        Log::info("scsi", cdDriveName(i).toStdString() + ": inserted " +
                              QFileInfo(path).fileName().toStdString() + ", " +
                              std::to_string(cdrom->blocks()) + " blocks");
        // the settings' own disc changes nothing
        if (complain) {
            rememberMedium("cdrom", path);
            config_.cdromDrives[i].disc = path;
            saveConfig();
            updateActions();
        }
    }

    void ejectCdDisc(size_t i) {
        if (i >= cdroms_.size() || !cdroms_[i]->hasMedium()) return;
        if (!cdroms_[i]->ejectByButton()) {
            Log::info("scsi", "CD-ROM: the machine has locked the drive; the "
                              "eject button does nothing");
            if (!releaseByHand([this, i] { return i < cdroms_.size() ? cdroms_[i].get() : nullptr; }, cdDriveName(i)))
                return;
        }
        updateActions();
    }

    void chooseFloppy(size_t i) {
        if (!driveAt(i)) return;
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, "Insert a floppy disk image", lastDirectory("floppy"),
            "Floppy images (*.img *.dsk *.image *.dc42 *.moof *.bin);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("floppy", path);
        insertFloppy(i, path, true);
    }

    // make a blank disk and put it in drive i
    void newFloppy(size_t i) {
        if (!driveAt(i)) return;
        const auto media = i == 0 ? happymac::floppyMediaForProfile(profile_)
                                  : happymac::floppyMediaFor(config_.bayKind(int(i - 1)));
        const QString path = newFloppyDisk(this, driveName(i), media);
        if (path.isEmpty()) return;
        insertFloppy(i, path, true);
    }

    // drive 0 the machine's first; 1 on its extra positions; null if empty
    FloppyDrive* driveAt(size_t i) {
        if (!mac_) return nullptr;
        if (i == 0) return &mac_->floppyDrive();
        FloppyDrive* d = mac_->extraFloppyDrive(unsigned(i - 1));
        return d && d->connected() ? d : nullptr;
    }
    QString driveName(size_t i) const {
        if (i == 0) return profile_.internalFloppyDrives == 0 ? "External drive" : "Internal drive";
        const auto& bays = floppyBaysFor(profile_.kind);
        return i - 1 < bays.size() ? QString::fromLatin1(bays[i - 1].name) : QString();
    }

    // put an image in drive i; remember saves it in the settings
    void insertFloppy(size_t i, const QString& path, bool remember) {
        FloppyDrive* drive = driveAt(i);
        if (!drive) return;
        FloppySlot& f = floppies_[i];
        // one disk at a time: the old one is written back and taken out first
        if (drive->hasMedium()) releaseFloppy(i);
        // a twiggy drive takes a twiggy disk only
        if (drive->twiggy()) {
            auto tw = TwiggyDisk::load(QFileInfo(path).fileName().toStdString(),
                                       path.toStdString());
            if (!tw) {
                Log::info("floppy", "Could not insert " +
                                        QFileInfo(path).fileName().toStdString());
                QMessageBox::warning(
                    this, "HappyMac",
                    QString("%1 is not a Twiggy disk image!")
                        .arg(QFileInfo(path).fileName()));
                return;
            }
            f.twiggy = std::make_unique<TwiggyDisk>(*tw);
            f.gcr.reset();
            f.mfm.reset();
            f.path = path;
            drive->insert(std::move(*tw), f.readOnly);
            Log::info("floppy", "Inserted " + f.twiggy->name() + " in the " +
                                    driveName(i).toLower().toStdString() +
                                    ", Twiggy" +
                                    (f.readOnly ? ", write protected" : ""));
            if (remember) rememberFloppy(i, path);
            updateActions();
            return;
        }
        // mfm or gcr by the image's size
        if (auto mfm = MfmDisk::load(QFileInfo(path).fileName().toStdString(),
                                     path.toStdString())) {
            f.mfm = std::make_unique<MfmDisk>(*mfm);
            f.gcr.reset();
            f.path = path;
            drive->insert(std::move(*mfm), f.readOnly);
            char detail[256];
            std::snprintf(detail, sizeof detail,
                          "Inserted %s in the %s, MFM, %u sectors a side, %zu blocks%s",
                          f.mfm->name().c_str(), driveName(i).toLower().toStdString().c_str(),
                          f.mfm->sectorsPerSide(),
                          f.mfm->image().size() / MfmDisk::kSectorSize,
                          f.readOnly || f.mfm->writeProtected() ? ", write protected" : "");
            Log::info("floppy", detail);
            if (remember) rememberFloppy(i, path);
            updateActions();
            return;
        }
        auto loaded = GcrDisk::load(QFileInfo(path).fileName().toStdString(),
                                    path.toStdString());
        if (!loaded) {
            Log::info("floppy", "Could not insert " +
                                    QFileInfo(path).fileName().toStdString());
            QMessageBox::warning(
                this, "HappyMac",
                QString("%1 is not a valid Macintosh floppy image!")
                    .arg(QFileInfo(path).fileName()));
            return;
        }

        // kept so a reset does not empty the drive
        f.gcr = std::make_unique<GcrDisk>(*loaded);
        f.mfm.reset();
        f.path = path;
        drive->insert(std::move(*loaded), f.readOnly);

        char detail[256];
        std::snprintf(detail, sizeof detail,
                      "Inserted %s in the %s, %u side(s), %u sectors%s",
                      f.gcr->name().c_str(), driveName(i).toLower().toStdString().c_str(),
                      f.gcr->sides(), GcrDisk::sectorsPerSide() * f.gcr->sides(),
                      f.readOnly || f.gcr->writeProtected() ? ", write protected" : "");
        Log::info("floppy", detail);
        if (remember) rememberFloppy(i, path);

        // no reset: the system polls the drive and sees the disk
        updateActions();
    }

    // --- drag and drop ---
    // a dropped image goes where its contents fit: a floppy drive, else the scsi bus
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (mac_ && event->mimeData()->hasUrls())
            for (const QUrl& url : event->mimeData()->urls())
                if (url.isLocalFile()) {
                    event->acceptProposedAction();
                    return;
                }
        QMainWindow::dragEnterEvent(event);
    }

    void dropEvent(QDropEvent* event) override {
        QStringList paths;
        for (const QUrl& url : event->mimeData()->urls())
            if (url.isLocalFile()) paths << url.toLocalFile();
        if (!mac_ || paths.isEmpty()) {
            QMainWindow::dropEvent(event);
            return;
        }
        event->acceptProposedAction();
        for (const QString& path : paths) insertDropped(path);
    }

    // whether a drive of this kind reads the image as a disk
    static bool floppyImage(const QString& path, bool twiggy) {
        const std::string name = QFileInfo(path).fileName().toStdString();
        if (twiggy) return TwiggyDisk::load(name, path.toStdString()).has_value();
        return MfmDisk::load(name, path.toStdString()).has_value() ||
               GcrDisk::load(name, path.toStdString()).has_value();
    }

    // the image decides, not its name: the first empty drive that reads it
    void insertDropped(const QString& path) {
        bool aDriveReadsIt = false;
        for (size_t i = 0; i < floppies_.size(); ++i) {
            FloppyDrive* drive = driveAt(i);
            if (!drive || !floppyImage(path, drive->twiggy())) continue;
            aDriveReadsIt = true;
            if (drive->hasMedium()) continue;
            rememberDirectory("floppy", path);
            insertFloppy(i, path, true);
            return;
        }
        if (aDriveReadsIt) {
            QMessageBox::information(
                this, "HappyMac",
                QString("%1 is a floppy disk, but every floppy drive already has a disk in it. Eject one first.")
                    .arg(QFileInfo(path).fileName()));
            return;
        }
        rememberDirectory("disk", path);
        attachDisk(path);
    }

    // write back drive i's disk and take it out
    void releaseFloppy(size_t i) {
        FloppyDrive* drive = driveAt(i);
        if (!drive) return;
        FloppySlot& f = floppies_[i];
        saveFloppyIfWritten(i);
        drive->eject();
        f.gcr.reset();
        f.mfm.reset();
        f.twiggy.reset();
        f.path.clear();
    }

    void ejectFloppy(size_t i) {
        FloppyDrive* drive = driveAt(i);
        if (!drive || !drive->diskInserted()) return;
        FloppySlot& f = floppies_[i];
        Log::info("floppy", "Ejected " + (f.gcr   ? f.gcr->name()
                                          : f.twiggy ? f.twiggy->name()
                                          : f.mfm ? f.mfm->name()
                                                  : std::string("disk")));
        releaseFloppy(i);
        rememberFloppy(i, QString());
        updateActions();
    }

    // ask before throwing the running machine away
    bool confirmRestart(const QString& because) {
        if (!mac_) return true;
        const auto answer = QMessageBox::question(
            this, "HappyMac",
            because + "\n\nThe machine has to restart, and anything running on "
                      "it will be lost. Continue?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        return answer == QMessageBox::Yes;
    }

    // the bay's ide module: choose its image and put it in
    void insertBayIdeModule() {
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, "Choose the disk image for the IDE module", QFileInfo(bayPath_).absolutePath(),
            "Disk images (*.img *.dsk *.hda *.image *.dmg *.toast *.iso *.bin);;All files (*)"); });
        if (path.isEmpty() || !mac_) return;
        std::string why;
        auto image = whileShowing(this, busyText("Loading", path),
                                  [&] { return DiskImage::load(path.toStdString(), &why); });
        if (!mac_) return;
        if (!image) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be put in the IDE module: %2.")
                                     .arg(shortPath(path), QString::fromStdString(why)));
            return;
        }
        mac_->setExpansionBayModule(0);  // the old module comes out first
        saveBayDisk();
        const DiskImage::Format format = image->format();
        const size_t blocks = image->blockCount();
        if (!mac_->fitBayIdeDisk(image->take())) return;
        bayPath_ = path;
        bayFormat_ = format;
        baySavedWrites_ = 0;
        mac_->setExpansionBayModule(2);
        Log::info("ide", "Put " + QFileInfo(path).fileName().toStdString() + ", " +
                             std::to_string(blocks) + " blocks, in the expansion bay's IDE module");
    }

    // a card for one of a powerbook's pc card sockets
    void insertPcCard(unsigned socket, const QString& path, PcCardKind kind = PcCardKind::CompactFlash) {
        if (!mac_ || path.isEmpty()) return;
        std::string why;
        auto image = whileShowing(this, busyText("Loading", path),
                                  [&] { return DiskImage::load(path.toStdString(), &why); });
        if (!mac_) return;
        if (!image) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be put in the PC card slot: %2.")
                                     .arg(shortPath(path), QString::fromStdString(why)));
            return;
        }
        const bool sram = kind == PcCardKind::Sram;
        if (sram && !SramCard::isSize(image->blocks().size())) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 cannot be inserted as an SRAM card. They must exactly be 256 KB, 512 KB, 1 MB, 2 MB, 4 MB or 8 MB in size.")
                                     .arg(shortPath(path)));
            return;
        }
        takePcCard(socket);
        const DiskImage::Format format = image->format();
        if (!mac_->insertPcCard(socket, image->take(), kind)) return;
        pcCards_[socket] = {path, format, 0, kind};
        followPcCardEjects();
        rememberMedium(sram ? "sramcard" : "pccard", path);
        Log::info("pccard", "Put " + QFileInfo(path).fileName().toStdString() + " in PC card slot " +
                                std::to_string(socket + 1) + (sram ? " as an SRAM card" : " as a CompactFlash card"));
    }
    void followPcCardEjects() {
        mac_->onPcCardEjected([this](unsigned i) {
            // on the machine's thread; the window acts on its own
            QMetaObject::invokeMethod(this, [this, i] { takePcCard(i); }, Qt::QueuedConnection);
        });
    }
    // the cards stay in their slots over a reset, saved before it
    void refitPcCards() {
        for (unsigned i = 0; i < pcCards_.size(); ++i) {
            if (pcCards_[i].path.isEmpty()) continue;
            const PcCardFile file = std::exchange(pcCards_[i], {});
            if (i >= mac_->pcCardSockets()) continue;
            std::string why;
            auto image = whileShowing(this, busyText("Loading", file.path),
                                      [&] { return DiskImage::load(file.path.toStdString(), &why); });
            if (!image || !mac_->insertPcCard(i, image->take(), file.kind)) {
                Log::info("pccard", "Could not put " + shortPath(file.path).toStdString() + " back in its slot - " + why);
                continue;
            }
            pcCards_[i] = {file.path, file.format, 0, file.kind};
            followPcCardEjects();
        }
    }
    void choosePcCard(unsigned socket, PcCardKind kind) {
        const bool sram = kind == PcCardKind::Sram;
        const char* history = sram ? "sramcard" : "pccard";
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, sram ? "Choose the image for the SRAM card" : "Choose the disk image for the CompactFlash card", lastDirectory(history),
            "Disk images (*.img *.dsk *.hda *.image *.dmg *.bin);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory(history, path);
        insertPcCard(socket, path, kind);
    }
    // a new sram card, its memory all zero: the system offers to initialize it
    void createSramCard(unsigned socket) {
        QStringList sizes;
        for (size_t bytes : SramCard::kSizes)
            sizes << (bytes < 1u << 20 ? QString("%1 KB").arg(bytes >> 10) : QString("%1 MB").arg(bytes >> 20));
        bool ok = false;
        const QString size = QInputDialog::getItem(this, "Create SRAM Card", "Memory:", sizes, 2, false, &ok);
        if (!ok) return;
        const QString path = whileMachineRuns([&] { return QFileDialog::getSaveFileName(
            this, "Save the new SRAM card as", lastDirectory("sramcard"), "Disk images (*.img);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("sramcard", path);
        QFile file(path);
        const qint64 bytes = qint64(SramCard::kSizes[size_t(sizes.indexOf(size))]);
        if (!file.open(QIODevice::WriteOnly) || file.write(QByteArray(int(bytes), '\0')) != bytes) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be written: %2.").arg(shortPath(path), file.errorString()));
            return;
        }
        file.close();
        insertPcCard(socket, path, PcCardKind::Sram);
    }
    // by hand, whatever the system thinks of it
    void removePcCard(unsigned socket) {
        const PcCard* card = mac_ ? mac_->pcCard(socket) : nullptr;
        if (!card) return;
        if (hfs::volumeUse(card->contents()) == hfs::VolumeUse::Mounted) {
            QMessageBox box(QMessageBox::Warning, "HappyMac",
                            QString("The system has %1 mounted! Eject it in the system first, or unsaved data may be lost.")
                                .arg(shortPath(pcCards_[socket].path)),
                            QMessageBox::NoButton, this);
            QPushButton* anyway = box.addButton("Remove Anyway", QMessageBox::DestructiveRole);
            box.setDefaultButton(box.addButton(QMessageBox::Cancel));
            box.exec();
            if (box.clickedButton() != anyway) return;
        }
        takePcCard(socket);
    }
    void takePcCard(unsigned socket) {
        if (!mac_ || !mac_->pcCard(socket)) return;
        savePcCard(socket);
        mac_->removePcCard(socket);
        Log::info("pccard", "Took the card out of PC card slot " + std::to_string(socket + 1));
        pcCards_[socket] = {};
    }
    void savePcCard(unsigned socket) {
        const PcCard* card = mac_ ? mac_->pcCard(socket) : nullptr;
        PcCardFile& file = pcCards_[socket];
        if (!card || file.path.isEmpty() || card->writes() == file.savedWrites) return;
        const Hold hold(*this);
        std::string why;
        if (whileShowing(this, busyText("Saving", file.path), [&] {
                return DiskImage::fromBlocks(card->contents(), file.format).save(file.path.toStdString(), file.format, &why);
            })) {
            file.savedWrites = card->writes();
            Log::info("pccard", "Wrote " + shortPath(file.path).toStdString() + " back to disk");
        } else {
            Log::info("pccard", "Could not write " + shortPath(file.path).toStdString() + " - " + why);
            QMessageBox::warning(this, "HappyMac",
                                 QString("The machine's changes to %1 could not be saved: %2.")
                                     .arg(shortPath(file.path), QString::fromStdString(why)));
        }
    }

    // a disc for the bay's cd-rom drive; the module goes in with it
    void insertBayCdDisc(const QString& path) {
        if (!mac_ || !mac_->bayCdRom()) return;
        std::string why;
        auto image = whileShowing(this, busyText("Loading", path),
                                  [&] { return ScsiCdRom::readImage(path.toStdString(), &why); });
        ScsiCdRom* drive = mac_ ? mac_->bayCdRom() : nullptr;
        if (!drive) return;
        const QString name = QFileInfo(path).fileName();
        if (!image) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be inserted: %2.").arg(name, QString::fromStdString(why)));
            return;
        }
        if (drive->hasMedium() && !drive->ejectByButton()) {
            const auto bayDrive = [this] { return mac_ ? mac_->bayCdRom() : nullptr; };
            if (!releaseByHand(bayDrive, "CD-ROM drive")) return;
            drive = bayDrive();
        }
        drive->insertMedium(std::move(*image), path.toStdString());
        if (mac_->expansionBayModule() != kBayCdModule) {
            mac_->setExpansionBayModule(kBayCdModule);
            saveBayDisk();
        }
        rememberMedium("cdrom", path);
        Log::info("ide", "Expansion bay CD-ROM: inserted " + name.toStdString() + ", " +
                             std::to_string(drive->blocks()) + " blocks");
    }
    void chooseBayCdDisc() {
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, "Insert a CD-ROM disc image", lastDirectory("cdrom"),
            "CD-ROM images (*.cue *.iso *.img *.dsk *.image *.bin *.cdr *.toast);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("cdrom", path);
        insertBayCdDisc(path);
    }

    // the machine and its clock stand still while its disks are written
    struct Hold {
        explicit Hold(MainWindow& w) : window(w), ran(w.emulation_->running()), ticked(w.timer_.isActive()) {
            window.emulation_->setRunning(false);
            window.timer_.stop();
        }
        ~Hold() {
            window.emulation_->setRunning(ran);
            if (ticked) window.timer_.start();
        }
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
        MainWindow& window;
        const bool ran, ticked;
    };

    // write the bay's ide disk back to its file
    void saveBayDisk() {
        const AtaDisk* disk = mac_ ? mac_->bayIdeDisk() : nullptr;
        if (!disk || bayPath_.isEmpty() || disk->writes() == baySavedWrites_) return;
        const Hold hold(*this);
        std::string why;
        if (whileShowing(this, busyText("Saving", bayPath_), [&] {
                return DiskImage::fromBlocks(disk->blocks(), bayFormat_).save(bayPath_.toStdString(), bayFormat_, &why);
            })) {
            baySavedWrites_ = disk->writes();
            Log::info("ide", "Wrote " + shortPath(bayPath_).toStdString() + " back to disk");
        } else {
            Log::info("ide", "Could not write " + shortPath(bayPath_).toStdString() + " - " + why);
            QMessageBox::warning(this, "HappyMac",
                                 QString("The machine's changes to %1 could not be saved: %2.")
                                     .arg(shortPath(bayPath_), QString::fromStdString(why)));
        }
    }

    void saveDiskIfWritten() {
        saveBayDisk();
        for (unsigned i = 0; i < pcCards_.size(); ++i) savePcCard(i);
        // a read-only disk's file is never written
        if (const AtaDisk* ide = mac_ ? mac_->ideDisk() : nullptr;
            ide && !idePath_.isEmpty() && !config_.ideReadOnly && ide->writes() != ideSavedWrites_) {
            const Hold hold(*this);
            std::string why;
            if (whileShowing(this, busyText("Saving", idePath_), [&] {
                    return DiskImage::fromBlocks(ide->blocks(), ideFormat_)
                        .save(idePath_.toStdString(), ideFormat_, &why);
                })) {
                ideSavedWrites_ = ide->writes();
                Log::info("ide", "Wrote " + shortPath(idePath_).toStdString() + " back to disk");
            } else {
                Log::info("ide", "Could not write " + shortPath(idePath_).toStdString() + " - " + why);
                QMessageBox::warning(
                    this, "HappyMac",
                    QString("The machine's changes to %1 could not be saved: %2.")
                        .arg(shortPath(idePath_), QString::fromStdString(why)));
            }
        }
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            auto& disk = disks_[size_t(id)];
            const QString& path = diskPaths_[size_t(id)];
            if (!disk || !disk->written() || path.isEmpty()) continue;
            if (config_.hardDiskReadOnly[size_t(id)]) continue;
            const Hold hold(*this);
            std::string why;
            if (whileShowing(this, busyText("Saving", path),
                             [&] { return disk->save(path.toStdString(), &why); })) {
                disk->markSaved();
                Log::info("scsi", "Wrote " + shortPath(path).toStdString() +
                                      " back to disk");
                continue;
            }
            Log::info("scsi", "Could not write " +
                                  shortPath(path).toStdString() + " - " + why);
            QMessageBox::warning(
                this, "HappyMac",
                QString("The machine's changes to %1 could not be saved: %2.")
                    .arg(shortPath(path), QString::fromStdString(why)));
        }
    }

    // write back what the machine wrote to the floppy
    void saveFloppyIfWritten(size_t i) {
        FloppyDrive* drive = driveAt(i);
        if (!drive || !drive->mediumDirty()) return;
        const QString& path = floppies_[i].path;
        const auto result = drive->flush();
        if (!result) {
            Log::info("floppy", "Could not write " + shortPath(path).toStdString() +
                                    " back to disk");
            QMessageBox::warning(
                this, "HappyMac",
                QString("The machine's changes to %1 could not be saved.")
                    .arg(shortPath(path)));
            return;
        }
        char detail[256];
        std::snprintf(detail, sizeof detail,
                      "Wrote %s back to disk - %u track%s, %u of %u sector%s "
                      "still readable, %u changed",
                      shortPath(path).toStdString().c_str(),
                      result->tracks, result->tracks == 1 ? "" : "s",
                      result->decoded, result->expected,
                      result->expected == 1 ? "" : "s", result->changed);
        Log::info("floppy", detail);
    }
    void saveFloppiesIfWritten() {
        for (size_t i = 0; i < floppies_.size(); ++i) saveFloppyIfWritten(i);
    }

    // copy each surface so a rebuilt machine gets the written disk
    void keepFloppySurfaces() {
        for (size_t i = 0; i < floppies_.size(); ++i) {
            FloppyDrive* drive = driveAt(i);
            if (!drive) continue;
            if (drive->medium()) floppies_[i].gcr = std::make_unique<GcrDisk>(*drive->medium());
            if (drive->mfmMedium()) floppies_[i].mfm = std::make_unique<MfmDisk>(*drive->mfmMedium());
            if (drive->twiggy() && drive->twiggy()->medium())
                floppies_[i].twiggy = std::make_unique<TwiggyDisk>(*drive->twiggy()->medium());
        }
    }

    // whether the disk at id goes on the external bus
    bool onExternalBus(int id) const {
        return config_.hardDiskExternal[size_t(id)] && mac_ && mac_->scsiBusExternal();
    }

    // detaching a running disk: refused while its volume is mounted (hfs::volumeUse)
    void detachDisk(int id) {
        if (id < 0 || id >= MachineConfig::kScsiIds || !disks_[size_t(id)]) return;
        const QString name = shortPath(diskPaths_[size_t(id)]);
        const bool hot = mac_ && !poweredOff_ && !machineKeepsInside(id);
        if (!hot) {
            if (!confirmRestart(QString("Detach %1 from SCSI ID %2.").arg(name).arg(id)))
                return;
            saveDiskIfWritten();
            forgetDisk(id);
            resetMachine();
            return;
        }
        ScsiDisk& disk = *disks_[size_t(id)];
        ScsiBus* bus = onExternalBus(id) ? mac_->scsiBusExternal() : mac_->scsiBus();
        if (bus && !bus->free()) {
            QMessageBox::information(this, "HappyMac",
                                     "The SCSI bus is being used by the system. Try again in a moment.");
            return;
        }
        QString warning;
        switch (hfs::volumeUse(disk.image())) {
            case hfs::VolumeUse::Unmounted: break;
            case hfs::VolumeUse::Mounted:
                warning = QString("The system has %1 mounted! Ensure you have ejected the disk or have shut down the machine before detaching it, unsaved data may be lost!").arg(name);
                break;
            case hfs::VolumeUse::NoHfsVolume:
                warning = QString("The disk has no HFS volume, so the emulator can't tell whether it is safe to detach the disk or not. Ensure you have ejected the disk or have shut down the machine before detaching it!").arg(name);
                break;
        }
        if (!warning.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, "HappyMac", warning, QMessageBox::NoButton, this);
            QPushButton* anyway = box.addButton("Detach Anyway", QMessageBox::DestructiveRole);
            QPushButton* cancel = box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(cancel);
            box.exec();
            if (box.clickedButton() != anyway) return;
        }
        saveDiskIfWritten();
        if (bus) {
            disk.powerDown(*bus);
            bus->detach(&disk);
        }
        Log::info("scsi", "Switched off and detached ID " + std::to_string(id) +
                              " while the machine runs");
        forgetDisk(id);
    }

    // take the disk at id out; a drive with a deferred request is kept, emptied
    void forgetDisk(int id) {
        auto& disk = disks_[size_t(id)];
        Log::info("scsi", "Detached " + disk->name());
        disk->image().clear();
        disk->image().shrink_to_fit();
        retiredDisks_.push_back(std::move(disk));
        diskPaths_[size_t(id)].clear();
        config_.hardDisks[size_t(id)].clear();
        config_.hardDiskExternal[size_t(id)] = false;
        config_.hardDiskReadOnly[size_t(id)] = false;
        saveConfig();
    }

    void loadRom(const QString& path, bool complainIfMissing) {
        const QString name = QFileInfo(path).fileName();
        auto rom = RomImage::load(path.toStdString());
        if (!rom) {
            Log::info("rom", "Could not load " + name.toStdString());
            if (complainIfMissing)
                QMessageBox::warning(this, "HappyMac",
                                     QString("Could not load %1.").arg(name));
            return;
        }
        stop();
        rom_ = std::move(rom);
        char detail[160];
        std::snprintf(detail, sizeof detail,
                      "Loaded %s, %zu bytes, checksum $%08X",
                      name.toStdString().c_str(), rom_->bytes().size(),
                      rom_->storedChecksum());
        Log::info("rom", detail);
        buildMachine();
        updateActions();
        run();
    }

    // read the battery back: the classic 20 bytes, then the 256 extended
    void loadParameterRam() {
        const QString path = config_.parameterRamPath();
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;
        const QByteArray kept = file.read(kParameterRamFileSize);
        if (kept.size() != int(RealTimeClock::kParameterRamSize) &&
            kept.size() != int(kParameterRamFileSize))
            return;
        if (mac_->hasBatteryController()) {
            // egret's 256 bytes are the file's extended part
            if (kept.size() == int(kParameterRamFileSize))
                batteryPram_.assign(kept.constData() + RealTimeClock::kParameterRamSize,
                                    kept.constData() + kParameterRamFileSize);
            return;
        }
        if (mac_->clockChip() == nullptr) return;  // no clock chip: a microcontroller keeps the pram
        mac_->clockChip()->loadBatteryFile(
            reinterpret_cast<const uint8_t*>(kept.constData()), size_t(kept.size()));
    }

    // the machine's own clock, kept as its distance from the host's
    void saveClockOffset() {
        if (config_.clockFromHost || clockChosenInSettings_) return;
        // switched off, the emulated clock stops: take it once, at switch-off
        if (!mac_->supplyOn()) {
            if (clockTakenWhileOff_) return;
            clockTakenWhileOff_ = true;
        }
        uint32_t machine = 0;
        if (mac_->hasBatteryController()) machine = mac_->batterySeconds();
        else if (mac_->clockChip()) machine = mac_->clockChip()->seconds();
        else return;
        config_.clockOffset = static_cast<long long>(machine) - MachineConfig::hostClockSeconds();
        config_.saveClock();
    }

    // write the battery back whenever the machine goes down
    void saveParameterRam() {
        if (!mac_) return;
        saveClockOffset();
        const QString path = config_.parameterRamPath();
        if (path.isEmpty()) return;
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) return;
        if (mac_->hasBatteryController()) {
            QByteArray out(int(RealTimeClock::kParameterRamSize), '\0');
            for (unsigned i = 0; i < RealTimeClock::kExtendedBytes; ++i)
                out.append(static_cast<char>(mac_->batteryParameterRam(i)));
            file.write(out);
            return;
        }
        if (mac_->clockChip() == nullptr) return;  // no clock chip: a microcontroller keeps the pram
        QByteArray out(int(kParameterRamFileSize), '\0');
        mac_->clockChip()->saveBatteryFile(reinterpret_cast<uint8_t*>(out.data()));
        file.write(out);
    }

    // the startup disk the settings chose, as the control panel would
    void applyStartupDevice() {
        const int choice = config_.startupDevice;
        if (choice == MachineConfig::kStartupAsTheMacChose) return;
        if (!StartupDevice::romReadsIt(mac_->profile())) return;
        const auto record = choice == MachineConfig::kStartupFirstFound
                                ? StartupDevice::firstFound()
                                : StartupDevice::scsi(unsigned(choice));
        if (mac_->hasBatteryController()) {
            // a controller's memory is handed over whole
            if (batteryPram_.size() != RealTimeClock::kExtendedBytes) {
                Log::info("machine", "Startup disk: kept by the Macintosh this time "
                                     "(no parameter RAM saved yet)");
                return;
            }
            for (unsigned i = 0; i < StartupDevice::kBytes; ++i)
                batteryPram_[StartupDevice::kExtendedPramOffset + i] = record[i];
            return;
        }
        if (mac_->clockChip() == nullptr) return;  // no clock chip: a microcontroller keeps the pram
        for (unsigned i = 0; i < StartupDevice::kBytes; ++i)
            mac_->clockChip()->setExtendedByte(StartupDevice::kExtendedPramOffset + i,
                                               record[i]);
    }

    // egret's pram, read from the file until the machine takes it
    std::vector<uint8_t> batteryPram_;
    // a date chosen in the settings waits for the next start
    bool clockChosenInSettings_ = false;
    bool clockTakenWhileOff_ = false;

    static constexpr unsigned kParameterRamFileSize =
        RealTimeClock::kParameterRamSize + RealTimeClock::kExtendedBytes;

    // the host's microphone in a codec's sound input jack (the machine thread reads it)
    void plugCodecMicrophone() {
        if (!mac_) return;
        mac_->plugSoundInput([this] { return (int(microphone_.sample()) - 0x80) / 128.0; });
    }

    // connect the machine's loudspeaker at its own rate
    void openSpeaker() {
        // an asc at its own rate; a 16-bit codec at its starting rate
        if (const double codecRate = mac_->codecSampleRate(); codecRate > 0) {
            if (!speaker_.isOpen()) speaker_.open(unsigned(codecRate + 0.5));
            applyMute();
            mac_->onCodecSample([this](int16_t left, int16_t right) {
                speaker_.push16(int16_t((int(left) + int(right)) / 2));
            });
            // a bay drive's line out, where the board cables it to the codec
            for (size_t i = 0; i < cdroms_.size(); ++i)
                if (config_.inBay(config_.cdromDrives[i]) && mac_->attachCdAudio(*cdroms_[i])) break;
            if (microphone_.isOpen()) plugCodecMicrophone();
            return;
        }
        if (auto* asc = mac_->soundChip()) {
            if (!speaker_.isOpen()) speaker_.open(AppleSoundChip::kSampleRate);
            applyMute();
            // a bay drive's sound mixed in by the board, where the route is known
            cdBay_.reset();
            asc->setSilenceHolds(nullptr);
            for (auto& drive : cdroms_) drive->onPlayStart(nullptr);
            CodecCdPath codecPath;
            if (mac_->scsiBus() &&
                (!profile_.cdAudioThroughCodec || mac_->cdThroughCodec(codecPath)))
                for (size_t i = 0; i < cdroms_.size(); ++i)
                    if (config_.inBay(config_.cdromDrives[i])) {
                        cdBay_ = std::make_unique<CdBayAudio>(*cdroms_[i], mac_->machine().scheduler(),
                                                              mac_->machine().clock().masterRate());
                        CdBayAudio::letChipRest(*asc, *cdroms_[i]);
                        if (profile_.cdAudioThroughCodec)
                            cdBay_->setGate([this] {
                                CodecCdPath p;
                                mac_->cdThroughCodec(p);
                                return p;
                            });
                    }
            // the bay's disc is mixed into the speaker, which has one channel
            asc->onSpeaker(nullptr);
            asc->onOutput(nullptr);
            if (cdBay_)
                asc->onSpeaker([this](uint8_t level) { speaker_.push16(cdBay_->speaker(level)); });
            else
                asc->onOutput([this](uint8_t left, uint8_t right) {
                    speaker_.pushStereo(left, right);
                });
            // the bay's mixer reads the time of each sample only while its
            // disc sounds (letChipRest)
            asc->setLateSilence(true);
            // the input jack: the microphone, or mid-range
            if (asc->hasSoundInput())
                asc->setInputSource([this, asc] {
                    // read even when unrouted, so the stream stays current
                    const uint8_t heard = microphone_.sample();
                    const uint8_t jack =
                        asc->microphoneRouted() ? heard : AppleSoundChip::kInputSilence;
                    return cdBay_ ? cdBay_->input(jack) : jack;
                });
            return;
        }
        if (mac_->sound() == nullptr) return;
        const unsigned rate =
            MacintoshPlus::kDotClock / ClassicVideo::kPixelsPerLine;
        if (!speaker_.isOpen()) speaker_.open(rate);
        applyMute();
        mac_->sound()->onSpeaker([this](uint8_t level) {
            speaker_.push(level);
        });
    }

    // the host's time, or the machine's own kept as its offset from it
    void setClockFromHost() {
        clockChosenInSettings_ = false;
        clockTakenWhileOff_ = false;
        long long start = MachineConfig::hostClockSeconds();
        if (!config_.clockFromHost) start += config_.clockOffset;
        // the counter is 32 bits wide
        const auto seconds = static_cast<uint32_t>(start);
        if (mac_->hasBatteryController()) {
            mac_->restoreBattery(seconds,
                                 batteryPram_.size() == RealTimeClock::kExtendedBytes
                                     ? batteryPram_.data() : nullptr);
            return;
        }
        if (mac_->clockChip() == nullptr) return;  // no clock chip: a microcontroller keeps the pram
        mac_->clockChip()->setSeconds(seconds);
    }

    // a whole multiple of the display, or a half step
    void setScale(double factor) {
        if (fullScreenAction_ && fullScreenAction_->isChecked()) return;
        // enlarging from 1x smooths, the tester's choice; nearest is a click away
        if (screen_->scale() == 1.0 && factor > 1.0) setSmooth(true);
        screen_->setScale(factor);
        syncScaleActions();
        // remembered for the machine's next run
        if (factor != config_.viewScale) {
            config_.viewScale = factor;
            config_.saveView();
        }
        fitWindow();
    }

    // the window is the display plus its bars; lay out before measuring
    void fitWindow() {
        setMinimumSize(0, 0);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        if (layout()) layout()->activate();
        setFixedSize(sizeHint());
    }

    void setSmooth(bool smooth) {
        screen_->setSmooth(smooth);
        if (nearestAction_) nearestAction_->setChecked(!smooth);
        if (linearAction_) linearAction_->setChecked(smooth);
        if (smooth != config_.viewSmooth) {
            config_.viewSmooth = smooth;
            config_.saveView();
        }
    }

    // full screen fits, keeping the shape, the rest black
    void setFullScreenMode(bool on) {
        if (on) {
            windowedScale_ = screen_->scale();
            menuBar()->setVisible(false);
            statusBar()->setVisible(false);
            setMinimumSize(0, 0);
            setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            screen_->setStretchToFit(true);
            showFullScreen();
            // the shortcut is on the window, so it works without the menu bar
            Log::info("view", "Full screen - press F11 to leave it");
        } else {
            screen_->setStretchToFit(false);
            menuBar()->setVisible(true);
            statusBar()->setVisible(true);
            showNormal();
            // resize on the next event-loop turn, once the window has arrived
            const double back = windowedScale_;
            QTimer::singleShot(0, this, [this, back] { setScale(back); });
        }
        if (fullScreenAction_) fullScreenAction_->setChecked(on);
    }

    // tick the scale in use; disable those that would not fit
    void syncScaleActions() {
        QSize room(0, 0);
        if (QScreen* display = windowHandle() ? windowHandle()->screen()
                                             : QGuiApplication::primaryScreen())
            room = display->availableGeometry().size();
        // the window's chrome beyond the picture
        const QSize chrome = frameGeometry().size() - screen_->size();

        for (QAction* item : scaleActions_) {
            const double factor = item->data().toDouble();
            item->setChecked(factor == screen_->scale());
            if (room.isEmpty()) continue;
            // the frame the machine is producing
            const QSize frame = screen_->frameSize();
            const QSize want =
                QSize(int(frame.width() * factor),
                      int(frame.height() * factor)) + chrome;
            const bool fits = want.width() <= room.width() &&
                              want.height() <= room.height();
            // the scale in use stays enabled
            item->setEnabled(fits || factor == screen_->scale());
        }
    }

    // save the window's image: png or bmp, one mac pixel each
    void takeScreenshot() {
        if (!mac_) return;
        const QString suggested =
            QString("%1/HappyMac %2.png")
                .arg(config_.screenshotStart())
                .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HHmmss"));
        // the screen as it was asked for; the machine runs while the name is chosen
        const QImage picture = screen_->image();
        const QString path = whileMachineRuns([&] { return QFileDialog::getSaveFileName(
            this, "Save a screenshot", suggested,
            "PNG image (*.png);;BMP image (*.bmp)"); });
        if (path.isEmpty()) return;
        config_.rememberScreenshotFolder(QFileInfo(path).absolutePath());
        if (picture.save(path)) {
            Log::info("screen", "Wrote " + shortPath(path).toStdString());
            return;
        }
        Log::info("screen", "Could not write " + shortPath(path).toStdString());
        QMessageBox::warning(this, "HappyMac",
                             QString("%1 could not be written.")
                                 .arg(shortPath(path)));
    }

    // the about banner's width
    static constexpr int kAboutBannerWidth = 420;

    void showAbout() {
        QDialog about(this);
        about.setWindowTitle("About HappyMac");
        auto* layout = new QVBoxLayout(&about);

        // the banner scaled to a fixed width
        auto* banner = new QLabel(&about);
        banner->setPixmap(QPixmap(":/happymac_banner.png")
                              .scaledToWidth(kAboutBannerWidth,
                                             Qt::SmoothTransformation));
        banner->setAlignment(Qt::AlignCenter);
        layout->addWidget(banner);

        auto* name = new QLabel(QString("HappyMac %1").arg(happymac::kVersion), &about);
        QFont bold = name->font();
        bold.setBold(true);
        name->setFont(bold);
        name->setAlignment(Qt::AlignCenter);
        layout->addWidget(name);

        auto* built = new QLabel(
            QString("Compiled %1").arg(HAPPYMAC_BUILD_TIMESTAMP), &about);
        built->setAlignment(Qt::AlignCenter);
        layout->addWidget(built);

        auto* body = new QLabel(
            "A hardware-accurate, Motorola 68k and PPC Macintosh emulator.",
            &about);
        body->setWordWrap(true);
        body->setAlignment(Qt::AlignCenter);
        layout->addWidget(body);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &about);
        connect(buttons, &QDialogButtonBox::accepted, &about, &QDialog::accept);
        layout->addWidget(buttons);

        about.exec();
    }

    // write the settings back to the folder
    void saveConfig() {
        QString why;
        if (!config_.save(&why))
            Log::info("machine", "Could not save the settings - " + why.toStdString());
    }

    void rememberFloppy(size_t i, const QString& path) {
        rememberMedium("floppy", path);
        QString& slot = i == 0 ? config_.floppy : config_.floppyBayDisk[i - 1];
        if (slot == path) return;
        slot = path;
        saveConfig();
    }
    // each drive's write-protect tab for its next disk
    void loadFloppyTabs() {
        floppies_[0].readOnly = config_.floppyReadOnly;
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i)
            floppies_[size_t(i) + 1].readOnly = config_.floppyBayReadOnly[i];
    }
    QString configuredFloppy(size_t i) const {
        return i == 0 ? config_.floppy : config_.floppyBayDisk[i - 1];
    }

    // whether the machine has a scsi bus
    bool hasScsiBus() const { return profile_.hasScsi; }

    // the settings' scsi disks, loaded before the machine is built
    void loadConfiguredDisks() {
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            disks_[size_t(id)].reset();
            diskPaths_[size_t(id)].clear();
            const QString& path = config_.hardDisks[size_t(id)];
            if (!path.isEmpty()) loadDisk(path, id, true);
        }
        cdBay_.reset();
        cdroms_.clear();
        if (!hasScsiBus()) return;
        for (size_t i = 0; i < config_.cdromDrives.size(); ++i) {
            const auto& d = config_.cdromDrives[i];
            std::unique_ptr<ScsiCdRom> drive;
            if (config_.onIde(d)) {
                drive = std::make_unique<AtapiCdRom>("cdrom");
            } else {
                drive = std::make_unique<ScsiCdRom>("cdrom", unsigned(d.id));
                drive->setIdentity(d.vendor.toStdString(), d.product.toStdString());
            }
            drive->onEjected([this, i] {
                const auto released = [this, i] {
                    if (i >= config_.cdromDrives.size()) return;
                    // a released disc clears the settings' disc
                    config_.cdromDrives[i].disc.clear();
                    saveConfig();
                    Log::info("scsi", cdDriveName(i).toStdString() + ": disc ejected");
                    updateActions();
                };
                // the window's own eject (a swap included) is handled before the next disc goes in
                if (QThread::currentThread() == thread()) released();
                // the machine ejects on its own thread; the window acts on its own
                else QMetaObject::invokeMethod(this, released, Qt::QueuedConnection);
            });
            Log::info("scsi", cdDriveName(i).toStdString());
            cdroms_.push_back(std::move(drive));
            if (!d.disc.isEmpty()) insertCdDisc(i, d.disc, false);
        }
    }

    void insertConfiguredFloppy() {
        for (size_t i = 0; i < floppies_.size(); ++i) {
            const QString path = configuredFloppy(i);
            FloppyDrive* drive = driveAt(i);
            if (path.isEmpty() || !drive || drive->diskInserted()) continue;
            insertFloppy(i, path, false);
        }
    }

    void showConsole() {
        if (!console_) {
            console_ = new ConsoleWindow(config_.name, this);
            console_->setDebuggerConnected(nubHost_ != nullptr);
            console_->setDebuggerCommand([this](const QString& c) { return debuggerCommand(c); });
            console_->setDebuggerConnect([this](bool on) {
                config_.modemPortDebugger = on;
                saveConfig();
                connectDebugger();
            });
        }
        console_->show();
        console_->raise();
        console_->activateWindow();
    }

    // --- the debugger host on the modem port ---
    // the far end of the port, as a second mac running a debugger would be
    void connectDebugger() {
        nubHost_.reset();
        DebugBook::instance().setStopped(false);
        Scc* scc = mac_ ? mac_->serialController() : nullptr;
        if (!config_.modemPortDebugger || !scc || serialCables_[Scc::kChannelA]) {
            if (config_.modemPortDebugger && scc) Log::info("machine", "the modem port has a serial cable, so the debugger is not connected");
            if (console_) console_->setDebuggerConnected(false);
            return;
        }
        nubHost_ = std::make_unique<NubHost>(*scc, Scc::kChannelA, mac_->machine().scheduler());
        // the host's callbacks come on the machine's thread; each line goes
        // to the log and to the debugger view alike
        nubHost_->onText([](const std::string& s) { debuggerLine(s); });
        nubHost_->onNote([](const std::string& s) {
            debuggerLine("host: " + s);
            if (s == "resumed") DebugBook::post([] { DebugBook::instance().setStopped(false); });
        });
        QPointer<MainWindow> self(this);
        nubHost_->onStopped([self] {
            debuggerLine("host: machine stopped");
            DebugBook::post([self] {
                if (!self) return;
                self->showConsole();
                DebugBook::instance().setStopped(true);
            });
        });
        if (console_) console_->setDebuggerConnected(true);
    }

    // "[debugger] TEXT", in the log and the debugger view
    static void debuggerLine(const std::string& text) {
        Log::info("debugger", text);
        DebugBook::post([line = QString::fromStdString("[debugger] " + text)] {
            DebugBook::instance().append(line);
        });
    }

    // a command at the console's prompt; the gui thread holds the machine
    QString debuggerCommand(const QString& typed) {
        if (typed == "g") {
            if (!nubHost_) return "No debugger is on the modem port, go to View > Debugger on the Modem Port to add one.";
            if (!nubHost_->halted()) return "The guest is not stopped.";
            if (!nubHost_->go()) return "A resume is already under way.";
            return "[debugger] host: resuming";
        }
        return QString("Unknown command \"%1\", type \"?\" to view available commands.").arg(typed);
    }

    void comeForward() {
        if (isMinimized()) showNormal();
        raise();
        activateWindow();
    }

    // the manager was asked to start this machine again
    void takeFrontRequest() {
        if (QFile::remove(config_.folder + "/" + MachineConfig::kFrontRequestName)) comeForward();
    }

    // the manager asked for settings: come forward and open them
    void takeSettingsRequest() {
        const QString request = config_.folder + "/" + MachineConfig::kSettingsRequestName;
        if (!QFile::exists(request)) return;
        QFile::remove(request);
        comeForward();
        if (QApplication::activeModalWidget()) {
            QApplication::activeModalWidget()->raise();
            QApplication::activeModalWidget()->activateWindow();
            return;
        }
        // not from inside the watcher's signal
        QTimer::singleShot(0, this, [this] { openSettings(SettingsDialog::kMachine); });
    }

    // what the settings put on the video input; a source already playing goes on
    void connectVideoInput() {
        if (!profile_.videoInput && !(profile_.avCardOption() && config_.avCard)) return;
        using happymac::HostVideo;
        const QString& kind = config_.videoInput;
        const QString what = kind == "file" ? config_.videoInputFile : kind == "camera" ? config_.videoInputCamera : "";
        const QString wanted = what.isEmpty() ? QString() : kind + (config_.videoInputPal ? " pal " : " ntsc ") + what;
        // held until the machine has let go of it
        std::unique_ptr<happymac::VideoSource> before;
        if (wanted != videoSourceName_) {
            before = std::move(videoSource_);
            hostVideo_ = nullptr;
            videoSourceName_ = wanted;
            const bool sixtyHz = !config_.videoInputPal;
            const QImage still = kind == "file" && !wanted.isEmpty()
                                     ? QImage(what).convertToFormat(QImage::Format_RGB32) : QImage();
            if (!still.isNull()) {
                videoSource_ = std::make_unique<happymac::StillPicture>(
                    sixtyHz, happymac::VideoRaster::fit(sixtyHz, still.constBits(), still.bytesPerLine(),
                                                        unsigned(still.width()), unsigned(still.height()),
                                                        double(still.width()) / still.height()));
            } else if (!wanted.isEmpty()) {
                std::unique_ptr<HostVideo> made =
                    kind == "camera"
                        ? HostVideo::camera(sixtyHz, what.toStdString())
                        : HostVideo::movie(sixtyHz, QDir::toNativeSeparators(what).toStdString(), [this] {
                              auto& machine = mac_->machine();
                              return double(machine.scheduler().now()) / double(machine.clock().masterRate());
                          });
                hostVideo_ = made.get();
                videoSource_ = std::move(made);
            }
        }
        mac_->connectVideoInput(kind == "bars"       ? &ntscBars_
                                : kind == "pal-bars" ? static_cast<happymac::VideoSource*>(&palBars_)
                                                     : videoSource_.get());
    }

    // a file or camera that cannot be read is unplugged, and the user told
    void checkVideoInput() {
        if (!hostVideo_ || hostVideo_->state() != happymac::HostVideo::State::Failed) return;
        const QString why = QString::fromStdString(hostVideo_->error());
        const QString name = config_.videoInput == "camera" ? config_.videoInputCameraName
                                                            : QFileInfo(config_.videoInputFile).fileName();
        hostVideo_ = nullptr;
        // tried again at a restart, or when the settings are next closed
        videoSourceName_.clear();
        if (mac_) mac_->connectVideoInput(nullptr);
        videoSource_.reset();
        Log::info("video", "The video input could not use " + name.toStdString() + ": " + why.toStdString());
        QMessageBox::warning(this, "HappyMac",
                             QString("\"%1\" could not be used for the video input: %2.").arg(name, why));
    }

    // the settings window: running changes now, hardware after a restart
    void openSettings(SettingsDialog::Page page) {
        MachineConfig before = config_;
        SettingsDialog dialog(config_, this, page);
        // asked while the settings are open, so cancel goes back
        bool restartNow = false;
        dialog.setConfirm([this, &before, &restartNow](const MachineConfig& next) {
            restartNow = false;
            if (!next.needsRestartFrom(before, !disksChangeLive(before, next), !monitorPlugsIn())) return true;
            const auto answer = QMessageBox::question(
                this, "HappyMac",
                "The machine's hardware has changed. Restart it now?\n\nAnything running on it will be lost. Otherwise, the changes will apply the next time it starts.",
                QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
                QMessageBox::Yes);
            if (answer == QMessageBox::Cancel) return false;
            restartNow = answer == QMessageBox::Yes;
            return true;
        });
        if (dialog.exec() != QDialog::Accepted) return;
        applySettings(before, dialog.result(), restartNow);
    }

    // what the settings window's OK does, from the settings before and after
    void applySettings(const MachineConfig& before, MachineConfig after, bool restartNow) {
        QString why;
        if (!after.save(&why)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("The settings could not be saved: %1.").arg(why));
            return;
        }
        const bool disksLive = disksChangeLive(before, after);
        const bool restart = after.needsRestartFrom(before, !disksLive, !monitorPlugsIn());
        if (after.clockFromHost != before.clockFromHost ||
            after.clockOffset != before.clockOffset)
            clockChosenInSettings_ = true;
        // the battery is written where it was first
        if (restart) saveParameterRam();
        config_ = after;
        if (disksLive) changeDisksLive(before, after);
        Log::debugEnabled() = config_.debugLogging || commandLineDebug();
        if (config_.stopAfterInstructions != before.stopAfterInstructions)
            stopLimitReached_ = false;
        if (config_.turbo != before.turbo) turboChanged();
        loadFloppyTabs();
        // a slider and a plug act at once
        if (mac_) {
            mac_->setBrightnessSlider(uint8_t(config_.brightness));
            mac_->setPowerAdapter(config_.powerAdapter);
            mac_->plugHeadphones(hasHeadphoneJack(profile_.kind) && config_.headphones);
            mac_->connectScsiDiskAdapter(config_.scsiDiskAdapter);
            useBlocks(config_.translatedBlocks);
            if (estimatedAction_ && !restartNow) estimatedAction_->setChecked(config_.experimental().estimatedTiming);
            // a restart connects it to the new machine
            if (!restartNow) connectVideoInput();
        }
        if (monitorPlugsIn() && !restartNow && after.effectiveMonitor() != before.effectiveMonitor()) {
            mac_->connectMonitor(*config_.effectiveMonitor());
            closeCardWindows();
            openCardWindows();
        }
        for (auto& d : disks_)
            if (d) d->setInstantReady(config_.instantDisks);
        // a different disk goes in now; a different drive at the restart
        for (size_t i = 0; i < floppies_.size() && mac_; ++i) {
            const QString wanted = configuredFloppy(i);
            const QString was = i == 0 ? before.floppy : before.floppyBayDisk[i - 1];
            if (wanted == was) continue;
            if (driveAt(i) && driveAt(i)->diskInserted()) ejectFloppy(i);
            rememberFloppy(i, wanted);
            if (!wanted.isEmpty()) insertFloppy(i, wanted, true);
            else saveConfig();
        }
        // a different disc goes in now if the drive is unchanged
        if (config_.sameCdRomDrives(before) && cdroms_.size() == config_.cdromDrives.size()) {
            for (size_t i = 0; i < cdroms_.size(); ++i) {
                const QString wanted = config_.cdromDrives[i].disc;
                if (wanted == before.cdromDrives[i].disc) continue;
                if (wanted.isEmpty()) ejectCdDisc(i);
                else insertCdDisc(i, wanted, true);
                // the settings remember what the drive holds
                config_.cdromDrives[i].disc = cdroms_[i]->hasMedium()
                                                  ? QString::fromStdString(cdroms_[i]->mediumPath())
                                                  : QString();
                saveConfig();
            }
        }
        updateTitle();
        updateActions();
        if (restart && restartNow) applyHardware();
    }

    bool monitorPlugsIn() const { return mac_ && mac_->monitorPlugsIn(); }

    // whether the scsi disks changed on a machine that can switch them while it runs
    bool disksChangeLive(const MachineConfig& before, const MachineConfig& next) const {
        if (!mac_ || poweredOff_ || next.sameHardDisks(before)) return false;
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            const size_t i = size_t(id);
            const bool changed = next.hardDisks[i] != before.hardDisks[i] ||
                                 next.hardDiskExternal[i] != before.hardDiskExternal[i];
            if (changed && machineKeepsInside(id)) return false;
        }
        return true;
    }

    // the settings' disk list, as Media > Hard Disk would do it: detaches, then attaches
    void changeDisksLive(const MachineConfig& before, const MachineConfig& after) {
        std::vector<int> changed;
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            const size_t i = size_t(id);
            if (after.hardDisks[i] == before.hardDisks[i] &&
                after.hardDiskExternal[i] == before.hardDiskExternal[i])
                continue;
            changed.push_back(id);
            // as it is until its own detach or attach changes it
            config_.hardDisks[i] = before.hardDisks[i];
            config_.hardDiskExternal[i] = before.hardDiskExternal[i];
            config_.hardDiskReadOnly[i] = before.hardDiskReadOnly[i];
        }
        for (int id : changed)
            if (disks_[size_t(id)]) detachDisk(id);
        for (int id : changed) {
            const size_t i = size_t(id);
            // a detach the user refused keeps its disk, and its id
            if (after.hardDisks[i].isEmpty() || disks_[i]) continue;
            attachDisk(after.hardDisks[i], id, after.hardDiskExternal[i]);
            if (disks_[i]) config_.hardDiskReadOnly[i] = after.hardDiskReadOnly[i];
        }
        saveConfig();
    }

    // build the machine again from its settings
    void applyHardware() {
        saveFloppiesIfWritten();
        saveDiskIfWritten();
        keepFloppySurfaces();
        stop();
        screen_->setCaptured(false);
        closeCardWindows();
        scsiCable_.reset();  // before the bus and the disks it reaches
        nubHost_.reset();  // before the scc it listens to
        for (auto& c : serialCables_) c.reset();
        mac_.reset();
        sentKeys_.clear();
        forgetControlClick();
        pointer_.clear();  // meant for the machine just gone
        retiredDisks_.clear();
        capsLockDown_ = false;
        if (routerWatch_) routerWatch_->stop();
        router_.reset();  // before the cable it shares
        cable_.reset();
        moreCables_.clear();
        profile_ = config_.profile();
        experimental_ = config_.experimental();
        const std::string on = experimentalSummary(experimental_);
        Log::info("experimental", on.empty() ? std::string("all off") : on);
        if (experimentalMachine(profile_.kind))
            Log::info("experimental", std::string(profile_.name) +
                                          " is an experimental machine, not the real one");
        loadConfiguredDisks();
        buildMediaMenu();
        updateTitle();
        rom_.reset();
        startFromSettings();
        addMachineMedia();
        updateActions();
    }

    // build and start from the settings, or say what is missing
    void startFromSettings() {
        if (config_.romPath().isEmpty()) {
            Log::info("machine", "No ROM chosen - set one in Machine > Settings...");
            QTimer::singleShot(0, this, [this] {
                QMessageBox::information(
                    this, "HappyMac",
                    "No ROM image is chosen for this machine, so it cannot start.\n\nPlease choose one in Machine > Settings...");
            });
            return;
        }
        loadRom(config_.romPath(), true);
    }

    // an insert item with recent images and clear history
    QMenu* addRecentMenu(QMenu* parent, const QString& title, const QString& chooseText,
                         const QString& kind, std::function<void()> choose,
                         std::function<void(const QString&)> use) {
        QMenu* menu = parent->addMenu(title);
        menu->setToolTipsVisible(true);
        auto fill = [this, menu, chooseText, kind, choose, use] {
            menu->clear();
            connect(menu->addAction(chooseText), &QAction::triggered, this, choose);
            const QStringList recent = recentMedia(kind);
            menu->addSeparator();
            for (const QString& path : recent) {
                QString text = shortPath(path);
                QAction* a = menu->addAction(text.replace("&", "&&"));
                a->setToolTip(QDir::toNativeSeparators(path));
                a->setEnabled(QFileInfo::exists(path));
                connect(a, &QAction::triggered, this, [use, path] { use(path); });
            }
            if (!recent.isEmpty()) menu->addSeparator();
            QAction* clear = menu->addAction("C&lear History");
            clear->setEnabled(!recent.isEmpty());
            connect(clear, &QAction::triggered, this, [kind] { clearRecentMedia(kind); });
        };
        fill();
        connect(menu, &QMenu::aboutToShow, this, fill);
        return menu;
    }

    // the lowest free scsi id, or -1
    int freeScsiId() const {
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            bool held = disks_[size_t(id)] || !config_.hardDisks[size_t(id)].isEmpty();
            for (const auto& d : config_.cdromDrives) held = held || (d.id == id && !config_.onIde(d));
            if (!held) return id;
        }
        return -1;
    }

    // add a cd-rom drive at the lowest free id; the machine restarts
    void addCdDrive() {
        MachineConfig::CdRomDrive d;
        bool bayTaken = false;
        for (const auto& other : config_.cdromDrives) bayTaken = bayTaken || config_.inBay(other);
        d.internal = profile_.hasCdRom && !bayTaken;
        const bool ide = config_.onIde(d);
        const int id = ide ? 0 : freeScsiId();
        if (id < 0) {
            QMessageBox::warning(this, "HappyMac",
                                 "Each SCSI ID has already been taken. Detach one first, then retry.");
            return;
        }
        d.id = id;
        if (!confirmRestart(ide ? QString("Fit the internal CD-ROM drive.")
                                : QString("Fit an %1 CD-ROM drive at SCSI ID %2.")
                                      .arg(d.internal ? "internal" : "external").arg(id)))
            return;
        config_.cdromDrives.push_back(d);
        saveConfig();
        saveParameterRam();
        applyHardware();
    }

    // card sockets and a bay's cd-rom drive are known once the machine is built
    void addMachineMedia() {
        if (mac_ && (mac_->pcCardSockets() || mac_->bayCdRom())) {
            buildMediaMenu();
            for (QMenu* m : mediaMenu_->findChildren<QMenu*>()) m->setToolTipsVisible(true);
        }
    }

    void buildMediaMenu() {
        mediaMenu_->clear();
        for (FloppySlot& f : floppies_) f.insert = f.eject = f.lock = nullptr;
        detachMenu_ = nullptr;
        cdEjects_.clear();

        // what the menu offers is what the machine has

        // one submenu per kind of drive
        auto* floppy = profile_.internalFloppyDrives > 0 || profile_.hasExternalFloppyPort
                           ? mediaMenu_->addMenu("&Floppy")
                           : nullptr;
        if (floppy) {
            // one drive: its items; more: a submenu each
            std::vector<size_t> drives{0};
            const auto& bays = floppyBaysFor(profile_.kind);
            for (size_t b = 0; b < bays.size() && b < size_t(MachineConfig::kFloppyBays); ++b)
                if (config_.bayKind(int(b)) != FloppyKind::None) drives.push_back(b + 1);
            for (size_t i : drives) {
                QMenu* menu = drives.size() == 1 ? floppy : floppy->addMenu(driveName(i));
                FloppySlot& f = floppies_[i];
                f.create = menu->addAction("&New Floppy Disk...");
                connect(f.create, &QAction::triggered, this, [this, i] { newFloppy(i); });
                f.insert = addRecentMenu(menu, "&Insert Floppy", "&Choose Floppy Image...", "floppy",
                                         [this, i] { chooseFloppy(i); },
                                         [this, i](const QString& path) { insertFloppy(i, path, true); })
                               ->menuAction();
                f.eject = menu->addAction("&Eject Floppy");
                connect(f.eject, &QAction::triggered, this, [this, i] { ejectFloppy(i); });
                menu->addSeparator();
                // the write-protect tab, for the next disk in
                f.lock = menu->addAction("&Read-only (write protected)");
                f.lock->setCheckable(true);
                f.lock->setChecked(false);
                connect(f.lock, &QAction::toggled, this, [this, i](bool on) {
                    floppies_[i].readOnly = on;
                    if (i == 0) config_.floppyReadOnly = on;
                    else config_.floppyBayReadOnly[i - 1] = on;
                    saveConfig();
                    updateActions();
                });
                // triggered is the user's; "no" puts the tick back
                QAction* lock = f.lock;
                connect(lock, &QAction::triggered, this, [this, lock](bool on) {
                    if (!on && !confirmWritableFloppies(this)) lock->setChecked(true);
                });
            }
        }

        // the 190's expansion bay: modules go in and out while running
        if (profile_.expansionBay) {
            auto* bay = mediaMenu_->addMenu("Expansion &Bay");
            auto* group = new QActionGroup(bay);
            const char* names[] = {"&Empty", "&Floppy Drive Module", "&IDE Module...", "&CD-ROM Drive Module"};
            const bool bayCd = mac_ && mac_->bayCdRom();
            for (size_t i = 0; i < (bayCd ? 4u : 3u); ++i) {
                QAction* a = bay->addAction(names[i]);
                a->setCheckable(true);
                group->addAction(a);
                connect(a, &QAction::triggered, this, [this, i] {
                    if (!mac_) return;
                    if (i == 2) { insertBayIdeModule(); return; }
                    mac_->setExpansionBayModule(i);
                    saveBayDisk();
                });
            }
            QAction* bayEject = nullptr;
            if (bayCd) {
                bay->addSeparator();
                addRecentMenu(bay, "I&nsert Disc", "&Choose Disc Image...", "cdrom",
                              [this] { chooseBayCdDisc(); }, [this](const QString& path) { insertBayCdDisc(path); });
                bayEject = bay->addAction("E&ject Disc");
                connect(bayEject, &QAction::triggered, this, [this] {
                    ScsiCdRom* drive = mac_ ? mac_->bayCdRom() : nullptr;
                    if (drive && drive->hasMedium() && !drive->ejectByButton()) {
                        Log::info("ide", "CD-ROM: the machine has locked the drive; the eject button does nothing");
                        releaseByHand([this] { return mac_ ? mac_->bayCdRom() : nullptr; }, "CD-ROM drive");
                    }
                });
            }
            connect(bay, &QMenu::aboutToShow, this, [this, group, bayEject] {
                if (bayEject) bayEject->setEnabled(mac_ && mac_->bayCdRom() && mac_->bayCdRom()->hasMedium());
                const size_t now = mac_ ? mac_->expansionBayModule() : 1;
                const auto actions = group->actions();
                for (int i = 0; i < actions.size(); ++i) {
                    actions[i]->setChecked(size_t(i) == now);
                    actions[i]->setEnabled(mac_ != nullptr);
                }
            });
        }

        // a powerbook's pc card sockets, one menu each
        for (unsigned i = 0; i < (mac_ ? std::min<size_t>(mac_->pcCardSockets(), pcCards_.size()) : 0u); ++i) {
            auto* slot = mediaMenu_->addMenu(QString("PC Card Slot &%1").arg(i + 1));
            addRecentMenu(slot, "&Insert CompactFlash Card", "&Choose Disk Image...", "pccard",
                          [this, i] { choosePcCard(i, PcCardKind::CompactFlash); },
                          [this, i](const QString& path) { insertPcCard(i, path); });
            addRecentMenu(slot, "Insert &SRAM Card", "&Choose Image...", "sramcard",
                          [this, i] { choosePcCard(i, PcCardKind::Sram); },
                          [this, i](const QString& path) { insertPcCard(i, path, PcCardKind::Sram); });
            connect(slot->addAction("Create S&RAM Card..."), &QAction::triggered, this, [this, i] { createSramCard(i); });
            QAction* out = slot->addAction("&Remove Card");
            connect(out, &QAction::triggered, this, [this, i] { removePcCard(i); });
            connect(slot, &QMenu::aboutToShow, this, [this, i, out] {
                out->setEnabled(mac_ && mac_->pcCard(i));
                out->setText(pcCards_[i].path.isEmpty() ? QString("&Remove Card")
                                                        : QString("&Remove %1").arg(QFileInfo(pcCards_[i].path).fileName()));
            });
        }

        // offered when the machine has a scsi bus
        auto* hard = profile_.hasScsi ? mediaMenu_->addMenu("&Hard Disk") : nullptr;
        if (hard) {
        addRecentMenu(hard, "&Attach Hard Disk", "&Choose Disk Image...", "disk",
                      [this] { chooseDisk(); }, [this](const QString& path) { attachDisk(path); });
        // one entry per disk on the bus
        detachMenu_ = hard->addMenu("Detac&h Hard Disk");
        connect(detachMenu_, &QMenu::aboutToShow, this, [this] {
            detachMenu_->clear();
            for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
                if (!disks_[size_t(id)]) continue;
                QAction* a = detachMenu_->addAction(
                    QString("ID %1%2: %3...")
                        .arg(id)
                        .arg(onExternalBus(id) ? " (external)" : "")
                        .arg(shortPath(diskPaths_[size_t(id)])));
                a->setToolTip(diskPaths_[size_t(id)]);
                connect(a, &QAction::triggered, this, [this, id] { detachDisk(id); });
            }
        });
        hard->addSeparator();
        }

        // a cd-rom menu for every machine with a scsi bus
        if (hasScsiBus()) {
            // on an experimental bus the drive says so
            auto* cd = mediaMenu_->addMenu(profile_.hasScsi ? "&CD-ROM"
                                                            : "&CD-ROM (experimental)");
            // one drive: its items; several: a heading each
            for (size_t i = 0; i < cdroms_.size(); ++i) {
                if (cdroms_.size() > 1) {
                    if (i) cd->addSeparator();
                    cd->addSection(cdDriveName(i));
                }
                addRecentMenu(cd, "&Insert Disc", "&Choose Disc Image...", "cdrom",
                              [this, i] { chooseCdDisc(i); },
                              [this, i](const QString& path) { insertCdDisc(i, path, true); });
                QAction* eject = cd->addAction("&Eject Disc");
                connect(eject, &QAction::triggered, this, [this, i] { ejectCdDisc(i); });
                cdEjects_.push_back(eject);
            }
            if (!cdroms_.empty()) cd->addSeparator();
            QAction* add = cd->addAction("&Add CD-ROM Drive...");
            bool bayFree = profile_.ideCdRom();
            for (const auto& d : config_.cdromDrives) bayFree = bayFree && !config_.inBay(d);
            add->setEnabled(bayFree || freeScsiId() >= 0);
            connect(add, &QAction::triggered, this, &MainWindow::addCdDrive);
        }

        // the sound input jack: empty until the user plugs in
        microphoneAction_ = nullptr;
        if (profile_.hasSoundInput) {
            mediaMenu_->addSeparator();
            microphoneAction_ = mediaMenu_->addAction("Plug &Microphone into Sound Input");
            microphoneAction_->setCheckable(true);
            microphoneAction_->setChecked(microphone_.isOpen());
            connect(microphoneAction_, &QAction::toggled, this, [this](bool on) {
                // a codec's jack runs at the codec's rate; the asc's at its own
                const double codecRate = mac_ ? mac_->codecSampleRate() : 0;
                if (on) {
                    const unsigned rate = codecRate > 0 ? unsigned(codecRate + 0.5) : AppleSoundChip::kSampleRate;
                    if (microphone_.open(rate)) {
                        plugCodecMicrophone();
                    } else {
                        // a refused microphone: the tick comes off and the user is told
                        if (microphoneAction_) {
                            QSignalBlocker quiet(microphoneAction_);
                            microphoneAction_->setChecked(false);
                        }
                        QMessageBox::warning(
                            this, "HappyMac",
                            QString("The microphone could not be plugged in. %1")
                                .arg(QString::fromStdString(microphone_.lastError())));
                    }
                } else {
                    microphone_.close();
                    if (mac_) mac_->plugSoundInput(nullptr);
                }
            });
        }
        // a menu shows its items' tooltips only when told to
        for (QMenu* m : mediaMenu_->findChildren<QMenu*>()) m->setToolTipsVisible(true);
        mediaMenu_->setToolTipsVisible(true);
    }

    // the pds card the settings name, fitted before power-on
    void fitPdsCard() {
        const QString chosen = config_.effectivePdsCard();
        if (chosen.isEmpty()) return;
        auto image = RomImage::load(chosen.toStdString());
        if (!image) {
            Log::info("machine", "the LC Ethernet Card's declaration ROM could not be read - "
                                 "the processor-direct slot stays empty");
            return;
        }
        // the twisted-pair card is apple's 08:00:07 (the System ties that prefix to
        // it); the aaui card is not, so an old 08:00:07 one is replaced once
        const bool twistedPair =
            LcEthernetCard::boardId(image->bytes()) == LcEthernetCard::kTwistedPairBoard;
        // beside the board's own port, the card's address is its own
        QString& text = config_.boardEthernet() ? config_.pdsEthernetAddress : config_.ethernetAddress;
        std::array<uint8_t, 6> address{};
        const bool valid = MachineConfig::addressBytes(text, address);
        const bool appleAddress = valid && address[0] == 0x08 && address[1] == 0x00 && address[2] == 0x07;
        if (!valid || (appleAddress && !twistedPair)) {
            const QString old = text;
            text = MachineConfig::newEthernetAddress(twistedPair);
            config_.save();
            MachineConfig::addressBytes(text, address);
            if (valid)
                Log::info("machine", "the LC Ethernet Card's address " + old.toStdString() +
                                     " is replaced by " + text.toStdString() +
                                     ": with an 08:00:07 address the System may take it for the LC Twisted-Pair Card");
        }
        if (mac_->fitPdsCard(image->bytes(), address))
            Log::info("machine", std::string(twistedPair ? "Apple Ethernet LC Twisted-Pair Card"
                                                         : "Apple Macintosh LC Ethernet Card") +
                                     " in the expansion slot, Ethernet address " + text.toStdString());
    }

    // the duo dock the settings name, fitted before power-on
    void fitDock() {
        const QString chosen = config_.effectiveDock();
        if (chosen.isEmpty()) return;
        auto image = RomImage::load(chosen.toStdString());
        if (!image) {
            Log::info("machine", "the Duo Dock's declaration ROM could not be read - "
                                 "the Duo starts on its own");
            return;
        }
        if (!mac_->fitDock(image->bytes(), config_.effectiveDockVramSimm(),
                           config_.effectiveDockFpu()))
            Log::info("machine", "this machine cannot be docked");
    }

    // the colour panel's declaration rom, fitted before power-on
    void fitPanelDeclarationRom() {
        const QString chosen = config_.effectivePanelRom();
        if (!profile_.panelDeclarationRom) return;
        auto image = chosen.isEmpty() ? std::nullopt : RomImage::load(chosen.toStdString());
        if (!image) {
            Log::info("machine", "no colour panel declaration ROM could be read - "
                                 "the panel will show nothing");
            return;
        }
        mac_->fitPanelDeclarationRom(image->bytes());
    }

    // the board's ethernet address and the cable it is on
    void connectEthernet() {
        if (profile_.optionalEthernet) mac_->fitEthernet(config_.ethernetFitted);
        // a comm slot ethernet card counts as the board's
        if (config_.modemCard()) mac_->fitModemEthernet(true);
        else if (profile_.commSlotEthernet) mac_->fitEthernet(config_.commSlotCard());
        if (config_.boardEthernet()) {
            // apple's driver takes only its own prefix; any other replaced once
            std::array<uint8_t, 6> address{};
            const bool valid = config_.ethernetAddressBytes(address);
            const std::array<uint8_t, 3> prefix = mac_->ethernetPrefix();
            const bool apple = valid && std::equal(prefix.begin(), prefix.end(), address.begin());
            if (!apple) {
                const QString old = config_.ethernetAddress;
                char text[9];
                std::snprintf(text, sizeof text, "%02X:%02X:%02X", prefix[0], prefix[1], prefix[2]);
                config_.ethernetAddress = MachineConfig::newEthernetAddressWith(text);
                config_.save();
                config_.ethernetAddressBytes(address);
                if (valid)
                    Log::info("machine", "the built-in Ethernet address " + old.toStdString() +
                                         " is replaced by " + config_.ethernetAddress.toStdString() +
                                         " (since Apple's Ethernet driver works only with an " +
                                         text + " address)");
            }
            mac_->setEthernetAddress(address);
            Log::info("machine", "built-in Ethernet address " + config_.ethernetAddress.toStdString());
        } else if (EtherTalkNbCard* card = mac_->slotEthernetCard()) {
            // an ethertalk nb card's address, made once
            std::array<uint8_t, 6> address{};
            if (!config_.ethernetAddressBytes(address)) {
                config_.ethernetAddress = MachineConfig::newNuBusCardEthernetAddress();
                config_.save();
                config_.ethernetAddressBytes(address);
            }
            if (card->setStationAddress(address))
                Log::info("machine", "EtherTalk NB card in slot $" +
                                         QString::number(card->slot(), 16).toUpper().toStdString() +
                                         ", Ethernet address " + config_.ethernetAddress.toStdString());
        }
        EthernetPort* sonic = mac_->ethernet();
        if (!sonic || config_.ethernetCable == 0) return;
        std::string error;
        cable_ = LoopbackCable::join(config_.ethernetCable, error);
        if (!cable_) {
            Log::info("machine", "the Ethernet port is not connected: " + error);
            return;
        }
        sonic->attachCable(cable_.get());
        Log::info("machine", "Ethernet on cable " + std::to_string(cable_->number()) + ", place " +
                                 std::to_string(cable_->station() + 1) + " of " +
                                 std::to_string(LoopbackCable::kLoopbackStations));
        // a second card's port goes on the same cable, as two cards on one hub
        const std::vector<EthernetPort*> ports = mac_->ethernetPorts();
        for (size_t i = 1; i < ports.size(); ++i) {
            auto more = LoopbackCable::join(config_.ethernetCable, error);
            if (!more) {
                Log::info("machine", "a second Ethernet port is not connected: " + error);
                continue;
            }
            ports[i]->attachCable(more.get());
            Log::info("machine", "a second Ethernet port on cable " + std::to_string(more->number()) +
                                     ", place " + std::to_string(more->station() + 1));
            moreCables_.push_back(std::move(more));
        }
        if (config_.hostNetwork) startRouter(true);
    }

    // the router to this computer's network; one machine on a cable runs it, and
    // another with the setting takes over when that one goes
    void startRouter(bool first) {
        if (router_ || !cable_ || !config_.hostNetwork) return;
        uint32_t network = HostRouter::kDefaultNetwork;
        HostRouter::parseDotted(config_.hostNetworkAddress.toStdString(), network);
        std::string error;
        bool taken = false;
        router_ = HostRouter::start(cable_->number(), network, error, &taken);
        if (router_) {
            Log::info("machine", "cable " + std::to_string(cable_->number()) +
                                     " routed to this computer's network: " + HostRouter::dotted(network) +
                                     "/24, the router " + HostRouter::dotted(network | HostRouter::kRouterHost));
        } else if (taken) {
            if (first) Log::info("machine", "another machine routes cable " + std::to_string(cable_->number()) +
                                                " to this computer's network");
            if (!routerWatch_) {
                routerWatch_ = new QTimer(this);
                connect(routerWatch_, &QTimer::timeout, this, [this] { startRouter(false); });
            }
            routerWatch_->start(kRouterRetryMs);
        } else if (first) {
            Log::info("machine", "the cable is not routed to this computer's network: " + error);
        }
        if (router_ && routerWatch_) routerWatch_->stop();
    }

    // the scsi port on the settings' cable
    void connectScsiCable() {
        if (config_.scsiCable == 0) return;
        ScsiBus* bus = mac_->scsiBusExternal() ? mac_->scsiBusExternal() : mac_->scsiBus();
        if (!bus) return;
        std::string error;
        scsiCable_ = ScsiCable::join(config_.scsiCable, *bus, mac_->machine().scheduler(),
                                     mac_->machine().clock().masterRate(), error);
        if (!scsiCable_) {
            Log::info("machine", "the SCSI port is not connected: " + error);
            return;
        }
        Log::info("machine", "SCSI port on SCSI cable " + std::to_string(scsiCable_->number()) +
                                 ", end " + std::to_string(scsiCable_->end() + 1) + " of " +
                                 std::to_string(ScsiCable::kEnds));
    }

    // the serial ports on the settings' cables; an scc's channel a is the modem port
    void connectSerialCables() {
        Scc* scc = mac_->serialController();
        const SerialPorts ports = serialPortsOf(profile_.kind, !config_.dock.isEmpty());
        for (Scc::Channel c : {Scc::kChannelA, Scc::kChannelB}) {
            const unsigned number = c == Scc::kChannelA ? config_.modemCable : config_.printerCable;
            if (!number || !scc || !(c == Scc::kChannelA ? ports.modem : ports.printer)) continue;
            const std::string port = c == Scc::kChannelA ? "modem" : "printer";
            std::string error;
            serialCables_[c] = SerialCable::join(number, *scc, c, mac_->machine().scheduler(),
                                                 mac_->machine().clock().masterRate(), error);
            Log::info("machine", serialCables_[c]
                                     ? "the " + port + " port on serial cable " + std::to_string(number) + ", end " +
                                           std::to_string(serialCables_[c]->end() + 1) + " of 2"
                                     : "the " + port + " port is not connected: " + error);
        }
    }

    // the settings' slot cards, fitted before power-on; problems said
    void fitSlotCards() {
        closeCardWindows();
        std::vector<NuBusFit> fits;
        const QMap<unsigned, QString> chosen = profile_.nuBusCardSlotCount + profile_.pciSlotCount == 0
                                                   ? QMap<unsigned, QString>()
                                                   : config_.effectiveSlotCards();
        for (auto it = chosen.begin(); it != chosen.end(); ++it) {
            auto image = RomImage::load(it.value().toStdString());
            if (!image) {
                Log::info("machine", "the declaration ROM for the card in slot $" +
                                         QString::number(it.key(), 16).toUpper().toStdString() +
                                         " could not be read. The slot stays empty");
                continue;
            }
            NuBusFit fit;
            fit.slot = it.key();
            fit.declarationRom = image->bytes();
            // a pci graphics card's memory and monitor: the machine's own where it has no other video
            if (profile_.pciSlotCount && !profile_.videoOnLogicBoard) {
                fit.monitor = config_.effectiveMonitor();
                fit.vramSimms = config_.effectiveVideoRam() > profile_.videoRamSizes[0];
            }
            fits.push_back(std::move(fit));
        }
        if (const unsigned slot = config_.effectiveDisplayCardSlot()) {
            NuBusFit fit;
            fit.slot = slot;
            fit.displayWidth = config_.displayCardWidth;
            fit.displayHeight = config_.displayCardHeight;
            fits.push_back(std::move(fit));
        } else if (config_.displayCard) {
            Log::info("machine", "the HappyMac Display Card (experimental) needs a free NuBus "
                                 "slot, and this machine has none - it is not fitted");
        }
        if (const QString rom = config_.effectiveVramCard(); !rom.isEmpty()) {
            NuBusFit fit;
            fit.slot = 0xE;
            fit.monitor = config_.effectiveVramCardMonitor();
            fit.vramSimms = config_.vramCardSimms;
            auto image = RomImage::load(rom.toStdString());
            if (image) fit.declarationRom = image->bytes();
            if (image && happymac::NuBusCard("probe", fit.slot, fit.declarationRom).boardId() == happymac::HpvCard::kBoardId)
                fits.push_back(std::move(fit));
            else
                Log::info("machine", "the file chosen for the VRAM expansion card is not its declaration "
                                     "ROM. The card is not fitted");
        }
        for (unsigned slot : mac_->fitSlotCards(fits))
            Log::info("machine", "this machine cannot take a card in slot " +
                                     (profile_.pciSlotCount ? MachineConfig::pciSlotName(slot)
                                                            : "$" + QString::number(slot, 16).toUpper())
                                         .toStdString());
        openCardWindows();
    }

    // a window for each card with a screen of its own
    void openCardWindows() {
        for (size_t i = 0; i < mac_->slotCardCount(); ++i) {
            if (mac_->displaySlotCard() && mac_->slotCardSlot(i) == mac_->displaySlotCard())
                continue;  // the main window
            const bool external = profile_.nuBusCardSlotCount == 0;
            const Monitor* monitor = config_.effectiveMonitor();
            const QString title =
                mac_->slotCardName(i) ? QString("%1 - %2").arg(config_.name, mac_->slotCardName(i))
                : external ? QString("%1 - External display (%2)")
                               .arg(config_.name,
                                    monitor ? QString::fromLatin1(monitor->name) : QString("no monitor"))
                         : QString("%1 - %2, NuBus slot $%3")
                               .arg(config_.name,
                                    mac_->slotCardIsDisplayCard(i)
                                        ? QString("HappyMac Display Card (experimental)")
                                        : QString("Macintosh II Video Card"),
                                    QString::number(mac_->slotCardSlot(i), 16).toUpper());
            const QSize size =
                profile_.pciSlotCount ? QSize()
                : mac_->slotCardName(i) ? QSize(int(config_.effectiveVramCardMonitor()->width),
                                              int(config_.effectiveVramCardMonitor()->height))
                : external && monitor ? QSize(int(monitor->width), int(monitor->height))
                : mac_->slotCardIsDisplayCard(i)
                    ? QSize(int(happymac::HappyMacDisplayCard::clampSide(config_.displayCardWidth)),
                            int(happymac::HappyMacDisplayCard::clampSide(config_.displayCardHeight)))
                    : QSize();
            auto* w = new CardWindow(this, title, mac_->slotCardSlot(i), size,
                                     [this] { screen_->setCaptured(true); });
            w->show();
            // beside the machine's window, once sized
            QTimer::singleShot(0, w, [this, w] {
                const QRect room = screen() ? screen()->availableGeometry() : QRect();
                const QSize size = w->frameGeometry().size();
                QPoint at = frameGeometry().topRight() + QPoint(8, 0);
                if (!room.isNull() && at.x() + size.width() > room.right()) {
                    at = frameGeometry().topLeft() - QPoint(size.width() + 8, 0);
                    if (at.x() < room.left())
                        at.setX(std::max(room.left(), room.right() - size.width()));
                }
                w->move(at);
            });
            cardWindows_.push_back(w);
            const std::string slot = QString::number(w->slot(), 16).toUpper().toStdString();
            Log::info("machine", profile_.televisionOutput && w->slot() == 0
                                     ? std::string("a television is on the video output")
                                 : profile_.pciSlotCount
                                     ? "a graphics card is fitted in PCI slot " +
                                           MachineConfig::pciSlotName(w->slot()).toStdString()
                                 : external
                                     ? w->slot() ? "the external monitor is on the video controller in slot $" + slot
                                                 : std::string("the external monitor is connected")
                                     : "a Macintosh II Video Card is fitted in slot $" + slot);
        }
    }
    void closeCardWindows() {
        for (CardWindow* w : cardWindows_) {
            w->close();
            w->deleteLater();
        }
        cardWindows_.clear();
    }
    void refreshCardWindows() {
        for (size_t i = 0; i < cardWindows_.size() && mac_; ++i)
            cardWindows_[i]->refresh(mac_->slotCardDisplay(i));
    }

    void buildMachine() {
        // the memory: the model's sizes, or anything with the override
        const size_t kRam = config_.effectiveRam();
        // a macintosh ii needs its video card: the slot $9 rom from settings
        std::vector<uint8_t> card;
        unsigned cardSlot = 0x9;
        // the display card as the only screen replaces slot $9's card
        const bool cardReplacesSlot9 = config_.displayCardIsScreen() && config_.videoCardInSlot9();
        if (cardReplacesSlot9) {
            Log::info("machine", "the HappyMac Display Card (experimental) is the screen - "
                                 "the video card in slot $9 is left out");
        } else if (!profile_.videoOnLogicBoard || profile_.videoRomOnLogicBoard ||
            profile_.powerManagerRom || profile_.egretRom) {
            const QString path = config_.declarationRomPath();
            if (path.isEmpty()) {
                Log::info("machine",
                          profile_.powerManagerRom
                              ? "no Power Manager microcode chosen - the machine "
                                "cannot power on"
                          : profile_.egretRom
                              ? "no Egret firmware chosen, the machine cannot power on"
                              : "no video card ROM chosen, the machine may not show any picture.");
            } else if (auto image = RomImage::load(path.toStdString())) {
                card = image->bytes();
            } else {
                Log::info("machine",
                          profile_.powerManagerRom
                              ? "the Power Manager microcode could not be read - "
                                "the machine cannot power on"
                          : profile_.egretRom
                              ? "the Egret firmware could not be read, the machine cannot power on, ensure you are using an appropriate ROM image."
                              : "no declaration ROM for the video card, the machine may not show any picture.");
            }
        }
        // what listens to the old machine goes before it does
        scsiCable_.reset();
        nubHost_.reset();
        for (auto& c : serialCables_) c.reset();
        // an experimental amount may fail here, and says so
        try {
            mac_ = createMachine(profile_.kind, *rom_, kRam, experimental_,
                                 std::move(card), cardSlot, config_.effectiveVideoRam());
            retiredDisks_.clear();  // the machine that could reach them is gone
        } catch (const std::bad_alloc&) {
            mac_.reset();
            sentKeys_.clear();
            forgetControlClick();
            Log::info("machine", "could not allocate " +
                                     ramLabel(kRam).toStdString() + " of RAM");
            QMessageBox::warning(this, "HappyMac",
                                 QString("Not enough memory! (machine requires %1 for this machine). Lower the amount in Machine > Settings... > Experimental.")
                                     .arg(ramLabel(kRam)));
            return;
        }
        totalInstructions_ = 0;
        stopLimitReached_ = false;
        if (!mac_) {
            Log::info("machine", std::string("no implementation for ") +
                                     profile_.name);
            return;
        }
        // the portable sleeps until a key is pressed (GMFH ch. 2)
        if (profile_.powerManagerRom)
            Log::info("machine", "the Portable is asleep - press a key to "
                                 "wake it (it has no power switch)");
        // each disk on its bus; ids are shared
        if (mac_->scsiBus())
            for (int id = 0; id < MachineConfig::kScsiIds; ++id)
                if (auto& d = disks_[size_t(id)]) {
                    ScsiBus* bus = onExternalBus(id) ? mac_->scsiBusExternal() : mac_->scsiBus();
                    // power comes on with the machine's
                    d->setInstantReady(config_.instantDisks);
                    d->poweredOnAt(bus->seconds());
                    bus->attach(d.get());
                    if (!onExternalBus(id)) mac_->scsiDiskAttached(*d);
                }
        // the internal ide drive, fitted from its image before power-on
        ideSavedWrites_ = 0;
        idePath_.clear();
        if (profile_.internalIdeDrive && !config_.ideDisk.isEmpty()) {
            std::string why;
            if (auto image = whileShowing(this, busyText("Loading", config_.ideDisk), [&] {
                    return DiskImage::load(config_.ideDisk.toStdString(), &why);
                })) {
                ideFormat_ = image->format();
                const size_t blocks = image->blockCount();
                mac_->fitIdeDisk(image->take());
                idePath_ = config_.ideDisk;
                Log::info("ide", "Fitted " + QFileInfo(config_.ideDisk).fileName().toStdString() +
                                     ", " + std::to_string(blocks) + " blocks, in the IDE drive");
            } else {
                Log::info("ide", "Could not fit " + QFileInfo(config_.ideDisk).fileName().toStdString() +
                                     " - " + why);
                QMessageBox::warning(this, "HappyMac",
                                     QString("%1 could not be put in the IDE drive: %2.")
                                         .arg(shortPath(config_.ideDisk), QString::fromStdString(why)));
            }
        }
        refitPcCards();
        // a bay drive on the internal bus; external on the external one
        if (mac_->scsiBus())
            for (size_t i = 0; i < cdroms_.size(); ++i) {
                ScsiCdRom& drive = *cdroms_[i];
                if (auto* ide = dynamic_cast<AtapiCdRom*>(&drive)) {
                    drive.reset();
                    mac_->attachIdeCdRom(*ide);
                    continue;
                }
                drive.attachClock(mac_->machine().scheduler(), mac_->machine().clock().masterRate());
                drive.reset();
                const bool external = !config_.inBay(config_.cdromDrives[i]) && mac_->scsiBusExternal();
                (external ? mac_->scsiBusExternal() : mac_->scsiBus())->attach(&drive);
            }
        // the drive keeps its written disk across a reset; extra drives fitted
        for (int b = 0; b < MachineConfig::kFloppyBays; ++b)
            mac_->fitFloppyBay(unsigned(b), config_.bayKind(b));
        for (size_t i = 0; i < floppies_.size(); ++i) {
            FloppyDrive* drive = driveAt(i);
            FloppySlot& f = floppies_[i];
            if (!drive) continue;
            if (f.gcr) drive->insert(GcrDisk(*f.gcr), f.readOnly);
            else if (f.mfm) drive->insert(MfmDisk(*f.mfm), f.readOnly);
            else if (f.twiggy) drive->insert(TwiggyDisk(*f.twiggy), f.readOnly);
        }
        loadParameterRam();
        applyStartupDevice();
        setClockFromHost();
        // the dock first, then the monitor, then the card windows
        fitDock();
        // the display card as the only screen: no monitor on built-in video
        if (config_.displayCardIsScreen()) mac_->connectMonitor(kMonitorNone);
        else if (const Monitor* m = config_.effectiveMonitor()) mac_->connectMonitor(*m);
        if (profile_.videoCardOption) mac_->fitVideoCard(config_.videoCard);
        const bool avCard = profile_.avCardOption() && config_.avCard;
        if (avCard) mac_->fitAvCard();
        connectVideoInput();
        mac_->connectTelevision(profile_.televisionOutput && config_.television);
        mac_->showSlotCardAsDisplay(config_.displayCardIsScreen() ? config_.effectiveDisplayCardSlot() : 0);
        fitSlotCards();
        fitPdsCard();
        fitPanelDeclarationRom();
        connectEthernet();
        connectScsiCable();
        connectSerialCables();
        connectDebugger();
        mac_->fitFpuCard(config_.fpuCard);
        mac_->fitParityOption(profile_.parityOption && config_.parity);
        mac_->fitCacheSimm(profile_.cacheSimmOption && config_.cacheSimm);
        mac_->fitPagedMmu(profile_.pagedMmuOption && config_.pagedMmu);
        mac_->fitMc68Lc040(profile_.lc040Option && config_.lc040);
        mac_->setBrightnessSlider(uint8_t(config_.brightness));
        mac_->setPowerAdapter(config_.powerAdapter);
        mac_->plugHeadphones(hasHeadphoneJack(profile_.kind) && config_.headphones);
        mac_->connectScsiDiskAdapter(config_.scsiDiskAdapter);
        mac_->powerOn();
        // a supply that waits for its switch: the key held until it answers
        supplyWasOn_ = mac_->supplyOn();
        powerKeyHeld_ = !supplyWasOn_;
        if (powerKeyHeld_) mac_->powerKey(true);
        powerKeyUntil_ = mac_->machine().scheduler().now() +
            Tick(double(mac_->machine().clock().masterRate()) * MachineHost::kPowerKeyHoldSeconds);
        openSpeaker();
        // from the machine built, not a name
        cpuTick_ = mac_->machine().clock().ticksPerCycle(mac_->cpuClock());
        processorPace_ = ProcessorPace(
            cpuTick_, config_.effectiveProcessorMultiplier(),
            Tick(double(mac_->machine().clock().masterRate()) * ProcessorPace::kIoWindowSeconds));
        if (fasterAction_) {
            const QSignalBlocker quiet(fasterAction_);
            fasterAction_->setChecked(config_.fasterProcessor);
        }
        mac_->setEstimatedTiming(experimental_.estimatedTiming);
        if (estimatedAction_) {
            const QSignalBlocker quiet(estimatedAction_);
            estimatedAction_->setChecked(experimental_.estimatedTiming);
            estimatedAction_->setVisible(offersEstimatedTiming(profile_));
        }
        useBlocks(config_.translatedBlocks);
        screen_->clear();
        overlayWasActive_ = true;
        frameAtLastReport_ = 0;

        char detail[192];
        std::snprintf(detail, sizeof detail,
                      "%s, %zu KB RAM, power on at PC $%06X",
                      profile_.name, kRam / 1024, unsigned(mac_->processorPc()));
        Log::info("machine", detail);

        std::snprintf(detail, sizeof detail,
                      "Master clock %llu Hz; CPU %llu Hz, video dot clock %llu Hz",
                      static_cast<unsigned long long>(
                          mac_->machine().clock().masterRate()),
                      static_cast<unsigned long long>(MacintoshPlus::kCpuClock),
                      static_cast<unsigned long long>(MacintoshPlus::kDotClock));
        Log::debug("clock", detail);

        // the screen and sound buffers, where the machine has them
        if (mac_->video() != nullptr && mac_->sound() != nullptr) {
            std::snprintf(detail, sizeof detail,
                          "Screen buffers at $%06X and $%06X, sound at $%06X",
                          mac_->video()->mainScreenBase(),
                          mac_->video()->alternateScreenBase(),
                          mac_->sound()->mainSoundBase());
        } else {
            const DisplayFrame frame = mac_->display();
            if (frame.valid())
                std::snprintf(detail, sizeof detail,
                              "Display %u by %u, %u bit(s) per pixel, %u "
                              "byte(s) per line",
                              frame.width, frame.height, frame.bitsPerPixel,
                              frame.bytesPerLine);
            else
                std::snprintf(detail, sizeof detail,
                              "No display: nothing in the slots, or a mode "
                              "that cannot be read out");
        }
        Log::debug("video", detail);
    }

    // the menu item asks first
    void resetRequested() {
        if (!confirmRestart("Restart the machine.")) return;
        resetMachine();
    }

    void resetMachine() {
        if (!rom_) return;
        // keep the written surfaces
        keepFloppySurfaces();
        // disks and pram survive the rebuild
        saveFloppiesIfWritten();
        saveDiskIfWritten();
        saveParameterRam();
        Log::info("machine", "Reset");
        // reset switches on a machine that switched itself off
        const bool wasRunning = timer_.isActive() || poweredOff_;
        poweredOff_ = false;
        screen_->setCaptured(false);
        stop();
        buildMachine();
        if (wasRunning) run();
        else updateActions();
    }

    void run() {
        if (!mac_) return;
        // switching on is a cold start: the board built again
        if (poweredOff_) {
            Log::info("machine", "Power on");
            resetMachine();
        }
        if (!timer_.isActive()) Log::info("machine", "Running");
        // time stopped is not machine time
        paceOriginTicks_ = mac_->machine().scheduler().now();
        pace_.start();
        speedTimer_.invalidate();
        stopping_ = Stopping::None;
        timer_.start();
        emulation_->setRunning(true);
        updateActions();
    }

    void stop() {
        if (timer_.isActive()) Log::info("machine", "Stopped");
        // the lock is held: no slice is under way, and none follows
        emulation_->setRunning(false);
        timer_.stop();
        updateActions();
    }

public:
    ~MainWindow() override { emulation_->quit(); }

    // the settings window's OK with a change made to the current settings
    void applySettingsChange(const std::function<void(MachineConfig&)>& change) {
        const MachineConfig before = config_;
        MachineConfig after = config_;
        change(after);
        applySettings(before, after, false);
    }
    const MachineConfig& settings() const { return config_; }
    // the menu's Reset without its question, for an instrument
    void resetWithoutAsking() { resetMachine(); }

protected:
    void closeEvent(QCloseEvent* event) override {
        // nothing more runs once the disks are written back
        emulation_->setRunning(false);
        timer_.stop();
        // last chance: write back disks and pram
        saveFloppiesIfWritten();
        saveDiskIfWritten();
        saveParameterRam();
        QMainWindow::closeEvent(event);
    }

private:
    // how far behind before the pacing clock gives up the time
    static Tick behindLimit(Tick masterRate) { return masterRate / 2; }

    // run until the video generator ends a frame, or until machine time
    // reaches until: a machine whose video is off has no frames
    unsigned long long runOneFrame(Tick until) {
        // the pointer input that arrived since the last frame, in order
        [[maybe_unused]] int sentX = 0, sentY = 0;  // for the mouse log
        for (const PointerQueue::Packet& p : pointer_.take()) {
            if (p.button) mac_->setMouseButton(p.down);
            else { mac_->moveMouse(p.dx, p.dy); sentX += p.dx; sentY += p.dy; }
        }
        stepControlClick();
        // a stopped or reset-held processor lets time pass
        const unsigned long long ran = mac_->runFrame(
            processorPace_, cpuTick_ * 64, until,
            [](void* self, bool on) {
                return static_cast<MainWindow*>(self)->supplyWentOff(on);
            },
            this);
        static const bool logging = !developerText("HAPPYMAC_MOUSE_LOG").isEmpty();
        if (logging) {
            int px = 0, py = 0;
            unsigned long long reports = 0;
            mac_->mouseTravel(px, py, reports);
            // low memory as the processor sees it: a copyback line first
            auto lowByte = [&](Address p) -> unsigned {
                M68000& cpu = mac_->cpu();
                if (cpu.mmu040()) {
                    const auto& set = cpu.dataCache040().sets[(p >> 4) & 63u];
                    for (const auto& line : set)
                        if (line.valid && line.tag == (p >> 10))
                            return (line.data[(p >> 2) & 3u] >> (8u * (3u - (p & 3u)))) & 0xFFu;
                }
                return mac_->ram().data()[p];
            };
            const int rawV = int(int16_t((lowByte(0x82C) << 8) | lowByte(0x82D)));
            const int rawH = int(int16_t((lowByte(0x82E) << 8) | lowByte(0x82F)));
            mouseLog("F sent %d %d pending %d %d reports %llu raw %d %d frame %llu steps %llu",
                     sentX, sentY, px, py, reports, rawH, rawV, mac_->frameCount(), ran);
        }
        return ran;
    }

    // the emulation thread's slice, under the lock; false when ahead of time
    bool emulateSlice() {
        if (!mac_) return false;
        // the last slice's sound goes to the host now, silence given late too
        if (AppleSoundChip* asc = mac_->soundChip()) asc->catchUp();
        speaker_.flush();
        microphone_.poll();
        auto& scheduler = mac_->machine().scheduler();

        // pace against the host clock; capped catch-up
        const Tick masterRate =
            static_cast<Tick>(mac_->machine().clock().masterRate());
        // turbo has no due time
        const Tick due = config_.turbo
            ? std::numeric_limits<Tick>::max()
            : paceOriginTicks_ +
                  masterRate * static_cast<Tick>(pace_.elapsed()) / 1000;
        if (scheduler.now() >= due) return false;

        // a slice bounded in host time, and ended when the window wants in
        // the cap is machine time, not frames
        unsigned long long steps = 0;
        const Tick sliceEnd = config_.turbo
            ? std::numeric_limits<Tick>::max()
            : scheduler.now() + masterRate / 2;
        QElapsedTimer inSlice;
        inSlice.start();
        while (scheduler.now() < due && scheduler.now() < sliceEnd) {
            // at most half a second of machine time a call, turbo too
            const Tick until = std::min({due, sliceEnd, scheduler.now() + masterRate / 2});
            const Tick before = scheduler.now();
            steps += runOneFrame(until);
            // instructions that took no time: a defect in the model, said once
            if (scheduler.now() == before && !mac_->processorHalted() && !supplyWentOff()) {
                if (!reportedStall_) {
                    reportedStall_ = true;
                    char detail[96];
                    std::snprintf(detail, sizeof detail,
                                  "Machine time stopped passing at PC $%08X; please report this",
                                  unsigned(mac_->processorPc()));
                    Log::info("machine", detail);
                }
                break;
            }
            if (mac_->processorHalted()) break;
            if (supplyWentOff()) break;
            if (inSlice.elapsed() >= kSliceMs) break;
            if (MachineLock::instance().guiWaiting()) break;
        }
        if (!config_.turbo && scheduler.now() + behindLimit(masterRate) < due) {
            // half a second behind: give the time up
            paceOriginTicks_ = scheduler.now();
            pace_.restart();
        }
        instructionsThisSecond_ += steps;
        totalInstructions_ += steps;
        stepsSinceFollowed_ += steps;

        // reasons to stop here; the window says why when it next follows
        if (supplyWentOff()) {
            stopping_ = Stopping::SwitchedOff;
        } else if (mac_->processorHalted()) {
            stopping_ = Stopping::Halted;
        } else if (config_.stopAfterInstructions && !stopLimitReached_ &&
                   totalInstructions_ >= config_.stopAfterInstructions) {
            // extra > stop after: checked each frame
            stopLimitReached_ = true;
            stopping_ = Stopping::Limit;
        }
        if (stopping_ != Stopping::None) emulation_->setRunning(false);
        return true;
    }

    // the window follows the machine: the screen, the menus, the status bar
    void followMachine() {
        if (!mac_) return;
        auto& scheduler = mac_->machine().scheduler();
        const unsigned long long steps = std::exchange(stepsSinceFollowed_, 0);
        const Stopping stopping = std::exchange(stopping_, Stopping::None);
        // the system can eject a disk itself: the menu follows
        for (size_t i = 0; i < floppies_.size(); ++i) {
            FloppyDrive* drive = driveAt(i);
            FloppySlot& f = floppies_[i];
            const bool inserted = drive && drive->diskInserted();
            if (inserted == f.wasInserted) continue;
            f.wasInserted = inserted;
            if (!inserted && drive) {
                // written back, as for an eject from the menu
                Log::info("floppy", "Ejected by the machine from the " +
                                        driveName(i).toLower().toStdString());
                releaseFloppy(i);
                rememberFloppy(i, QString());
            }
            updateActions();
        }

        // the machine switched its own supply off
        if (stopping == Stopping::SwitchedOff) {
            switchedOff();
            return;
        }

        // drawn when a frame has ended since last time
        if (mac_->frameCount() != frameAtLastDraw_) {
            frameAtLastDraw_ = mac_->frameCount();
            screen_->refresh(mac_->display());
            refreshCardWindows();
        }

        if (stopping == Stopping::Limit) {
            stop();
            Log::info("machine", "Stopped after " + std::to_string(totalInstructions_) +
                                     " instructions (Extra > Stop after)");
        }

        // the speed measured over a whole second
        if (!speedTimer_.isValid()) {
            speedTimer_.start();
            ticksAtLastReport_ = scheduler.now();
        }
        if (speedTimer_.elapsed() >= 1000) {
            QTimer::singleShot(0, this, [this] { checkVideoInput(); });
            const double wall = double(speedTimer_.elapsed()) / 1000.0;
            const double perSecond = double(instructionsThisSecond_) / wall;
            const double machineSeconds =
                double(scheduler.now() - ticksAtLastReport_) /
                double(mac_->machine().clock().masterRate());
            const double fps =
                double(mac_->frameCount() - frameAtLastSpeedReport_) /
                wall;
            frameAtLastSpeedReport_ = mac_->frameCount();
            updateSoundStatus();
            // the instruction rate to the log, averaged over kRateReportSeconds
            rateSum_ += perSecond;
            if (++rateSeconds_ >= kRateReportSeconds) {
                Log::info("machine", "Running " +
                                         formatRate(rateSum_ / double(rateSeconds_)).toStdString());
                rateSum_ = 0;
                rateSeconds_ = 0;
            }
            // "47.7 fps - 0.72x", or "fps - x @ Nx speed" with the faster processor
            if (processorPace_.multiplier() > 1)
                speedStatus_->setText(
                    QString(config_.turbo ? "%1 fps - %2 @ %3x speed (Turbo)"
                                          : "%1 fps - %2 @ %3x speed")
                        .arg(fps, 0, 'f', 1)
                        .arg(machineSeconds / wall, 0, 'f', 2)
                        .arg(processorPace_.multiplier()));
            else
                speedStatus_->setText(
                    QString(config_.turbo ? "%1 fps - %2x (Turbo)" : "%1 fps - %2x")
                        .arg(fps, 0, 'f', 1)
                        .arg(machineSeconds / wall, 0, 'f', 2));
            // HAPPYMAC_SPEED_LOG=FILE: the same line each second
            static const QString speedLog = developerText("HAPPYMAC_SPEED_LOG");
            if (!speedLog.isEmpty()) {
                QFile f(speedLog);
                if (f.open(QIODevice::Append | QIODevice::Text))
                    f.write((speedStatus_->text() + "\n").toUtf8());
            }
            instructionsThisSecond_ = 0;
            ticksAtLastReport_ = scheduler.now();
            speedTimer_.restart();
        }

        // the overlay changing is worth one line
        const bool overlay =
            mac_->machine().decoder().mode() == MapMode::Overlay;
        if (overlay != overlayWasActive_) {
            overlayWasActive_ = overlay;
            Log::info("machine", overlay ? "Address map: ROM overlay"
                                         : "Address map: normal, overlay cleared");
        }

        // per-frame output is throttled
        static Log::Throttle progress;
        if (Log::debugEnabled() && progress.ready(1000)) {
            char detail[192];
            std::snprintf(detail, sizeof detail,
                          "PC $%06X, %llu frames (%llu since last report), "
                          "%llu instructions since the window last looked",
                          unsigned(mac_->processorPc()), mac_->frameCount(),
                          mac_->frameCount() - frameAtLastReport_, steps);
            frameAtLastReport_ = mac_->frameCount();
            Log::debug("machine", detail);
        }

        // a halted processor is stopped, as on hardware
        if (mac_->processorHalted()) {
            char detail[256];
            const std::string why = mac_->stopReason();
            if (why.empty())
                std::snprintf(detail, sizeof detail, "Halted by a double bus fault at PC $%06X",
                              unsigned(mac_->processorPc()));
            else
                std::snprintf(detail, sizeof detail, "Stopped at PC $%08X: %s",
                              unsigned(mac_->processorPc()), why.c_str());
            Log::info("machine", detail);
            stop();
            // a stuck machine must not keep the pointer
            screen_->setCaptured(false);
            updateInputStatus();
        } else if (mac_->m68k() && mac_->m68k()->stopped()) {
            Log::debug("machine", "Processor is stopped, waiting for an interrupt");
        }
    }

    // whether the supply has gone from on to off
    bool supplyWentOff() { return supplyWentOff(mac_->supplyOn()); }
    bool supplyWentOff(bool on) {
        // a menu press is let go after a person's press
        if (powerButtonUntil_ && mac_->machine().scheduler().now() >= powerButtonUntil_) {
            powerButtonUntil_ = 0;
            mac_->powerKey(false);
        }
        if (!sentKeys_.empty() && mac_->machine().scheduler().now() >= sentKeysUntil_) {
            for (auto k = sentKeys_.rbegin(); k != sentKeys_.rend(); ++k) mac_->key(*k, false);
            sentKeys_.clear();
        }
        if (frontPanelUntil_ && mac_->machine().scheduler().now() >= frontPanelUntil_) {
            frontPanelUntil_ = 0;
            mac_->frontPanelButton(frontPanelPressed_, false);
        }
        // let go once the supply answers or a second passes
        if (powerKeyHeld_ && (on || mac_->machine().scheduler().now() >= powerKeyUntil_)) {
            powerKeyHeld_ = false;
            mac_->powerKey(false);
        }
        // the duo's rear button may drop the supply; waited on as at power-on
        if (frontPanelUntil_ && !on) supplyWasOn_ = false;
        if (on) supplyWasOn_ = true;
        return supplyWasOn_ && !on && !mac_->asleep();
    }

    // the supply is off: save what it wrote, darken the screen
    void switchedOff() {
        saveFloppiesIfWritten();
        saveDiskIfWritten();
        saveParameterRam();
        Log::info("machine", "The machine switched its power off");
        poweredOff_ = true;
        stop();
        screen_->clear(ScreenWidget::Notice::PoweredOff);
        for (CardWindow* w : cardWindows_) w->off();
        screen_->setCaptured(false);
        updateInputStatus();
        speedStatus_->setText("Off");
        // close the window on shut down, queued
        if (config_.closeOnShutDown)
            QMetaObject::invokeMethod(this, &QWidget::close, Qt::QueuedConnection);
    }

    // "5.2M instructions/s"
    static QString formatRate(double perSecond) {
        if (perSecond >= 1e6)
            return QString("%1M instructions/s")
                .arg(perSecond / 1e6, 0, 'f', perSecond >= 1e7 ? 0 : 1);
        if (perSecond >= 1e3)
            return QString("%1K instructions/s").arg(perSecond / 1e3, 0, 'f', 0);
        return QString("%1 instructions/s").arg(perSecond, 0, 'f', 0);
    }

    ScreenWidget* screen_ = nullptr;
    std::vector<CardWindow*> cardWindows_;
    happymac::ColourBars ntscBars_{true}, palBars_{false};
    // a picture, movie or camera on the video input; hostVideo_ is it when it can fail
    std::unique_ptr<happymac::VideoSource> videoSource_;
    happymac::HostVideo* hostVideo_ = nullptr;
    QString videoSourceName_;
    QAction* showCardsAction_ = nullptr;
    QLabel* inputStatus_ = nullptr;
    // which halt ending shows, or -1 while running
    int haltEnding_ = -1;
    QLabel* speedStatus_ = nullptr;
    // what the log was last told about sound and speed
    static constexpr qint64 kDroppedReportMs = 10000;
    static constexpr unsigned kRateReportSeconds = 30;
    std::string loggedSoundState_;
    unsigned long long droppedAtLastReport_ = 0;
    QElapsedTimer droppedReportTimer_;
    double rateSum_ = 0;
    unsigned rateSeconds_ = 0;
    QElapsedTimer speedTimer_;
    unsigned long long instructionsThisSecond_ = 0;
    QAction* runAction_ = nullptr;
    QAction* stopAction_ = nullptr;
    QAction* resetAction_ = nullptr;
    // where the pacing clock was last synchronised
    QElapsedTimer pace_;
    Tick paceOriginTicks_ = 0;
    Tick ticksAtLastReport_ = 0;
    unsigned long long frameAtLastSpeedReport_ = 0;
    QMenu* detachMenu_ = nullptr;
    QTimer timer_;
    std::optional<RomImage> rom_;
    // the ethernet cable's end; outlives the sonic
    std::unique_ptr<LoopbackCable> cable_;
    std::vector<std::unique_ptr<LoopbackCable>> moreCables_;
    std::unique_ptr<HostRouter> router_;
    QTimer* routerWatch_ = nullptr;
    // how often a machine looks for a router gone from its cable
    static constexpr int kRouterRetryMs = 3000;
    std::unique_ptr<MachineHost> mac_;
    // the debugger host on its modem port; goes before the machine
    std::unique_ptr<NubHost> nubHost_;
    // which keys the machine believes are down
    std::vector<uint8_t> heldKeys_;
    // whether the machine's caps lock is down
    bool capsLockDown_ = false;
    Speaker speaker_;
    QAction* muteAction_ = nullptr;
    Microphone microphone_;
    QAction* microphoneAction_ = nullptr;
    // disks outlive the machine: a reset does not unplug them
    std::array<std::unique_ptr<ScsiDisk>, MachineConfig::kScsiIds> disks_;
    // the ide image, its container, and the last write count saved
    QString idePath_;
    DiskImage::Format ideFormat_ = DiskImage::Format::Raw;
    unsigned long long ideSavedWrites_ = 0;
    // the bay ide module's image, container, and write count
    static constexpr size_t kBayCdModule = 3;  ///< the machine host's order of modules
    QString bayPath_;
    DiskImage::Format bayFormat_ = DiskImage::Format::Raw;
    unsigned long long baySavedWrites_ = 0;
    // the cards in the pc card sockets
    struct PcCardFile {
        QString path;
        DiskImage::Format format = DiskImage::Format::Raw;
        unsigned long long savedWrites = 0;
        PcCardKind kind = PcCardKind::CompactFlash;
    };
    std::array<PcCardFile, 2> pcCards_;
    // drives detached while running, kept until the machine is gone
    std::vector<std::unique_ptr<ScsiDisk>> retiredDisks_;
    // the scsi port's cable; lets go before the bus
    std::unique_ptr<ScsiCable> scsiCable_;
    std::array<std::unique_ptr<SerialCable>, 2> serialCables_;   // by scc channel
    // the cd-rom drives, one each of the settings'; they outlive resets
    std::vector<std::unique_ptr<ScsiCdRom>> cdroms_;
    std::unique_ptr<CdBayAudio> cdBay_;
    std::vector<QAction*> cdEjects_;  // eject disc, a drive each
    // the view menu's scale items
    std::vector<QAction*> scaleActions_;
    QAction* nearestAction_ = nullptr;
    QAction* linearAction_ = nullptr;
    QAction* fullScreenAction_ = nullptr;
    double windowedScale_ = 1.0;
    bool fittedOnShow_ = false;
    MachineProfile profile_ = profileFor(MachineKind::MacintoshPlus);
    // off until the settings say otherwise
    Experimental experimental_;
    QMenu* mediaMenu_ = nullptr;
    QMenu* toolsMenu_ = nullptr;
    QAction* turboAction_ = nullptr;
    QAction* fasterAction_ = nullptr;
    QAction* estimatedAction_ = nullptr;
    QAction* jitAction_ = nullptr;
    // the screen's pointer input, for the emulation thread
    PointerQueue pointer_;
    // this machine: its folder and its settings
    MachineConfig config_;
    QPointer<ConsoleWindow> console_;
    unsigned long long totalInstructions_ = 0;
    bool stopLimitReached_ = false;
    // the machine switched itself off and is not on again
    bool poweredOff_ = false;
    // the supply has been on since the board was built
    bool supplyWasOn_ = false;
    // the power key is held for a supply that waits for it
    bool powerKeyHeld_ = false;
    Tick powerKeyUntil_ = 0;
    Tick powerButtonUntil_ = 0;
    QMenu* frontPanelMenu_ = nullptr;
    // the send keys menu's press: how long, and what is down
    static constexpr double kSentKeySeconds = 0.15;
    QMenu* sendKeysMenu_ = nullptr;
    std::vector<uint8_t> sentKeys_;
    Tick sentKeysUntil_ = 0;
    // the right button's control-click: presses to make, and the step of the one under way
    static constexpr uint8_t kControlCode = 0x36 << 1 | 1;
    static constexpr double kControlClickSeconds = 0.05;
    unsigned controlClicks_ = 0, controlClickStep_ = 0;
    bool controlClickHeld_ = false;
    Tick controlClickNext_ = 0;
    std::vector<std::string> frontPanelButtons_;
    unsigned frontPanelPressed_ = 0;
    Tick frontPanelUntil_ = 0;
    QAction* powerButtonAction_ = nullptr;
    // one floppy drive as the window serves it: the disk, its source, its tab
    struct FloppySlot {
        QString path;
        std::unique_ptr<GcrDisk> gcr;
        std::unique_ptr<MfmDisk> mfm;
        // a twiggy disk, for a twiggy drive
        std::unique_ptr<TwiggyDisk> twiggy;
        bool readOnly = false;
        bool wasInserted = false;
        QAction* create = nullptr;
        QAction* insert = nullptr;
        QAction* eject = nullptr;
        QAction* lock = nullptr;
    };
    std::array<FloppySlot, 1 + MachineConfig::kFloppyBays> floppies_;
    std::array<QString, MachineConfig::kScsiIds> diskPaths_;
    Tick cpuTick_ = 1;
    // each instruction's cost
    ProcessorPace processorPace_{1, 1};
    bool overlayWasActive_ = true;
    unsigned long long frameAtLastReport_ = 0;

    // --- the emulation thread ---
    // a slice's host time; the window waits at most about this long for the lock
    static constexpr qint64 kSliceMs = 4;
    // how often the window follows the machine
    static constexpr int kFollowMs = 8;
    // why the thread stopped running, for the window to act on
    enum class Stopping { None, SwitchedOff, Halted, Limit };
    Stopping stopping_ = Stopping::None;
    // a stall of machine time, reported once a session
    bool reportedStall_ = false;
    unsigned long long stepsSinceFollowed_ = 0;
    unsigned long long frameAtLastDraw_ = ~0ull;
    // last: stopped before anything it uses goes
    std::unique_ptr<EmulationThread> emulation_;
};

// --debug from the command line; extra > debug cannot undo it

}  // namespace
