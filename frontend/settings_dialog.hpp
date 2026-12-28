// settings_dialog.hpp - a machine's settings window
// references: none (host-side; each page follows the model's MachineProfile)

#pragma once

// one window for a stopped machine (manager) or a running one (its window)
// the pages follow the profile; the impossible is on the experimental page

#include <algorithm>
#include <initializer_list>
#include <string_view>

#include <QCheckBox>
#include <QColor>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCompleter>
#include <QKeyEvent>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QPixmap>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QVBoxLayout>

#include <functional>
#include <vector>

#include "happymac/media/disk_image.hpp"
#include "happymac/devices/scsi/scsi_cable.hpp"
#include "happymac/devices/serial/serial_cable.hpp"
#include "happymac/devices/network/host_router.hpp"
#include "happymac/media/floppy_media.hpp"
#include "happymac/devices/video/host_video.hpp"
#include "happymac/machines/experimental.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine_profile.hpp"
#include "happymac/core/rom_image.hpp"
#include "happymac/machines/startup_device.hpp"

#include "frontend_common.hpp"
#include "machine_config.hpp"
#include "new_floppy_dialog.hpp"
#include "emulation_thread.hpp"
#include "busy_window.hpp"
#include "disk_browser.hpp"
#include "model_picker.hpp"

namespace {

// the running machine using a disk image, by name
inline QString machineUsingDisk(const QString& path);

class SettingsDialog : public QDialog {
public:
    enum Page { kMachine, kDisplay, kFloppy, kHardDisks, kCdRom, kMachineExtensions, kExtra,
                kExperimental, kPageCount };

    SettingsDialog(const MachineConfig& config, QWidget* parent,
                   Page start = kMachine)
        : QDialog(parent), config_(config) {
        setWindowTitle(QString("Machine settings for \"%1\"").arg(config.name));
        // modal to its opener only, so the disk browser still takes input
        if (parent) setWindowModality(Qt::WindowModal);

        auto* outer = new QVBoxLayout(this);
        auto* body = new QHBoxLayout;
        outer->addLayout(body, 1);

        // the sidebar: the control panel's 33-pixel icons, names beneath
        sidebar_ = new QListWidget(this);
        struct SidebarEntry { const char* name; const char* icon; };
        const std::initializer_list<SidebarEntry> entries = {SidebarEntry{"Machine", "machine"},
                                      SidebarEntry{"Display", "display"},
                                      SidebarEntry{"Floppy Drives", "floppy_drives"},
                                      SidebarEntry{"Hard Disks", "hard_disks"},
                                      SidebarEntry{"CD-ROM Drives", "cd_rom_drives"},
                                      SidebarEntry{"Machine Extensions", "machine_extensions"},
                                      SidebarEntry{"Extra", "extra"},
                                      SidebarEntry{"Experimental", "experimental"}};
        // items fit the widest name in this system's font, never below windows' size
        const QFontMetrics metrics(sidebar_->font());
        int itemWidth = 136;
        for (const SidebarEntry& e : entries)
            itemWidth = std::max(itemWidth, metrics.horizontalAdvance(QString::fromLatin1(e.name)) + 16);
        const int itemHeight = std::max(64, 33 + metrics.height() + 15);
        for (const SidebarEntry& e : entries) {
            auto* item = new QListWidgetItem(
                pixelIcon(QString(":/icons/%1.png").arg(e.icon)),
                QString::fromLatin1(e.name), sidebar_);
            item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
            item->setSizeHint(QSize(itemWidth, itemHeight));
        }
        sidebar_->setViewMode(QListView::IconMode);
        sidebar_->setFlow(QListView::TopToBottom);
        sidebar_->setWrapping(false);
        sidebar_->setMovement(QListView::Static);
        sidebar_->setResizeMode(QListView::Adjust);
        sidebar_->setUniformItemSizes(true);
        sidebar_->setIconSize(QSize(33, 33));
        sidebar_->setSpacing(4);
        // a dark sidebar marks its own selection
        if (darkInUse())
            sidebar_->setStyleSheet(
                "QListWidget { outline: 0; }"
                "QListWidget::item { border: none; }"
                "QListWidget::item:selected { background: #2d4f73; }"
                "QListWidget::item:hover:!selected { background: #3b3b3b; }");
        // every page in view: no scroll bars, the list as tall as its items
        sidebar_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sidebar_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        const int sidebarSpacing = 4;
        const int frame = 2 * sidebar_->frameWidth();
        sidebar_->setFixedWidth(std::max(150, itemWidth + 2 * sidebarSpacing + frame));
        sidebar_->setMinimumHeight(int(entries.size()) * (itemHeight + 2 * sidebarSpacing) +
                                   sidebarSpacing + frame);
        body->addWidget(sidebar_);

        pages_ = new QStackedWidget(this);
        pages_->addWidget(buildMachinePage());
        pages_->addWidget(buildDisplayPage());
        pages_->addWidget(buildFloppyPage());
        pages_->addWidget(buildHardDiskPage());
        pages_->addWidget(buildCdRomPage());
        pages_->addWidget(buildMachineExtensionsPage());
        pages_->addWidget(buildExtraPage());
        pages_->addWidget(buildExperimentalPage());
        // the open page's name above it, in line with its content
        pageTitle_ = new QLabel(this);
        QFont titleFont = pageTitle_->font();
        titleFont.setPointSizeF(titleFont.pointSizeF() * 1.6);
        titleFont.setBold(true);
        pageTitle_->setFont(titleFont);
        pageTitle_->setContentsMargins(
            style()->pixelMetric(QStyle::PM_LayoutLeftMargin), 0, 0, 0);
        auto* right = new QVBoxLayout;
        right->setSpacing(0);
        right->addWidget(pageTitle_);
        right->addWidget(pages_, 1);
        body->addLayout(right, 1);
        connect(sidebar_, &QListWidget::currentRowChanged, this, [this](int row) {
            pages_->setCurrentIndex(row);
            if (const QListWidgetItem* item = sidebar_->item(row))
                pageTitle_->setText(item->text());
        });

        auto* buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        connect(buttons, &QDialogButtonBox::accepted, this,
                &SettingsDialog::acceptIfValid);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        outer->addWidget(buttons);

        load();
        modelChanged();
        sidebar_->setCurrentRow(start);
        // a page the model lacks is not opened
        if (sidebar_->item(start)->isHidden()) sidebar_->setCurrentRow(kMachine);
        resize(760, 520);
    }

    // the edited copy; meaningful once accepted
    MachineConfig result() const { return config_; }

    // asked on ok, before closing; false keeps the window open
    void setConfirm(std::function<bool(const MachineConfig&)> confirm) {
        confirm_ = std::move(confirm);
    }

protected:
    // a page that makes the window taller must not push its title bar off the screen
    void resizeEvent(QResizeEvent* e) override {
        QDialog::resizeEvent(e);
        QTimer::singleShot(0, this, [this] {
            if (!isVisible()) return;
            const int top = screen()->availableGeometry().top();
            if (frameGeometry().top() < top) move(frameGeometry().left(), top);
        });
    }

private:
    // --- building ---

    // an icon sharp at high dpi: the picture and its unsmoothed double
    static QIcon pixelIcon(const QString& resource) {
        const QPixmap one(resource);
        QIcon icon;
        icon.addPixmap(one);
        icon.addPixmap(one.scaled(one.size() * 2, Qt::IgnoreAspectRatio,
                                  Qt::FastTransformation));
        return icon;
    }

    static QLabel* heading(const QString& text, QWidget* parent) {
        auto* label = new QLabel(text, parent);
        QFont f = label->font();
        f.setBold(true);
        label->setFont(f);
        return label;
    }
    static QLabel* note(const QString& text, QWidget* parent) {
        auto* label = new QLabel(text, parent);
        label->setWordWrap(true);
        QFont f = label->font();
        f.setPointSizeF(f.pointSizeF() * 0.9);
        label->setFont(f);
        return label;
    }

    // the rows the chosen video source needs
    void showVideoInput() {
        const bool fitted = selectedProfile().videoInput || avCard_->isChecked();
        const QString source = videoInput_->currentData().toString();
        videoInput_->setEnabled(fitted);
        videoFileRow_->setVisible(fitted && source == "file");
        videoCamera_->setVisible(fitted && source == "camera");
        videoSignal_->setVisible(fitted && (source == "file" || source == "camera"));
        if (!videoCamera_->isVisibleTo(videoPortsRow_) || videoCamera_->count()) return;
        // looked for once, when first wanted
        const auto cameras = whileMachineRuns([] { return happymac::HostVideo::cameras(); });
        for (const auto& c : cameras)
            videoCamera_->addItem(QString::fromStdString(c.name), QString::fromStdString(c.id));
        // the one chosen before stays chosen while it is unplugged
        if (!config_.videoInputCamera.isEmpty()) {
            if (videoCamera_->findData(config_.videoInputCamera) < 0)
                videoCamera_->addItem(config_.videoInputCameraName, config_.videoInputCamera);
            videoCamera_->setCurrentIndex(videoCamera_->findData(config_.videoInputCamera));
        }
        if (!videoCamera_->count()) videoCamera_->addItem("No camera found", "");
    }

    // whether the model offers nubus slot `slot`
    static bool slotOffered(const MachineProfile& p, unsigned slot) {
        for (unsigned i = 0; i < p.nuBusCardSlotCount; ++i)
            if (p.nuBusCardSlots[i] == slot) return true;
        if (slot - MachineConfig::kFirstPciSlot < p.pciSlotCount) return true;
        return false;
    }

    static constexpr const char* kChooserTitle = "chooserTitle";

    QWidget* pathRow(QLineEdit*& edit, const QString& caption,
                     const QString& filter, bool clear, bool save = false,
                     const QString& kind = QStringLiteral("rom"),
                     std::function<QString()> makeNew = nullptr) {
        auto* row = new QWidget(this);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        edit = new QLineEdit(row);
        h->addWidget(edit, 1);
        if (makeNew) {
            auto* create = new QPushButton("New...", row);
            h->addWidget(create);
            QLineEdit* into = edit;
            connect(create, &QPushButton::clicked, this, [into, makeNew] {
                const QString path = makeNew();
                if (path.isEmpty()) return;
                into->setText(path);
                emit into->editingFinished();
            });
        }
        auto* browse = new QPushButton("Browse...", row);
        h->addWidget(browse);
        QLineEdit* target = edit;
        connect(browse, &QPushButton::clicked, this,
                [this, target, caption, filter, save, kind] {
            const QString start = target->text().isEmpty()
                                      ? lastDirectory(kind)
                                      : QFileInfo(target->text()).absolutePath();
            // a row that asks for different files by model names its own
            const QString named = target->property(kChooserTitle).toString();
            const QString title = named.isEmpty() ? caption : named;
            const QString path = whileMachineRuns([&] {
                return save ? QFileDialog::getSaveFileName(this, title, start, filter)
                            : QFileDialog::getOpenFileName(this, title, start, filter);
            });
            if (!path.isEmpty()) {
                rememberDirectory(kind, path);
                target->setText(QDir::toNativeSeparators(path));
                emit target->editingFinished();
            }
        });
        if (clear) {
            auto* none = new QPushButton("Clear", row);
            h->addWidget(none);
            connect(none, &QPushButton::clicked, this, [target] {
                target->clear();
                emit target->editingFinished();
            });
        }
        return row;
    }

    QWidget* buildMachinePage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);

        auto* modelRow = new QHBoxLayout;
        modelRow->addWidget(new QLabel("Model:", page));
        model_ = new QComboBox(page);
        auto* list = new QStandardItemModel(model_);
        // each category once, its models in listing order
        QStringList categories;
        for (const ModelListing& m : kModelListings)
            if (!categories.contains(QString::fromLatin1(m.category)))
                categories << QString::fromLatin1(m.category);
        for (const QString& category : categories) {
            auto* header = new QStandardItem(category);
            header->setFlags(Qt::NoItemFlags);
            QFont f = header->font();
            f.setBold(true);
            header->setFont(f);
            list->appendRow(header);
            for (const ModelListing& m : kModelListings) {
                if (category != QString::fromLatin1(m.category)) continue;
                if (!m.offered) continue;  // built, but does not boot
                const MachineProfile& p = happymac::profileFor(m.kind);
                // a model's speeds share one entry, whose data is the speed chosen
                if (listedAsAnotherSpeed(m.kind)) continue;
                const SpeedFamily* family = speedFamily(m.kind);
                auto* item = new QStandardItem("    " + modelLabel(p, family ? family->name : nullptr));
                item->setData(QString::fromLatin1(p.id), Qt::UserRole);
                list->appendRow(item);
            }
        }
        model_->setModel(list);
        // the model box can be searched; tab or enter takes a suggestion
        model_->setEditable(true);
        model_->setInsertPolicy(QComboBox::NoInsert);
        model_->lineEdit()->setPlaceholderText("Search...");
        QStringList names;
        for (int i = 0; i < list->rowCount(); ++i)
            if (!list->item(i)->data(Qt::UserRole).toString().isEmpty())
                names << list->item(i)->text().trimmed();
        // each speed's own name can be typed too
        for (const SpeedFamily& f : speedFamilies())
            for (const SpeedFamily::Speed& s : f.speeds) {
                const QString own = modelLabel(happymac::profileFor(s.kind));
                if (!names.contains(own)) names << own;
            }
        modelCompleter_ = new QCompleter(names, model_);
        modelCompleter_->setCaseSensitivity(Qt::CaseInsensitive);
        modelCompleter_->setFilterMode(Qt::MatchContains);
        modelCompleter_->setCompletionMode(QCompleter::PopupCompletion);
        model_->setCompleter(nullptr);
        model_->lineEdit()->setCompleter(modelCompleter_);
        connect(modelCompleter_, qOverload<const QString&>(&QCompleter::activated), this,
                [this](const QString& name) { chooseModelNamed(name); });
        model_->lineEdit()->installEventFilter(this);
        // a filter installed after the completer's is asked first
        modelCompleter_->popup()->installEventFilter(this);
        connect(model_->lineEdit(), &QLineEdit::editingFinished, this, [this] {
            // text naming no model goes back to the chosen one
            if (!chooseModelNamed(model_->lineEdit()->text())) showModelName();
        });
        model_->lineEdit()->addAction(searchIcon(), QLineEdit::LeadingPosition);
        modelRow->addWidget(model_, 1);
        // the whole list, with filters and what each model has
        auto* change = new QPushButton("Change...", page);
        connect(change, &QPushButton::clicked, this, [this] {
            ModelPickerDialog picker(config_.name, selectedModel(), this);
            if (picker.exec() != QDialog::Accepted) return;
            chooseModel(picker.chosen());
            showModelName();
        });
        modelRow->addWidget(change);
        v->addLayout(modelRow);
        connect(model_, &QComboBox::currentIndexChanged, this,
                [this] { modelChanged(); });

        v->addSpacing(8);
        v->addWidget(heading("Machine ROM image", page));
        v->addWidget(note("A ROM image is required for the machine to boot.",
                          page));
        v->addWidget(pathRow(rom_, "Choose a Macintosh ROM",
                             "ROM images (*.ROM *.rom *.bin *.BIN *.uk6 *.UK6);;All files (*)",
                             true));
        autoDetect_ = new QCheckBox("Auto-detect machine from ROM image", page);
        v->addWidget(autoDetect_);
        romInfo_ = note("", page);
        v->addWidget(romInfo_);
        connect(rom_, &QLineEdit::editingFinished, this, [this] { romChanged(); });
        connect(autoDetect_, &QCheckBox::toggled, this, [this] { romChanged(); });

        // only where the display is on a card
        cardRow_ = new QWidget(page);
        auto* cv = new QVBoxLayout(cardRow_);
        cv->setContentsMargins(0, 8, 0, 0);
        cardHeading_ = heading("Video card declaration ROM", cardRow_);
        cv->addWidget(cardHeading_);
        cardNote_ = note("", cardRow_);
        cv->addWidget(cardNote_);
        cv->addWidget(pathRow(cardRom_, "Choose the video card's declaration ROM",
                              "ROM images (*.bin *.BIN *.rom *.ROM *.uk6 *.UK6);;All files (*)",
                              true));
        v->addWidget(cardRow_);

        v->addSpacing(8);
        v->addWidget(heading("Memory", page));
        ramValue_ = new QLabel(page);
        QFont big = ramValue_->font();
        big.setPointSizeF(big.pointSizeF() * 1.2);
        ramValue_->setFont(big);
        v->addWidget(ramValue_);
        auto* sliderRow = new QHBoxLayout;
        ramMin_ = new QLabel(page);
        ramMax_ = new QLabel(page);
        ramSlider_ = new QSlider(Qt::Horizontal, page);
        ramSlider_->setTickPosition(QSlider::TicksBelow);
        ramSlider_->setPageStep(1);
        sliderRow->addWidget(ramMin_);
        sliderRow->addWidget(ramSlider_, 1);
        sliderRow->addWidget(ramMax_);
        v->addLayout(sliderRow);
        ramNote_ = note("", page);
        v->addWidget(ramNote_);
        connect(ramSlider_, &QSlider::valueChanged, this, [this] { showRam(); });

        // only a model sold at more than one speed
        speedRow_ = new QWidget(page);
        auto* sv = new QVBoxLayout(speedRow_);
        sv->setContentsMargins(0, 8, 0, 0);
        sv->addWidget(heading("CPU frequency", speedRow_));
        speedValue_ = new QLabel(speedRow_);
        speedValue_->setFont(big);
        sv->addWidget(speedValue_);
        auto* speedSliderRow = new QHBoxLayout;
        speedMin_ = new QLabel(speedRow_);
        speedMax_ = new QLabel(speedRow_);
        speedSlider_ = new QSlider(Qt::Horizontal, speedRow_);
        speedSlider_->setTickPosition(QSlider::TicksBelow);
        speedSlider_->setPageStep(1);
        speedSlider_->setObjectName("cpuFrequency");
        speedSliderRow->addWidget(speedMin_);
        speedSliderRow->addWidget(speedSlider_, 1);
        speedSliderRow->addWidget(speedMax_);
        sv->addLayout(speedSliderRow);
        speedNote_ = note("", speedRow_);
        sv->addWidget(speedNote_);
        v->addWidget(speedRow_);
        connect(speedSlider_, &QSlider::valueChanged, this, [this](int at) { chooseSpeed(at); });

        // the powerpc's code in blocks: the same results, sooner
        blocksRow_ = new QWidget(page);
        auto* bv = new QVBoxLayout(blocksRow_);
        bv->setContentsMargins(0, 8, 0, 0);
        bv->addWidget(heading("Processor", blocksRow_));
        translatedBlocks_ = new QCheckBox("Run the machine with JIT", blocksRow_);
        bv->addWidget(translatedBlocks_);
        bv->addWidget(note("Run the machine using a JIT rather than a standard interpreter by running the machine's code in prepared blocks instead of one instruction at a time. Allows for increased performance.", blocksRow_));
        v->addWidget(blocksRow_);

        // only where an fpu card is decoded
        fpuRow_ = new QWidget(page);
        auto* fv = new QVBoxLayout(fpuRow_);
        fv->setContentsMargins(0, 8, 0, 0);
        fv->addWidget(heading("Floating-point unit", fpuRow_));
        fpuCard_ = new QCheckBox("Fit an MC68882 FPU card", fpuRow_);
        fv->addWidget(fpuCard_);
        // an MC68LC040 in place of the MC68040, where offered
        lc040_ = new QCheckBox("MC68LC040 fitted in place of the MC68040", fpuRow_);
        fv->addWidget(lc040_);
        v->addWidget(fpuRow_);

        // only where the board takes the parity chip
        parityRow_ = new QWidget(page);
        auto* parityLayout = new QVBoxLayout(parityRow_);
        parityLayout->setContentsMargins(0, 8, 0, 0);
        parityLayout->addWidget(heading("Memory parity", parityRow_));
        parity_ = new QCheckBox("Parity chip and 9-bit SIMMs fitted", parityRow_);
        parityLayout->addWidget(parity_);
        v->addWidget(parityRow_);

        // only where the board has a cache simm slot
        cacheSimmRow_ = new QWidget(page);
        auto* cacheLayout = new QVBoxLayout(cacheSimmRow_);
        cacheLayout->setContentsMargins(0, 8, 0, 0);
        cacheLayout->addWidget(heading("Second-level cache", cacheSimmRow_));
        cacheSimm_ = new QCheckBox("256 KB cache SIMM fitted", cacheSimmRow_);
        cacheLayout->addWidget(cacheSimm_);
        v->addWidget(cacheSimmRow_);

        // only where the board's amu socket takes an MC68851
        pmmuRow_ = new QWidget(page);
        auto* pmmuLayout = new QVBoxLayout(pmmuRow_);
        pmmuLayout->setContentsMargins(0, 8, 0, 0);
        pmmuLayout->addWidget(heading("Memory management", pmmuRow_));
        pmmu_ = new QCheckBox("MC68851 PMMU fitted in place of the AMU", pmmuRow_);
        pmmuLayout->addWidget(pmmu_);
        v->addWidget(pmmuRow_);

        // only for a powerbook: its charger
        powerRow_ = new QWidget(page);
        auto* pv = new QVBoxLayout(powerRow_);
        pv->setContentsMargins(0, 8, 0, 0);
        pv->addWidget(heading("Power", powerRow_));
        powerAdapter_ = new QCheckBox("Power adapter plugged in", powerRow_);
        pv->addWidget(powerAdapter_);
        v->addWidget(powerRow_);

        // a plug in the sound out jack: the machine's stereo to the host
        headphonesRow_ = new QWidget(page);
        auto* hv = new QVBoxLayout(headphonesRow_);
        hv->setContentsMargins(0, 8, 0, 0);
        hv->addWidget(heading("Sound", headphonesRow_));
        headphones_ = new QCheckBox("Headphones plugged into the sound out jack", headphonesRow_);
        hv->addWidget(headphones_);
        v->addWidget(headphonesRow_);

        v->addStretch(1);
        // an experimental model's note, in red at the page's foot
        experimentalModelRow_ = new QWidget(page);
        experimentalModelRow_->setStyleSheet("QLabel { color: #e53935; }");
        auto* xv = new QVBoxLayout(experimentalModelRow_);
        xv->setContentsMargins(0, 8, 0, 0);
        xv->addWidget(heading(QString::fromLatin1(happymac::kExperimentalMachineHeading),
                              experimentalModelRow_));
        experimentalModelNote_ = note("", experimentalModelRow_);
        xv->addWidget(experimentalModelNote_);
        v->addWidget(experimentalModelRow_);
        return page;
    }

    // the display page: brightness, vram, monitor; shown when a row is
    QWidget* buildDisplayPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);

        // only for a powerbook with a brightness control
        brightnessRow_ = new QWidget(page);
        auto* bv = new QVBoxLayout(brightnessRow_);
        bv->setContentsMargins(0, 0, 0, 8);
        bv->addWidget(heading("Brightness", brightnessRow_));
        auto* brow = new QHBoxLayout;
        brow->addWidget(new QLabel("Dim", brightnessRow_));
        brightness_ = new QSlider(Qt::Horizontal, brightnessRow_);
        brightness_->setRange(0, 255);
        brow->addWidget(brightness_, 1);
        brow->addWidget(new QLabel("Bright", brightnessRow_));
        bv->addLayout(brow);
        v->addWidget(brightnessRow_);

        // only where built-in video takes vram simms
        vramRow_ = new QWidget(page);
        auto* vv = new QVBoxLayout(vramRow_);
        vv->setContentsMargins(0, 0, 0, 8);
        vv->addWidget(heading("Video RAM", vramRow_));
        vram_ = new QComboBox(vramRow_);
        vv->addWidget(vram_);
        v->addWidget(vramRow_);

        // only where built-in video drives several monitors
        monitorRow_ = new QWidget(page);
        auto* mv = new QVBoxLayout(monitorRow_);
        mv->setContentsMargins(0, 0, 0, 8);
        mv->addWidget(heading("Monitor", monitorRow_));
        monitorNote_ = note("", monitorRow_);
        mv->addWidget(monitorNote_);
        // an optional external video card
        videoCard_ = new QCheckBox("Fit a video card", monitorRow_);
        mv->addWidget(videoCard_);
        monitor_ = new QComboBox(monitorRow_);
        mv->addWidget(monitor_);
        v->addWidget(monitorRow_);

        videoPortsRow_ = new QWidget(page);
        auto* pv = new QVBoxLayout(videoPortsRow_);
        pv->setContentsMargins(0, 0, 0, 0);
        pv->addWidget(heading("Video input", videoPortsRow_));
        avCard_ = new QCheckBox("Use the audio/video card (adds a video input)", videoPortsRow_);
        connect(avCard_, &QCheckBox::toggled, this, [this] { showVideoInput(); });
        pv->addWidget(avCard_);
        videoInput_ = new QComboBox(videoPortsRow_);
        videoInput_->addItem("Nothing connected", "");
        videoInput_->addItem("Color bars (NTSC)", "bars");
        videoInput_->addItem("Color bars (PAL)", "pal-bars");
        const bool movies = happymac::HostVideo::supported();
        videoInput_->addItem(movies ? "Picture or movie file" : "Picture file", "file");
        if (movies) videoInput_->addItem("Camera", "camera");
        pv->addWidget(videoInput_);
        videoFileRow_ = pathRow(videoFile_, movies ? "Choose a picture or a movie" : "Choose a picture",
                                movies ? "Pictures and movies (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.mp4 *.m4v *.mov "
                                         "*.avi *.wmv *.mkv *.mpg *.mpeg);;All files (*)"
                                       : "Pictures (*.png *.jpg *.jpeg *.bmp *.gif *.webp);;All files (*)",
                                false, false, "video");
        pv->addWidget(videoFileRow_);
        videoCamera_ = new QComboBox(videoPortsRow_);
        pv->addWidget(videoCamera_);
        videoSignal_ = new QComboBox(videoPortsRow_);
        videoSignal_->addItem("NTSC signal", false);
        videoSignal_->addItem("PAL signal", true);
        pv->addWidget(videoSignal_);
        connect(videoInput_, &QComboBox::currentIndexChanged, this, [this] { showVideoInput(); });
        television_ = new QCheckBox("Connect a television to the video output", videoPortsRow_);
        television_->setToolTip("Allows the television to open in its own window. Requires 4 MB of VRAM.");
        pv->addWidget(television_);
        v->addWidget(videoPortsRow_);

        v->addStretch(1);
        return page;
    }

    // the floppy drives page: one row a drive position
    // the first is the model's own; extra positions are a choice
    QWidget* buildFloppyPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);
        otherBays_ = note("", page);
        v->addWidget(otherBays_);

        floppyTable_ = new QTableWidget(1 + MachineConfig::kFloppyBays, 5, page);
        floppyTable_->setHorizontalHeaderLabels({"Drive", "Type", "Disk", "Size", "Read-only"});
        floppyTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        floppyTable_->setSelectionMode(QAbstractItemView::SingleSelection);
        floppyTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        floppyTable_->verticalHeader()->hide();
        floppyTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        for (int c : {0, 1, 3, 4})
            floppyTable_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        floppyTable_->horizontalHeader()->setHighlightSections(false);
        for (int row = 0; row < floppyTable_->rowCount(); ++row)
            for (int c : {0, 1, 2, 3}) floppyTable_->setItem(row, c, new QTableWidgetItem);

        // a read-only box, centred; using it selects its row
        auto readOnlyCell = [this](QCheckBox*& box, int row) {
            auto* cell = new QWidget(floppyTable_);
            auto* h = new QHBoxLayout(cell);
            h->setContentsMargins(0, 0, 0, 0);
            h->setAlignment(Qt::AlignCenter);
            box = new QCheckBox(cell);
            box->setToolTip("The disk is write protected.");
            h->addWidget(box);
            QCheckBox* b = box;
            // clicked is the user's own; "no" leaves the protection on
            connect(b, &QCheckBox::clicked, this, [this, b, row](bool on) {
                floppyTable_->selectRow(row);
                if (!on && !confirmWritableFloppies(this)) b->setChecked(true);
            });
            floppyTable_->setCellWidget(row, 4, cell);
        };
        floppy_ = new QLineEdit(page);
        floppy_->hide();
        readOnlyCell(floppyReadOnly_, 0);
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i) {
            bayDisk_[i] = new QLineEdit(page);
            bayDisk_[i]->hide();
            bayKind_[i] = new QComboBox(floppyTable_);
            const int row = 1 + i;
            connect(bayKind_[i], &QComboBox::activated, this, [this, row] {
                floppyTable_->selectRow(row);
            });
            floppyTable_->setCellWidget(row, 1, bayKind_[i]);
            readOnlyCell(bayReadOnly_[i], row);
        }
        for (int row = 0; row < floppyTable_->rowCount(); ++row)
            connect(floppyEdit(row), &QLineEdit::textChanged, this, [this] { refreshFloppyRows(); });
        connect(floppyTable_, &QTableWidget::itemSelectionChanged, this,
                [this] { floppyButtonsChanged(); });
        connect(floppyTable_, &QTableWidget::cellDoubleClicked, this,
                [this](int row, int) { chooseFloppy(row); });
        v->addWidget(floppyTable_, 1);

        auto* buttons = new QHBoxLayout;
        newFloppy_ = new QPushButton("New...", page);
        newFloppy_->setToolTip("Create a blank disk.");
        chooseFloppy_ = new QPushButton("Choose...", page);
        chooseFloppy_->setToolTip("Choose a disk image to be inserted inside of the selected drive.");
        ejectFloppy_ = new QPushButton("Eject", page);
        ejectFloppy_->setToolTip("Ejects the disk inserted inside the selected drive.");
        browseFloppy_ = new QPushButton("Browse...", page);
        browseFloppy_->setToolTip("Open the Disk Browser.");
        for (QPushButton* b : {newFloppy_, chooseFloppy_, ejectFloppy_, browseFloppy_})
            buttons->addWidget(b);
        buttons->addStretch(1);
        v->addLayout(buttons);
        connect(newFloppy_, &QPushButton::clicked, this, [this] { newFloppyFor(selectedFloppyRow()); });
        connect(chooseFloppy_, &QPushButton::clicked, this, [this] { chooseFloppy(selectedFloppyRow()); });
        connect(ejectFloppy_, &QPushButton::clicked, this, [this] {
            if (QLineEdit* e = floppyEdit(selectedFloppyRow())) e->clear();
        });
        connect(browseFloppy_, &QPushButton::clicked, this, [this] {
            if (QLineEdit* e = floppyEdit(selectedFloppyRow()))
                browseDiskImage(QDir::fromNativeSeparators(e->text().trimmed()));
        });
        floppyTable_->selectRow(0);
        floppyButtonsChanged();
        return page;
    }

    // --- the rows of the floppy drives page ---

    // row 0 the first position; row 1 + i extra position i
    QLineEdit* floppyEdit(int row) const {
        if (row == 0) return floppy_;
        if (row >= 1 && row <= MachineConfig::kFloppyBays) return bayDisk_[row - 1];
        return nullptr;
    }
    int selectedFloppyRow() const {
        const auto rows = floppyTable_->selectionModel()->selectedRows();
        return rows.isEmpty() ? -1 : rows.first().row();
    }
    // whether the model has extra position i
    bool bayFitted(int i) const {
        return size_t(i) < happymac::floppyBaysFor(selectedProfile().kind).size();
    }
    QString floppyRowName(int row) const {
        if (row == 0)
            return selectedProfile().internalFloppyDrives == 0 ? "External drive" : "Internal drive";
        return bayName_[row - 1];
    }
    // what a row's drive reads, best first
    std::vector<happymac::FloppyMedium> floppyRowMedia(int row) const {
        if (row == 0) return happymac::floppyMediaForProfile(selectedProfile());
        return happymac::floppyMediaFor(happymac::floppyKindFromName(
            bayKind_[row - 1]->currentData().toString().toStdString()));
    }
    static QString floppyKindLabel(happymac::FloppyKind k) {
        switch (k) {
            case happymac::FloppyKind::None: return "Not fitted";
            case happymac::FloppyKind::Drive400K: return "400K drive";
            case happymac::FloppyKind::Drive800K: return "800K drive";
            case happymac::FloppyKind::SuperDrive: return "SuperDrive (1.44 MB)";
        }
        return QString();
    }

    void refreshFloppyRows() {
        const MachineProfile& p = selectedProfile();
        floppyTable_->item(0, 1)->setText(p.twiggyDrive ? QString("Twiggy drive")
                                                       : floppyKindLabel(happymac::firstFloppyKindFor(p)));
        for (int row = 0; row < floppyTable_->rowCount(); ++row) {
            floppyTable_->setRowHidden(row, row > 0 && !bayFitted(row - 1));
            floppyTable_->item(row, 0)->setText(floppyRowName(row));
            const QString path = QDir::fromNativeSeparators(floppyEdit(row)->text().trimmed());
            QTableWidgetItem* name = floppyTable_->item(row, 2);
            QTableWidgetItem* size = floppyTable_->item(row, 3);
            const bool missing = !path.isEmpty() && !QFileInfo::exists(path);
            name->setText(path.isEmpty() ? QString("No disk") : shortDiskName(path));
            name->setToolTip(QDir::toNativeSeparators(path));
            size->setText(path.isEmpty() ? QString() : diskSizeText(path));
            const QColor colour = missing ? QColor("#e53935")
                                          : floppyTable_->palette().color(
                                                path.isEmpty() ? QPalette::PlaceholderText
                                                               : QPalette::Text);
            name->setForeground(colour);
            size->setForeground(colour);
        }
        // the selection may be on a row the new model lacks
        const int row = selectedFloppyRow();
        if (row < 0 || floppyTable_->isRowHidden(row)) floppyTable_->selectRow(0);
        floppyButtonsChanged();
    }

    void floppyButtonsChanged() {
        QLineEdit* e = floppyEdit(selectedFloppyRow());
        const bool any = e != nullptr;
        const bool disk = any && !e->text().trimmed().isEmpty();
        newFloppy_->setEnabled(any);
        chooseFloppy_->setEnabled(any);
        ejectFloppy_->setVisible(disk);
        browseFloppy_->setVisible(disk);
    }

    void chooseFloppy(int row) {
        QLineEdit* e = floppyEdit(row);
        if (!e) return;
        const QString start = e->text().isEmpty() ? lastDirectory("floppy")
                                                  : QFileInfo(e->text()).absolutePath();
        const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
            this, QString("Choose a floppy disk image for the %1").arg(floppyRowName(row).toLower()),
            start, "Floppy images (*.img *.dsk *.image *.dc42 *.moof *.bin);;All files (*)"); });
        if (path.isEmpty()) return;
        rememberDirectory("floppy", path);
        e->setText(QDir::toNativeSeparators(path));
    }

    void newFloppyFor(int row) {
        QLineEdit* e = floppyEdit(row);
        if (!e) return;
        // only what this position's drive can read
        const auto media = floppyRowMedia(row);
        if (media.empty()) {
            QMessageBox::information(this, "New Floppy Disk",
                                     "There is no drive fitted in this position. "
                                     "Choose a drive first.");
            return;
        }
        const QString path = newFloppyDisk(this, floppyRowName(row), media);
        if (!path.isEmpty()) e->setText(path);
    }

    // open an image in the disk browser; read-only if in use
    void browseDiskImage(const QString& path) {
        if (!QFileInfo::exists(path)) {
            QMessageBox::warning(this, "Disk Browser",
                                 QString("%1 does not exist.").arg(QDir::toNativeSeparators(path)));
            return;
        }
        browser::DiskBrowser::open(this, path, [](const QString& p) { return machineUsingDisk(p); });
    }

    // the hard disks page: one row a disk; ids held elsewhere greyed out
    QWidget* buildHardDiskPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);

        // the powerbook 150's internal drive is the one ATA row

        diskTable_ = new QTableWidget(0, kDiskColumns, page);
        diskTable_->setHorizontalHeaderLabels({"Name", "Type", "ID", "Bus Type", "Size", "Read-only"});
        diskTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        diskTable_->setSelectionMode(QAbstractItemView::SingleSelection);
        diskTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        diskTable_->verticalHeader()->hide();
        diskTable_->horizontalHeader()->setSectionResizeMode(kDiskName, QHeaderView::Stretch);
        for (int c = 1; c < kDiskColumns; ++c)
            diskTable_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        diskTable_->horizontalHeader()->setHighlightSections(false);
        connect(diskTable_, &QTableWidget::itemSelectionChanged, this,
                [this] { diskButtonsChanged(); });
        v->addWidget(diskTable_, 1);

        auto* buttons = new QHBoxLayout;
        newDisk_ = new QPushButton("New...", page);
        newDisk_->setToolTip("Create a blank disk image.");
        addDisk_ = new QPushButton("Add...", page);
        addDisk_->setToolTip("Insert an already existing disk image.");
        removeDisk_ = new QPushButton("Remove", page);
        removeDisk_->setToolTip("Detaches the disk off the SCSI bus.");
        deleteDisk_ = new QPushButton("Delete", page);
        deleteDisk_->setToolTip("Detaches the disk and deletes it.");
        browseDisk_ = new QPushButton("Browse...", page);
        browseDisk_->setToolTip("Open the Disk Browser.");
        for (QPushButton* b : {newDisk_, addDisk_, removeDisk_, deleteDisk_, browseDisk_})
            buttons->addWidget(b);
        buttons->addStretch(1);
        v->addLayout(buttons);
        connect(newDisk_, &QPushButton::clicked, this, [this] { newDiskImage(); });
        connect(addDisk_, &QPushButton::clicked, this, [this] { addDiskImages(); });
        connect(removeDisk_, &QPushButton::clicked, this, [this] { removeSelectedDisk(false); });
        connect(deleteDisk_, &QPushButton::clicked, this, [this] { removeSelectedDisk(true); });
        connect(browseDisk_, &QPushButton::clicked, this, [this] {
            if (const int row = selectedDiskRow(); row >= 0) browseDiskImage(diskPath(row));
        });
        connect(diskTable_, &QTableWidget::cellDoubleClicked, this,
                [this](int row, int) { browseDiskImage(diskPath(row)); });
        diskButtonsChanged();

        // the startup disk, where the rom reads it
        startupRow_ = new QWidget(page);
        auto* sv = new QVBoxLayout(startupRow_);
        sv->setContentsMargins(0, 0, 0, 0);
        sv->addWidget(heading("Startup disk", startupRow_));
        auto* startupLine = new QHBoxLayout();
        startupLine->addWidget(new QLabel("Start from:", startupRow_));
        startup_ = new QComboBox(startupRow_);
        startup_->addItem("Default (whatever the Macintosh picks)",
                          MachineConfig::kStartupAsTheMacChose);
        startup_->addItem("The first disk found", MachineConfig::kStartupFirstFound);
        for (int id = 0; id < MachineConfig::kScsiIds; ++id)
            startup_->addItem(QString("ID %1").arg(id), id);
        startupLine->addWidget(startup_, 1);
        sv->addLayout(startupLine);
        v->addWidget(startupRow_);

        // the scsi port's cable to other emulated machines
        v->addWidget(heading("SCSI cable", page));
        v->addWidget(note("Connects the drive to an SCSI cable so that other machines can connect to the same disk.", page));
        auto* cableRow = new QHBoxLayout();
        cableRow->addWidget(new QLabel("Cable:", page));
        scsiCable_ = new QComboBox(page);
        scsiCable_->addItem("Not connected", 0u);
        for (unsigned n = 1; n <= happymac::ScsiCable::kCables; ++n)
            scsiCable_->addItem(QString("Cable %1").arg(n), n);
        cableRow->addWidget(scsiCable_);
        cableRow->addStretch(1);
        v->addLayout(cableRow);

        // only where the rom has scsi disk mode
        scsiAdapterRow_ = new QWidget(page);
        auto* av = new QVBoxLayout(scsiAdapterRow_);
        av->setContentsMargins(0, 0, 0, 0);
        scsiDiskAdapter_ = new QCheckBox("HDI-30 SCSI Disk Adapter cable fitted",
                                         scsiAdapterRow_);
        av->addWidget(scsiDiskAdapter_);
        av->addWidget(note("Boots the machine to SCSI disk mode.",
                           scsiAdapterRow_));
        v->addWidget(scsiAdapterRow_);

        // the drives' 13 s spin-up skipped
        instantDisks_ = new QCheckBox("Allow the drive to instantly answer after a startup", page);
        v->addWidget(instantDisks_);
        return page;
    }

    // the machine extensions page: cards in the nubus slots
    // a row per possible slot, shown for those the model has
    QWidget* buildMachineExtensionsPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);
        nuBusRow_ = new QWidget(page);
        auto* nv = new QVBoxLayout(nuBusRow_);
        nv->setContentsMargins(0, 0, 0, 0);
        nuBusHeading_ = heading("NuBus cards", nuBusRow_);
        nv->addWidget(nuBusHeading_);
        nuBusNote_ = note("", nuBusRow_);
        nv->addWidget(nuBusNote_);
        for (unsigned slot = 0x9; slot <= MachineConfig::kLastSlot; ++slot) {
            auto* slotRow = new QWidget(nuBusRow_);
            auto* sv = new QVBoxLayout(slotRow);
            sv->setContentsMargins(0, 0, 0, 0);
            slotCardLabel_[slot - 0x9] = new QLabel(slotRow);
            sv->addWidget(slotCardLabel_[slot - 0x9]);
            sv->addWidget(pathRow(slotCardRom_[slot - 0x9],
                                  "Choose the card's declaration ROM",
                                  "ROM images (*.bin *.BIN *.rom *.ROM);;All files (*)", true));
            slotCardRow_[slot - 0x9] = slotRow;
            nv->addWidget(slotRow);
            if (slot == 0x9)
                connect(slotCardRom_[0], &QLineEdit::textChanged, this,
                        [this](const QString&) { syncAdapterFpu(); });
        }
        v->addWidget(nuBusRow_);

        // only where the pds slot takes a card
        pdsRow_ = new QWidget(page);
        auto* pv = new QVBoxLayout(pdsRow_);
        pv->setContentsMargins(0, 0, 0, 0);
        pv->addWidget(heading("Processor-direct slot", pdsRow_));
        pv->addWidget(note("Holds an LC Ethernet Card and allows for the machine to interact with other machines via AppleShare when fitted, the functionality itself is optional and could be left blank.", pdsRow_));
        pv->addWidget(new QLabel("Apple LC Ethernet Card declaration ROM (the AAUI card or the twisted-pair card)", pdsRow_));
        pv->addWidget(pathRow(pdsCardRom_, "Choose the LC Ethernet Card's declaration ROM",
                              "ROM images (*.bin *.BIN *.rom *.ROM);;All files (*)", true));
        v->addWidget(pdsRow_);

        // only where the colour panel has its own rom
        panelRow_ = new QWidget(page);
        auto* lv = new QVBoxLayout(panelRow_);
        lv->setContentsMargins(0, 0, 0, 0);
        lv->addWidget(heading("Color panel declaration ROM", panelRow_));
        lv->addWidget(note("Required for the machine's main display to show a picture.",
                           panelRow_));
        lv->addWidget(pathRow(panelRom_, "Choose the color panel's declaration ROM",
                              "ROM images (*.bin *.BIN *.rom *.ROM);;All files (*)", true));
        v->addWidget(panelRow_);

        // only for a model that docks
        vramCardRow_ = new QWidget(page);
        auto* hv = new QVBoxLayout(vramCardRow_);
        hv->setContentsMargins(0, 0, 0, 0);
        hv->addWidget(heading("VRAM expansion card", vramCardRow_));
        hv->addWidget(note("Apple's card for the processor-direct slot, which adds a second monitor. It needs the card's declaration ROM and could be left blank.",
                           vramCardRow_));
        hv->addWidget(pathRow(vramCardRom_, "Choose the VRAM expansion card's declaration ROM",
                              "ROM images (*.bin *.BIN *.rom *.ROM);;All files (*)", true));
        vramCardSimms_ = new QCheckBox("Card's VRAM SIMMs fitted (doubles its video memory)", vramCardRow_);
        hv->addWidget(vramCardSimms_);
        hv->addWidget(new QLabel("Monitor on the card", vramCardRow_));
        vramCardMonitor_ = new QComboBox(vramCardRow_);
        for (const happymac::Monitor* m : happymac::kHpvMonitors)
            vramCardMonitor_->addItem(QString::fromLatin1(m->name));
        hv->addWidget(vramCardMonitor_);
        v->addWidget(vramCardRow_);

        dockRow_ = new QWidget(page);
        auto* dv = new QVBoxLayout(dockRow_);
        dv->setContentsMargins(0, 0, 0, 0);
        dv->addWidget(heading("Duo Dock", dockRow_));
        dv->addWidget(note("Provides extra functionality, such as an external monitor. The feature itself is optional and could be left blank.",
                           dockRow_));
        dv->addWidget(pathRow(dockRom_, "Choose the Duo Dock's declaration ROM",
                              "ROM images (*.bin *.BIN *.rom *.ROM);;All files (*)", true));
        connect(dockRom_, &QLineEdit::textChanged, this, [this] { showSerialPorts(); });
        dockVramSimm_ = new QCheckBox("Dock's 512 KB VRAM SIMM fitted", dockRow_);
        dv->addWidget(dockVramSimm_);
        dockFpu_ = new QCheckBox("Dock's 68882 FPU fitted", dockRow_);
        dv->addWidget(dockFpu_);
        v->addWidget(dockRow_);

        // an ethernet port: built in, on a card, or a nubus card
        ethernetRow_ = new QWidget(page);
        auto* ev = new QVBoxLayout(ethernetRow_);
        ev->setContentsMargins(0, 0, 0, 0);
        ev->addWidget(heading("Ethernet", ethernetRow_));
        // a board built with or without its ethernet
        ethernetFitted_ = new QCheckBox("Built-in Ethernet fitted", ethernetRow_);
        ev->addWidget(ethernetFitted_);
        // an ethernet card in the comm slot
        commSlotEthernet_ = new QCheckBox("Ethernet card in the communication slot", ethernetRow_);
        ev->addWidget(commSlotEthernet_);
        // the slot holds one card
        modemEthernet_ = new QCheckBox("Ethernet and modem card in the PCI expansion slot", ethernetRow_);
        modemEthernet_->setToolTip("Worth noting that the modem isn't connected to a telephone line. Attempting to dial reports \"NO DIALTONE\".");
        ev->addWidget(modemEthernet_);
        connect(modemEthernet_, &QCheckBox::toggled, this, [this](bool on) { if (on) commSlotEthernet_->setChecked(false); });
        connect(commSlotEthernet_, &QCheckBox::toggled, this, [this](bool on) { if (on) modemEthernet_->setChecked(false); });
        ev->addWidget(note("Allows the machine to interact with other machines in the emulator when 2 machines share the same cable.", ethernetRow_));
        auto* cableRow = new QHBoxLayout();
        cableRow->addWidget(new QLabel("Cable:", ethernetRow_));
        ethernetCable_ = new QComboBox(ethernetRow_);
        ethernetCable_->addItem("Not connected", 0u);
        for (unsigned n = 1; n <= happymac::LoopbackCable::kLoopbackCables; ++n)
            ethernetCable_->addItem(QString("Cable %1").arg(n), n);
        cableRow->addWidget(ethernetCable_);
        cableRow->addStretch(1);
        ev->addLayout(cableRow);
        // a router from the cable to this computer's network
        hostNetwork_ = new QCheckBox("Connect the cable to this computer's network (via TCP/IP)", ethernetRow_);
        ev->addWidget(hostNetwork_);
        auto* networkRow = new QHBoxLayout();
        networkRow->addWidget(new QLabel("Network:", ethernetRow_));
        hostNetworkAddress_ = new QLineEdit(ethernetRow_);
        hostNetworkAddress_->setValidator(new QRegularExpressionValidator(
            QRegularExpression("^\\d{1,3}\\.\\d{1,3}\\.\\d{1,3}\\.0$"), hostNetworkAddress_));
        hostNetworkAddress_->setMaximumWidth(140);
        networkRow->addWidget(hostNetworkAddress_);
        networkRow->addWidget(new QLabel("/24", ethernetRow_));
        networkRow->addStretch(1);
        ev->addLayout(networkRow);
        ev->addWidget(note("Allows the machine to reach the Internet through this computer via TCP and UDP. Some System Software versions may require network configuration first via the TCP/IP Control Panel Applet before the internet could be accessed.", ethernetRow_));
        connect(hostNetwork_, &QCheckBox::toggled, hostNetworkAddress_, &QWidget::setEnabled);
        ethernetAddress_ = note("", ethernetRow_);
        ev->addWidget(ethernetAddress_);
        v->addWidget(ethernetRow_);

        // the serial ports' cables to other emulated machines
        v->addWidget(heading("Serial cables", page));
        v->addWidget(note("Connects a serial port to another machine's when both share the same cable. When enabled, it takes the place of the Console debugger.", page));
        auto* serialRow = new QHBoxLayout();
        for (QComboBox** box : {&modemCable_, &printerCable_}) {
            serialRow->addWidget(new QLabel(box == &modemCable_ ? "Modem port:" : "Printer port:", page));
            *box = new QComboBox(page);
            (*box)->addItem("Not connected", 0u);
            for (unsigned n = 1; n <= happymac::SerialCable::kCables; ++n)
                (*box)->addItem(QString("Cable %1").arg(n), n);
            serialRow->addWidget(*box);
        }
        serialRow->addStretch(1);
        v->addLayout(serialRow);
        v->addStretch(1);
        return page;
    }

    // the cd-rom drives page: one row a drive, fitted before start
    // external at any id; the bay's internal one where the model has a bay
    QWidget* buildCdRomPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);

        cdTable_ = new QTableWidget(0, 5, page);
        cdTable_->setHorizontalHeaderLabels({"Disc", "ID", "Location", "Vendor", "Product"});
        cdTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        cdTable_->setSelectionMode(QAbstractItemView::SingleSelection);
        cdTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        cdTable_->verticalHeader()->hide();
        cdTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int c = 1; c < 5; ++c)
            cdTable_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        cdTable_->horizontalHeader()->setHighlightSections(false);
        connect(cdTable_, &QTableWidget::itemSelectionChanged, this, [this] { cdButtonsChanged(); });
        v->addWidget(cdTable_, 1);

        auto* buttons = new QHBoxLayout;
        addCd_ = new QPushButton("Add Drive", page);
        addCd_->setToolTip("Fit another CD-ROM drive.");
        removeCd_ = new QPushButton("Remove Drive", page);
        removeCd_->setToolTip("Take the selected drive off the bus.");
        chooseCd_ = new QPushButton("Insert Disc...", page);
        chooseCd_->setToolTip("Choose the disc image in the selected drive.");
        ejectCd_ = new QPushButton("Eject Disc", page);
        ejectCd_->setToolTip("Leave the selected drive empty.");
        browseCd_ = new QPushButton("Browse...", page);
        browseCd_->setToolTip("Open the Disk Browser.");
        for (QPushButton* b : {addCd_, removeCd_, chooseCd_, ejectCd_, browseCd_}) buttons->addWidget(b);
        buttons->addStretch(1);
        v->addLayout(buttons);
        connect(addCd_, &QPushButton::clicked, this, [this] { addCdDrive(); });
        connect(removeCd_, &QPushButton::clicked, this, [this] {
            if (const int row = selectedCdRow(); row >= 0) {
                // clear the selection while the row is whole
                cdTable_->clearSelection();
                cdTable_->removeRow(row);
                refreshDiskIds();
                cdButtonsChanged();
            }
        });
        connect(chooseCd_, &QPushButton::clicked, this, [this] {
            const int row = selectedCdRow();
            if (row < 0) return;
            const QString start = cdDisc(row).isEmpty() ? lastDirectory("cdrom")
                                                        : QFileInfo(cdDisc(row)).absolutePath();
            const QString path = whileMachineRuns([&] { return QFileDialog::getOpenFileName(
                this, "Choose a CD-ROM disc image", start,
                "CD-ROM images (*.cue *.iso *.img *.dsk *.image *.bin *.cdr *.toast);;All files (*)"); });
            if (path.isEmpty()) return;
            rememberDirectory("cdrom", path);
            setCdDisc(row, path);
        });
        connect(ejectCd_, &QPushButton::clicked, this, [this] {
            if (const int row = selectedCdRow(); row >= 0) setCdDisc(row, QString());
        });
        connect(browseCd_, &QPushButton::clicked, this, [this] {
            if (const int row = selectedCdRow(); row >= 0 && !cdDisc(row).isEmpty()) browseDiskImage(cdDisc(row));
        });
        connect(cdTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (!cdDisc(row).isEmpty()) browseDiskImage(cdDisc(row));
        });
        v->addWidget(note("A CD-ROM mounts only with the Apple CD-ROM extension in the System Folder.", page));
        cdButtonsChanged();
        return page;
    }

    // --- the rows of the cd-rom drives page ---

    // null-safe: a row's cells may be gone while it is removed
    QString cdDisc(int row) const {
        const QTableWidgetItem* item = row >= 0 ? cdTable_->item(row, 0) : nullptr;
        return item ? item->data(Qt::UserRole).toString() : QString();
    }
    QComboBox* cdIdBox(int row) const { return qobject_cast<QComboBox*>(cdTable_->cellWidget(row, 1)); }
    int cdId(int row) const {
        const QComboBox* box = cdIdBox(row);
        return box ? box->currentData().toInt() : -1;
    }
    // the bay's drive on the ide cable takes no scsi id
    bool cdOnIde(int row) const { return cdInternal(row) && selectedProfile().ideCdRom(); }
    QComboBox* cdPlaceBox(int row) const { return qobject_cast<QComboBox*>(cdTable_->cellWidget(row, 2)); }
    bool cdInternal(int row) const {
        const QComboBox* box = cdPlaceBox(row);
        return box && box->currentIndex() == 0;
    }
    QLineEdit* cdVendor(int row) const { return qobject_cast<QLineEdit*>(cdTable_->cellWidget(row, 3)); }
    QComboBox* cdProduct(int row) const { return qobject_cast<QComboBox*>(cdTable_->cellWidget(row, 4)); }
    int cdRowOfWidget(const QWidget* w, int column) const {
        for (int r = 0; r < cdTable_->rowCount(); ++r)
            if (cdTable_->cellWidget(r, column) == w) return r;
        return -1;
    }
    int selectedCdRow() const {
        const auto rows = cdTable_->selectionModel()->selectedRows();
        if (rows.isEmpty()) return -1;
        const int row = rows.first().row();
        return row < cdTable_->rowCount() && cdTable_->item(row, 0) ? row : -1;
    }

    void setCdDisc(int row, const QString& path) {
        QTableWidgetItem* item = cdTable_->item(row, 0);
        item->setData(Qt::UserRole, path);
        item->setText(path.isEmpty() ? QString("No disc") : shortDiskName(path));
        item->setToolTip(path.isEmpty() ? QString() : QDir::toNativeSeparators(path));
        item->setForeground(path.isEmpty() ? palette().color(QPalette::Disabled, QPalette::Text)
                            : QFileInfo::exists(path) ? palette().color(QPalette::Text)
                                                      : QColor("#e53935"));
        cdButtonsChanged();
    }

    void addCdRow(const MachineConfig::CdRomDrive& d) {
        const int row = cdTable_->rowCount();
        cdTable_->insertRow(row);
        cdTable_->setItem(row, 0, new QTableWidgetItem);
        auto* ids = new QComboBox(cdTable_);
        for (int i = 0; i < MachineConfig::kScsiIds; ++i) ids->addItem(QString::number(i), i);
        ids->setCurrentIndex(d.id);
        connect(ids, &QComboBox::currentIndexChanged, this, [this] { refreshDiskIds(); });
        connect(ids, &QComboBox::activated, this, [this, ids] { cdTable_->selectRow(cdRowOfWidget(ids, 1)); });
        cdTable_->setCellWidget(row, 1, ids);
        // internal only in the bay, one drive
        auto* place = new QComboBox(cdTable_);
        place->addItem("Internal");
        place->addItem("External");
        place->setCurrentIndex(d.internal ? 0 : 1);
        connect(place, &QComboBox::currentIndexChanged, this, [this] {
            refreshCdPlaces();
            refreshDiskIds();
        });
        connect(place, &QComboBox::activated, this, [this, place] { cdTable_->selectRow(cdRowOfWidget(place, 2)); });
        cdTable_->setCellWidget(row, 2, place);
        // the INQUIRY strings; the driver matches sony names, so it is a setting
        auto* vendor = new QLineEdit(d.vendor, cdTable_);
        vendor->setMaxLength(8);
        vendor->setFrame(false);
        cdTable_->setCellWidget(row, 3, vendor);
        auto* product = new QComboBox(cdTable_);
        product->setEditable(true);
        product->lineEdit()->setMaxLength(16);
        for (const char* p : ScsiCdRom::kDriverProducts) product->addItem(QString::fromLatin1(p));
        product->setCurrentText(d.product);
        cdTable_->setCellWidget(row, 4, product);
        setCdDisc(row, d.disc);
        refreshCdPlaces();
        refreshDiskIds();
    }

    void addCdDrive() {
        MachineConfig::CdRomDrive d;
        // the bay first, while it is empty
        bool bayTaken = false;
        for (int r = 0; r < cdTable_->rowCount(); ++r) bayTaken = bayTaken || cdInternal(r);
        d.internal = selectedProfile().hasCdRom && !bayTaken;
        d.id = d.internal && selectedProfile().ideCdRom() ? std::max(freeScsiId(), 0) : freeScsiId();
        if (d.id < 0) return;
        addCdRow(d);
        cdTable_->selectRow(cdTable_->rowCount() - 1);
    }

    // the bay holds one drive; elsewhere "internal" is greyed out
    void refreshCdPlaces() {
        const bool bay = selectedProfile().hasCdRom;
        int holder = -1;
        for (int r = 0; r < cdTable_->rowCount(); ++r) {
            QComboBox* place = cdPlaceBox(r);
            if (!bay && place->currentIndex() == 0) {
                const QSignalBlocker quiet(place);
                place->setCurrentIndex(1);
            }
            if (place->currentIndex() == 0) {
                if (holder >= 0) {
                    const QSignalBlocker quiet(place);
                    place->setCurrentIndex(1);
                } else {
                    holder = r;
                }
            }
        }
        for (int r = 0; r < cdTable_->rowCount(); ++r) {
            QComboBox* place = cdPlaceBox(r);
            if (auto* model = qobject_cast<QStandardItemModel*>(place->model()))
                if (QStandardItem* item = model->item(0)) item->setEnabled(bay && (holder < 0 || holder == r));
            // the ide drive has no id, and names itself
            const bool ide = cdOnIde(r);
            cdIdBox(r)->setEnabled(!ide);
            cdIdBox(r)->setToolTip(ide ? "The internal drive is on the IDE cable, so it takes no SCSI ID." : "");
            cdVendor(r)->setEnabled(!ide);
            cdProduct(r)->setEnabled(!ide);
            place->setToolTip(bay ? "The machine's CD-ROM bay holds one drive."
                                  : "This model only supports external CD-ROM drives.");
        }
    }

    void cdButtonsChanged() {
        if (!removeCd_) return;
        const int row = selectedCdRow();
        const bool selected = row >= 0;
        removeCd_->setVisible(selected);
        chooseCd_->setVisible(selected);
        ejectCd_->setVisible(selected && !cdDisc(row).isEmpty());
        browseCd_->setVisible(selected && !cdDisc(row).isEmpty());
        bool room = freeScsiId() >= 0;
        if (!room && selectedProfile().ideCdRom()) {
            room = true;
            for (int r = 0; r < cdTable_->rowCount(); ++r) room = room && !cdInternal(r);
        }
        addCd_->setEnabled(room);
        addCd_->setToolTip(room ? "Fit another CD-ROM drive."
                                             : "All seven SCSI IDs are taken, please remove a disk or drive first before retrying.");
    }

    void loadCdDrives() {
        cdTable_->setRowCount(0);
        for (const auto& d : config_.cdromDrives) addCdRow(d);
        cdButtonsChanged();
    }

    // --- the rows of the hard disks page ---

    // ".../disks/name.img"; the whole path is the tooltip
    static QString shortDiskName(const QString& path) {
        const QFileInfo fi(path);
        const QString folder = fi.absoluteDir().dirName();
        return folder.isEmpty() ? fi.fileName()
                                : QString(".../%1/%2").arg(folder, fi.fileName());
    }
    static QString diskSizeText(const QString& path) {
        const QFileInfo fi(path);
        if (!fi.exists()) return "missing";
        const qint64 bytes = fi.size();
        constexpr qint64 kMegabyte = 1024 * 1024;
        if (bytes >= kMegabyte)
            return QString("%1 MB").arg(QString::number(double(bytes) / double(kMegabyte), 'g', 4));
        return QString("%1 KB").arg((bytes + 1023) / 1024);
    }

    // the hard disk table's columns
    enum DiskColumn { kDiskName, kDiskType, kDiskId, kDiskBus, kDiskSize, kDiskReadOnly, kDiskColumns };

    QString diskPath(int row) const {
        return diskTable_->item(row, kDiskName)->data(Qt::UserRole).toString();
    }
    QComboBox* typeBox(int row) const {
        return qobject_cast<QComboBox*>(diskTable_->cellWidget(row, kDiskType));
    }
    // the row is the internal ide drive's
    bool diskIsAta(int row) const { return typeBox(row)->currentIndex() == 1; }
    // id and bus boxes in their own cells, so an ATA row can hide them
    QComboBox* cellBox(int row, int column) const {
        const QWidget* cell = diskTable_->cellWidget(row, column);
        return cell ? cell->findChild<QComboBox*>() : nullptr;
    }
    QComboBox* idBox(int row) const { return cellBox(row, kDiskId); }
    int diskId(int row) const { return idBox(row)->currentData().toInt(); }
    bool diskExternal(int row) const { return cellBox(row, kDiskBus)->currentIndex() == 1; }
    // a cell holding inner alone
    QWidget* boxCell(QWidget* inner) {
        auto* cell = new QWidget(diskTable_);
        auto* h = new QHBoxLayout(cell);
        h->setContentsMargins(0, 0, 0, 0);
        inner->setParent(cell);
        h->addWidget(inner);
        return cell;
    }
    bool diskReadOnly(int row) const {
        const QWidget* cell = diskTable_->cellWidget(row, kDiskReadOnly);
        const QCheckBox* box = cell ? cell->findChild<QCheckBox*>() : nullptr;
        return box && box->isChecked();
    }
    // the scsi ids the disk rows hold
    QSet<int> diskIdsHeld() const {
        QSet<int> used;
        for (int r = 0; r < diskTable_->rowCount(); ++r)
            if (!diskIsAta(r)) used.insert(diskId(r));
        return used;
    }
    int rowOfWidget(const QWidget* w, int column) const {
        for (int r = 0; r < diskTable_->rowCount(); ++r)
            if (diskTable_->cellWidget(r, column) == w) return r;
        return -1;
    }
    int selectedDiskRow() const {
        const auto rows = diskTable_->selectionModel()->selectedRows();
        return rows.isEmpty() ? -1 : rows.first().row();
    }
    // the ids the cd-rom drives hold
    QSet<int> cdIdsHeld() const {
        QSet<int> ids;
        for (int r = 0; cdTable_ && r < cdTable_->rowCount(); ++r)
            if (const int id = cdId(r); id >= 0 && !cdOnIde(r)) ids.insert(id);
        return ids;
    }
    // the lowest free scsi id, or -1
    int freeScsiId() const {
        QSet<int> used = cdIdsHeld() + diskIdsHeld();
        for (int id = 0; id < MachineConfig::kScsiIds; ++id)
            if (!used.contains(id)) return id;
        return -1;
    }
    bool diskListed(const QString& path) const {
        const QString key = QFileInfo(path).absoluteFilePath().toLower();
        for (int r = 0; r < diskTable_->rowCount(); ++r)
            if (QFileInfo(diskPath(r)).absoluteFilePath().toLower() == key) return true;
        return false;
    }

    void addDiskRow(const QString& path, int id, bool external, bool ata = false,
                    bool readOnly = false) {
        const int row = diskTable_->rowCount();
        diskTable_->insertRow(row);
        auto* name = new QTableWidgetItem(shortDiskName(path));
        name->setData(Qt::UserRole, path);
        name->setToolTip(QDir::toNativeSeparators(path));
        if (!QFileInfo::exists(path)) name->setForeground(QColor("#e53935"));
        diskTable_->setItem(row, kDiskName, name);

        // scsi, or ATA for a powerbook 150's internal drive
        auto* type = new QComboBox(diskTable_);
        type->addItem("SCSI");
        type->addItem("ATA");
        type->setCurrentIndex(ata ? 1 : 0);
        connect(type, &QComboBox::activated, this, [this, type] {
            const int r = rowOfWidget(type, kDiskType);
            diskTable_->selectRow(r);
            // back on the bus, a disk whose id was taken gets a free one
            if (r >= 0 && !diskIsAta(r)) {
                QSet<int> others = cdIdsHeld();
                for (int o = 0; o < diskTable_->rowCount(); ++o)
                    if (o != r && !diskIsAta(o)) others.insert(diskId(o));
                if (others.contains(diskId(r)))
                    if (const int id = freeScsiId(); id >= 0) idBox(r)->setCurrentIndex(id);
            }
            refreshDiskTypes();
        });
        diskTable_->setCellWidget(row, kDiskType, type);

        auto* ids = new QComboBox(diskTable_);
        for (int i = 0; i < MachineConfig::kScsiIds; ++i)
            ids->addItem(QString::number(i), i);
        ids->setCurrentIndex(std::max(0, id));
        QWidget* idCell = boxCell(ids);
        connect(ids, &QComboBox::currentIndexChanged, this, [this] { refreshDiskIds(); });
        connect(ids, &QComboBox::activated, this, [this, idCell] {
            diskTable_->selectRow(rowOfWidget(idCell, kDiskId));
        });
        diskTable_->setCellWidget(row, kDiskId, idCell);

        // the quadra 900's second bus, one id space (its DN)
        auto* bus = new QComboBox(diskTable_);
        bus->addItem("Internal");
        bus->addItem("External");
        bus->setCurrentIndex(external ? 1 : 0);
        QWidget* busCell = boxCell(bus);
        connect(bus, &QComboBox::activated, this, [this, busCell] {
            diskTable_->selectRow(rowOfWidget(busCell, kDiskBus));
        });
        diskTable_->setCellWidget(row, kDiskBus, busCell);

        auto* size = new QTableWidgetItem(diskSizeText(path));
        if (!QFileInfo::exists(path)) size->setForeground(QColor("#e53935"));
        diskTable_->setItem(row, kDiskSize, size);

        // read-only: the file's setting
        auto* cell = new QWidget(diskTable_);
        auto* h = new QHBoxLayout(cell);
        h->setContentsMargins(0, 0, 0, 0);
        h->setAlignment(Qt::AlignCenter);
        auto* box = new QCheckBox(cell);
        box->setChecked(readOnly);
        box->setToolTip("Enables read-only mode, keep in mind you could still write to the disk when in the system, the changes just never get written afterwards.");
        h->addWidget(box);
        connect(box, &QCheckBox::clicked, this, [this, cell] {
            diskTable_->selectRow(rowOfWidget(cell, kDiskReadOnly));
        });
        diskTable_->setCellWidget(row, kDiskReadOnly, cell);
        refreshDiskTypes();
    }

    // one ATA disk at most, with no id or bus
    void refreshDiskTypes() {
        int ataRow = -1;
        for (int r = 0; r < diskTable_->rowCount(); ++r)
            if (diskIsAta(r)) ataRow = r;
        for (int r = 0; r < diskTable_->rowCount(); ++r) {
            const bool ata = diskIsAta(r);
            idBox(r)->setVisible(!ata);
            cellBox(r, kDiskBus)->setVisible(!ata);
            if (auto* model = qobject_cast<QStandardItemModel*>(typeBox(r)->model()))
                if (QStandardItem* item = model->item(1))
                    item->setEnabled(ideOffered_ && (ataRow < 0 || ataRow == r));
        }
        refreshDiskIds();
    }

    // one id space for everything on the bus: others' ids greyed out
    void refreshDiskIds() {
        const QSet<int> used = diskIdsHeld();
        const QSet<int> cds = cdIdsHeld();
        // the startup choices follow the ids
        if (startup_) {
            for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
                QString what = cds.contains(id) ? QString("CD-ROM drive") : QString("nothing");
                for (int r = 0; r < diskTable_->rowCount(); ++r)
                    if (!diskIsAta(r) && diskId(r) == id) what = shortDiskName(diskPath(r));
                startup_->setItemText(startup_->findData(id), QString("ID %1: %2").arg(id).arg(what));
            }
        }
        for (int r = 0; r < diskTable_->rowCount(); ++r) {
            QComboBox* box = idBox(r);
            auto* model = qobject_cast<QStandardItemModel*>(box->model());
            if (!model) continue;
            const int own = diskId(r);
            for (int i = 0; i < box->count(); ++i)
                if (QStandardItem* item = model->item(i))
                    item->setEnabled(i == own || (!used.contains(i) && !cds.contains(i)));
        }
        // each drive's id box greys the ids others hold
        for (int r = 0; cdTable_ && r < cdTable_->rowCount(); ++r) {
            QComboBox* box = cdIdBox(r);
            if (!box) continue;
            auto* model = qobject_cast<QStandardItemModel*>(box->model());
            if (!model) continue;
            const int own = cdId(r);
            QSet<int> others = used;
            for (int o = 0; o < cdTable_->rowCount(); ++o)
                if (o != r && !cdOnIde(o)) others.insert(cdId(o));
            for (int i = 0; i < box->count(); ++i)
                if (QStandardItem* item = model->item(i)) item->setEnabled(i == own || !others.contains(i));
        }
        cdButtonsChanged();
    }

    void diskButtonsChanged() {
        const bool selected = selectedDiskRow() >= 0;
        removeDisk_->setVisible(selected);
        deleteDisk_->setVisible(selected);
        browseDisk_->setVisible(selected);
    }

    void loadDisks() {
        diskTable_->setRowCount(0);
        if (!config_.ideDisk.isEmpty())
            addDiskRow(config_.ideDisk, -1, false, true, config_.ideReadOnly);
        for (int id = 0; id < MachineConfig::kScsiIds; ++id)
            if (!config_.hardDisks[id].isEmpty())
                addDiskRow(config_.hardDisks[id], id, config_.hardDiskExternal[id], false,
                           config_.hardDiskReadOnly[id]);
        diskButtonsChanged();
    }

    static constexpr const char* kHardDiskFilter =
        "Hard disk images (*.img *.dsk *.image *.hda *.vhd *.bin);;All files (*)";

    void addDiskImages() {
        const QStringList paths = whileMachineRuns([&] { return QFileDialog::getOpenFileNames(
            this, "Add hard disk images", lastDirectory("disk"), kHardDiskFilter); });
        if (paths.isEmpty()) return;
        rememberDirectory("disk", paths.first());
        QStringList skipped;
        for (const QString& native : paths) {
            const QString path = QDir::fromNativeSeparators(native);
            if (diskListed(path)) {
                skipped << QString("%1 is on the bus already.").arg(QFileInfo(path).fileName());
                continue;
            }
            const int id = freeScsiId();
            if (id < 0) {
                skipped << "All seven SCSI IDs are in use.";
                break;
            }
            addDiskRow(path, id, false);
            diskTable_->selectRow(diskTable_->rowCount() - 1);
        }
        if (!skipped.isEmpty())
            QMessageBox::information(this, "Hard disks", skipped.join("\n"));
    }

    // a blank disk; the container follows the file name
    void newDiskImage() {
        const int id = freeScsiId();
        if (id < 0) {
            QMessageBox::information(this, "Hard disks", "All seven SCSI IDs are in use.");
            return;
        }
        const QString path = QDir::fromNativeSeparators(whileMachineRuns([&] {
            return QFileDialog::getSaveFileName(
                this, "New hard disk image", lastDirectory("disk"),
                "Raw disk image (*.img);;Virtual hard disk (*.vhd)"); }));
        if (path.isEmpty()) return;
        rememberDirectory("disk", path);

        bool accepted = false;
        const int megabytes = QInputDialog::getInt(
            this, "New Hard Disk",
            "Size in megabytes.\n\nDon't forget to initialize it using a utility like Apple HD SC Setup or Drive Setup!",
            20, 1, 2048, 1, &accepted);
        if (!accepted) return;

        const happymac::DiskImage::Format format =
            happymac::DiskImage::formatForExtension(path.toStdString());
        const size_t blocks = static_cast<size_t>(megabytes) * 1024 * 1024 /
                              happymac::DiskImage::kBlockSize;
        std::string why;
        const bool made = whileShowing(
            this, QString("Creating \"%1\" (%2 MB)...").arg(QFileInfo(path).fileName()).arg(megabytes),
            [&] { return happymac::DiskImage::create(path.toStdString(), blocks, format, &why); });
        if (!made) {
            Log::info("scsi", "Could not create " + QFileInfo(path).fileName().toStdString() +
                                  " - " + why);
            QMessageBox::warning(this, "HappyMac",
                                 QString("%1 could not be created: %2.")
                                     .arg(QFileInfo(path).fileName(),
                                          QString::fromStdString(why)));
            return;
        }
        char detail[256];
        std::snprintf(detail, sizeof detail, "Created %s, %s, %zu blocks",
                      QFileInfo(path).fileName().toStdString().c_str(),
                      happymac::DiskImage::formatName(format), blocks);
        Log::info("scsi", detail);
        if (!diskListed(path)) {
            addDiskRow(path, id, false);
            diskTable_->selectRow(diskTable_->rowCount() - 1);
        }
    }

    // remove the selected disk; with trash, its file too, after asking
    void removeSelectedDisk(bool trash) {
        const int row = selectedDiskRow();
        if (row < 0) return;
        const QString path = diskPath(row);
        if (trash) {
            const auto answer = QMessageBox::question(
                this, "Delete hard disk",
                QString("Move %1 to the trash?\n\nThe disk will additionally get taken off the bus.")
                    .arg(QDir::toNativeSeparators(path)),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) return;
            if (QFileInfo::exists(path) && !QFile::moveToTrash(path)) {
                QMessageBox::warning(this, "HappyMac",
                                     QString("%1 could not be moved to the trash.")
                                         .arg(QDir::toNativeSeparators(path)));
                return;
            }
        }
        diskTable_->removeRow(row);
        refreshDiskIds();
        diskButtonsChanged();
    }

    QWidget* buildExtraPage() {
        auto* page = new QWidget(this);
        auto* v = new QVBoxLayout(page);
        v->addWidget(heading("Stop after", page));
        v->addWidget(note("Stop the machine after a set amount of instructions, leave 0 to leave it continuously running.", page));
        stopAfter_ = new QLineEdit(page);
        stopAfter_->setValidator(new QRegularExpressionValidator(
            QRegularExpression("[0-9]{1,19}"), stopAfter_));
        v->addWidget(stopAfter_);

        v->addSpacing(8);
        turbo_ = new QCheckBox("Turbo (faster than real time)", page);
        v->addWidget(turbo_);
        v->addWidget(note("Run the machine as fast as the host system could, certain features, such as sound, are disabled.", page));

        v->addSpacing(8);
        v->addWidget(heading("Parameter RAM", page));
        v->addWidget(note("Where machine settings and other information are saved. Leave empty to use the machine's folder.", page));
        v->addWidget(pathRow(pram_, "Where to keep this machine's parameter RAM",
                             "Parameter RAM (*.bin);;All files (*)", true, true,
                             "pram"));

        v->addSpacing(8);
        v->addWidget(heading("Clock", page));
        clockFromHost_ = new QCheckBox("Sync time with host machine time", page);
        v->addWidget(clockFromHost_);
        auto* clockRow = new QHBoxLayout;
        clockRow->addWidget(new QLabel("Date and time:", page));
        clockDate_ = new QDateTimeEdit(page);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        clockDate_->setTimeZone(QTimeZone::utc());
#else
        clockDate_->setTimeSpec(Qt::UTC);
#endif
        clockDate_->setDisplayFormat("yyyy-MM-dd HH:mm:ss");
        // the counter's range: 32 bits of seconds from 1904
        clockDate_->setDateTimeRange(clockDateTime(0), clockDateTime(0xFFFFFFFFLL));
        clockRow->addWidget(clockDate_);
        clockRow->addStretch(1);
        v->addLayout(clockRow);
        connect(clockFromHost_, &QCheckBox::toggled, clockDate_,
                [this](bool fromHost) { clockDate_->setEnabled(!fromHost); });

        v->addSpacing(8);
        debug_ = new QCheckBox("Debug logging", page);
        v->addWidget(debug_);
        v->addWidget(note("Adds more verbose detail to the log, useful to determine whether a machine is stuck or not.",
                          page));
        console_ = new QCheckBox("Open the console window when the machine "
                                 "starts", page);
        v->addWidget(console_);
        closeOnShutDown_ = new QCheckBox("Close the window when the machine "
                                         "shuts down", page);
        v->addWidget(closeOnShutDown_);
        closeOnShutDownNote_ = note("", page);
        v->addWidget(closeOnShutDownNote_);
        v->addStretch(1);
        return page;
    }

    // clock seconds since 1904 as a calendar date, no zone applied
    static QDateTime clockDateTime(long long seconds) {
        return QDateTime::fromSecsSinceEpoch(
            seconds + MachineConfig::kMacEpochInUnixSeconds, QTimeZone::utc());
    }
    static long long clockSeconds(const QDateTime& when) {
        return when.toSecsSinceEpoch() - MachineConfig::kMacEpochInUnixSeconds;
    }

    QWidget* buildExperimentalPage() {
        auto* scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* page = new QWidget(scroll);
        auto* v = new QVBoxLayout(page);
        auto* warning = new QLabel(
            "<b>These features are experimental and do not follow real hardware.</b><br><br>Use these at your own risk! They're experimental for a reason, and may break certain machines or not function at all.", page);
        warning->setWordWrap(true);
        warning->setTextFormat(Qt::RichText);
        v->addWidget(warning);
        auto* line = new QFrame(page);
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Sunken);
        v->addWidget(line);

        for (const happymac::ExperimentalFeature& f : happymac::experimentalFeatures()) {
            auto* box = new QCheckBox(QString::fromUtf8(f.name), page);
            v->addWidget(box);
            auto* detail = note(QString::fromUtf8(f.detail), page);
            detail->setIndent(24);
            v->addWidget(detail);
            featureBoxes_.push_back({box, f.flag});
            if (f.flag == &happymac::Experimental::estimatedTiming) estimatedTiming_ = {box, detail};
            if (f.flag == &happymac::Experimental::memoryOverride) {
                auto* row = new QHBoxLayout;
                row->addSpacing(24);
                row->addWidget(new QLabel("Memory:", page));
                overrideMb_ = new QSpinBox(page);
                overrideMb_->setRange(1, int(MachineConfig::kOverrideMaxMegabytes));
                overrideMb_->setSuffix(" MB");
                overrideMb_->setSingleStep(1);
                row->addWidget(overrideMb_);
                row->addStretch(1);
                v->addLayout(row);
                QSpinBox* mb = overrideMb_;
                connect(box, &QCheckBox::toggled, this, [this, mb](bool on) {
                    mb->setEnabled(on);
                    showRam();
                });
            }
            if (f.flag == &happymac::Experimental::displayCard) {
                auto* row = new QHBoxLayout;
                row->addSpacing(24);
                row->addWidget(new QLabel("Screen:", page));
                displayWidth_ = new QSpinBox(page);
                displayHeight_ = new QSpinBox(page);
                for (QSpinBox* side : {displayWidth_, displayHeight_}) {
                    side->setRange(int(happymac::HappyMacDisplayCard::kMinSide),
                                   int(happymac::HappyMacDisplayCard::kMaxSide));
                    side->setAccelerated(true);
                }
                row->addWidget(displayWidth_);
                row->addWidget(new QLabel("x", page));
                row->addWidget(displayHeight_);
                row->addSpacing(12);
                row->addWidget(new QLabel("Slot:", page));
                displaySlot_ = new QComboBox(page);
                row->addWidget(displaySlot_);
                row->addStretch(1);
                v->addLayout(row);
                displayDepths_ = note(QString(), page);
                displayDepths_->setIndent(24);
                v->addWidget(displayDepths_);
                auto* externalRow = new QHBoxLayout;
                externalRow->addSpacing(24);
                displayExternal_ = new QCheckBox(
                    "Use as a second monitor", page);
                externalRow->addWidget(displayExternal_);
                externalRow->addStretch(1);
                v->addLayout(externalRow);
                connect(displayExternal_, &QCheckBox::toggled, this, [this](bool) { showDisplayCard(); });
                connect(box, &QCheckBox::toggled, this, [this](bool) { showDisplayCard(); });
                connect(displayWidth_, &QSpinBox::valueChanged, this, [this](int) { showDisplayCard(); });
                connect(displayHeight_, &QSpinBox::valueChanged, this, [this](int) { showDisplayCard(); });
            }
            if (f.flag == &happymac::Experimental::fasterProcessor) {
                auto* row = new QHBoxLayout;
                row->addSpacing(24);
                row->addWidget(new QLabel("Speed:", page));
                processorMultiplier_ = new QSpinBox(page);
                processorMultiplier_->setRange(int(MachineConfig::kMinProcessorMultiplier),
                                               int(MachineConfig::kMaxProcessorMultiplier));
                processorMultiplier_->setSuffix(" x");
                row->addWidget(processorMultiplier_);
                row->addStretch(1);
                v->addLayout(row);
                QSpinBox* m = processorMultiplier_;
                connect(box, &QCheckBox::toggled, m, &QWidget::setEnabled);
                // its warning, in red as an experimental model's note, while ticked
                auto* warning = new QWidget(page);
                warning->setStyleSheet("QLabel { color: #e53935; }");
                auto* wv = new QVBoxLayout(warning);
                wv->setContentsMargins(24, 6, 0, 0);
                wv->addWidget(heading(QString::fromLatin1(happymac::kFasterProcessorWarningHeading), warning));
                QLabel* text = note(QString("- %1").arg(QString::fromLatin1(happymac::kFasterProcessorWarning)), warning);
                wv->addWidget(text);
                v->addWidget(warning);
                warning->setVisible(box->isChecked());
                connect(box, &QCheckBox::toggled, warning, &QWidget::setVisible);
            }
            v->addSpacing(6);
        }
        v->addStretch(1);
        scroll->setWidget(page);
        return scroll;
    }

    // --- state ---

    void load() {
        chooseModel(config_.model);
        rom_->setText(QDir::toNativeSeparators(config_.rom));
        cardRom_->setText(QDir::toNativeSeparators(config_.declarationRom));
        for (unsigned slot = 0x9; slot <= MachineConfig::kLastSlot; ++slot)
            slotCardRom_[slot - 0x9]->setText(
                QDir::toNativeSeparators(config_.slotCards.value(slot)));
        pdsCardRom_->setText(QDir::toNativeSeparators(config_.pdsCard));
        panelRom_->setText(QDir::toNativeSeparators(config_.panelRom));
        dockRom_->setText(QDir::toNativeSeparators(config_.dock));
        dockVramSimm_->setChecked(config_.dockVramSimm);
        vramCardRom_->setText(QDir::toNativeSeparators(config_.vramCard));
        vramCardSimms_->setChecked(config_.vramCardSimms);
        vramCardMonitor_->setCurrentText(QString::fromLatin1(config_.effectiveVramCardMonitor()->name));
        dockFpu_->setChecked(config_.dockFpu);
        ethernetAddress_->setText(
            config_.ethernetAddress.isEmpty()
                ? QString()
                : QString("Ethernet address: %1").arg(config_.ethernetAddress));
        ethernetAddress_->setVisible(!config_.ethernetAddress.isEmpty());
        ethernetCable_->setCurrentIndex(
            std::max(0, ethernetCable_->findData(config_.ethernetCable)));
        hostNetwork_->setChecked(config_.hostNetwork);
        hostNetworkAddress_->setText(config_.hostNetworkAddress);
        hostNetworkAddress_->setEnabled(config_.hostNetwork);
        floppy_->setText(QDir::toNativeSeparators(config_.floppy));
        floppyReadOnly_->setChecked(config_.floppyReadOnly);
        fpuCard_->setEnabled(true);
        fpuCard_->setChecked(config_.fpuCard);
        fpuChosen_ = config_.fpuCard;
        parity_->setChecked(config_.parity);
        cacheSimm_->setChecked(config_.cacheSimm);
        videoFile_->setText(QDir::toNativeSeparators(config_.videoInputFile));
        videoSignal_->setCurrentIndex(config_.videoInputPal ? 1 : 0);
        videoInput_->setCurrentIndex(std::max(0, videoInput_->findData(config_.videoInput)));
        television_->setChecked(config_.television);
        pmmu_->setChecked(config_.pagedMmu);
        lc040_->setChecked(config_.lc040);
        ethernetFitted_->setChecked(config_.ethernetFitted);
        videoCard_->setChecked(config_.videoCard);
        avCard_->setChecked(config_.avCard);
        commSlotEthernet_->setChecked(config_.commSlotEthernet);
        modemEthernet_->setChecked(config_.modemEthernet);
        brightness_->setValue(config_.brightness);
        powerAdapter_->setChecked(config_.powerAdapter);
        headphones_->setChecked(config_.headphones);
        scsiCable_->setCurrentIndex(std::max(0, scsiCable_->findData(config_.scsiCable)));
        modemCable_->setCurrentIndex(std::max(0, modemCable_->findData(config_.modemCable)));
        printerCable_->setCurrentIndex(std::max(0, printerCable_->findData(config_.printerCable)));
        scsiDiskAdapter_->setChecked(config_.scsiDiskAdapter);
        instantDisks_->setChecked(config_.instantDisks);
        loadDisks();
        startup_->setCurrentIndex(startup_->findData(config_.startupDevice));
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i) {
            bayDisk_[i]->setText(QDir::toNativeSeparators(config_.floppyBayDisk[i]));
            bayReadOnly_[i]->setChecked(config_.floppyBayReadOnly[i]);
        }
        stopAfter_->setText(QString::number(config_.stopAfterInstructions));
        turbo_->setChecked(config_.turbo);
        loadCdDrives();
        refreshDiskIds();
        pram_->setText(QDir::toNativeSeparators(config_.parameterRamFile));
        debug_->setChecked(config_.debugLogging);
        console_->setChecked(config_.consoleOnStart);
        closeOnShutDown_->setChecked(config_.closeOnShutDown);
        clockFromHost_->setChecked(config_.clockFromHost);
        clockDate_->setEnabled(!config_.clockFromHost);
        clockShown_ = MachineConfig::hostClockSeconds() + config_.clockOffset;
        clockDate_->setDateTime(clockDateTime(clockShown_));
        happymac::Experimental e = config_.experimental();
        for (auto& [box, flag] : featureBoxes_) box->setChecked(e.*flag);
        // the override starts at the current size, rounded up
        overrideMb_->setValue(config_.overrideMegabytes
                                  ? int(config_.overrideMegabytes)
                                  : int((config_.effectiveRam() + 1024 * 1024 - 1) /
                                        (1024 * 1024)));
        overrideMb_->setEnabled(config_.memoryOverride);
        processorMultiplier_->setValue(int(config_.processorMultiplier));
        processorMultiplier_->setEnabled(config_.fasterProcessor);
        translatedBlocks_->setChecked(config_.translatedBlocks);
        displayWidth_->setValue(int(config_.displayCardWidth));
        displayHeight_->setValue(int(config_.displayCardHeight));
        displayExternal_->setChecked(config_.displayCardExternal);
        romChanged();
        showDisplayCard();
    }

    // a card in the iisi's slot $9 comes on the nubus adapter, which
    // carries the fpu; the box shows it, and the owner's choice is kept
    void syncAdapterFpu() {
        const MachineProfile& p = selectedProfile();
        const bool adapter = p.fpuCardOption && slotOffered(p, 0x9) &&
                             (!slotCardRom_[0]->text().trimmed().isEmpty() ||
                              featureOn(&happymac::Experimental::displayCard));
        if (adapter && fpuCard_->isEnabled()) {
            fpuChosen_ = fpuCard_->isChecked();
            fpuCard_->setChecked(true);
        } else if (!adapter && !fpuCard_->isEnabled()) {
            fpuCard_->setChecked(fpuChosen_);
        }
        fpuCard_->setEnabled(!adapter);
    }

    // a port the case lacks takes no cable
    void showSerialPorts() {
        if (!modemCable_ || !printerCable_) return;
        const happymac::MachineProfile& p = selectedProfile();
        const auto ports = happymac::serialPortsOf(p.kind, p.dockOption && !dockRom_->text().trimmed().isEmpty());
        for (auto [box, there] : {std::pair{modemCable_, ports.modem}, std::pair{printerCable_, ports.printer}}) {
            box->setEnabled(there);
            if (!there) box->setCurrentIndex(0);
        }
    }

    // the display card's slots and what depths its size allows
    void showDisplayCard() {
        syncAdapterFpu();
        if (displaySlot_ == nullptr) return;
        const unsigned wanted = displaySlot_->count() ? displaySlot_->currentData().toUInt()
                                                      : config_.displayCardSlot;
        const MachineProfile& p = selectedProfile();
        displaySlot_->blockSignals(true);
        displaySlot_->clear();
        displaySlot_->addItem("Automatic", 0u);
        for (unsigned i = 0; i < p.nuBusCardSlotCount; ++i)
            displaySlot_->addItem(QString("$%1").arg(p.nuBusCardSlots[i], 0, 16).toUpper(),
                                  p.nuBusCardSlots[i]);
        displaySlot_->setCurrentIndex(std::max(0, displaySlot_->findData(wanted)));
        displaySlot_->blockSignals(false);
        const bool on = featureOn(&happymac::Experimental::displayCard);
        displayWidth_->setEnabled(on);
        displayHeight_->setEnabled(on);
        displaySlot_->setEnabled(on && p.nuBusCardSlotCount > 0);
        displayExternal_->setEnabled(on && p.nuBusCardSlotCount > 0);
        displayDepths_->setVisible(p.nuBusCardSlotCount == 0);
        displayDepths_->setText("This model is not supported.");
    }

    QString selectedModel() const {
        return model_->currentData(Qt::UserRole).toString();
    }
    const MachineProfile& selectedProfile() const {
        const MachineProfile* p = happymac::profileForId(selectedModel().toStdString());
        return p ? *p : *happymac::profileForId(MachineConfig::kDefaultModel);
    }
    bool featureOn(bool happymac::Experimental::*flag) const {
        for (const auto& [box, f] : featureBoxes_)
            if (f == flag) return box->isChecked();
        return false;
    }

    // the model box's text, without the list's indent
    void showModelName() {
        // not currentText(): an editable box returns what was typed
        model_->lineEdit()->setText(model_->itemText(model_->currentIndex()).trimmed());
    }
    // choose the model with this id, at its speed
    void chooseModel(const QString& id) {
        for (int i = 0; i < model_->count(); ++i) {
            const QString listed = model_->itemData(i, Qt::UserRole).toString();
            if (listed.isEmpty() || !sameModelLine(listed, id)) continue;
            model_->setItemData(i, id, Qt::UserRole);
            if (model_->currentIndex() != i) model_->setCurrentIndex(i);
            else if (listed != id) modelChanged();
            return;
        }
    }
    // another speed of the same model: what was set stays as it was
    void chooseSpeed(int at) {
        const SpeedFamily* f = speedFamily(selectedModel());
        if (!f || at < 0 || size_t(at) >= f->speeds.size()) return;
        const size_t ram = selectedProfile().ramSizes[ramSlider_->value()];
        speedModel_ = QString::fromLatin1(happymac::profileFor(f->speeds[size_t(at)].kind).id);
        speedRom_ = rom_->text().trimmed();
        chooseModel(speedModel_);
        const MachineProfile& p = selectedProfile();
        for (unsigned i = 0; i < p.ramSizeCount; ++i)
            if (p.ramSizes[i] == ram) ramSlider_->setValue(int(i));
    }
    void showSpeed() {
        const SpeedFamily* f = speedFamily(selectedModel());
        speedRow_->setVisible(f != nullptr);
        if (!f) return;
        speedSlider_->blockSignals(true);
        speedSlider_->setRange(0, int(f->speeds.size()) - 1);
        for (size_t i = 0; i < f->speeds.size(); ++i)
            if (f->speeds[i].kind == selectedProfile().kind) {
                speedSlider_->setValue(int(i));
                speedValue_->setText(QString("%1 MHz").arg(f->speeds[i].mhz));
            }
        speedSlider_->blockSignals(false);
        speedMin_->setText(QString("%1 MHz").arg(f->speeds.front().mhz));
        speedMax_->setText(QString("%1 MHz").arg(f->speeds.back().mhz));
        speedNote_->setText(QString("Supported CPU frequencies for the %1.").arg(QString::fromLatin1(f->name)));
    }
    // choose the model with this name; false if none
    bool chooseModelNamed(const QString& name) {
        const QString wanted = name.trimmed();
        if (wanted.isEmpty()) return false;
        for (int i = 0; i < model_->count(); ++i) {
            if (model_->itemData(i, Qt::UserRole).toString().isEmpty()) continue;
            if (model_->itemText(i).trimmed().compare(wanted, Qt::CaseInsensitive) != 0) continue;
            if (model_->currentIndex() != i) model_->setCurrentIndex(i);
            else showModelName();
            return true;
        }
        for (const SpeedFamily& f : speedFamilies())
            for (const SpeedFamily::Speed& s : f.speeds) {
                const MachineProfile& p = happymac::profileFor(s.kind);
                if (modelLabel(p).compare(wanted, Qt::CaseInsensitive) != 0) continue;
                chooseModel(QString::fromLatin1(p.id));
                showModelName();
                return true;
            }
        return false;
    }

protected:
    // tab accepts the highlighted suggestion, or the first
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (model_ && (watched == model_->lineEdit() || watched == modelCompleter_->popup()) &&
            event->type() == QEvent::KeyPress) {
            const auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
                QAbstractItemView* popup = modelCompleter_->popup();
                QString pick;
                if (popup->isVisible()) {
                    QModelIndex at = popup->currentIndex();
                    if (!at.isValid()) at = modelCompleter_->completionModel()->index(0, 0);
                    pick = at.data().toString();
                } else if (model_->lineEdit()->text().trimmed() !=
                           model_->itemText(model_->currentIndex()).trimmed()) {
                    modelCompleter_->setCompletionPrefix(model_->lineEdit()->text());
                    if (modelCompleter_->completionCount() > 0)
                        pick = modelCompleter_->completionModel()->index(0, 0).data().toString();
                }
                if (!pick.isEmpty()) {
                    popup->hide();
                    chooseModelNamed(pick);
                    model_->lineEdit()->selectAll();
                    return true;
                }
            }
        }
        return QDialog::eventFilter(watched, event);
    }

private:
    void modelChanged() {
        showModelName();
        const MachineProfile& p = selectedProfile();
        blocksRow_->setVisible(isPowerPc(p));
        for (QWidget* w : estimatedTiming_) w->setVisible(offersEstimatedTiming(p));
        // only a machine that switches itself off can be followed out
        closeOnShutDown_->setEnabled(p.softPowerOff);
        closeOnShutDownNote_->setText("This machine cannot switch itself off.");
        closeOnShutDownNote_->setVisible(!p.softPowerOff);
        rom_->setPlaceholderText("No ROM chosen");
        // a model with a bay fits a drive inside it (IIvx DN)
        if (cdTable_) refreshCdPlaces();
        cardRow_->setVisible(!p.videoOnLogicBoard || p.videoRomOnLogicBoard ||
                             p.powerManagerRom || p.egretRom);
        nuBusRow_->setVisible(p.nuBusCardSlotCount != 0 || p.pciSlotCount != 0);
        nuBusHeading_->setText(p.pciSlotCount ? "PCI cards" : "NuBus cards");
        showDisplayCard();
        nuBusNote_->setText(
            p.pciSlotCount == 0
                ? "Each slot could host either an EtherTalk NB card or a Macintosh II Video Card."
            : p.videoOnLogicBoard
                ? "Each slot could host an Apple Mach64 graphics card, which adds another monitor. The slots could be left blank."
                : "Each slot could host an Apple Mach64 graphics card. The machine has no video of its own, so at least one is required to show a picture.");
        pdsRow_->setVisible(p.pdsCardOption);
        panelRow_->setVisible(p.panelDeclarationRom);
        dockRow_->setVisible(p.dockOption);
        showSerialPorts();
        vramCardRow_->setVisible(p.vramExpansionCard);
        scsiAdapterRow_->setVisible(p.scsiDiskMode);
        startupRow_->setVisible(happymac::StartupDevice::romReadsIt(p));
        // the type column only where there is an ide drive
        ideOffered_ = p.internalIdeDrive;
        diskTable_->setColumnHidden(kDiskType, !p.internalIdeDrive);
        if (!p.internalIdeDrive)
            for (int r = 0; r < diskTable_->rowCount(); ++r)
                if (diskIsAta(r)) {
                    typeBox(r)->setCurrentIndex(0);
                    if (const int id = freeScsiId(); id >= 0) idBox(r)->setCurrentIndex(id);
                }
        refreshDiskTypes();
        ethernetRow_->setVisible(p.builtInEthernet || p.pdsCardOption || p.commSlotEthernet ||
                                 p.nuBusCardSlotCount != 0);
        for (unsigned slot = 0x9; slot <= MachineConfig::kLastSlot; ++slot) {
            slotCardRow_[slot - 0x9]->setVisible(slotOffered(p, slot));
            slotCardLabel_[slot - 0x9]->setText(
                p.pciSlotCount
                    ? QString("Slot %1: card's ROM").arg(MachineConfig::pciSlotName(slot))
                    : QString("Slot $%1: card's declaration ROM").arg(slot, 1, 16).toUpper());
        }
        fpuRow_->setVisible(p.fpuCardOption || p.lc040Option);
        parityRow_->setVisible(p.parityOption);
        cacheSimmRow_->setVisible(p.cacheSimmOption);
        // another model starts with the cache it was sold with
        if (cacheShownFor_ && cacheShownFor_ != &p &&
            (!cacheShownFor_->cacheSimmOption || cacheShownFor_->cacheSimmStandard != p.cacheSimmStandard))
            cacheSimm_->setChecked(p.cacheSimmStandard);
        cacheShownFor_ = &p;
        cacheSimm_->setText(p.cacheSimmKb < 1024 ? QString("%1 KB cache SIMM fitted").arg(p.cacheSimmKb)
                                                 : QString("%1 MB cache SIMM fitted").arg(p.cacheSimmKb / 1024));
        pmmuRow_->setVisible(p.pagedMmuOption);
        fpuCard_->setVisible(p.fpuCardOption);
        lc040_->setVisible(p.lc040Option);
        ethernetFitted_->setVisible(p.optionalEthernet);
        commSlotEthernet_->setVisible(p.commSlotEthernet);
        modemEthernet_->setVisible(p.takesModemEthernet());
        commSlotEthernet_->setText(p.expansionBay ? "Ethernet card in the PCI expansion slot"
                                                  : "Ethernet card in the communication slot");
        // the centris 610's fpu is a processor swap, not a card (DN table 1-1)
        const bool lc040 = QString(p.processor) == "MC68LC040";
        fpuCard_->setText(lc040 ? "MC68040 fitted in place of the MC68LC040"
                                : "Fit an MC68882 FPU card");
        powerRow_->setVisible(p.powerAdapter);
        headphonesRow_->setVisible(hasHeadphoneJack(p.kind));
        brightnessRow_->setVisible(p.brightnessSlider);
        vramRow_->setVisible(p.videoRamSizeCount > 1);
        monitorRow_->setVisible(p.monitorCount > 1);
        videoPortsRow_->setVisible(p.videoInput || p.televisionOutput || p.avCardOption());
        avCard_->setVisible(p.avCardOption());
        showVideoInput();
        television_->setVisible(p.televisionOutput);
        videoCard_->setVisible(p.videoCardOption);
        monitorNote_->setText(
            p.dockOption
                ? "The external monitor the Duo Dock will use."
            : p.videoCardOption
                ? "The monitor on the optional video card's connector in Apple's 8-bit "
                  "video-out upgrade kit. Used as an external monitor."
                : "The monitor on the video connector. If the selected machine is a PowerBook, "
                  "ensure the power adapter is plugged in, else the external display will be "
                  "unavailable.");
        diskTable_->setColumnHidden(kDiskBus, !p.hasExternalScsiBus);
        if (const happymac::ExperimentalMachine* x = happymac::experimentalMachine(p.kind)) {
            QString text = QString::fromLatin1(happymac::kExperimentalMachineLead);
            for (const char* reason : x->reasons)
                text += QString("\n- %1").arg(QString::fromLatin1(reason));
            experimentalModelNote_->setText(text);
        }
        experimentalModelRow_->setVisible(happymac::experimentalMachine(p.kind) != nullptr);
        {
            const QString want = monitor_->count() ? monitor_->currentText() : config_.monitor;
            monitor_->clear();
            for (unsigned i = 0; i < p.monitorCount; ++i) {
                monitor_->addItem(QString::fromLatin1(p.monitors[i]->name));
                if (want == QString::fromLatin1(p.monitors[i]->name))
                    monitor_->setCurrentIndex(int(i));
            }
        }
        {
            const unsigned long long want = vram_->count() ? vram_->currentData().toULongLong()
                                                           : config_.videoRamBytes;
            vram_->clear();
            for (unsigned i = 0; i < p.videoRamSizeCount; ++i) {
                const size_t b = p.videoRamSizes[i];
                const QString label = b >= 1024u * 1024u
                    ? QString("%1 MB").arg(double(b) / (1024.0 * 1024.0))
                    : QString("%1 KB").arg(b / 1024u);
                // the 4400's is one dimm, none of it on the board (4400 DN ch. 2)
                const bool dimm = p.kind == MachineKind::PowerMacintosh4400_200;
                vram_->addItem(dimm ? label + " (VRAM DIMM)"
                               : i == 0 ? label + " (soldered only)"
                                        : label + " (with VRAM SIMMs)",
                               QVariant::fromValue<qulonglong>(b));
                if (b == want) vram_->setCurrentIndex(int(i));
            }
        }
        if (p.egretRom && (p.kind == MachineKind::MacintoshQuadra900 ||
                           p.kind == MachineKind::MacintoshQuadra950)) {
            cardHeading_->setText("Egret firmware");
            cardNote_->setText("This machine requires Egret's firmware, part number 341S0850 or 341S0851, to run. Caboose is also accepted for this machine, but is untested.");
        } else if (p.egretRom && cudaFirmware(p.kind) != nullptr) {
            // these boards have cuda, not egret: the rom speaks cuda's protocol
            cardHeading_->setText("Cuda firmware");
            cardNote_->setText(QString("This machine requires the firmware for Cuda part number %1 to run.")
                                   .arg(QString::fromLatin1(cudaFirmware(p.kind))));
        } else if (p.egretRom && p.kind == MachineKind::MacintoshIIsi) {
            // the iisi board's own egret is 344S0100 (its schematic)
            cardHeading_->setText("Egret firmware");
            cardNote_->setText("This machine requires Egret's firmware, part number 344S0100 (the IIsi's own) or 341S0851, to run.");
        } else if (p.egretRom) {
            cardHeading_->setText("Egret firmware");
            cardNote_->setText("This machine requires Egret's firmware, part number 341S0850 or 341S0851, to run.");
        } else if (p.powerManagerRom) {
            cardHeading_->setText("Power Manager microcode");
            cardNote_->setText("This machine requires its Power Manager "
                               "microcode to run.");
        } else if (p.videoRomOnLogicBoard) {
            cardHeading_->setText("Video declaration ROM");
            cardNote_->setText("This machine requires its video ROM to show "
                               "a picture.");
        } else {
            cardHeading_->setText("Video card declaration ROM");
            cardNote_->setText("This machine has no built-in video. It requires "
                               "the Macintosh II Video Card's ROM to show a "
                               "picture.");
        }
        cardRom_->setProperty(kChooserTitle,
                              p.egretRom || p.powerManagerRom ? "Choose the " + cardHeading_->text()
                              : p.videoRomOnLogicBoard        ? QString("Choose the video declaration ROM")
                                                              : QString());

        // memory: the configurations the model was sold in
        ramSlider_->blockSignals(true);
        ramSlider_->setRange(0, int(p.ramSizeCount) - 1);
        int at = -1;
        const size_t want = sameModelLine(config_.model, QString::fromLatin1(p.id)) &&
                                    config_.ramBytes != 0
                                ? size_t(config_.ramBytes)
                                : p.defaultRam;
        for (unsigned i = 0; i < p.ramSizeCount; ++i)
            if (p.ramSizes[i] == want) at = int(i);
        if (at < 0)
            for (unsigned i = 0; i < p.ramSizeCount; ++i)
                if (p.ramSizes[i] == p.defaultRam) at = int(i);
        ramSlider_->setValue(at < 0 ? 0 : at);
        ramSlider_->blockSignals(false);
        ramMin_->setText(ramLabel(p.ramSizes[0]));
        ramMax_->setText(ramLabel(p.ramSizes[p.ramSizeCount - 1]));

        // the positions beyond the first
        const auto& bays = happymac::floppyBaysFor(p.kind);
        otherBays_->setText(p.internalFloppyDrives != 0 && bays.empty()
                                ? QString("This machine has one floppy drive.")
                                : QString());
        otherBays_->setVisible(!otherBays_->text().isEmpty());
        const bool sameModel = sameModelLine(config_.model, QString::fromLatin1(p.id));
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i) {
            const bool has = size_t(i) < bays.size();
            if (!has) continue;
            const happymac::FloppyBay& bay = bays[size_t(i)];
            bayName_[i] = QString::fromLatin1(bay.name);
            const happymac::FloppyKind want =
                sameModel ? config_.bayKind(i) : bay.asShipped;
            bayKind_[i]->clear();
            auto add = [&](happymac::FloppyKind k, const char* label) {
                if (!bay.takes(k)) return;
                bayKind_[i]->addItem(label, QString::fromLatin1(happymac::floppyKindName(k)));
                if (k == want) bayKind_[i]->setCurrentIndex(bayKind_[i]->count() - 1);
            };
            for (happymac::FloppyKind k : {happymac::FloppyKind::None, happymac::FloppyKind::Drive400K,
                                           happymac::FloppyKind::Drive800K, happymac::FloppyKind::SuperDrive})
                add(k, floppyKindLabel(k).toLatin1().constData());
        }
        refreshFloppyRows();
        syncPages();
        showRam();
        showSpeed();
        romChanged();
    }

    void showRam() {
        const MachineProfile& p = selectedProfile();
        const size_t bytes = p.ramSizes[ramSlider_->value()];
        const bool overridden = featureOn(&happymac::Experimental::memoryOverride);
        ramSlider_->setEnabled(!overridden && p.ramSizeCount > 1);
        if (overridden) {
            ramValue_->setText(QString("%1 MB").arg(overrideMb_->value()));
            ramNote_->setText("A custom memory configuration has been set.");
        } else {
            ramValue_->setText(ramLabel(bytes));
            ramNote_->setText(p.ramSizeCount > 1
                                  ? QString("Supported memory configurations for the %1.").arg(QString::fromLatin1(p.name))
                                  : QString("The %1's memory size is not upgradable and only has one configuration.")
                                        .arg(QString::fromLatin1(p.name)));
        }
    }

    // a page for hardware the model lacks is not offered
    void syncPages() {
        const MachineProfile& p = selectedProfile();
        const bool scsi = p.hasScsi;
        sidebar_->item(kHardDisks)->setHidden(!scsi);
        sidebar_->item(kCdRom)->setHidden(!scsi);
        // each page is shown by the same tests as its rows
        // machine extensions always has the serial cables: every machine has the ports
        sidebar_->item(kFloppy)->setHidden(p.internalFloppyDrives == 0 &&
                                           !p.hasExternalFloppyPort);
        // the same tests as the page's rows
        sidebar_->item(kDisplay)->setHidden(!p.brightnessSlider && p.videoRamSizeCount <= 1 &&
                                            p.monitorCount <= 1);
        if (sidebar_->currentItem() && sidebar_->currentItem()->isHidden())
            sidebar_->setCurrentRow(kMachine);
    }

    // say what the rom is by its checksum; follow it with auto-detect
    void romChanged() {
        const QString path = rom_->text().trimmed();
        romInfo_->setVisible(true);
        if (path.isEmpty()) {
            romInfo_->setText("No ROM chosen. The machine cannot start without one.");
            return;
        }
        auto image = happymac::RomImage::load(QDir::fromNativeSeparators(path).toStdString());
        if (!image) {
            romInfo_->setText("This file could not be read.");
            return;
        }
        // the rom line shows only with auto-detect on
        romInfo_->setVisible(autoDetect_->isChecked());
        if (!autoDetect_->isChecked()) return;
        const happymac::RomIdentity* id = image->identify();
        if (!id) {
            romInfo_->setText("This ROM is not recognized.");
            return;
        }
        // every model the image was built for, its own first
        std::vector<const MachineProfile*> models;
        for (const MachineProfile& p : happymac::kMachineProfiles)
            if (std::string(id->machine) == p.name) models.push_back(&p);
        for (const MachineProfile& p : happymac::kMachineProfiles)
            for (const char* other : id->also)
                if (other && std::string(other) == p.id &&
                    std::find(models.begin(), models.end(), &p) == models.end())
                    models.push_back(&p);
        QStringList names;
        for (const MachineProfile* p : models) {
            QString name = QString::fromLatin1(p->name);
            // the family name said once
            if (!names.isEmpty() && name.startsWith("Macintosh ")) name.remove(0, 10);
            names << name;
        }
        if (names.isEmpty()) names << QString::fromLatin1(id->machine);
        QString list = names.first();
        if (names.size() == 2) {
            list = names[0] + " and " + names[1];
        } else if (names.size() > 2) {
            list = names.mid(0, names.size() - 1).join(", ") + ", and " + names.last();
        }
        romInfo_->setText(QString("ROM for %1.").arg(list));
        // a shared rom keeps the chosen model if it uses it
        bool selectedUses = false;
        for (const MachineProfile* p : models)
            if (QString::fromLatin1(p->id) == selectedModel()) selectedUses = true;
        if (models.empty() || selectedUses) return;
        // a speed chosen with this rom stays, and the line says its rom was another
        if (speedModel_ == selectedModel() && speedRom_ == path) {
            romInfo_->setText(romInfo_->text() + QString(" The %1 came with a different ROM.")
                                                     .arg(QString::fromLatin1(selectedProfile().name)));
            return;
        }
        // another speed of the chosen model before another model
        const MachineProfile* use = models.front();
        for (const MachineProfile* p : models)
            if (sameModelLine(QString::fromLatin1(p->id), selectedModel())) { use = p; break; }
        chooseModel(QString::fromLatin1(use->id));
    }

    void acceptIfValid() {
        auto missing = [](const QString& p) {
            return !p.trimmed().isEmpty() && !QFileInfo::exists(p.trimmed());
        };
        QStringList problems;
        if (missing(rom_->text())) problems << "The ROM image does not exist.";
        if (cardRow_->isVisible() && missing(cardRom_->text()))
            problems << "The video card's declaration ROM does not exist.";
        for (unsigned slot = 0x9; slot <= MachineConfig::kLastSlot; ++slot)
            if (slotOffered(selectedProfile(), slot) &&
                missing(slotCardRom_[slot - 0x9]->text()))
                problems << QString("The ROM for the card in slot %1 does not exist.")
                                .arg(selectedProfile().pciSlotCount ? MachineConfig::pciSlotName(slot)
                                                                    : QString("$%1").arg(slot, 1, 16).toUpper());
        if (selectedProfile().pdsCardOption && missing(pdsCardRom_->text()))
            problems << "The LC Ethernet Card's declaration ROM does not exist.";
        if (selectedProfile().panelDeclarationRom && missing(panelRom_->text()))
            problems << "The color panel's declaration ROM does not exist.";
        if (selectedProfile().vramExpansionCard && missing(vramCardRom_->text()))
            problems << "The VRAM expansion card's declaration ROM does not exist.";
        if (selectedProfile().dockOption && missing(dockRom_->text()))
            problems << "The Duo Dock's declaration ROM does not exist.";
        if (missing(floppy_->text())) problems << "The floppy disk image does not exist.";
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i) {
            // by the model, not by whether the row is visible
            if (!bayFitted(i)) continue;
            if (missing(bayDisk_[i]->text()))
                problems << QString("The disk image for the %1 does not exist.")
                                .arg(bayName_[i].toLower());
            if (!bayDisk_[i]->text().trimmed().isEmpty() &&
                bayKind_[i]->currentData().toString() == "none")
                problems << QString("A disk is chosen for the %1, but no drive is fitted.")
                                .arg(bayName_[i].toLower());
        }
        QSet<QString> seen;
        const bool scsiShown = !sidebar_->item(kHardDisks)->isHidden();
        for (int r = 0; r < cdTable_->rowCount() && scsiShown; ++r) {
            if (missing(cdDisc(r)))
                problems << QString("The disc image for the CD-ROM drive at ID %1 does not exist.")
                                .arg(cdId(r));
            for (int row = 0; row < diskTable_->rowCount(); ++row)
                if (!diskIsAta(row) && diskId(row) == cdId(r))
                    problems << QString("SCSI ID %1 is used by both a disk and a CD-ROM drive.")
                                    .arg(cdId(r));
            for (int o = r + 1; o < cdTable_->rowCount(); ++o)
                if (cdId(o) == cdId(r))
                    problems << QString("SCSI ID %1 is used by two CD-ROM drives.").arg(cdId(r));
        }
        for (int row = 0; row < diskTable_->rowCount() && scsiShown; ++row) {
            const int id = diskId(row);
            const QString p = diskPath(row).trimmed();
            if (p.isEmpty()) continue;
            if (!QFileInfo::exists(p))
                problems << (diskIsAta(row)
                                 ? QString("The disk image for the IDE drive does not exist.")
                                 : QString("The disk image for ID %1 does not exist.").arg(id));
            const QString key = QFileInfo(p).absoluteFilePath().toLower();
            if (seen.contains(key))
                problems << QString("%1 is on the bus twice. One image can only "
                                    "be one disk.").arg(QFileInfo(p).fileName());
            seen.insert(key);
        }
        if (!problems.isEmpty()) {
            QMessageBox::warning(this, "Machine settings", problems.join("\n"));
            return;
        }

        const MachineProfile& p = selectedProfile();
        auto path = [](const QLineEdit* e) {
            return QDir::fromNativeSeparators(e->text().trimmed());
        };
        config_.model = QString::fromLatin1(p.id);
        config_.rom = path(rom_);
        config_.declarationRom = (p.videoOnLogicBoard && !p.videoRomOnLogicBoard &&
                                  !p.powerManagerRom && !p.egretRom)
                                     ? QString() : path(cardRom_);
        config_.slotCards.clear();
        for (unsigned slot = 0x9; slot <= MachineConfig::kLastSlot; ++slot) {
            const QString card = path(slotCardRom_[slot - 0x9]);
            if (slotOffered(selectedProfile(), slot) && !card.isEmpty())
                config_.slotCards[slot] = card;
        }
        config_.pdsCard = p.pdsCardOption ? path(pdsCardRom_) : QString();
        config_.panelRom = p.panelDeclarationRom ? path(panelRom_) : QString();
        config_.dock = p.dockOption ? path(dockRom_) : QString();
        config_.dockVramSimm = p.dockOption && dockVramSimm_->isChecked();
        config_.vramCard = p.vramExpansionCard ? path(vramCardRom_) : QString();
        config_.vramCardSimms = p.vramExpansionCard && vramCardSimms_->isChecked();
        config_.vramCardMonitor = vramCardMonitor_->currentText();
        config_.dockFpu = p.dockOption && dockFpu_->isChecked();
        // a card's address is made once and kept
        std::array<uint8_t, 6> address{};
        if ((!config_.pdsCard.isEmpty() || p.builtInEthernet) && !config_.ethernetAddressBytes(address))
            config_.ethernetAddress = MachineConfig::newEthernetAddress(p.builtInEthernet);
        config_.ethernetCable = ethernetCable_->currentData().toUInt();
        config_.hostNetwork = hostNetwork_->isChecked();
        // a network that does not parse keeps the last one
        uint32_t network = 0;
        if (happymac::HostRouter::parseDotted(hostNetworkAddress_->text().toStdString(), network) &&
            (network & 0xFFu) == 0)
            config_.hostNetworkAddress = hostNetworkAddress_->text();
        config_.ramBytes = p.ramSizes[ramSlider_->value()];
        config_.fpuCard = p.fpuCardOption &&
                          (fpuCard_->isEnabled() ? fpuCard_->isChecked() : fpuChosen_);
        config_.parity = p.parityOption && parity_->isChecked();
        config_.cacheSimm = p.cacheSimmOption && cacheSimm_->isChecked();
        config_.avCard = p.avCardOption() && avCard_->isChecked();
        config_.videoInput = p.videoInput || config_.avCard ? videoInput_->currentData().toString() : QString();
        config_.videoInputFile = QDir::fromNativeSeparators(videoFile_->text().trimmed());
        config_.videoInputPal = videoSignal_->currentData().toBool();
        if (videoCamera_->currentIndex() >= 0 && !videoCamera_->currentData().toString().isEmpty()) {
            config_.videoInputCamera = videoCamera_->currentData().toString();
            config_.videoInputCameraName = videoCamera_->currentText();
        }
        config_.television = p.televisionOutput && television_->isChecked();
        config_.pagedMmu = p.pagedMmuOption && pmmu_->isChecked();
        config_.lc040 = p.lc040Option && lc040_->isChecked();
        config_.ethernetFitted = !p.optionalEthernet || ethernetFitted_->isChecked();
        config_.videoCard = p.videoCardOption && videoCard_->isChecked();
        config_.commSlotEthernet = p.commSlotEthernet && commSlotEthernet_->isChecked();
        config_.modemEthernet = p.takesModemEthernet() && modemEthernet_->isChecked();
        config_.brightness = brightness_->value();
        config_.powerAdapter = powerAdapter_->isChecked();
        config_.headphones = hasHeadphoneJack(p.kind) && headphones_->isChecked();
        config_.scsiCable = scsiCable_->currentData().toUInt();
        config_.modemCable = modemCable_->isEnabled() ? modemCable_->currentData().toUInt() : 0;
        config_.printerCable = printerCable_->isEnabled() ? printerCable_->currentData().toUInt() : 0;
        config_.scsiDiskAdapter = p.scsiDiskMode && scsiDiskAdapter_->isChecked();
        config_.monitor = p.monitorCount > 1 ? monitor_->currentText() : QString();
        config_.videoRamBytes = p.videoRamSizeCount > 1 && vram_->count()
                                    ? vram_->currentData().toULongLong()
                                    : 0;
        config_.floppy = path(floppy_);
        config_.floppyReadOnly = floppyReadOnly_->isChecked();
        for (int i = 0; i < MachineConfig::kFloppyBays; ++i) {
            const bool has = size_t(i) < happymac::floppyBaysFor(p.kind).size();
            config_.floppyBayKind[i] = has ? bayKind_[i]->currentData().toString() : QString();
            config_.floppyBayDisk[i] = has ? path(bayDisk_[i]) : QString();
            // kept for a bay the model lacks too: the default is protection
            config_.floppyBayReadOnly[i] = bayReadOnly_[i]->isChecked();
        }
        for (int id = 0; id < MachineConfig::kScsiIds; ++id) {
            config_.hardDisks[id].clear();
            config_.hardDiskExternal[id] = false;
            config_.hardDiskReadOnly[id] = false;
        }
        config_.ideDisk.clear();
        config_.ideReadOnly = false;
        for (int row = 0; row < diskTable_->rowCount() && scsiShown; ++row) {
            if (diskIsAta(row)) {
                if (!p.internalIdeDrive) continue;
                config_.ideDisk = diskPath(row).trimmed();
                config_.ideReadOnly = diskReadOnly(row);
                continue;
            }
            const int id = diskId(row);
            config_.hardDisks[id] = diskPath(row).trimmed();
            config_.hardDiskExternal[id] = p.hasExternalScsiBus && diskExternal(row);
            config_.hardDiskReadOnly[id] = diskReadOnly(row);
        }
        config_.startupDevice = startup_->currentData().toInt();
        config_.instantDisks = instantDisks_->isChecked();
        config_.stopAfterInstructions = stopAfter_->text().toULongLong();
        config_.turbo = turbo_->isChecked();
        config_.clockFromHost = clockFromHost_->isChecked();
        // a date the user changed: the machine starts from it next time
        const long long chosen = clockSeconds(clockDate_->dateTime());
        if (!config_.clockFromHost && chosen != clockShown_)
            config_.clockOffset = chosen - MachineConfig::hostClockSeconds();
        config_.cdromDrives.clear();
        for (int r = 0; r < cdTable_->rowCount() && scsiShown; ++r) {
            MachineConfig::CdRomDrive d;
            d.id = cdId(r);
            d.internal = p.hasCdRom && cdInternal(r);
            d.disc = cdDisc(r).trimmed();
            d.vendor = cdVendor(r)->text();
            d.product = cdProduct(r)->currentText();
            config_.cdromDrives.push_back(d);
        }
        config_.parameterRamFile = path(pram_);
        config_.debugLogging = debug_->isChecked();
        config_.consoleOnStart = console_->isChecked();
        config_.closeOnShutDown = closeOnShutDown_->isChecked();
        config_.memoryOverride = featureOn(&happymac::Experimental::memoryOverride);
        config_.overrideMegabytes = static_cast<unsigned long long>(overrideMb_->value());
        config_.displayCard = featureOn(&happymac::Experimental::displayCard);
        config_.displayCardWidth = unsigned(displayWidth_->value());
        config_.displayCardHeight = unsigned(displayHeight_->value());
        config_.displayCardSlot = displaySlot_->currentData().toUInt();
        config_.displayCardExternal = displayExternal_->isChecked();
        config_.fasterProcessor = featureOn(&happymac::Experimental::fasterProcessor);
        config_.estimatedTiming = featureOn(&happymac::Experimental::estimatedTiming);
        config_.processorMultiplier = unsigned(processorMultiplier_->value());
        config_.translatedBlocks = translatedBlocks_->isChecked();
        if (confirm_ && !confirm_(config_)) return;
        accept();
    }

    MachineConfig config_;
    std::function<bool(const MachineConfig&)> confirm_;
    QListWidget* sidebar_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QLabel* pageTitle_ = nullptr;
    QComboBox* model_ = nullptr;
    QCompleter* modelCompleter_ = nullptr;
    QWidget* vramRow_ = nullptr;
    QWidget* monitorRow_ = nullptr;
    QWidget* videoPortsRow_ = nullptr;
    QComboBox* videoInput_ = nullptr;
    QWidget* videoFileRow_ = nullptr;
    QLineEdit* videoFile_ = nullptr;
    QComboBox* videoCamera_ = nullptr;
    QComboBox* videoSignal_ = nullptr;
    QCheckBox* television_ = nullptr;
    QLabel* monitorNote_ = nullptr;
    QWidget* experimentalModelRow_ = nullptr;
    QLabel* experimentalModelNote_ = nullptr;
    QComboBox* monitor_ = nullptr;
    QComboBox* vram_ = nullptr;
    QLineEdit* rom_ = nullptr;
    QCheckBox* autoDetect_ = nullptr;
    QLabel* romInfo_ = nullptr;
    QWidget* cardRow_ = nullptr;
    QWidget* fpuRow_ = nullptr;
    QWidget* powerRow_ = nullptr;
    QWidget* brightnessRow_ = nullptr;
    QSlider* brightness_ = nullptr;
    QCheckBox* powerAdapter_ = nullptr;
    QWidget* headphonesRow_ = nullptr;
    QCheckBox* headphones_ = nullptr;
    QComboBox* scsiCable_ = nullptr;
    QComboBox* modemCable_ = nullptr;
    QComboBox* printerCable_ = nullptr;
    QWidget* scsiAdapterRow_ = nullptr;
    QWidget* startupRow_ = nullptr;
    // the hard disk page's note, and whether there is an ide drive
    bool ideOffered_ = false;
    QComboBox* startup_ = nullptr;
    QCheckBox* scsiDiskAdapter_ = nullptr;
    QCheckBox* instantDisks_ = nullptr;
    QCheckBox* fpuCard_ = nullptr;
    bool fpuChosen_ = false;  // the owner's fpu choice while an adapter overrides it
    QWidget* parityRow_ = nullptr;
    QCheckBox* parity_ = nullptr;
    QWidget* cacheSimmRow_ = nullptr;
    QCheckBox* cacheSimm_ = nullptr;
    const MachineProfile* cacheShownFor_ = nullptr;
    QWidget* pmmuRow_ = nullptr;
    QCheckBox* pmmu_ = nullptr;
    QCheckBox* lc040_ = nullptr;
    QCheckBox* ethernetFitted_ = nullptr;
    QCheckBox* videoCard_ = nullptr;
    QCheckBox* avCard_ = nullptr;
    QCheckBox* commSlotEthernet_ = nullptr;
    QCheckBox* modemEthernet_ = nullptr;
    QLabel* cardHeading_ = nullptr;
    QLabel* cardNote_ = nullptr;
    QLineEdit* cardRom_ = nullptr;
    QWidget* nuBusRow_ = nullptr;
    QLabel* nuBusNote_ = nullptr;
    QWidget* pdsRow_ = nullptr;
    QLineEdit* pdsCardRom_ = nullptr;
    QWidget* panelRow_ = nullptr;
    QLineEdit* panelRom_ = nullptr;
    QWidget* vramCardRow_ = nullptr;
    QLineEdit* vramCardRom_ = nullptr;
    QCheckBox* vramCardSimms_ = nullptr;
    QComboBox* vramCardMonitor_ = nullptr;
    QWidget* dockRow_ = nullptr;
    QLineEdit* dockRom_ = nullptr;
    QCheckBox* dockVramSimm_ = nullptr;
    QCheckBox* dockFpu_ = nullptr;
    QLabel* ethernetAddress_ = nullptr;
    QWidget* ethernetRow_ = nullptr;
    QComboBox* ethernetCable_ = nullptr;
    QCheckBox* hostNetwork_ = nullptr;
    QLineEdit* hostNetworkAddress_ = nullptr;
    QLineEdit* slotCardRom_[7] = {};
    QWidget* slotCardRow_[7] = {};
    QLabel* slotCardLabel_[7] = {};
    QLabel* nuBusHeading_ = nullptr;
    QLabel* ramValue_ = nullptr;
    QLabel* ramMin_ = nullptr;
    QLabel* ramMax_ = nullptr;
    QLabel* ramNote_ = nullptr;
    QSlider* ramSlider_ = nullptr;
    QWidget* speedRow_ = nullptr;
    QLabel* speedValue_ = nullptr;
    QLabel* speedMin_ = nullptr;
    QLabel* speedMax_ = nullptr;
    QLabel* speedNote_ = nullptr;
    QSlider* speedSlider_ = nullptr;
    QString speedModel_, speedRom_;  // what the slider chose, and the rom then
    QLineEdit* floppy_ = nullptr;
    QCheckBox* floppyReadOnly_ = nullptr;
    QLabel* otherBays_ = nullptr;
    QTableWidget* floppyTable_ = nullptr;
    QPushButton* newFloppy_ = nullptr;
    QPushButton* chooseFloppy_ = nullptr;
    QPushButton* ejectFloppy_ = nullptr;
    QPushButton* browseFloppy_ = nullptr;
    QString bayName_[MachineConfig::kFloppyBays];
    QComboBox* bayKind_[MachineConfig::kFloppyBays] = {};
    QLineEdit* bayDisk_[MachineConfig::kFloppyBays] = {};
    QCheckBox* bayReadOnly_[MachineConfig::kFloppyBays] = {};
    QTableWidget* diskTable_ = nullptr;
    QPushButton* newDisk_ = nullptr;
    QPushButton* addDisk_ = nullptr;
    QPushButton* removeDisk_ = nullptr;
    QPushButton* deleteDisk_ = nullptr;
    QPushButton* browseDisk_ = nullptr;
    QLineEdit* stopAfter_ = nullptr;
    QCheckBox* turbo_ = nullptr;
    QTableWidget* cdTable_ = nullptr;
    QPushButton* addCd_ = nullptr;
    QPushButton* removeCd_ = nullptr;
    QPushButton* chooseCd_ = nullptr;
    QPushButton* ejectCd_ = nullptr;
    QPushButton* browseCd_ = nullptr;
    QLineEdit* pram_ = nullptr;
    QCheckBox* debug_ = nullptr;
    QCheckBox* console_ = nullptr;
    QCheckBox* closeOnShutDown_ = nullptr;
    QCheckBox* clockFromHost_ = nullptr;
    QDateTimeEdit* clockDate_ = nullptr;
    long long clockShown_ = 0;  // what the date box showed when loaded
    QLabel* closeOnShutDownNote_ = nullptr;
    QSpinBox* overrideMb_ = nullptr;
    QSpinBox* processorMultiplier_ = nullptr;
    QWidget* blocksRow_ = nullptr;
    QCheckBox* translatedBlocks_ = nullptr;
    std::array<QWidget*, 2> estimatedTiming_{};  // its box and note
    QSpinBox* displayWidth_ = nullptr;
    QSpinBox* displayHeight_ = nullptr;
    QComboBox* displaySlot_ = nullptr;
    QLabel* displayDepths_ = nullptr;
    QCheckBox* displayExternal_ = nullptr;
    std::vector<std::pair<QCheckBox*, bool happymac::Experimental::*>> featureBoxes_;
};

}  // namespace
