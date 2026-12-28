// model_picker.hpp - the window that picks a machine model
// references: none (host-side)

#pragma once

// a searchable list of the models, filtered by processor family and line

#include <algorithm>

#include <QDialog>
#include <QMap>
#include <QDialogButtonBox>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#ifdef HAPPYMAC_HAVE_SVG
#include <QSvgRenderer>
#endif

#include "frontend_common.hpp"
#include "machine_config.hpp"

namespace {

// --- icons ---

// the processor family's logo, black or white for the theme
inline QIcon familyIcon(bool powerPc) {
#ifdef HAPPYMAC_HAVE_SVG
    const QString name = QString(":/other/%1-%2.svg")
                             .arg(powerPc ? "ppc" : "m68k", darkInUse() ? "white" : "black");
    QSvgRenderer svg(name);
    if (!svg.isValid()) return QIcon();
    QIcon icon;
    for (int size : {16, 20, 24, 32}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        // its own shape, centred in the square
        QSizeF shape = svg.viewBoxF().size();
        if (shape.isEmpty()) shape = QSizeF(svg.defaultSize());
        shape.scale(size, size, Qt::KeepAspectRatio);
        svg.render(&p, QRectF(QPointF((size - shape.width()) / 2, (size - shape.height()) / 2),
                              shape));
        icon.addPixmap(pixmap);
    }
    return icon;
#else
    (void)powerPc;
    return QIcon();
#endif
}

// a powerpc model says so in its processor
inline bool isPowerPc(const MachineProfile& p) {
    return QString::fromLatin1(p.processor).contains("PowerPC", Qt::CaseInsensitive);
}

// what the model has, in a sentence
inline QString modelFeatures(const MachineProfile& p) {
    const unsigned floppies = p.internalFloppyDrives + (p.hasExternalFloppyPort ? 1u : 0u);
    size_t largest = 0;
    for (unsigned i = 0; i < p.ramSizeCount; ++i) largest = std::max(largest, p.ramSizes[i]);
    QString text = QString("Supports %1 floppy drive%2, %3 memory configuration%4 up to %5 of memory.")
                       .arg(floppies)
                       .arg(floppies == 1 ? "" : "s")
                       .arg(p.ramSizeCount)
                       .arg(p.ramSizeCount == 1 ? "" : "s")
                       .arg(ramLabel(largest));
    QStringList also;
    if (p.hasScsi) also << "SCSI";
    if (p.hasCdRom) also << "an internal CD-ROM drive";
    if (p.builtInEthernet) also << "built-in Ethernet";
    if (p.hasSoundInput) also << "sound input";
    if (!also.isEmpty()) text += " Has " + also.join(", ") + ".";
    return text;
}

// --- the window ---

class ModelPickerDialog : public QDialog {
public:
    // machineName for the title; current is the model id chosen now
    ModelPickerDialog(const QString& machineName, const QString& current, QWidget* parent)
        : QDialog(parent) {
        setWindowTitle(QString("Select a machine for \"%1\"").arg(machineName));
        auto* v = new QVBoxLayout(this);

        auto* title = new QLabel("Pick a machine model", this);
        QFont big = title->font();
        big.setPointSizeF(big.pointSizeF() * 1.5);
        big.setBold(true);
        title->setFont(big);
        v->addWidget(title);
        int offered = 0;
        for (const ModelListing& m : kModelListings)
            if (m.offered && !listedAsAnotherSpeed(m.kind)) ++offered;
        v->addWidget(new QLabel(
            QString("HappyMac currently emulates %1 machines (and growing!)").arg(offered), this));

        search_ = new QLineEdit(this);
        search_->setPlaceholderText("Search for a machine model...");
        search_->setClearButtonEnabled(true);
        search_->addAction(searchIcon(), QLineEdit::LeadingPosition);
        v->addWidget(search_);

        auto* split = new QSplitter(Qt::Horizontal, this);
        filters_ = new QTreeWidget(split);
        filters_->setHeaderLabel("Filter by:");
        filters_->setRootIsDecorated(true);
        list_ = new QTreeWidget(split);
        list_->setHeaderLabels({"Machine", "Year", "CPU"});
        list_->setRootIsDecorated(false);
        list_->setSortingEnabled(true);
        list_->setAlternatingRowColors(true);
        // the manager's selection blue: grey on grey is hard to see
        const bool dark = darkInUse();
        const QString selection = QString(
            "QTreeWidget::item:selected { background: %1; color: %2; }")
            .arg(dark ? "#2d4f73" : "#cce4f7", dark ? "#ffffff" : "#000000");
        list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        // room for the heading and its sort arrow
        list_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
        list_->setColumnWidth(1, list_->fontMetrics().horizontalAdvance("Year 0000") + 24);
        list_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        list_->header()->setStretchLastSection(false);
        list_->setStyleSheet(selection);
        filters_->setStyleSheet(selection);
        split->setStretchFactor(0, 0);
        split->setStretchFactor(1, 1);
        split->setSizes({220, 480});
        v->addWidget(split, 1);

        auto* featuresTitle = new QLabel("Machine features:", this);
        QFont bold = featuresTitle->font();
        bold.setBold(true);
        featuresTitle->setFont(bold);
        v->addWidget(featuresTitle);
        features_ = new QLabel(this);
        features_->setWordWrap(true);
        features_->setMinimumHeight(features_->fontMetrics().height() * 2);
        features_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        v->addWidget(features_);
        // an experimental model says so, in red, as its settings do
        experimental_ = new QWidget(this);
        experimental_->setStyleSheet("QLabel { color: #e53935; }");
        auto* xv = new QVBoxLayout(experimental_);
        xv->setContentsMargins(0, 6, 0, 0);
        auto* xTitle = new QLabel(QString::fromLatin1(happymac::kExperimentalMachineHeading), experimental_);
        xTitle->setFont(bold);
        xv->addWidget(xTitle);
        experimentalNote_ = new QLabel(experimental_);
        experimentalNote_->setWordWrap(true);
        xv->addWidget(experimentalNote_);
        v->addWidget(experimental_);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        ok_ = buttons->button(QDialogButtonBox::Ok);
        v->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        fillModels(current);
        fillFilters();
        connect(search_, &QLineEdit::textChanged, this, [this] { applyFilter(); });
        connect(filters_, &QTreeWidget::currentItemChanged, this, [this] { applyFilter(); });
        connect(list_, &QTreeWidget::currentItemChanged, this, [this] { showFeatures(); });
        connect(list_, &QTreeWidget::itemDoubleClicked, this, [this] {
            if (!chosen().isEmpty()) accept();
        });
        applyFilter();
        if (list_->currentItem()) list_->scrollToItem(list_->currentItem());
        showFeatures();
        resize(760, 520);
        search_->setFocus();
    }

    // the model id picked, or empty
    QString chosen() const {
        const QTreeWidgetItem* item = list_->currentItem();
        return item && !item->isHidden() ? item->data(0, Qt::UserRole).toString() : QString();
    }

private:
    // the sort order of a year column is the year's, not the text's
    class Row : public QTreeWidgetItem {
    public:
        using QTreeWidgetItem::QTreeWidgetItem;
        bool operator<(const QTreeWidgetItem& other) const override {
            const int column = treeWidget() ? treeWidget()->sortColumn() : 0;
            if (column == 1) {
                const int a = text(1).toInt(), b = other.text(1).toInt();
                if (a != b) return a < b;
                return text(0) < other.text(0);
            }
            return QTreeWidgetItem::operator<(other);
        }
    };

    enum Role { kCategoryRole = Qt::UserRole + 1, kPowerPcRole, kListedRole };

    void fillModels(const QString& current) {
        const QIcon m68k = familyIcon(false), ppc = familyIcon(true);
        for (const ModelListing& m : kModelListings) {
            if (!m.offered) continue;
            const MachineProfile& p = happymac::profileFor(m.kind);
            // a model's speeds share a row; its settings choose among them
            if (listedAsAnotherSpeed(m.kind)) continue;
            const SpeedFamily* family = speedFamily(m.kind);
            auto* row = new Row(list_);
            row->setText(0, QString::fromLatin1(family ? family->name : p.name));
            row->setText(1, QString::fromLatin1(m.year));
            row->setText(2, QString::fromLatin1(p.processor));
            row->setIcon(0, isPowerPc(p) ? ppc : m68k);
            row->setData(0, Qt::UserRole, QString::fromLatin1(p.id));
            row->setData(0, kCategoryRole, QString::fromLatin1(m.category));
            row->setData(0, kPowerPcRole, isPowerPc(p));
            if (sameModelLine(current, QString::fromLatin1(p.id))) {
                row->setData(0, Qt::UserRole, current);
                list_->setCurrentItem(row);
            }
            row->setData(0, kListedRole, row->data(0, Qt::UserRole));
        }
        list_->sortItems(1, Qt::AscendingOrder);
    }

    // all, then each processor family with its lines and counts
    void fillFilters() {
        int total = 0, m68kCount = 0, ppcCount = 0;
        QMap<QString, int> perCategory;
        QMap<QString, bool> categoryIsPpc;
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            const QTreeWidgetItem* row = list_->topLevelItem(i);
            const bool ppc = row->data(0, kPowerPcRole).toBool();
            ++total;
            ++(ppc ? ppcCount : m68kCount);
            const QString category = row->data(0, kCategoryRole).toString();
            ++perCategory[category];
            categoryIsPpc[category] = ppc;
        }
        auto* all = new QTreeWidgetItem(filters_, {QString("All machines (%1)").arg(total)});
        auto* m68k = new QTreeWidgetItem(filters_, {QString("68k machines (%1)").arg(m68kCount)});
        m68k->setIcon(0, familyIcon(false));
        m68k->setData(0, kPowerPcRole, false);
        // shown once a powerpc model is built
        QTreeWidgetItem* ppc = nullptr;
        if (ppcCount > 0) {
            ppc = new QTreeWidgetItem(filters_, {QString("PowerPC machines (%1)").arg(ppcCount)});
            ppc->setIcon(0, familyIcon(true));
            ppc->setData(0, kPowerPcRole, true);
        }
        for (const QString& category : modelCategories()) {
            if (!perCategory.contains(category)) continue;
            auto* item = new QTreeWidgetItem(categoryIsPpc[category] ? ppc : m68k,
                                             {QString("%1 (%2)").arg(category).arg(perCategory[category])});
            item->setData(0, kCategoryRole, category);
        }
        m68k->setExpanded(true);
        filters_->setCurrentItem(all);
    }

    void applyFilter() {
        const QTreeWidgetItem* filter = filters_->currentItem();
        const QString category = filter ? filter->data(0, kCategoryRole).toString() : QString();
        const QVariant family = filter ? filter->data(0, kPowerPcRole) : QVariant();
        const QStringList words = search_->text().split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < list_->topLevelItemCount(); ++i) {
            QTreeWidgetItem* row = list_->topLevelItem(i);
            bool show = true;
            if (!category.isEmpty()) show = row->data(0, kCategoryRole).toString() == category;
            else if (family.isValid()) show = row->data(0, kPowerPcRole).toBool() == family.toBool();
            // every word somewhere in the name, year, processor or line
            const QString haystack = QStringList{row->text(0), row->text(1), row->text(2),
                                                 row->data(0, kCategoryRole).toString()}.join(' ');
            const auto matches = [&words](const QString& text) {
                for (const QString& word : words)
                    if (!text.contains(word, Qt::CaseInsensitive)) return false;
                return true;
            };
            bool found = matches(haystack);
            row->setData(0, Qt::UserRole, row->data(0, kListedRole));
            // one speed's own name ("8100/110") finds the model at that speed
            if (const SpeedFamily* family = speedFamily(row->data(0, kListedRole).toString()); family && !found)
                for (const SpeedFamily::Speed& s : family->speeds) {
                    const MachineProfile& p = happymac::profileFor(s.kind);
                    if (!matches(QString::fromLatin1(p.name) + " " + haystack)) continue;
                    row->setData(0, Qt::UserRole, QString::fromLatin1(p.id));
                    found = true;
                    break;
                }
            row->setHidden(!show || !found);
        }
        // the choice follows the search when it was filtered away
        QTreeWidgetItem* current = list_->currentItem();
        if (!current || current->isHidden()) {
            for (int i = 0; i < list_->topLevelItemCount(); ++i) {
                QTreeWidgetItem* row = list_->topLevelItem(i);
                if (!row->isHidden()) { list_->setCurrentItem(row); break; }
            }
        }
        showFeatures();
    }

    void showFeatures() {
        const QString id = chosen();
        ok_->setEnabled(!id.isEmpty());
        experimental_->setVisible(false);
        if (id.isEmpty()) {
            features_->setText("No machine matches the search.");
            return;
        }
        for (const happymac::MachineProfile& p : happymac::kMachineProfiles) {
            if (id != QString::fromLatin1(p.id)) continue;
            features_->setText(modelFeatures(p));
            if (const happymac::ExperimentalMachine* x = happymac::experimentalMachine(p.kind)) {
                QString text = QString::fromLatin1(happymac::kExperimentalMachineLead);
                for (const char* reason : x->reasons)
                    text += QString("\n- %1").arg(QString::fromLatin1(reason));
                experimentalNote_->setText(text);
                experimental_->setVisible(true);
            }
        }
    }

    QLineEdit* search_ = nullptr;
    QTreeWidget* filters_ = nullptr;
    QTreeWidget* list_ = nullptr;
    QLabel* features_ = nullptr;
    QWidget* experimental_ = nullptr;
    QLabel* experimentalNote_ = nullptr;
    QPushButton* ok_ = nullptr;
};

}  // namespace
