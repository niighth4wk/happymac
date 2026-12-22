// frontend_common.hpp - helpers for the window, manager and settings
// references: none (host-side)

#pragma once

// shared helpers; one translation unit, so an anonymous namespace
// nothing here assumes a file on this computer

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QLayout>
#include <QMessageBox>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QWidget>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOption>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

#include <algorithm>
#include "happymac/core/developer.hpp"
#include "happymac/core/log.hpp"
#include "happymac/machines/machine_profile.hpp"

namespace {

using happymac::Log;
using happymac::MachineKind;
using happymac::MachineProfile;

// the program's own settings, in the user's application data
inline QSettings& programSettings() {
    static QSettings s(
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
            "/manager.ini",
        QSettings::IniFormat);
    return s;
}

// asked before a floppy's write protection goes off; no is the default
// "do not show again" with yes is remembered; with no it is not
inline bool confirmWritableFloppies(QWidget* parent) {
    QSettings& s = programSettings();
    if (s.value("Warnings/floppyWriteProtectOff", false).toBool()) return true;
    QMessageBox box(QMessageBox::Warning, "HappyMac",
                    "Write protection is being turned off for this floppy drive.",
                    QMessageBox::Yes | QMessageBox::No, parent);
    box.setInformativeText(
        "Disabling this feature may cause unwanted disk modification and could "
        "potentially risk file corruption in certain scenarios, such as hard "
        "resets.\n\nAre you sure you want to proceed?");
    box.setDefaultButton(QMessageBox::No);
    QCheckBox again("Do not show this message again", &box);
    box.setCheckBox(&again);
    const bool yes = box.exec() == QMessageBox::Yes;
    if (yes && again.isChecked()) {
        s.setValue("Warnings/floppyWriteProtectOff", true);
        s.sync();
    }
    return yes;
}

// appearance: light, dark or system; light is the default
inline QString themePreference() {
    const QString v = programSettings().value("Appearance/theme", "light").toString();
    return v == "dark" || v == "system" ? v : QString("light");
}
inline void setThemePreference(const QString& theme) {
    programSettings().setValue("Appearance/theme", theme);
    programSettings().sync();
}

// whole pixels: the display's scale rounded to a whole number, so every
// emulated pixel is the same size; taken when the program starts
inline bool wholePixelsPreference() { return programSettings().value("Appearance/wholePixels", false).toBool(); }
inline void setWholePixelsPreference(bool on) {
    programSettings().setValue("Appearance/wholePixels", on);
    programSettings().sync();
}

// whether the palette is dark, for colours chosen by hand
inline bool darkInUse() {
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

// the windows 11 menu bar, sized as the vista style's
class CompactMenuBarStyle : public QProxyStyle {
public:
    explicit CompactMenuBarStyle(QStyle* base)
        : QProxyStyle(base), reference_(QStyleFactory::create("windowsvista")) {}
    ~CompactMenuBarStyle() override { delete reference_; }

    QSize sizeFromContents(ContentsType type, const QStyleOption* option,
                           const QSize& contents, const QWidget* widget) const override {
        if (type == CT_MenuBarItem && reference_)
            return reference_->sizeFromContents(type, option, contents, widget);
        return QProxyStyle::sizeFromContents(type, option, contents, widget);
    }

    // the title drawn in the widget's font, background kept
    void drawControl(ControlElement element, const QStyleOption* option,
                     QPainter* painter, const QWidget* widget) const override {
        if (element == CE_MenuBarItem) {
            if (const auto* item = qstyleoption_cast<const QStyleOptionMenuItem*>(option)) {
                QStyleOptionMenuItem bare(*item);
                bare.text.clear();
                QProxyStyle::drawControl(element, &bare, painter, widget);
                int flags = Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip;
                flags |= styleHint(SH_UnderlineShortcut, item, widget) ? Qt::TextShowMnemonic
                                                                       : Qt::TextHideMnemonic;
                painter->save();
                painter->setFont(item->font);
                drawItemText(painter, item->rect, flags, item->palette,
                             (item->state & State_Enabled) != 0, item->text,
                             QPalette::ButtonText);
                painter->restore();
                return;
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* option,
                    const QWidget* widget) const override {
        switch (metric) {
            case PM_MenuBarItemSpacing:
            case PM_MenuBarHMargin:
            case PM_MenuBarVMargin:
            case PM_MenuBarPanelWidth:
                if (reference_) return reference_->pixelMetric(metric, option, widget);
                break;
            default:
                break;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

private:
    QStyle* reference_ = nullptr;
};

// fusion's colours for dark, where qt cannot be asked for a colour scheme
inline QPalette darkPalette() {
    QPalette p;
    const QColor window(45, 45, 45), base(30, 30, 30), text(230, 230, 230), disabled(127, 127, 127);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::ToolTipBase, window);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, disabled);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, window);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Link, QColor(80, 160, 255));
    p.setColor(QPalette::Highlight, QColor(45, 79, 115));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Light, QColor(70, 70, 70));
    p.setColor(QPalette::Midlight, QColor(60, 60, 60));
    p.setColor(QPalette::Mid, QColor(40, 40, 40));
    p.setColor(QPalette::Dark, QColor(20, 20, 20));
    p.setColor(QPalette::Shadow, Qt::black);
    for (QPalette::ColorRole r : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, r, disabled);
    return p;
}

// the native styles: vista for light, windows 11 for dark and system
// fusion as the last resort
inline void applyTheme() {
    // the system's own colours, kept before any are replaced
    static const QPalette systemPalette = QGuiApplication::palette();
    const QString theme = themePreference();
    const bool light = theme == "light";
    const char* const light_order[] = {"windowsvista", "windows11", "Fusion"};
    const char* const dark_order[] = {"windows11", "Fusion"};
    QStyle* chosen = nullptr;
    std::string name;
    if (light) {
        for (const char* n : light_order)
            if ((chosen = QStyleFactory::create(n))) { name = n; break; }
    } else {
        for (const char* n : dark_order)
            if ((chosen = QStyleFactory::create(n))) { name = n; break; }
    }
    if (chosen) {
        // only the windows 11 style needs its menu bar trimmed
        if (name == "windows11") chosen = new CompactMenuBarStyle(chosen);
        QApplication::setStyle(chosen);
        Log::debug("style", "Using the " + name + " style, " + theme.toStdString());
    } else {
        Log::info("style", "No style could be created; using Qt's default");
    }
    // unknown follows the system as it changes; elsewhere the colours are set
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0) && defined(Q_OS_WIN)
    QGuiApplication::styleHints()->setColorScheme(
        light ? Qt::ColorScheme::Light
              : theme == "dark" ? Qt::ColorScheme::Dark : Qt::ColorScheme::Unknown);
#else
    if (theme == "dark") QApplication::setPalette(darkPalette());
    else if (light) QApplication::setPalette(QApplication::style()->standardPalette());
    else QApplication::setPalette(systemPalette);
#endif
}

// a dialog fixed at about this width: wider for a line that cannot wrap, and
// as tall as its wrapped text needs in this system's font
inline void fixDialogSize(QDialog& dialog, int width) {
    QLayout* layout = dialog.layout();
    if (!layout) return;
    layout->activate();
    const int w = std::max(width, layout->minimumSize().width());
    const int h = layout->hasHeightForWidth() ? layout->totalHeightForWidth(w)
                                              : dialog.sizeHint().height();
    dialog.setFixedSize(w, h);
}

// an instrument's switch as text; empty in the public build
inline QString developerText(const char* name, const QString& otherwise = QString()) {
    const char* value = happymac::developerSetting(name);
    return value ? QString::fromLocal8Bit(value) : otherwise;
}

// where a file dialog of this kind last found something
inline QString lastDirectory(const QString& kind) {
    const QString dir = programSettings().value("LastDirectory/" + kind).toString();
    return QDir(dir).exists() ? dir : QString();
}
inline void rememberDirectory(const QString& kind, const QString& file) {
    if (file.isEmpty()) return;
    programSettings().setValue("LastDirectory/" + kind,
                               QFileInfo(file).absolutePath());
}

// recent images of each kind for the media menu, newest first
constexpr int kRecentMediaKept = 10;
inline QStringList recentMedia(const QString& kind) {
    return programSettings().value("RecentMedia/" + kind).toStringList();
}
inline void rememberMedium(const QString& kind, const QString& path) {
    if (path.isEmpty()) return;
    const QString key = QFileInfo(path).absoluteFilePath();
    QStringList list = recentMedia(kind);
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const QString& p) {
                                  return QFileInfo(p).absoluteFilePath().compare(key, Qt::CaseInsensitive) == 0;
                              }),
               list.end());
    list.prepend(path);
    while (list.size() > kRecentMediaKept) list.removeLast();
    programSettings().setValue("RecentMedia/" + kind, list);
}
inline void clearRecentMedia(const QString& kind) { programSettings().remove("RecentMedia/" + kind); }

// a path for a menu: the folder and the file name
inline QString shortPath(const QString& path) {
    const QFileInfo info(path);
    const QString folder = info.dir().dirName();
    return folder.isEmpty() ? info.fileName()
                            : folder + "/" + info.fileName();
}

// a magnifying glass, drawn: sharp at any size and in either theme
inline QIcon searchIcon() {
    const QColor ink = darkInUse() ? QColor("#c8c8c8") : QColor("#5a5a5a");
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        const double s = size / 16.0;
        p.setPen(QPen(ink, 1.6 * s, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(6.5 * s, 6.5 * s), 4.3 * s, 4.3 * s);
        p.setPen(QPen(ink, 2.0 * s, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(9.8 * s, 9.8 * s), QPointF(14.0 * s, 14.0 * s));
        icon.addPixmap(pixmap);
    }
    return icon;
}

}  // namespace
