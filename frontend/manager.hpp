// manager.hpp - the machine manager window
// references: none (host-side)

#pragma once

// the machine manager: a list of machine folders, each run as its own process
// running is the machine's lock, not the manager's memory

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QDropEvent>
#include <QInputDialog>
#include <QLockFile>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

#include "happymac/core/log.hpp"
#include "happymac/core/version.hpp"

#include "frontend_common.hpp"
#include "machine_config.hpp"
#include "settings_dialog.hpp"
#include "disk_browser.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// written by tools/build_timestamp.cmake on every build
#include "happymac_build_info.h"

namespace {

// the build number, shown in the status bar and about box
inline constexpr const char* kGuiVersion = happymac::kVersion;

// --- host ---

// whether a process is still running
inline bool processAlive(qint64 pid) {
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h) return false;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    // a number used again by another program is not the machine
    if (pid <= 0) return false;
    const QString program = QFile::symLinkTarget(QString("/proc/%1/exe").arg(pid));
    return QFileInfo(program).fileName().startsWith(
        QFileInfo(QCoreApplication::applicationFilePath()).fileName());
#endif
}

// bring a running machine's window to the front
inline void raiseProcessWindow(qint64 pid, const QString& folder) {
#ifdef _WIN32
    struct Search { DWORD pid; HWND found; } search{DWORD(pid), nullptr};
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto* s = reinterpret_cast<Search*>(p);
        DWORD owner = 0;
        GetWindowThreadProcessId(w, &owner);
        if (owner == s->pid && IsWindowVisible(w) && GetWindow(w, GW_OWNER) == nullptr) {
            s->found = w;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    Q_UNUSED(folder);
    if (!search.found) return;
    if (IsIconic(search.found)) ShowWindow(search.found, SW_RESTORE);
    SetForegroundWindow(search.found);
#else
    // another program's window cannot be raised here: ask it to come forward
    Q_UNUSED(pid);
    QFile request(folder + "/" + MachineConfig::kFrontRequestName);
    if (request.open(QIODevice::WriteOnly)) request.close();
#endif
}

// the process running a folder's machine, or 0
qint64 runningPid(const QString& folder) {
    QLockFile lock(folder + "/" + MachineConfig::kLockName);
    qint64 pid = 0;
    QString host, app;
    if (!lock.getLockInfo(&pid, &host, &app)) return 0;
    return processAlive(pid) ? pid : 0;
}

// --- preferences ---

// the manager's own settings: the machines listed, where new ones go
class ManagerSettings {
public:
    ManagerSettings() : s_(programSettings()) {}

    QStringList machines() { return s_.value("machines").toStringList(); }
    void setMachines(const QStringList& list) { s_.setValue("machines", list); s_.sync(); }

    QString defaultLocation() {
        const QString fallback =
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
            "/HappyMac";
        return s_.value("defaultLocation", fallback).toString();
    }
    void setDefaultLocation(const QString& path) {
        s_.setValue("defaultLocation", path);
        s_.sync();
    }

private:
    QSettings& s_;
};

// --- names ---

// a machine's folder name for this system: forbidden characters become _
// on windows a device name gets an _ after its stem
inline QString folderNameFor(const QString& name) {
    QString out = name.trimmed();
#if defined(_WIN32)
    static const QRegularExpression forbidden(R"([<>:"/\\|?*\x00-\x1F])");
    out.replace(forbidden, "_");
    while (out.endsWith('.') || out.endsWith(' ')) out.chop(1);
    static const QRegularExpression reserved(
        "^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\..*)?$",
        QRegularExpression::CaseInsensitiveOption);
    const auto m = reserved.match(out);
    if (m.hasMatch()) out = m.captured(1) + "_" + m.captured(2);
#elif defined(__APPLE__)
    out.replace('/', '_');
    out.replace(':', '_');
#else
    out.replace('/', '_');
#endif
    if (out.isEmpty() || out == "." || out == "..") out = "Macintosh";
    return out;
}

// the process holding a folder's lock, if alive
inline qint64 runningPid(const QString& folder);

// --- dialogs ---

// create a new machine: problems are asked about when ok is pressed
class NewMachineDialog : public QDialog {
public:
    NewMachineDialog(const QString& defaultLocation, QWidget* parent)
        : QDialog(parent), base_(defaultLocation) {
        setWindowTitle("Create a new machine");
        auto* v = new QVBoxLayout(this);
        auto* grid = new QGridLayout;
        grid->addWidget(new QLabel("Machine name:", this), 0, 0);
        name_ = new QLineEdit("Macintosh", this);
        grid->addWidget(name_, 0, 1, 1, 2);
        v->addLayout(grid);
        v->addSpacing(8);
        v->addWidget(new QLabel("Location:", this));
        auto* row = new QHBoxLayout;
        location_ = new QLineEdit(this);
        row->addWidget(location_, 1);
        auto* browse = new QPushButton("...", this);
        browse->setFixedWidth(32);
        row->addWidget(browse);
        v->addLayout(row);
        auto* hint = new QLabel("(The default location can be changed in the "
                                "Machine Manager's Preferences)", this);
        QFont f = hint->font();
        f.setPointSizeF(f.pointSizeF() * 0.9);
        hint->setFont(f);
        v->addWidget(hint);
        v->addSpacing(8);
        configure_ = new QCheckBox("Configure this machine after it has been "
                                   "created", this);
        configure_->setChecked(true);
        v->addWidget(configure_);
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        v->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this,
                &NewMachineDialog::acceptIfConfirmed);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        // the location follows the name until edited
        connect(name_, &QLineEdit::textChanged, this, [this](const QString& n) {
            if (!locationEdited_) location_->setText(
                QDir::toNativeSeparators(base_ + "/" + folderNameFor(n)));
        });
        connect(location_, &QLineEdit::textEdited, this,
                [this] { locationEdited_ = true; });
        connect(browse, &QPushButton::clicked, this, [this] {
            const QString dir = QFileDialog::getExistingDirectory(
                this, "Where to keep the machine", base_);
            if (dir.isEmpty()) return;
            location_->setText(QDir::toNativeSeparators(
                dir + "/" + folderNameFor(name_->text())));
            locationEdited_ = true;
        });
        location_->setText(QDir::toNativeSeparators(
            base_ + "/" + folderNameFor(name_->text())));
        name_->selectAll();
        resize(640, 0);
    }

    QString name() const { return name_->text().trimmed(); }
    QString location() const {
        return QDir::cleanPath(QDir::fromNativeSeparators(location_->text().trimmed()));
    }
    bool configureAfter() const { return configure_->isChecked(); }
    // the user agreed to replace the folder's contents
    bool overwrite() const { return overwrite_; }

private:
    void acceptIfConfirmed() {
        overwrite_ = false;
        if (name().isEmpty()) {
            QMessageBox::information(this, windowTitle(), "Give the machine a name.");
            return;
        }
        if (location().isEmpty()) {
            QMessageBox::information(this, windowTitle(),
                                     "Choose where to keep the machine.");
            return;
        }
        // a folder this system cannot create: offer one it can
        QFileInfo where(location());
        const QString wanted = where.fileName();
        const QString safe = folderNameFor(wanted);
        if (safe != wanted) {
            const auto answer = QMessageBox::question(
                this, windowTitle(),
                QString("This system cannot create a folder called \"%1\". Create it as \"%2\" instead?\n\n(The machine will still be called \"%3\", only its folder is named differently).")
                    .arg(wanted, safe, name()),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (answer != QMessageBox::Yes) return;
            location_->setText(QDir::toNativeSeparators(
                where.absolutePath() + "/" + safe));
        }
        // a non-empty folder is replaced only with the user's agreement
        QDir dir(location());
        if (dir.exists() && !dir.isEmpty()) {
            if (runningPid(location())) {
                QMessageBox::warning(
                    this, windowTitle(),
                    QString("%1 belongs to a machine that is running. Shut it "
                            "down first, or choose another location.")
                        .arg(QDir::toNativeSeparators(location())));
                return;
            }
            MachineConfig other;
            const bool machineThere = other.load(location());
            const qsizetype count =
                dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                              QDir::NoDotAndDotDot).size();
            QString text = QString("%1 already exists and holds %2 item%3")
                               .arg(QDir::toNativeSeparators(location()))
                               .arg(count).arg(count == 1 ? "" : "s");
            if (machineThere)
                text += QString(", including the machine \"%1\" and anything "
                                "kept with it, such as its disk images")
                            .arg(other.name);
            text += ".\n\nOverwrite it? Everything in the folder will be "
                    "deleted permanently and the new machine created there.";
            QMessageBox box(QMessageBox::Warning, windowTitle(), text,
                            QMessageBox::NoButton, this);
            QPushButton* replace = box.addButton("Overwrite", QMessageBox::DestructiveRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() != replace) return;
            overwrite_ = true;
        }
        accept();
    }

    QString base_;
    QLineEdit* name_ = nullptr;
    QLineEdit* location_ = nullptr;
    QCheckBox* configure_ = nullptr;
    bool locationEdited_ = false;
    bool overwrite_ = false;
};

// rename: the label always, the folder only when asked
class RenameDialog : public QDialog {
public:
    RenameDialog(const QString& name, const QString& folder, QWidget* parent)
        : QDialog(parent), folder_(folder) {
        setWindowTitle("Rename machine");
        auto* v = new QVBoxLayout(this);
        // sized by its contents
        v->setSizeConstraint(QLayout::SetFixedSize);
        v->addWidget(new QLabel("Name:", this));
        name_ = new QLineEdit(name, this);
        name_->selectAll();
        name_->setMinimumWidth(420);
        v->addWidget(name_);
        renameFolder_ = new QCheckBox("Also rename the folder it is stored in", this);
        v->addWidget(renameFolder_);
        preview_ = new QLabel(this);
        preview_->setWordWrap(true);
        preview_->setIndent(22);
        preview_->setMaximumWidth(420);
        QFont f = preview_->font();
        f.setPointSizeF(f.pointSizeF() * 0.9);
        preview_->setFont(f);
        v->addWidget(preview_);
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        v->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &RenameDialog::acceptIfValid);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(name_, &QLineEdit::textChanged, this, [this] { showPreview(); });
        connect(renameFolder_, &QCheckBox::toggled, this, [this] { showPreview(); });
        showPreview();
    }

    QString name() const { return name_->text().trimmed(); }
    bool renameFolder() const { return renameFolder_->isChecked(); }
    QString newFolder() const {
        return QFileInfo(folder_).absolutePath() + "/" + folderNameFor(name());
    }

private:
    void showPreview() {
        preview_->setText(renameFolder_->isChecked()
                              ? QString("The folder becomes %1")
                                    .arg(QDir::toNativeSeparators(newFolder()))
                              : QString("The folder stays %1")
                                    .arg(QDir::toNativeSeparators(folder_)));
    }
    void acceptIfValid() {
        if (name().isEmpty()) {
            QMessageBox::information(this, windowTitle(), "Give the machine a name.");
            return;
        }
        if (renameFolder() &&
            QDir(newFolder()).absolutePath().compare(QDir(folder_).absolutePath(),
                                                     Qt::CaseSensitive) != 0 &&
            QFileInfo::exists(newFolder()) &&
            QDir(newFolder()).absolutePath().compare(QDir(folder_).absolutePath(),
                                                     Qt::CaseInsensitive) != 0) {
            QMessageBox::warning(this, windowTitle(),
                                 QString("%1 already exists. Choose another name, "
                                         "or leave the folder as it is.")
                                     .arg(QDir::toNativeSeparators(newFolder())));
            return;
        }
        accept();
    }

    QString folder_;
    QLineEdit* name_ = nullptr;
    QCheckBox* renameFolder_ = nullptr;
    QLabel* preview_ = nullptr;
};

// --- window ---

// selected items keep their own text colour
class KeepTextColourDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
protected:
    void initStyleOption(QStyleOptionViewItem* option,
                         const QModelIndex& index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        const QVariant fg = index.data(Qt::ForegroundRole);
        option->palette.setBrush(QPalette::HighlightedText,
                                 fg.isValid() ? fg.value<QBrush>()
                                              : option->palette.brush(QPalette::Text));
    }
};

// the running machine using a disk path, or empty
inline QString machineUsingDisk(const QString& path) {
    const QFileInfo target(path);
    for (const QString& folder : ManagerSettings().machines()) {
        MachineConfig config;
        if (!config.load(folder) || !runningPid(folder)) continue;
        QStringList disks{config.floppy};
        for (const auto& cd : config.cdromDrives) disks << cd.disc;
        for (const QString& d : config.floppyBayDisk) disks << d;
        for (const QString& d : config.hardDisks) disks << d;
        disks << config.ideDisk;
        for (const QString& d : disks)
            if (!d.isEmpty() && QFileInfo(d) == target) return config.name;
    }
    return QString();
}

// the machine list: a machine is dragged onto a group, or out of one
class MachineTree : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    // the machine's folder, the group it was dropped in (empty for none),
    // and the machine it was dropped on, which it goes above (empty: last)
    std::function<void(const QString& folder, const QString& group, const QString& above)> dropped;
    static constexpr int kGroupRole = Qt::UserRole + 1;

protected:
    void dropEvent(QDropEvent* event) override {
        const QTreeWidgetItem* moved = currentItem();
        const QString folder = moved ? moved->data(0, Qt::UserRole).toString() : QString();
        const QTreeWidgetItem* at = itemAt(event->position().toPoint());
        // onto a group or a machine in one: that group; anywhere else: none
        const QTreeWidgetItem* group = at && at->parent() ? at->parent() : at;
        const QString name = group ? group->data(0, kGroupRole).toString() : QString();
        const QString above = at ? at->data(0, Qt::UserRole).toString() : QString();
        // a copy, so the view removes nothing; the list is rebuilt instead
        event->setDropAction(Qt::CopyAction);
        event->accept();
        if (!folder.isEmpty() && above != folder && dropped) dropped(folder, name, above);
    }
};

class ManagerWindow : public QMainWindow {
public:
    ManagerWindow() {
        setWindowTitle("HappyMac Machine Manager");

        // the machines, in groups the user makes; a search above
        auto* central = new QWidget(this);
        auto* column = new QVBoxLayout(central);
        column->setContentsMargins(6, 6, 6, 0);
        column->setSpacing(6);
        search_ = new QLineEdit(central);
        search_->setPlaceholderText("Search for a machine...");
        search_->setClearButtonEnabled(true);
        search_->addAction(searchIcon(), QLineEdit::LeadingPosition);
        column->addWidget(search_);
        list_ = new MachineTree(central);
        list_->setHeaderHidden(true);
        list_->setRootIsDecorated(true);
        list_->setDragEnabled(true);
        list_->setAcceptDrops(true);
        list_->setDropIndicatorShown(true);
        list_->setDragDropMode(QAbstractItemView::DragDrop);
        list_->setDefaultDropAction(Qt::MoveAction);
        list_->dropped = [this](const QString& folder, const QString& group, const QString& above) {
            // after the drag has finished with the items
            QTimer::singleShot(0, this, [this, folder, group, above] {
                moveToGroup(folder, group, above);
            });
        };
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        list_->setMouseTracking(true);
        // every state on the same box, so the name does not move on hover
        list_->setItemDelegate(new KeepTextColourDelegate(list_));
        column->addWidget(list_, 1);
        setCentralWidget(central);
        connect(search_, &QLineEdit::textChanged, this, [this] { applySearch(); });
        // a group folded stays folded next time
        connect(list_, &QTreeWidget::itemCollapsed, this, [this] { rememberFolded(); });
        connect(list_, &QTreeWidget::itemExpanded, this, [this] { rememberFolded(); });

        // what an empty list says, over the viewport
        empty_ = new QLabel(
            // one menu path to a line
            "No machines are present.\n\n"
            "Create a new one with\nFile > New Machine\n\n"
            "or import one with\nFile > Add Existing Machine",
            list_->viewport());
        empty_->setAlignment(Qt::AlignCenter);
        empty_->setWordWrap(true);
        empty_->setAttribute(Qt::WA_TransparentForMouseEvents);
        restyle();
        auto* emptyLayout = new QVBoxLayout(list_->viewport());
        emptyLayout->setContentsMargins(24, 24, 24, 24);
        emptyLayout->addWidget(empty_);
        connect(list_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
            if (item && !item->data(0, Qt::UserRole).toString().isEmpty()) startSelected();
        });
        connect(list_, &QTreeWidget::currentItemChanged, this,
                [this] { updateActions(); });
        list_->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(list_, &QWidget::customContextMenuRequested, this,
                [this](const QPoint& at) { contextMenu(at); });

        auto* file = menuBar()->addMenu("&File");
        auto* create = file->addAction("&New Machine...");
        create->setShortcut(QKeySequence::New);
        connect(create, &QAction::triggered, this, &ManagerWindow::newMachine);
        connect(file->addAction("&Add Existing Machine..."), &QAction::triggered,
                this, &ManagerWindow::addExisting);
        connect(file->addAction("New &Group..."), &QAction::triggered, this,
                &ManagerWindow::newGroup);
        file->addSeparator();
        auto* openDisk = file->addAction("&Open Disk Image...");
        openDisk->setShortcut(QKeySequence::Open);
        connect(openDisk, &QAction::triggered, this, &ManagerWindow::openDiskImage);
        file->addSeparator();
        connect(file->addAction("&Preferences..."), &QAction::triggered, this,
                &ManagerWindow::preferences);
        file->addSeparator();
        connect(file->addAction("E&xit"), &QAction::triggered, this, &QWidget::close);

        auto* machine = menuBar()->addMenu("&Machine");
        startAction_ = machine->addAction("&Start");
        startAction_->setShortcut(Qt::Key_Return);
        connect(startAction_, &QAction::triggered, this, &ManagerWindow::startSelected);
        settingsAction_ = machine->addAction("S&ettings...");
        connect(settingsAction_, &QAction::triggered, this, &ManagerWindow::settings);
        renameAction_ = machine->addAction("Re&name...");
        renameAction_->setShortcut(Qt::Key_F2);
        connect(renameAction_, &QAction::triggered, this, &ManagerWindow::rename);
        folderAction_ = machine->addAction("Show in &Folder");
        connect(folderAction_, &QAction::triggered, this, &ManagerWindow::showFolder);
        machine->addSeparator();
        removeAction_ = machine->addAction("&Remove...");
        removeAction_->setShortcut(QKeySequence::Delete);
        connect(removeAction_, &QAction::triggered, this, &ManagerWindow::remove);
        // the shortcuts work in the list without the menu open
        for (QAction* a : {startAction_, settingsAction_, renameAction_, folderAction_,
                           removeAction_})
            list_->addAction(a);

        auto* help = menuBar()->addMenu("&Help");
        connect(help->addAction("&About HappyMac..."), &QAction::triggered, this,
                &ManagerWindow::about);

        counts_ = new QLabel(this);
        auto* version = new QLabel(QString("v%1").arg(kGuiVersion), this);
        version->setToolTip(QString("Compiled %1").arg(HAPPYMAC_BUILD_TIMESTAMP));
        statusBar()->addWidget(counts_, 1);
        statusBar()->addPermanentWidget(version);
        statusBar()->setSizeGripEnabled(true);

        reload();
        // look every second: machines run in other processes
        connect(&poll_, &QTimer::timeout, this, [this] { refreshRunning(); });
        poll_.start(1000);
        resize(420, 520);
    }

    // for checking: the preferences dialog, opened as its menu item would
    void preferencesForCheck() { preferences(); }

    // for checking: "GROUP=MACHINE[@ABOVE];..." as drops would; empty GROUP is none
    void groupForCheck(const QString& script) {
        for (const QString& step : script.split(';', Qt::SkipEmptyParts)) {
            const QString group = step.section('=', 0, 0);
            const QString name = step.section('=', 1).section('@', 0, 0);
            const QString aboveName = step.section('@', 1);
            if (!group.isEmpty() && !groupNames().contains(group))
                programSettings().setValue("Manager/groups", groupNames() << group);
            QString folder, above;
            for (const Entry& e : entries_) {
                if (e.config.name == name) folder = e.folder;
                if (!aboveName.isEmpty() && e.config.name == aboveName) above = e.folder;
            }
            if (!folder.isEmpty()) moveToGroup(folder, group, above);
        }
        reload();
    }

private:
    struct Entry {
        QString folder;
        MachineConfig config;
        bool present = false;
        qint64 pid = 0;
    };

    void reload() {
        const QString keep = selectedFolder();
        entries_.clear();
        for (const QString& folder : ManagerSettings().machines()) {
            Entry e;
            e.folder = folder;
            e.present = e.config.load(folder);
            if (!e.present) e.config.name = QFileInfo(folder).fileName();
            entries_.push_back(e);
        }
        // the groups in the order made, then the machines in none
        const QStringList groups = groupNames();
        const QVariantMap groupOf = groupMap();
        const QStringList folded = programSettings().value("Manager/folded").toStringList();
        {
            QSignalBlocker quiet(list_);
            list_->clear();
            items_.clear();
            QMap<QString, QTreeWidgetItem*> headings;
            for (const QString& name : groups) {
                auto* heading = new QTreeWidgetItem(list_);
                heading->setData(0, MachineTree::kGroupRole, name);
                // takes machines; is not itself dragged
                heading->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled);
                QFont bold = heading->font(0);
                bold.setBold(true);
                heading->setFont(0, bold);
                headings[name] = heading;
            }
            for (const Entry& e : entries_) {
                const QString in = groupOf.value(e.folder).toString();
                QTreeWidgetItem* heading = headings.value(in, nullptr);
                auto* item = heading ? new QTreeWidgetItem(heading) : new QTreeWidgetItem(list_);
                item->setData(0, Qt::UserRole, e.folder);
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
                items_[e.folder] = item;
            }
            for (QTreeWidgetItem* heading : headings) {
                const QString name = heading->data(0, MachineTree::kGroupRole).toString();
                heading->setText(0, QString("%1 (%2)").arg(name).arg(heading->childCount()));
                heading->setExpanded(!folded.contains(name));
            }
        }
        selectFolder(keep, false);
        for (const Entry& e : entries_)
            if (!selected()) selectFolder(e.folder, false);
        empty_->setVisible(entries_.empty());
        refreshRunning();
        applySearch();
    }

    // --- groups: the user's own, none at first ---
    static QStringList groupNames() {
        return programSettings().value("Manager/groups").toStringList();
    }
    // a machine's folder to its group's name
    static QVariantMap groupMap() { return programSettings().value("Manager/groupOf").toMap(); }

    // into a group (empty: none); placed above another machine, or last
    void moveToGroup(const QString& folder, const QString& group, const QString& above = QString()) {
        QVariantMap map = groupMap();
        if (group.isEmpty()) map.remove(folder);
        else map[folder] = group;
        programSettings().setValue("Manager/groupOf", map);
        {
            // the list's order is the order shown within each group
            ManagerSettings settings;
            QStringList machines = settings.machines();
            if (machines.removeAll(folder) > 0) {
                const qsizetype at = above.isEmpty() ? -1 : machines.indexOf(above);
                if (at < 0) machines.append(folder);
                else machines.insert(at, folder);
                settings.setMachines(machines);
            }
        }
        reload();
        selectFolder(folder);
    }

    // a group name: not empty, not taken (but its own)
    QString askGroupName(const QString& title, const QString& current) {
        for (;;) {
            bool ok = false;
            const QString name = QInputDialog::getText(this, title, "Group name:",
                                                       QLineEdit::Normal, current, &ok)
                                     .trimmed();
            if (!ok || name.isEmpty() || name == current) return QString();
            if (!groupNames().contains(name)) return name;
            QMessageBox::warning(this, title, QString("There is already a group named \"%1\".").arg(name));
        }
    }

    void newGroup() {
        const QString name = askGroupName("New Group", QString());
        if (name.isEmpty()) return;
        programSettings().setValue("Manager/groups", groupNames() << name);
        reload();
    }

    void renameGroup(const QString& from) {
        const QString to = askGroupName("Rename Group", from);
        if (to.isEmpty()) return;
        QStringList groups = groupNames();
        groups.replace(int(groups.indexOf(from)), to);
        QVariantMap map = groupMap();
        for (auto it = map.begin(); it != map.end(); ++it)
            if (it.value().toString() == from) it.value() = to;
        QStringList folded = programSettings().value("Manager/folded").toStringList();
        if (folded.removeAll(from)) folded << to;
        programSettings().setValue("Manager/groups", groups);
        programSettings().setValue("Manager/groupOf", map);
        programSettings().setValue("Manager/folded", folded);
        reload();
    }

    // the machines stay, out of any group
    void removeGroup(const QString& name) {
        if (QMessageBox::question(this, "Remove Group",
                                  QString("Remove the group \"%1\"? Its machines stay in the list.")
                                      .arg(name)) != QMessageBox::Yes)
            return;
        QStringList groups = groupNames();
        groups.removeAll(name);
        QVariantMap map = groupMap();
        for (auto it = map.begin(); it != map.end();)
            it = it.value().toString() == name ? map.erase(it) : std::next(it);
        programSettings().setValue("Manager/groups", groups);
        programSettings().setValue("Manager/groupOf", map);
        reload();
    }

    void contextMenu(const QPoint& at) {
        QTreeWidgetItem* item = list_->itemAt(at);
        if (item) list_->setCurrentItem(item);
        QMenu menu(this);
        const QString group = item ? item->data(0, MachineTree::kGroupRole).toString() : QString();
        if (!group.isEmpty()) {
            connect(menu.addAction("Re&name Group..."), &QAction::triggered, this,
                    [this, group] { renameGroup(group); });
            connect(menu.addAction("&Remove Group..."), &QAction::triggered, this,
                    [this, group] { removeGroup(group); });
        } else if (Entry* e = selected(); e && item) {
            for (QAction* a : {startAction_, settingsAction_, renameAction_, folderAction_})
                menu.addAction(a);
            // the same as a drag, from the keyboard or menu
            QMenu* move = menu.addMenu("&Move to Group");
            const QString folder = e->folder;
            const QString now = groupMap().value(folder).toString();
            QAction* none = move->addAction("No Group");
            none->setEnabled(!now.isEmpty());
            connect(none, &QAction::triggered, this, [this, folder] { moveToGroup(folder, QString()); });
            for (const QString& name : groupNames()) {
                QAction* a = move->addAction(name);
                a->setEnabled(name != now);
                connect(a, &QAction::triggered, this, [this, folder, name] { moveToGroup(folder, name); });
            }
            menu.addSeparator();
            menu.addAction(removeAction_);
        }
        menu.addSeparator();
        connect(menu.addAction("New &Group..."), &QAction::triggered, this, &ManagerWindow::newGroup);
        menu.exec(list_->viewport()->mapToGlobal(at));
    }

    // select a machine's row; reveal opens its folded group
    void selectFolder(const QString& folder, bool reveal = true) {
        QTreeWidgetItem* item = items_.value(folder, nullptr);
        if (!item) return;
        QTreeWidgetItem* heading = item->parent();
        if (heading && !heading->isExpanded()) {
            if (!reveal) return;
            heading->setExpanded(true);
        }
        list_->setCurrentItem(item);
    }

    // a machine shows when every word is in its name or model
    bool matches(QTreeWidgetItem* item, const QStringList& words) {
        const Entry* e = entryFor(item->data(0, Qt::UserRole).toString());
        QString haystack = item->text(0);
        if (e && e->present) haystack += " " + QString::fromLatin1(e->config.profile().name);
        for (const QString& word : words)
            if (!haystack.contains(word, Qt::CaseInsensitive)) return false;
        return true;
    }

    void applySearch() {
        const QStringList words = search_->text().split(' ', Qt::SkipEmptyParts);
        const QStringList folded = programSettings().value("Manager/folded").toStringList();
        QSignalBlocker quiet(list_);
        for (int t = 0; t < list_->topLevelItemCount(); ++t) {
            QTreeWidgetItem* top = list_->topLevelItem(t);
            const QString group = top->data(0, MachineTree::kGroupRole).toString();
            if (group.isEmpty()) {
                top->setHidden(!matches(top, words));
                continue;
            }
            int shown = 0;
            for (int i = 0; i < top->childCount(); ++i) {
                const bool show = matches(top->child(i), words);
                top->child(i)->setHidden(!show);
                if (show) ++shown;
            }
            // an empty group shows until a search finds nothing in it
            top->setHidden(!words.isEmpty() && shown == 0);
            top->setExpanded(!words.isEmpty() || !folded.contains(group));
        }
        updateActions();
    }

    void rememberFolded() {
        if (!search_->text().isEmpty()) return;  // a search's opening is not a choice
        QStringList folded;
        for (int t = 0; t < list_->topLevelItemCount(); ++t) {
            const QTreeWidgetItem* top = list_->topLevelItem(t);
            const QString group = top->data(0, MachineTree::kGroupRole).toString();
            if (!group.isEmpty() && !top->isExpanded()) folded << group;
        }
        programSettings().setValue("Manager/folded", folded);
    }

    Entry* entryFor(const QString& folder) {
        for (Entry& e : entries_)
            if (e.folder == folder) return &e;
        return nullptr;
    }

    // the colours chosen by hand, for the appearance in use
    void restyle() {
        const bool dark = darkInUse();
        list_->setStyleSheet(QString(
            "QTreeWidget { padding: 4px; outline: 0; }"
            "QTreeWidget::item { padding: 6px 8px; border: none;"
            " background: transparent; }"
            "QTreeWidget::item:selected { background: %1; }"
            "QTreeWidget::item:hover { background: %2; }")
            .arg(dark ? "#2d4f73" : "#cce4f7", dark ? "#3b3b3b" : "#c8c8c8"));
        empty_->setStyleSheet(QString("color: %1; background: transparent;")
                                  .arg(dark ? "#9a9a9a" : "#6e6e6e"));
    }

    void refreshRunning() {
        int running = 0;
        for (Entry& e : entries_) {
            e.pid = e.present ? runningPid(e.folder) : 0;
            if (e.pid) ++running;
            QTreeWidgetItem* item = items_.value(e.folder, nullptr);
            if (!item) continue;
            QString text = e.config.name;
            if (!e.present) text += "  (missing)";
            item->setText(0, text);
            item->setForeground(0, !e.present ? QColor("#8a8a8a")
                                : e.pid    ? QColor(darkInUse() ? "#6fcf6f" : "#1e7b1e")
                                           : palette().color(QPalette::Text));
            item->setToolTip(0,
                e.present ? QString("%1\n%2\n%3")
                                .arg(QString::fromLatin1(e.config.profile().name),
                                     QDir::toNativeSeparators(e.folder),
                                     e.pid ? "Running" : "Not running")
                          : QString("%1\nThe folder or its machine.ini cannot be found.")
                                .arg(QDir::toNativeSeparators(e.folder)));
        }
        counts_->setText(QString("%1 machine%2 total, %3 running")
                             .arg(entries_.size())
                             .arg(entries_.size() == 1 ? "" : "s")
                             .arg(running));
        updateActions();
    }

    QString machineUsing(const QString& path) { return machineUsingDisk(path); }

    void browseDisk(const QString& path) {
        QPointer<ManagerWindow> self(this);
        browser::DiskBrowser::open(this, path, [self](const QString& p) {
            return self ? self->machineUsing(p) : QString();
        });
    }

    void openDiskImage() {
        QSettings s;
        const QString path = QFileDialog::getOpenFileName(
            this, "Open Disk Image", s.value("DiskBrowser/openDir").toString(),
            "Disk images (*.img *.image *.dsk *.dc42 *.diskcopy42 *.hda *.hd *.vhd *.raw "
            "*.iso *.toast *.cdr *.cue *.bin);;"
            "CD-ROM images (*.iso *.toast *.cdr *.cue *.bin *.image *.dsk);;All files (*)");
        if (path.isEmpty()) return;
        s.setValue("DiskBrowser/openDir", QFileInfo(path).absolutePath());
        browseDisk(path);
    }

    Entry* selected() {
        const QTreeWidgetItem* item = list_->currentItem();
        if (!item || item->isHidden()) return nullptr;
        return entryFor(item->data(0, Qt::UserRole).toString());
    }
    QString selectedFolder() {
        Entry* e = selected();
        return e ? e->folder : QString();
    }

    void updateActions() {
        Entry* e = selected();
        startAction_->setEnabled(e && e->present);
        startAction_->setText(e && e->pid ? "&Show" : "&Start");
        settingsAction_->setEnabled(e && e->present);
        renameAction_->setEnabled(e && e->present && !e->pid);
        folderAction_->setEnabled(e && QDir(e->folder).exists());
        removeAction_->setEnabled(e && !e->pid);
    }

    void addFolder(const QString& folder) {
        ManagerSettings s;
        QStringList list = s.machines();
        const QString clean = QDir(folder).absolutePath();
        for (const QString& f : list)
            if (QDir(f).absolutePath().compare(clean, Qt::CaseInsensitive) == 0) {
                reload();
                return;
            }
        list << clean;
        s.setMachines(list);
        reload();
        selectFolder(clean);
    }

    void newMachine() {
        ManagerSettings s;
        NewMachineDialog dialog(s.defaultLocation(), this);
        if (dialog.exec() != QDialog::Accepted) return;
        MachineConfig config;
        config.folder = dialog.location();
        config.name = dialog.name();
        if (dialog.overwrite()) {
            if (!QDir(config.folder).removeRecursively()) {
                QMessageBox::warning(this, "HappyMac",
                                     QString("Some items inside %1 could not be deleted, please ensure that no applications are accessing the directory, then try again.")
                                         .arg(QDir::toNativeSeparators(config.folder)));
                return;
            }
            Log::info("manager", "Overwrote " +
                                     QDir::toNativeSeparators(config.folder).toStdString());
        }
        QString why;
        if (!config.save(&why)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("The machine could not be created: %1.").arg(why));
            return;
        }
        Log::info("manager", "Created " + config.name.toStdString() + " in " +
                                 QDir::toNativeSeparators(config.folder).toStdString());
        addFolder(config.folder);
        if (dialog.configureAfter()) settings();
    }

    // rename, not while it runs
    void rename() {
        Entry* e = selected();
        if (!e || !e->present) return;
        if (runningPid(e->folder)) {
            QMessageBox::information(this, "HappyMac",
                                     QString("%1 is running. Shut it down before "
                                             "renaming it.").arg(e->config.name));
            return;
        }
        RenameDialog dialog(e->config.name, e->folder, this);
        if (dialog.exec() != QDialog::Accepted) return;

        MachineConfig config;
        if (!config.load(e->folder)) return;
        const QString oldFolder = QDir(e->folder).absolutePath();
        const QString oldName = config.name;
        config.name = dialog.name();
        QString folder = oldFolder;
        if (dialog.renameFolder()) {
            const QString target = QDir(dialog.newFolder()).absolutePath();
            if (target != oldFolder) {
                if (!QDir().rename(oldFolder, target)) {
                    QMessageBox::warning(
                        this, "HappyMac",
                        QString("%1 could not be renamed, please ensure no applications are accessing the machine directory.").arg(QDir::toNativeSeparators(oldFolder)));
                    return;
                }
                folder = target;
                // paths inside the folder move with it
                auto follow = [&](QString& path) {
                    if (path.startsWith(oldFolder + "/", Qt::CaseInsensitive))
                        path = folder + path.mid(oldFolder.size());
                };
                follow(config.rom);
                follow(config.declarationRom);
                follow(config.vramCard);
                for (QString& c : config.slotCards) follow(c);
                follow(config.floppy);
                follow(config.parameterRamFile);
                for (QString& d : config.hardDisks) follow(d);
                config.folder = folder;
            }
        }
        QString why;
        if (!config.save(&why)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("The new name could not be saved: %1.").arg(why));
            return;
        }
        if (folder != oldFolder) {
            ManagerSettings s;
            QStringList list = s.machines();
            for (QString& f : list)
                if (QDir(f).absolutePath().compare(oldFolder, Qt::CaseInsensitive) == 0)
                    f = folder;
            s.setMachines(list);
        }
        Log::info("manager", "Renamed " + oldName.toStdString() + " to " +
                                 config.name.toStdString() +
                                 (folder != oldFolder ? " and moved it to " +
                                      QDir::toNativeSeparators(folder).toStdString()
                                                      : std::string()));
        reload();
        selectFolder(folder);
    }

    void addExisting() {
        const QString dir = QFileDialog::getExistingDirectory(
            this, "Choose a machine's folder", ManagerSettings().defaultLocation());
        if (dir.isEmpty()) return;
        if (!MachineConfig::exists(dir)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 is not a machine's folder: it has no %2.")
                                     .arg(QDir::toNativeSeparators(dir),
                                          MachineConfig::kFileName));
            return;
        }
        addFolder(dir);
    }

    void preferences() {
        ManagerSettings s;
        QDialog dialog(this);
        dialog.setWindowTitle("Preferences");
        auto* v = new QVBoxLayout(&dialog);
        v->addWidget(new QLabel("Default location for new machines:", &dialog));
        auto* row = new QHBoxLayout;
        auto* edit = new QLineEdit(QDir::toNativeSeparators(s.defaultLocation()), &dialog);
        auto* browse = new QPushButton("...", &dialog);
        browse->setFixedWidth(32);
        row->addWidget(edit, 1);
        row->addWidget(browse);
        v->addLayout(row);
        v->addSpacing(8);
        v->addWidget(new QLabel("Appearance:", &dialog));
        auto* theme = new QComboBox(&dialog);
        theme->addItem("Light", "light");
        theme->addItem("Dark", "dark");
        theme->addItem("System default", "system");
        theme->setCurrentIndex(std::max(0, theme->findData(themePreference())));
        v->addWidget(theme);
        auto* themeNote = new QLabel("(Machines that are already running may not update, please close all running machines and relaunch them for them to update).", &dialog);
        themeNote->setWordWrap(true);
        QFont themeFont = themeNote->font();
        themeFont.setPointSizeF(themeFont.pointSizeF() * 0.9);
        themeNote->setFont(themeFont);
        v->addWidget(themeNote);
        auto* whole = new QCheckBox("Round the emulator's display scaling to the nearest whole number", &dialog);
        whole->setChecked(wholePixelsPreference());
        v->addWidget(whole);
        auto* wholeNote = new QLabel("Enable this option if you use a scaling option that isn't a whole number (e.g. 125% or 150%). This change will take effect after a restart.", &dialog);
        wholeNote->setWordWrap(true);
        wholeNote->setFont(themeFont);
        v->addWidget(wholeNote);
        connect(browse, &QPushButton::clicked, &dialog, [&] {
            const QString dir = QFileDialog::getExistingDirectory(
                &dialog, "Default location for new machines", edit->text());
            if (!dir.isEmpty()) edit->setText(QDir::toNativeSeparators(dir));
        });
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        v->addWidget(buttons);
        fixDialogSize(dialog, 420);
        if (dialog.exec() != QDialog::Accepted) return;
        if (!edit->text().trimmed().isEmpty())
            s.setDefaultLocation(QDir::fromNativeSeparators(edit->text().trimmed()));
        if (whole->isChecked() != wholePixelsPreference()) setWholePixelsPreference(whole->isChecked());
        const QString chosen = theme->currentData().toString();
        if (chosen != themePreference()) {
            setThemePreference(chosen);
            applyTheme();
            restyle();
            refreshRunning();
        }
    }

    void startSelected() {
        Entry* e = selected();
        if (!e || !e->present) return;
        if (qint64 pid = runningPid(e->folder)) {
            raiseProcessWindow(pid, e->folder);
            return;
        }
        QStringList args{"--machine-dir", QDir::toNativeSeparators(e->folder)};
        qint64 pid = 0;
        if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), args,
                                     e->folder, &pid)) {
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be started.").arg(e->config.name));
            return;
        }
        Log::info("manager", "Started " + e->config.name.toStdString());
        QTimer::singleShot(1500, this, [this] { refreshRunning(); });
    }

    void settings() {
        Entry* e = selected();
        if (!e || !e->present) return;
        MachineConfig fresh;
        if (!fresh.load(e->folder)) return;
        // a running machine's own window opens its settings
        if (qint64 pid = runningPid(e->folder)) {
            QFile request(e->folder + "/" + MachineConfig::kSettingsRequestName);
            if (!request.open(QIODevice::WriteOnly)) {
                QMessageBox::warning(this, "HappyMac",
                                     QString("%1 is running, and was unable to open its settings: %2.")
                                         .arg(fresh.name, request.errorString()));
                return;
            }
            request.close();
#ifdef _WIN32
            AllowSetForegroundWindow(DWORD(pid));
            raiseProcessWindow(pid, e->folder);
#endif
            return;
        }
        SettingsDialog dialog(fresh, this);
        if (dialog.exec() != QDialog::Accepted) return;
        QString why;
        if (!dialog.result().save(&why))
            QMessageBox::warning(this, "HappyMac",
                                 QString("The settings could not be saved: %1.").arg(why));
        reload();
    }

    void showFolder() {
        Entry* e = selected();
        if (e) QDesktopServices::openUrl(QUrl::fromLocalFile(e->folder));
    }

    // remove from the list, optionally deleting the folder
    void remove() {
        Entry* e = selected();
        if (!e) return;
        if (runningPid(e->folder)) {
            QMessageBox::information(this, "HappyMac",
                                     QString("%1 is running. Shut it down before "
                                             "removing it.").arg(e->config.name));
            return;
        }
        QDialog dialog(this);
        dialog.setWindowTitle("Remove machine");
        auto* v = new QVBoxLayout(&dialog);
        auto* question = new QLabel(
            QString("Remove \"%1\" from the list?").arg(e->config.name), &dialog);
        v->addWidget(question);
        auto* wipe = new QCheckBox("Also delete the machine's folder and "
                                   "everything in it:", &dialog);
        wipe->setEnabled(QDir(e->folder).exists());
        v->addWidget(wipe);
        // the folder on its own wrapped line
        auto* where = new QLabel(QDir::toNativeSeparators(e->folder), &dialog);
        where->setWordWrap(true);
        where->setTextInteractionFlags(Qt::TextSelectableByMouse);
        where->setIndent(22);
        v->addWidget(where);
        dialog.setMinimumWidth(460);
        dialog.setMaximumWidth(620);
        auto* warn = new QLabel(
            "Deleting cannot be undone, anything inside the machine's folder are deleted alongside it.", &dialog);
        warn->setWordWrap(true);
        warn->setStyleSheet(darkInUse() ? "color: #ff6b6b;" : "color: #b00020;");
        warn->setVisible(false);
        v->addWidget(warn);
        connect(wipe, &QCheckBox::toggled, warn, &QWidget::setVisible);
        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText("Remove");
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        v->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted) return;

        const QString folder = e->folder;
        const QString name = e->config.name;
        if (wipe->isChecked()) {
            const auto sure = QMessageBox::warning(
                this, "Remove machine",
                QString("Permanently delete %1 and everything in it?")
                    .arg(QDir::toNativeSeparators(folder)),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (sure != QMessageBox::Yes) return;
            if (!QDir(folder).removeRecursively())
                QMessageBox::warning(this, "HappyMac",
                                     QString("Some of %1 could not be deleted.")
                                         .arg(QDir::toNativeSeparators(folder)));
        }
        ManagerSettings s;
        QStringList list = s.machines();
        list.removeAll(folder);
        s.setMachines(list);
        Log::info("manager", "Removed " + name.toStdString() +
                                 (wipe->isChecked() ? " and deleted its folder" : ""));
        reload();
    }

    void about() {
        QMessageBox::about(this, "About HappyMac",
                           QString("<b>HappyMac Machine Manager</b><br>v%1<br>"
                                   "Compiled %2")
                               .arg(kGuiVersion, HAPPYMAC_BUILD_TIMESTAMP));
    }

    std::vector<Entry> entries_;
    MachineTree* list_ = nullptr;
    QLineEdit* search_ = nullptr;
    // each machine's row, by folder
    QMap<QString, QTreeWidgetItem*> items_;
    QLabel* empty_ = nullptr;
    QLabel* counts_ = nullptr;
    QAction* startAction_ = nullptr;
    QAction* settingsAction_ = nullptr;
    QAction* folderAction_ = nullptr;
    QAction* removeAction_ = nullptr;
    QAction* renameAction_ = nullptr;
    QTimer poll_;
};

}  // namespace
