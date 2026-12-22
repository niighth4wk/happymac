// disk_browser.hpp - finder-style windows over a disk image
// references: Inside Macintosh VI ch. 9, 13; Inside Macintosh: Files; Technical Note TN1150

#pragma once

// a disk image in system 7 finder-style windows, with no machine
// the engine is the core's hfs library; changes go to the file through QSaveFile
// apple's icons and font are not shipped: the art is happymac's own

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDrag>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLocale>
#include <QSettings>
#include <QSpacerItem>
#include <QTimer>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressDialog>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QStyleOptionSlider>
#include <QTreeWidget>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "frontend_common.hpp"
#include "emulation_thread.hpp"

#include "happymac/hfs/hfs_disk.hpp"
#include "happymac/hfs/hfs_icons.hpp"
#include "happymac/hfs/hfs_script.hpp"
#include "happymac/core/log.hpp"
#include "happymac/hfs/hfs_transfer.hpp"
#include "happymac/hfs/hfs_volume.hpp"
#include "happymac/text/mac_roman.hpp"
#include "happymac/text/mac_text.hpp"

namespace {

namespace browser {

using happymac::hfs::Entry;
using happymac::hfs::Icon;

constexpr int kTitleHeight = 19;  // the title bar, its bottom line included
constexpr int kInfoHeight = 20;  // "4 items  13.9 MB in disk  4.8 MB available"
constexpr int kHeaderLines = 3;  // the double line under the info bar
constexpr int kScrollBar = 16;  // across, borders included; the outer one is the frame (measured)
constexpr int kCellWidth = 64, kCellHeight = 52;  // the finder's grid for unplaced icons (measured)
constexpr int kIconSize = 32;
// frView $0140: viewed by small icon (measured; IM VI 9-37)
constexpr uint16_t kViewBySmallIcon = 0x0140;
// by icon: $0100 in a folder (closedView, Apple's AppleDouble note), $0000 in a
// disk's window; the lists' high byte names the view (measured)
constexpr uint16_t kViewByIcon = 0x0100, kViewByIconOnDisk = 0x0000, kViewByName = 0x0200,
                   kViewByDate = 0x0300, kViewBySize = 0x0400, kViewByKind = 0x0500, kViewByLabel = 0x0700;
constexpr uint16_t kViewSmallBit = 0x0040;
constexpr int kNewWindowOffset = 16;  // a new folder's window below and right of its folder's (measured)
// how a frView is shown: 0 by icon, 1 by small icon, 2 and up the list it names;
// a folder's $0000 is not a legal view, and the finder shows it by small icon (measured)
inline int viewShown(uint16_t view, bool disk) {
    if ((view >> 8) >= (kViewByName >> 8)) return view >> 8;
    if (view == 0) return disk ? 0 : 1;
    return (view & kViewSmallBit) ? 1 : 0;
}
constexpr int kSmallIconSize = 16;
// --- list views (measured, from the window's left edge) ---
constexpr int kListHeader = 20;  // column titles; lines at 17 and 19
// baselines: the row under the text's last ink row, as qt and quickdraw place them
constexpr int kTitleBaseline = 12, kTitleUnderline = 13;
constexpr int kRowHeight = 16, kRowBaseline = 12;
constexpr int kTriangleX = 7, kTriangleTop = 3;  // the disclosure triangle
constexpr int kOpenTriangleX = 3, kOpenTriangleTop = 6;  // open, pointing down
constexpr int kListIndent = 24;
constexpr uint16_t kListOpened = 0x0010;  // in a folder's frView: open in its parent's list  // each level in, and every column right of the names
constexpr int kListIconX = 19;  // the system's 'SICN', 16 x 16
constexpr int kNameX = 38, kNameRight = 186;
constexpr int kSizeRight = 236;  // right aligned
constexpr int kKindX = 246, kKindRight = 350;
constexpr int kLabelX = 354, kDateX = 410, kListRight = 550;
// the finder's small-icon grid: 96 x 20, in folder coordinates (measured)
constexpr int kSmallCellWidth = 96, kSmallCellHeight = 20;
constexpr const char* kItemsMime = "application/x-happymac-hfs-items";

// --- strings ---

// macintosh text in an encoding (roman unless the disk's script differs)
inline QString fromMac(const std::string& s, uint32_t encoding = happymac::mactext::kRoman) {
    if (encoding == happymac::mactext::kRoman) return QString::fromUtf8(happymac::macroman::toUtf8(s).c_str());
    return QString::fromStdString(happymac::mactext::toUtf8(encoding, s));
}

// a host name as a mac name: no colon, at most limit bytes
inline std::string toMac(const QString& s, size_t limit = happymac::hfs::kMaxNameBytes,
                         uint32_t encoding = happymac::mactext::kRoman) {
    std::string out;
    for (const char32_t c : s.toUcs4()) {
        auto b = happymac::mactext::fromUnicode(encoding, std::u32string(1, c));
        std::string piece = b ? *b : std::string("_");
        if (piece == ":") piece = "-";
        if (out.size() + piece.size() > limit) break;
        out += piece;
    }
    return out;
}

// a mac name as a windows file name
inline QString hostName(const std::string& mac, uint32_t encoding = happymac::mactext::kRoman) {
    QString n = fromMac(mac, encoding);
    for (QChar& c : n)
        if (QString("\\/:*?\"<>|").contains(c) || c.unicode() < 32) c = '_';
    while (n.endsWith('.') || n.endsWith(' ')) n.chop(1);
    return n.isEmpty() ? QString("untitled") : n;
}

// the language chosen for each disk, by path
inline QVariantMap rememberedNameEncodings() {
    return programSettings().value("DiskBrowser/nameEncodings").toMap();
}

// sizes as the system 7.5 finder writes them
inline QString finderSize(uint64_t bytes) {
    if (!bytes) return QString("zero K");  // the finder's STR# 150
    const uint64_t k = (bytes + 1023) / 1024;
    if (k < 1024) return QString("%1K").arg(k);
    // tenths of a megabyte, cut rather than rounded (measured: 1,982,267 bytes is 1.8 MB)
    const uint64_t tenths = bytes * 10 / (1024 * 1024);
    return QString("%1.%2 MB").arg(tenths / 10).arg(tenths % 10);
}

// the finder's date in list views and get info: "Sun, Nov 8, 2026, 7:57 AM" (measured)
inline QString macListDate(uint32_t seconds) {
    if (!seconds) return QString("--");
    // mac time is local time from 1 january 1904
    const QDateTime epoch(QDate(1904, 1, 1), QTime(0, 0));
    return epoch.addSecs(qint64(seconds)).toString("ddd, MMM d, yyyy, h:mm AP");
}

// the finder's dash for nothing, and its ellipsis: mac roman $D1 and $C9
inline QString finderDash() { return fromMac("\xD1"); }
inline QString elided(const QFontMetrics& fm, const QString& s, int width) {
    if (fm.horizontalAdvance(s) <= width) return s;
    const QString dots = fromMac("\xC9");
    QString cut = s;
    while (!cut.isEmpty() && fm.horizontalAdvance(cut + dots) > width) cut.chop(1);
    return cut + dots;
}

// --- the finder's own folders and coordinates ---

// the finder's invisible root folders, known by name (IM VI 9-41)
inline bool finderOwnsFolder(const Entry& e) {
    return e.folder && e.parent == happymac::hfs::kRootFolderId &&
           (e.name == "Desktop Folder" || e.name == "Trash" || e.name == "Temporary Items");
}

// frRect, the folder's window; empty until the finder first gives it one
inline bool hasWindowRect(const Entry& folder) {
    const auto& f = folder.finderInfo;
    const int top = int16_t(f[0] << 8 | f[1]), left = int16_t(f[2] << 8 | f[3]);
    const int bottom = int16_t(f[4] << 8 | f[5]), right = int16_t(f[6] << 8 | f[7]);
    return bottom > top && right > left;
}

// a window's view starts at (-16, -8), where a disk's does (measured)
constexpr int kDefaultScrollH = -16, kDefaultScrollV = -8;

// where a folder's view starts: frScroll (IM VI 9-37); a folder with no
// window yet is shown from the default (measured)
inline QPoint viewOrigin(const Entry& folder) {
    const auto& x = folder.extraFinderInfo;
    const QPoint scroll(int16_t(x[2] << 8 | x[3]), int16_t(x[0] << 8 | x[1]));
    if (scroll.isNull() && !hasWindowRect(folder) && folder.id != happymac::hfs::kRootFolderId)
        return QPoint(kDefaultScrollH, kDefaultScrollV);
    return scroll;
}

// frView, the folder's view
inline uint16_t folderView(const Entry& folder) {
    return uint16_t(folder.finderInfo[14] << 8 | folder.finderInfo[15]);
}

// placed: hasBeenInited (IM VI 9-36), and not at (-1, -1) (measured)
inline bool placed(const Entry& e) {
    return (e.finderFlags() & happymac::hfs::kFinderHasBeenInited)
        && !(e.locationV() == -1 && e.locationH() == -1);
}

// --- fonts ---

inline QFont classicFont(int pixels, bool bold) {
    const QStringList families = QFontDatabase::families();
    QFont f;
    bool found = false;
    for (const char* name : {"Chicago", "ChicagoFLF", "Charcoal"})
        if (families.contains(QString(name))) {
            f = QFont(QString(name));
            bold = false;  // chicago is the bold face itself
            found = true;
            break;
        }
    if (!found)
        for (const char* name : {"Tahoma", "Segoe UI", "Arial"})
            if (families.contains(QString(name))) { f = QFont(QString(name)); break; }
    f.setPixelSize(pixels);
    f.setBold(bold);
    f.setStyleStrategy(QFont::NoAntialias);
    return f;
}
inline QFont titleFont() { return classicFont(12, true); }
inline QFont labelFont() {
    QFont f = QApplication::font();
    for (const char* name : {"Geneva", "Tahoma", "Verdana"})
        if (QFontDatabase::families().contains(QString(name))) { f = QFont(QString(name)); break; }
    f.setPixelSize(10);
    f.setStyleStrategy(QFont::NoAntialias);
    return f;
}

// geneva 9's advance widths by mac roman code, from System 7.0.1's own font
// (FOND 3 'Geneva', NFNT 5475); the finder measures icon names in it
inline constexpr uint8_t kGeneva9Widths[256] = {
    0,0,0,0,0,0,7,7,7,6,7,7,7,0,7,7,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
    3,3,5,7,6,9,8,3,4,4,7,6,4,5,3,6,
    6,6,6,6,6,6,6,6,6,6,4,4,5,6,5,6,
    8,7,6,6,6,5,5,6,6,3,6,6,5,8,6,6,
    6,6,6,6,6,6,6,8,6,6,5,4,6,4,4,6,
    3,5,5,5,5,5,4,5,5,3,4,5,3,8,5,5,
    5,5,5,5,4,5,6,8,6,6,5,4,2,4,6,0,
    7,7,6,5,6,6,6,5,5,5,5,5,5,5,5,5,
    5,5,3,3,4,4,5,5,5,5,5,5,5,5,5,5,
    4,5,6,6,6,6,6,6,9,9,9,4,4,6,9,7,
    10,6,5,5,6,6,5,6,7,8,5,5,5,8,9,6,
    6,3,5,8,5,6,7,8,8,8,6,7,7,6,9,8,
    5,7,7,7,4,4,6,8,6,9,7,7,7,7,7,7,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,
};

// a name's width as the finder measures it, the same on every host
inline int geneva9Width(const std::string& macRoman) {
    int w = 0;
    for (unsigned char c : macRoman) w += kGeneva9Widths[c];
    return w;
}

// --- colour or black and white ---

// the finder's look in colour, or on a one-bit screen; remembered
inline bool& colourShown() {
    static bool on = programSettings().value("DiskBrowser/colour", true).toBool();
    return on;
}

// system 7.5's window colours: the system file's 'wctb' tinges, and greys
// measured from its window manager's drawing with the screen's gamma undone
namespace tint {
inline const QColor kLight(0xCC, 0xCC, 0xFF);      // wctb tingeLight
inline const QColor kDark(0x33, 0x33, 0x66);       // wctb tingeDark
inline const QColor kMid(0x99, 0x99, 0xCC);
inline const QColor kGrip(0x66, 0x66, 0x99);
inline const QColor kTitle(0xEE, 0xEE, 0xEE);      // title bar, a scroll bar with nothing to scroll
inline const QColor kStripe(0x77, 0x77, 0x77);     // title stripes, track dots, arrow shadow
inline const QColor kBox(0xAA, 0xAA, 0xAA);        // close and zoom boxes, the thumb
inline const QColor kTrack(0xDD, 0xDD, 0xDD);      // the track, arrow boxes
inline const QColor kThumbEdge(0x55, 0x55, 0x55);  // the line over the thumb
inline const QColor kGrowFill(0xBB, 0xBB, 0xBB);
inline const QColor kInactiveFrame(0x55, 0x55, 0x55);
inline const QColor kInactiveTitle(0x88, 0x88, 0x88);
}  // namespace tint

// --- icons ---

// happymac's own icons, outline over mask as an 'ICN#'
template <typename Bits>
inline Bits drawBits(int size, const std::function<void(QPainter&, bool mask)>& draw) {
    QImage image(size, size, QImage::Format_RGB32), mask = image.copy();
    image.fill(Qt::white);
    mask.fill(Qt::white);
    {
        QPainter p(&image);
        draw(p, false);
    }
    {
        QPainter p(&mask);
        draw(p, true);
    }
    Bits icon{};
    const int row = size / 8, plane = row * size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const uint8_t bit = uint8_t(0x80 >> (x % 8));
            if (qGray(image.pixel(x, y)) < 128) icon[size_t(y * row + x / 8)] |= bit;
            if (qGray(mask.pixel(x, y)) < 128) icon[size_t(plane + y * row + x / 8)] |= bit;
        }
    return icon;
}
inline Icon drawIcon(const std::function<void(QPainter&, bool mask)>& draw) {
    return drawBits<Icon>(kIconSize, draw);
}
inline happymac::hfs::SmallIcon drawSmallIcon(const std::function<void(QPainter&, bool mask)>& draw) {
    return drawBits<happymac::hfs::SmallIcon>(kSmallIconSize, draw);
}

inline void shape(QPainter& p, bool mask, const QPolygon& poly) {
    p.setPen(Qt::black);
    p.setBrush(mask ? Qt::black : Qt::white);
    p.drawPolygon(poly);
}

enum class Generic { Document, Application, Folder, Floppy, HardDisk, System, CompactDisc };

inline const Icon& genericIcon(Generic kind) {
    static const std::map<Generic, Icon> icons = [] {
        std::map<Generic, Icon> m;
        m[Generic::Document] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(6, 1), QPoint(19, 1), QPoint(26, 8), QPoint(26, 30),
                                     QPoint(6, 30)}));
            if (mask) return;
            p.drawPolyline(QPolygon({QPoint(19, 1), QPoint(19, 8), QPoint(26, 8)}));
            for (int y = 13; y <= 25; y += 3) p.drawLine(10, y, y == 25 ? 17 : 22, y);
        });
        m[Generic::System] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(6, 1), QPoint(19, 1), QPoint(26, 8), QPoint(26, 30),
                                     QPoint(6, 30)}));
            if (mask) return;
            p.drawPolyline(QPolygon({QPoint(19, 1), QPoint(19, 8), QPoint(26, 8)}));
            p.setBrush(Qt::black);
            p.drawEllipse(QPoint(16, 19), 5, 5);
            p.setBrush(Qt::white);
            p.drawEllipse(QPoint(16, 19), 2, 2);
        });
        m[Generic::Application] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(16, 1), QPoint(30, 15), QPoint(16, 29), QPoint(2, 15)}));
            if (mask) return;
            shape(p, false, QPolygon({QPoint(16, 7), QPoint(24, 15), QPoint(16, 23), QPoint(8, 15)}));
            p.fillRect(QRect(14, 13, 5, 5), Qt::black);
        });
        m[Generic::Folder] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(2, 7), QPoint(4, 5), QPoint(11, 5), QPoint(13, 7),
                                     QPoint(29, 7), QPoint(29, 26), QPoint(2, 26)}));
            if (mask) return;
            p.drawLine(2, 9, 29, 9);
        });
        m[Generic::Floppy] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(3, 3), QPoint(26, 3), QPoint(29, 6), QPoint(29, 29),
                                     QPoint(3, 29)}));
            if (mask) return;
            p.setBrush(Qt::white);
            p.drawRect(QRect(9, 3, 14, 9));
            p.fillRect(QRect(18, 5, 3, 5), Qt::black);
            p.drawRect(QRect(7, 16, 18, 13));
            for (int y = 20; y <= 26; y += 3) p.drawLine(10, y, 22, y);
        });
        m[Generic::HardDisk] = drawIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(1, 11), QPoint(30, 11), QPoint(30, 23), QPoint(1, 23)}));
            if (mask) return;
            p.fillRect(QRect(4, 19, 3, 2), Qt::black);
            p.drawLine(1, 24, 30, 24);
        });
        m[Generic::CompactDisc] = drawIcon([](QPainter& p, bool mask) {
            p.setPen(Qt::black);
            p.setBrush(mask ? Qt::black : Qt::white);
            p.drawEllipse(QRect(2, 2, 27, 27));
            if (mask) return;
            p.drawEllipse(QRect(12, 12, 7, 7));
            p.drawArc(QRect(6, 6, 19, 19), 30 * 16, 60 * 16);
        });
        return m;
    }();
    return icons.at(kind);
}

// 16-pixel versions drawn, not shrunk, so thin lines survive
inline const happymac::hfs::SmallIcon& genericSmallIcon(Generic kind) {
    using happymac::hfs::SmallIcon;
    static const std::map<Generic, SmallIcon> icons = [] {
        std::map<Generic, SmallIcon> m;
        const QPolygon page({QPoint(2, 0), QPoint(10, 0), QPoint(13, 3), QPoint(13, 15), QPoint(2, 15)});
        m[Generic::Document] = drawSmallIcon([page](QPainter& p, bool mask) {
            shape(p, mask, page);
            if (mask) return;
            p.drawPolyline(QPolygon({QPoint(10, 0), QPoint(10, 3), QPoint(13, 3)}));
            for (int y = 6; y <= 12; y += 2) p.drawLine(4, y, y == 12 ? 8 : 11, y);
        });
        m[Generic::System] = drawSmallIcon([page](QPainter& p, bool mask) {
            shape(p, mask, page);
            if (mask) return;
            p.drawPolyline(QPolygon({QPoint(10, 0), QPoint(10, 3), QPoint(13, 3)}));
            p.fillRect(QRect(5, 7, 5, 5), Qt::black);
            p.fillRect(QRect(7, 9, 1, 1), Qt::white);
        });
        m[Generic::Application] = drawSmallIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(7, 0), QPoint(14, 7), QPoint(7, 14), QPoint(0, 7)}));
            if (mask) return;
            p.fillRect(QRect(6, 6, 3, 3), Qt::black);
        });
        m[Generic::Folder] = drawSmallIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(0, 3), QPoint(1, 2), QPoint(5, 2), QPoint(6, 3),
                                     QPoint(15, 3), QPoint(15, 13), QPoint(0, 13)}));
            if (mask) return;
            p.drawLine(0, 5, 15, 5);
        });
        m[Generic::Floppy] = drawSmallIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(1, 1), QPoint(13, 1), QPoint(14, 2), QPoint(14, 14), QPoint(1, 14)}));
            if (mask) return;
            p.drawRect(QRect(4, 1, 7, 4));
            p.drawRect(QRect(3, 8, 9, 6));
        });
        m[Generic::HardDisk] = drawSmallIcon([](QPainter& p, bool mask) {
            shape(p, mask, QPolygon({QPoint(0, 5), QPoint(15, 5), QPoint(15, 11), QPoint(0, 11)}));
            if (mask) return;
            p.fillRect(QRect(2, 9, 2, 1), Qt::black);
        });
        m[Generic::CompactDisc] = drawSmallIcon([](QPainter& p, bool mask) {
            p.setPen(Qt::black);
            p.setBrush(mask ? Qt::black : Qt::white);
            p.drawEllipse(QRect(1, 1, 13, 13));
            if (mask) return;
            p.drawRect(QRect(6, 6, 2, 2));
        });
        return m;
    }();
    return icons.at(kind);
}

// an icon as pixels: mask white, image black, inverted when selected
inline QImage bitsImage(const uint8_t* bits, int size, bool selected) {
    QImage img(size, size, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    const int row = size / 8, plane = row * size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const uint8_t bit = uint8_t(0x80 >> (x % 8));
            bool b = bits[size_t(y * row + x / 8)] & bit;
            const bool m = bits[size_t(plane + y * row + x / 8)] & bit;
            // drawn through its mask, as colour quickdraw's copymask does (IconUtils.c Render)
            if (m) {
                const bool black = selected ? !b : b;
                img.setPixel(x, y, black ? 0xFF000000u : 0xFFFFFFFFu);
            }
        }
    return img;
}
inline QImage iconImage(const Icon& icn, bool selected) {
    return bitsImage(icn.data(), kIconSize, selected);
}
inline QImage iconImage(const happymac::hfs::SmallIcon& ics, bool selected) {
    return bitsImage(ics.data(), kSmallIconSize, selected);
}

// a selected colour, as the icon utilities darken it: every component
// halved, then the weakest and the runner-up halved again (IconUtils.c Darken)
inline QColor fromRgb16(int r, int g, int b) { return QColor(QRgba64::fromRgba64(quint16(r), quint16(g), quint16(b), 0xFFFF)); }
inline QColor darkened(QColor c) {
    const QRgba64 w = c.rgba64();
    int rgb[3] = {w.red(), w.green(), w.blue()};
    constexpr int kAcceptableDelta = 2 * 256;
    auto compare = [](int a, int b) { return std::abs(a - b) < kAcceptableDelta ? 0 : a - b; };
    for (int& v : rgb) v >>= 1;
    int* smallest = &rgb[0];
    int* other1 = &rgb[1];
    int* other2 = &rgb[2];
    if (!compare(*smallest, *other1) && !compare(*smallest, *other2)) return fromRgb16(rgb[0], rgb[1], rgb[2]);
    if (compare(*smallest, *other1) > 0) std::swap(smallest, other1);
    if (compare(*smallest, *other2) > 0) std::swap(smallest, other2);
    *smallest >>= 1;
    const int runnerUp = compare(*other1, *other2);
    if (runnerUp < 0) *other1 >>= 1;
    else if (runnerUp > 0) *other2 >>= 1;
    return fromRgb16(rgb[0], rgb[1], rgb[2]);
}

// --- the 256-colour screen (Color Manager MakeITable, Color2Index) ---

// the standard 8-bit colour nearest a colour, as color quickdraw picks it: a
// 4-bit-per-channel inverse table filled breadth first from each entry's own
// cell, white then black then the rest in order, neighbours by blue, green, red
inline uint8_t screenIndex(const QRgba64& c) {
    constexpr int kRes = 4, kCells = 1 << kRes;
    static const std::vector<uint8_t> table = [] {
        auto at = [](int r, int g, int b) { return (r * kCells + g) * kCells + b; };
        std::vector<int16_t> cube(size_t(kCells * kCells * kCells), -1);
        std::deque<int> queue;
        auto seed = [&](int i) {
            const uint32_t rgb = happymac::hfs::kStandardColors8[size_t(i)];
            const int cell = at(int(rgb >> 20) & 15, int(rgb >> 12) & 15, int(rgb >> 4) & 15);
            if (cube[size_t(cell)] >= 0) return;  // a hidden entry: the standard table has none
            cube[size_t(cell)] = int16_t(i);
            queue.push_back(cell);
        };
        seed(0);
        seed(255);
        for (int i = 1; i < 255; ++i) seed(i);
        while (!queue.empty()) {
            const int cell = queue.front();
            queue.pop_front();
            const int r = cell / (kCells * kCells), g = cell / kCells % kCells, b = cell % kCells;
            const int next[6][3] = {{r, g, b + 1}, {r, g, b - 1}, {r, g + 1, b}, {r, g - 1, b}, {r + 1, g, b}, {r - 1, g, b}};
            for (const auto& n : next) {
                if (n[0] < 0 || n[1] < 0 || n[2] < 0 || n[0] >= kCells || n[1] >= kCells || n[2] >= kCells) continue;
                const int k = at(n[0], n[1], n[2]);
                if (cube[size_t(k)] >= 0) continue;
                cube[size_t(k)] = cube[size_t(cell)];
                queue.push_back(k);
            }
        }
        return std::vector<uint8_t>(cube.begin(), cube.end());
    }();
    const int cell = ((c.red() >> 12) * kCells + (c.green() >> 12)) * kCells + (c.blue() >> 12);
    return table[size_t(cell)];
}

// a colour as a 256-colour screen shows it
inline QColor onScreen(const QColor& c) {
    return QColor(QRgb(0xFF000000u | happymac::hfs::kStandardColors8[screenIndex(c.rgba64())]));
}

// --- labels and selection on icons (IconUtils.c MakeClut, PlotShallowColor) ---

// how an icon is plotted: its label's colour (none when invalid) and whether selected
struct IconInk {
    QColor label;
    bool selected = false;
};

// the clut entries a label or a selection changes: the System's 'indl'
// -16392 (8-bit) and -16391 (4-bit), as System 7.5.3 has them
constexpr uint8_t kTintedEntries8[] = {0x00, 0x01, 0x05, 0x08, 0x13, 0x16, 0x2A, 0x2B, 0x33, 0x48, 0x54, 0x5C,
                                       0x69, 0x7F, 0x92, 0x9F, 0xA5, 0xAB, 0xB0, 0xC0, 0xD8, 0xE3, 0xEC, 0xF5,
                                       0xF6, 0xF7, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF};
constexpr uint8_t kTintedEntries4[] = {0, 1, 7, 8, 11, 12, 13, 14, 15};

// a label colour made paler for tinting 8-bit icons (IconUtils.c Brighten)
inline QColor brightened(QColor label) {
    const QRgba64 w = label.rgba64();
    const uint32_t c[3] = {w.red(), w.green(), w.blue()};
    const uint32_t most = std::max({c[0], c[1], c[2]});
    if (!most) return QColor(Qt::white);  // a black label tints nothing
    uint32_t luminance = (5 * c[0] + 9 * c[1] + 2 * c[2]) >> 4;
    luminance >>= 1;
    luminance += luminance >> 2;  // five eighths
    luminance += 0x6000;
    const uint32_t basis = 0xFFFF - luminance;
    uint32_t out[3];
    for (int i = 0; i < 3; ++i) {
        uint32_t t = c[i];
        if (most < 0xFFFF) t = t * 0xFFFF / most;
        out[i] = basis + t * luminance / 0xFFFF;
    }
    return fromRgb16(int(out[0]), int(out[1]), int(out[2]));
}

// a colour table entry filtered through the brightened label; the table's
// first entry, white, is averaged with it instead (MakeClut)
inline QColor tinted(const QColor& entry, bool first, const QColor& label) {
    const QRgba64 l = brightened(label).rgba64(), e = entry.rgba64();
    if (first) return fromRgb16((e.red() + l.red()) >> 1, (e.green() + l.green()) >> 1, (e.blue() + l.blue()) >> 1);
    return fromRgb16(int(uint32_t(e.red()) * l.red() >> 16), int(uint32_t(e.green()) * l.green() >> 16),
                     int(uint32_t(e.blue()) * l.blue() >> 16));
}

// an 8-bit icon colour: a protected entry tinted, then darkened when selected
inline uint32_t inked8(uint8_t index, const IconInk& ink) {
    const uint32_t rgb = happymac::hfs::kStandardColors8[index];
    if (!std::count(std::begin(kTintedEntries8), std::end(kTintedEntries8), index)) return rgb;
    QColor c(QRgb(0xFF000000u | rgb));
    if (ink.label.isValid()) c = tinted(c, index == 0, ink.label);
    if (ink.selected) c = darkened(c);
    return onScreen(c).rgb() & 0xFFFFFFu;
}

// a 4-bit icon colour: the label replaces black; protected entries darkened when selected
inline uint32_t inked4(uint8_t index, const IconInk& ink) {
    const uint32_t rgb = happymac::hfs::kStandardColors4[index];
    if (!std::count(std::begin(kTintedEntries4), std::end(kTintedEntries4), index)) return rgb;
    QColor c(QRgb(0xFF000000u | rgb));
    constexpr uint8_t kBlackEntry = 15;
    if (ink.label.isValid() && index == kBlackEntry) c = ink.label;
    if (ink.selected) c = darkened(c);
    return onScreen(c).rgb() & 0xFFFFFFu;
}

// one-bit data on a colour screen: the label's colour (else black) on white,
// both darkened when selected (PlotShallowColor); black and white otherwise
inline QImage shallowImage(const uint8_t* bits, int size, const IconInk& ink) {
    if (!colourShown()) return bitsImage(bits, size, ink.selected);
    QColor fore = ink.label.isValid() ? ink.label : QColor(Qt::black), back = Qt::white;
    if (ink.selected) { fore = darkened(fore); back = darkened(back); }
    fore = onScreen(fore);
    back = onScreen(back);
    QImage img(size, size, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    const int row = size / 8, plane = row * size;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const uint8_t bit = uint8_t(0x80 >> (x % 8));
            const bool b = bits[size_t(y * row + x / 8)] & bit, m = bits[size_t(plane + y * row + x / 8)] & bit;
            if (m) img.setPixel(x, y, (b ? fore : back).rgb());  // through its mask (measured)
        }
    return img;
}

// an open item's icon, the icon utilities' open transform (IconUtils.c): the
// mask's outline and a 25% pattern inside, in the label's colour (else black)
// on $CCCCFF, which the source hard-codes; black on white in black and white
inline QImage openImage(const QImage& icon, bool selected, QColor ink) {
    const int w = icon.width(), h = icon.height();
    auto inside = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && qAlpha(icon.pixel(x, y)); };
    QColor fore = colourShown() ? ink : QColor(Qt::black);
    QColor back = colourShown() ? QColor(0xCC, 0xCC, 0xFF) : QColor(Qt::white);
    if (selected) {
        if (colourShown()) { fore = darkened(fore); back = darkened(back); }
        else std::swap(fore, back);  // one bit: the colours exchanged
    if (colourShown()) { fore = onScreen(fore); back = onScreen(back); }
    }
    QImage out(w, h, QImage::Format_ARGB32);
    out.fill(Qt::transparent);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!inside(x, y)) continue;
            // a mask pixel with mask on all four sides is hollowed (DoOutline)
            const bool edge = !(inside(x - 1, y) && inside(x + 1, y) && inside(x, y - 1) && inside(x, y + 1));
            // ltGray, from the icon's own top row: $88 then $22 (ApplyPattern)
            const bool dot = (x & 3) == ((y & 1) ? 2 : 0);
            out.setPixel(x, y, (edge || dot ? fore : back).rgb());
        }
    return out;
}

// a colour icon through its 'ICN#' mask (IM VI 9-10), labelled and selected
// as the icon utilities plot it
inline QImage iconImage(const happymac::hfs::IconFamily& f, const IconInk& ink) {
    if ((!f.icl8 && !f.icl4) || !colourShown()) return shallowImage(f.icn.data(), kIconSize, ink);
    QImage img(kIconSize, kIconSize, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    for (int y = 0; y < kIconSize; ++y)
        for (int x = 0; x < kIconSize; ++x) {
            const uint8_t bit = uint8_t(0x80 >> (x % 8));
            if (!(f.icn[size_t(128 + y * 4 + x / 8)] & bit)) continue;
            const size_t i = size_t(y * kIconSize + x);
            const uint32_t rgb = f.icl8 ? inked8((*f.icl8)[i], ink)
                                        : inked4(((*f.icl4)[i / 2] >> (i % 2 ? 0 : 4)) & 15, ink);
            img.setPixel(x, y, 0xFF000000u | rgb);
        }
    return img;
}

// a family with no small icon at 16: only its 'ICN#', image and mask, each
// 2x2 block set if any of its pixels is; its colour icons are not used (measured)
inline happymac::hfs::SmallIcon reducedIcon(const happymac::hfs::Icon& large) {
    happymac::hfs::SmallIcon out{};
    constexpr int kLargeRow = 4, kSmallRow = 2, kLargePlane = 128, kSmallPlane = 32;
    for (int plane = 0; plane < 2; ++plane)
        for (int y = 0; y < kSmallIconSize; ++y)
            for (int x = 0; x < kSmallIconSize; ++x) {
                bool any = false;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const int lx = 2 * x + dx, ly = 2 * y + dy;
                        any = any || (large[size_t(plane * kLargePlane + ly * kLargeRow + lx / 8)] & (0x80 >> (lx % 8)));
                    }
                if (any) out[size_t(plane * kSmallPlane + y * kSmallRow + x / 8)] |= uint8_t(0x80 >> (x % 8));
            }
    return out;
}

// a small icon: ics8, ics4 or ics#, or the large one reduced
inline QImage smallIconImage(const happymac::hfs::IconFamily& f, const IconInk& ink) {
    if (!f.ics) return shallowImage(reducedIcon(f.icn).data(), kSmallIconSize, ink);
    if ((!f.ics8 && !f.ics4) || !colourShown()) return shallowImage(f.ics->data(), kSmallIconSize, ink);
    QImage img(kSmallIconSize, kSmallIconSize, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    for (int y = 0; y < kSmallIconSize; ++y)
        for (int x = 0; x < kSmallIconSize; ++x) {
            const uint8_t bit = uint8_t(0x80 >> (x % 8));
            if (!((*f.ics)[size_t(32 + y * 2 + x / 8)] & bit)) continue;
            const size_t i = size_t(y * kSmallIconSize + x);
            const uint32_t rgb = f.ics8 ? inked8((*f.ics8)[i], ink)
                                        : inked4(((*f.ics4)[i / 2] >> (i % 2 ? 0 : 4)) & 15, ink);
            img.setPixel(x, y, 0xFF000000u | rgb);
        }
    return img;
}

// a list view's 'SICN', image then mask, plotted as one-bit data
inline QImage sicnImage(const std::array<uint8_t, 64>& s, const IconInk& ink) {
    return shallowImage(s.data(), kSmallIconSize, ink);
}

// an icon pixel for pixel, on the device-pixel grid
inline void drawIconPixels(QPainter& p, QPoint at, const QImage& icon, qreal dpr) {
    const int w = qRound(icon.width() * dpr), h = qRound(icon.height() * dpr);
    QImage device = icon.scaled(w, h, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    device.setDevicePixelRatio(dpr);
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(QPointF(qRound(at.x() * dpr) / dpr, qRound(at.y() * dpr) / dpr), device);
    p.restore();
}

// --- the window frame ---

// a frameless window drawn as a system 7 document window
class ClassicWindow : public QWidget {
public:
    explicit ClassicWindow(bool zoomBox, bool growBox)
        : QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint),
          zoomBox_(zoomBox), growBox_(growBox) {
        setAttribute(Qt::WA_DeleteOnClose);
        setAutoFillBackground(false);
        setMouseTracking(false);
        QPalette pal = palette();
        pal.setColor(QPalette::Window, Qt::white);
        pal.setColor(QPalette::WindowText, Qt::black);
        pal.setColor(QPalette::Base, Qt::white);
        pal.setColor(QPalette::Text, Qt::black);
        setPalette(pal);
    }

    void setTitle(const QString& t) {
        title_ = t;
        setWindowTitle(t);
        update();
    }

protected:
    // the content: inside the frame, under the title, left of the shadow
    QRect contentRect() const { return QRect(1, kTitleHeight, width() - 3, height() - kTitleHeight - 2); }
    virtual void zoom() {}
    virtual void paintContent(QPainter&) {}

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const bool active = isActiveWindow();
        const bool colour = colourShown();
        // in colour an inactive frame is grey; the shadow stays black (measured)
        const QColor frameColour = colour && !active ? tint::kInactiveFrame : QColor(Qt::black);
        const QRect frame(0, 0, width() - 1, height() - 1);  // shadow is the last pixel
        p.fillRect(rect(), Qt::white);
        p.fillRect(QRect(width() - 1, 1, 1, height() - 1), Qt::black);  // shadow
        p.fillRect(QRect(1, height() - 1, width() - 1, 1), Qt::black);
        // a cosmetic pen: one device pixel on every monitor
        p.setPen(QPen(frameColour, 0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(frame.adjusted(0, 0, -1, -1));
        p.drawLine(1, kTitleHeight - 1, width() - 3, kTitleHeight - 1);
        p.setPen(QPen(Qt::black, 0));
        paintContent(p);

        const QFont font = titleFont();
        p.setFont(font);
        const QFontMetrics fm(font);
        const int textWidth = std::min(fm.horizontalAdvance(title_), width() - 80);
        const int textLeft = (width() - 2 - textWidth) / 2;
        if (colour) {
            if (active) paintColourTitleBar(p, textLeft, textWidth);
            p.setPen(active ? QColor(Qt::black) : tint::kInactiveTitle);
            p.drawText(QRect(textLeft, 0, textWidth, kTitleHeight - 1), Qt::AlignCenter,
                       fm.elidedText(title_, Qt::ElideRight, textWidth));
            return;
        }
        if (active) {
            // six title-bar lines, broken around the boxes
            for (int y = 4; y <= 14; y += 2) p.drawLine(2, y, width() - 5, y);
            p.fillRect(QRect(textLeft - 6, 1, textWidth + 12, kTitleHeight - 2), Qt::white);
            p.fillRect(closeBox().adjusted(-1, 0, 1, 0), Qt::white);
            p.drawRect(closeBox().adjusted(0, 0, -1, -1));
            if (pressedClose_) {
                p.drawLine(closeBox().topLeft() + QPoint(2, 2), closeBox().bottomRight() - QPoint(3, 3));
                p.drawLine(closeBox().topRight() + QPoint(-3, 2), closeBox().bottomLeft() + QPoint(2, -3));
            }
            if (zoomBox_) {
                p.fillRect(zoomBoxRect().adjusted(-1, 0, 1, 0), Qt::white);
                p.drawRect(zoomBoxRect().adjusted(0, 0, -1, -1));
                p.drawRect(QRect(zoomBoxRect().left(), zoomBoxRect().top(), 6, 6));
            }
        }
        p.setPen(active ? Qt::black : QColor(0x80, 0x80, 0x80));
        p.drawText(QRect(textLeft, 0, textWidth, kTitleHeight - 1), Qt::AlignCenter,
                   fm.elidedText(title_, Qt::ElideRight, textWidth));
        if (growBox_ && active) {
            p.setPen(QPen(Qt::black, 0));
            paintGrowBox(p, growBoxRect());
        }
    }

public:
    // the grow box: two overlapping squares
    static void paintGrowBox(QPainter& p, const QRect& g) {
        p.fillRect(g, Qt::white);
        p.drawLine(g.left(), g.top(), g.left(), g.bottom());
        p.drawLine(g.left(), g.top(), g.right(), g.top());
        p.drawRect(QRect(g.left() + 4, g.top() + 4, 8, 8));
        p.fillRect(QRect(g.left() + 3, g.top() + 3, 6, 6), Qt::white);
        p.drawRect(QRect(g.left() + 3, g.top() + 3, 5, 5));
    }

protected:

    void changeEvent(QEvent* e) override {
        if (e->type() == QEvent::ActivationChange) update();
        QWidget::changeEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return;
        const QPoint pos = e->pos();
        if (closeBox().contains(pos)) { pressedClose_ = true; update(); return; }
        if (zoomBox_ && zoomBoxRect().contains(pos)) { pressedZoom_ = true; return; }
        // the system's own move and size loops, across monitors of other scales
        if (growBox_ && growBoxRect().contains(pos)) {
            if (windowHandle() && windowHandle()->startSystemResize(Qt::RightEdge | Qt::BottomEdge)) return;
            growing_ = true;
            dragFrom_ = e->globalPosition().toPoint();
            startSize_ = size();
            return;
        }
        if (pos.y() < kTitleHeight) {
            if (windowHandle() && windowHandle()->startSystemMove()) return;
            moving_ = true;
            dragFrom_ = e->globalPosition().toPoint() - frameGeometry().topLeft();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (moving_) move(e->globalPosition().toPoint() - dragFrom_);
        if (growing_) {
            const QPoint d = e->globalPosition().toPoint() - dragFrom_;
            resize(std::max(minimumWidth(), std::max(160, startSize_.width() + d.x())),
                   std::max(minimumHeight(), std::max(100, startSize_.height() + d.y())));
        }
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (pressedClose_) {
            pressedClose_ = false;
            update();
            if (closeBox().contains(e->pos())) close();
        }
        if (pressedZoom_) {
            pressedZoom_ = false;
            if (zoomBoxRect().contains(e->pos())) zoom();
        }
        moving_ = growing_ = false;
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->matches(QKeySequence::Close)) { close(); return; }
        QWidget::keyPressEvent(e);
    }

    QRect growBoxRect() const { return QRect(width() - 1 - kScrollBar, height() - 1 - kScrollBar, kScrollBar, kScrollBar); }

private:
    // the active title bar in colour: a bevel, six stripes, recessed boxes (measured, 7.5.3)
    void paintColourTitleBar(QPainter& p, int textLeft, int textWidth) const {
        const int right = width() - 3;  // the bevel's right column
        p.fillRect(QRect(1, 1, right, kTitleHeight - 2), tint::kTitle);
        p.fillRect(QRect(1, 1, right - 1, 1), tint::kLight);
        p.fillRect(QRect(1, 1, 1, kTitleHeight - 3), tint::kLight);
        p.fillRect(QRect(1, kTitleHeight - 2, right, 1), tint::kMid);
        p.fillRect(QRect(right, 1, 1, kTitleHeight - 2), tint::kMid);
        for (int y = 4; y <= 14; y += 2) p.fillRect(QRect(2, y, right - 2, 1), tint::kStripe);
        // the stripes stop a pixel short of each box and round the title
        p.fillRect(QRect(textLeft - 6, 4, textWidth + 12, 11), tint::kTitle);
        const QRect close = colourCloseBox();
        p.fillRect(QRect(close.left() - 1, 4, close.width() + 2, 11), tint::kTitle);
        paintColourBox(p, close.left(), close.top(), false, pressedClose_);
        if (zoomBox_) {
            p.fillRect(QRect(zoomBoxRect().left() - 1, 4, zoomBoxRect().width() + 2, 11), tint::kTitle);
            paintColourBox(p, zoomBoxRect().left(), zoomBoxRect().top(), true, pressedZoom_);
        }
    }
    // a recessed ring round a raised square, eleven pixels; the zoom box's has a small box
    static void paintColourBox(QPainter& p, int x, int y, bool zoom, bool pressed) {
        (void)pressed;
        p.fillRect(QRect(x, y, 11, 1), tint::kDark);
        p.fillRect(QRect(x, y, 1, 11), tint::kDark);
        p.fillRect(QRect(x + 1, y + 1, 10, 1), tint::kLight);
        p.fillRect(QRect(x + 1, y + 1, 1, 10), tint::kLight);
        p.fillRect(QRect(x + 1, y + 10, 10, 1), tint::kLight);
        p.fillRect(QRect(x + 10, y + 1, 1, 10), tint::kLight);
        p.fillRect(QRect(x + 2, y + 2, 7, 7), tint::kBox);
        p.fillRect(QRect(x + 9, y + 2, 1, 8), tint::kDark);
        p.fillRect(QRect(x + 2, y + 9, 8, 1), tint::kDark);
        if (zoom) {
            p.fillRect(QRect(x + 6, y + 2, 1, 5), tint::kDark);
            p.fillRect(QRect(x + 2, y + 6, 5, 1), tint::kDark);
        }
    }
    // in colour the close box sits a pixel further right (measured)
    QRect colourCloseBox() const { return QRect(9, 4, 11, 11); }
    QRect closeBox() const { return QRect(8, 4, 11, 11); }
    QRect zoomBoxRect() const { return QRect(width() - 21, 4, 11, 11); }

    QString title_;
    bool zoomBox_, growBox_;
    bool pressedClose_ = false, pressedZoom_ = false, moving_ = false, growing_ = false;
    QPoint dragFrom_;
    QSize startSize_;
};

class DiskBrowser;
class FolderWindow;
class FindWindow;

// system 7 scroll bars: 16 pixels across, the outer border the window frame's,
// a fixed 16-pixel thumb (measured, 7.5.3); the style sheet gives only geometry
inline const char* kScrollStyle =
    "QScrollBar { background: transparent; border: none; margin: 0; }"
    "QScrollBar:vertical { width: 16px; margin: 16px 0 16px 0; }"
    "QScrollBar:horizontal { height: 16px; margin: 0 16px 0 16px; }"
    "QScrollBar::handle { background: transparent; border: none; }"
    "QScrollBar::handle:vertical { height: 16px; }"
    "QScrollBar::handle:horizontal { width: 16px; }"
    "QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }"
    "QScrollBar::add-line, QScrollBar::sub-line { background: transparent; border: none;"
    " subcontrol-origin: margin; }"
    "QScrollBar::add-line:vertical { height: 16px; subcontrol-position: bottom; }"
    "QScrollBar::sub-line:vertical { height: 16px; subcontrol-position: top; }"
    "QScrollBar::add-line:horizontal { width: 16px; subcontrol-position: right; }"
    "QScrollBar::sub-line:horizontal { width: 16px; subcontrol-position: left; }"
    "QScrollBar::up-arrow, QScrollBar::down-arrow, QScrollBar::left-arrow, QScrollBar::right-arrow"
    " { width: 0; height: 0; }";

// the frame's colour: grey round an inactive window in colour (measured)
inline QColor frameColourOf(const QWidget* w) {
    return colourShown() && !w->window()->isActiveWindow() ? tint::kInactiveFrame : QColor(Qt::black);
}

// a scroll bar drawn as system 7 draws one, in colour or black and white; its
// thumb and clicks are its own, as the control manager's are: a 16-pixel thumb
// placed by the value along the track between the arrows, arrows and page
// areas repeating while held, and the thumb dragged as a dotted outline that
// sets the value when let go (IM I-323, TrackControl)
class ClassicScrollBar : public QScrollBar {
public:
    ClassicScrollBar(Qt::Orientation o, QWidget* parent) : QScrollBar(o, parent) {
        repeat_.setInterval(kRepeatMs);
        QObject::connect(&repeat_, &QTimer::timeout, this, [this] { act(); });
    }
protected:
    void paintEvent(QPaintEvent*) override {
        const bool vertical = orientation() == Qt::Vertical;
        QPainter p(this);
        // a horizontal bar is drawn as a vertical one, transposed
        if (!vertical) p.setTransform(QTransform(0, 1, 1, 0, 0, 0));
        paintBar(p, across(), along(), thumbAt(), vertical);
        if (dragging_ && window()->isActiveWindow()) {
            // the outline: the thumb's edge in quickdraw's grey
            const int t = ghost_, inner = across() - 2;
            for (int y = t; y < t + kBox; ++y)
                for (int x = 1; x <= inner; ++x) {
                    const bool edge = y == t || y == t + kBox - 1 || x == 1 || x == inner;
                    if (edge && (x + y) % 2 == 0) p.fillRect(QRect(x, y, 1, 1), Qt::black);
                }
        }
    }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton || maximum() <= minimum()) return;
        const int at = pointAlong(e);
        const int t = thumbAt();
        if (at < kBox) part_ = SliderSingleStepSub;
        else if (at >= along() - kBox) part_ = SliderSingleStepAdd;
        else if (at < t) part_ = SliderPageStepSub;
        else if (at >= t + kBox) part_ = SliderPageStepAdd;
        else {
            dragging_ = true;
            grab_ = at - t;
            ghost_ = t;
            update();
            return;
        }
        held_ = at;
        act();
        repeat_.start();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (dragging_) {
            ghost_ = std::clamp(pointAlong(e) - grab_, kBox, along() - 2 * kBox);
            update();
        } else if (repeat_.isActive()) {
            held_ = pointAlong(e);
        }
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        repeat_.stop();
        if (!dragging_) return;
        dragging_ = false;
        const int travel = along() - 3 * kBox;
        if (travel > 0)
            setValue(minimum() + int((int64_t(ghost_ - kBox) * (maximum() - minimum()) + travel / 2) / travel));
        update();
    }

private:
    static constexpr int kBox = 16;        // an arrow box, and the thumb
    static constexpr int kRepeatMs = 16;   // a tick: the action again while held
    int across() const { return orientation() == Qt::Vertical ? width() : height(); }
    int along() const { return orientation() == Qt::Vertical ? height() : width(); }
    int pointAlong(QMouseEvent* e) const {
        return orientation() == Qt::Vertical ? int(e->position().y()) : int(e->position().x());
    }
    // the thumb's start: the value's share of the track left over by the thumb
    int thumbAt() const {
        const int travel = std::max(0, along() - 3 * kBox);
        if (maximum() <= minimum()) return kBox;
        return kBox + int((int64_t(value() - minimum()) * travel + (maximum() - minimum()) / 2) / (maximum() - minimum()));
    }
    // an arrow or page step; a page step stops once the thumb reaches the pointer
    void act() {
        if (part_ == SliderPageStepSub && held_ >= thumbAt()) return;
        if (part_ == SliderPageStepAdd && held_ < thumbAt() + kBox) return;
        triggerAction(part_);
    }
    QTimer repeat_;
    SliderAction part_ = SliderNoAction;
    int held_ = 0;
    bool dragging_ = false;
    int grab_ = 0, ghost_ = 0;

    void paintBar(QPainter& p, int w, int h, int thumbAt, bool vertical) const {
        auto fill = [&p](int x, int y, int cw, int ch, const QColor& c) { p.fillRect(QRect(x, y, cw, ch), c); };
        const bool colour = colourShown();
        const QColor frame = frameColourOf(this);
        fill(0, 0, w, h, Qt::white);
        // the inner side black; the outer side and a horizontal bar's start are the frame
        fill(0, 0, 1, h, Qt::black);
        fill(w - 1, 0, 1, h, frame);
        fill(0, 0, w, 1, vertical ? QColor(Qt::black) : frame);
        fill(0, h - 1, w, 1, Qt::black);
        // an inactive window's bars are empty (measured)
        if (!window()->isActiveWindow()) return;
        const bool scrolls = maximum() > minimum();
        const int inner = w - 2;  // fourteen pixels
        const QColor line = colour && !scrolls ? tint::kStripe : QColor(Qt::black);
        // the arrow boxes and their separators
        fill(1, 15, inner, 1, line);
        fill(1, h - 16, inner, 1, line);
        if (colour && !scrolls) {
            // nothing to scroll: a plain bar, the arrows outlined in grey
            fill(1, 1, inner, 14, tint::kTitle);
            fill(1, 16, inner, h - 32, tint::kTitle);
            fill(1, h - 15, inner, 14, tint::kTitle);
            paintArrow(p, 1, false, tint::kStripe, tint::kTitle);
            paintArrow(p, h - 15, true, tint::kStripe, tint::kTitle);
            return;
        }
        if (colour) {
            for (int top : {1, h - 15}) {
                fill(1, top, inner, 14, tint::kTrack);
                fill(1, top, inner - 1, 1, Qt::white);
                fill(1, top, 1, 13, Qt::white);
                fill(w - 2, top, 1, 14, tint::kStripe);
                fill(1, top + 13, inner, 1, tint::kStripe);
            }
            paintArrow(p, 1, false, tint::kDark, tint::kMid);
            paintArrow(p, h - 15, true, tint::kDark, tint::kMid);
            // the track: a dot in four, staggered by two each line
            fill(1, 16, inner, h - 32, tint::kTrack);
            for (int y = 16; y < h - 16; ++y)
                for (int x = 1 + ((y - 16) % 2 ? 2 : 0); x < w - 1; x += 4) fill(x, y, 1, 1, tint::kStripe);
            const int t = std::clamp(thumbAt, 16, std::max(16, h - 32));
            fill(1, t, inner, 1, tint::kThumbEdge);
            fill(1, t + 1, inner, 14, tint::kBox);
            fill(1, t + 1, inner - 1, 1, tint::kLight);
            fill(1, t + 1, 1, 14, tint::kLight);
            fill(w - 2, t + 1, 1, 15, tint::kDark);
            fill(1, t + 15, inner, 1, tint::kDark);
            // the grip: ten lines across six pixels
            fill(5, t + 3, 6, 1, tint::kMid);
            for (int i = 0; i < 9; ++i) fill(5, t + 4 + i, 6, 1, i % 2 ? tint::kGrip : tint::kLight);
            return;
        }
        paintArrow(p, 1, false, Qt::black, Qt::white);
        paintArrow(p, h - 15, true, Qt::black, Qt::white);
        if (!scrolls) return;
        // the one-bit track: quickdraw's 50% grey, a checkerboard
        for (int y = 16; y < h - 16; ++y)
            for (int x = 1 + (y % 2); x < w - 1; x += 2) fill(x, y, 1, 1, Qt::black);
        const int t = std::clamp(thumbAt, 16, std::max(16, h - 32));
        fill(1, t, inner, 16, Qt::white);
        fill(1, t, inner, 1, Qt::black);
        fill(1, t + 15, inner, 1, Qt::black);
    }

    // the arrow in a box's fourteen rows from top, as drawn: an eleven-pixel head over a stem
    static void paintArrow(QPainter& p, int top, bool down, const QColor& outline, const QColor& inside) {
        auto row = [&](int r, int from, int to, const QColor& c) {
            p.fillRect(QRect(from, down ? top + 13 - r : top + r, to - from + 1, 1), c);
        };
        for (int r = 0; r < 5; ++r) {
            row(2 + r, 7 - r, 7 + r, inside);
            row(2 + r, 7 - r, 7 - r, outline);
            row(2 + r, 7 + r, 7 + r, outline);
        }
        row(7, 2, 12, outline);
        row(7, 6, 8, inside);
        for (int r = 8; r < 11; ++r) {
            row(r, 5, 9, inside);
            row(r, 5, 5, outline);
            row(r, 9, 9, outline);
        }
        row(11, 5, 9, outline);
    }
};

// the corner between the scroll bars: the grow box, two raised boxes (measured)
class GrowBoxCorner : public QWidget {
public:
    explicit GrowBoxCorner(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    // a box outlined, lit along its top and left, filled inside
    static void raisedBox(QPainter& p, int x0, int y0, int x1, int y1, const QColor& fill) {
        p.fillRect(QRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1), tint::kDark);
        p.fillRect(QRect(x0 + 1, y0 + 1, x1 - x0, 1), tint::kLight);
        p.fillRect(QRect(x0 + 1, y0 + 1, 1, y1 - y0), tint::kLight);
        p.fillRect(QRect(x0 + 2, y0 + 2, x1 - x0 - 2, y1 - y0 - 2), fill);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const QColor frame = frameColourOf(this);
        p.fillRect(rect(), Qt::white);
        p.fillRect(QRect(0, 0, 1, height()), Qt::black);
        p.fillRect(QRect(0, 0, width(), 1), Qt::black);
        p.fillRect(QRect(width() - 1, 0, 1, height()), frame);
        p.fillRect(QRect(0, height() - 1, width(), 1), frame);
        if (!window()->isActiveWindow()) return;
        if (colourShown()) {
            p.fillRect(QRect(1, 1, width() - 2, height() - 2), tint::kTitle);
            raisedBox(p, 4, 4, 12, 12, tint::kBox);
            raisedBox(p, 3, 3, 8, 8, tint::kGrowFill);
            return;
        }
        p.setPen(QPen(Qt::black, 0));
        p.drawRect(QRect(4, 4, 8, 8));
        p.fillRect(QRect(3, 3, 6, 6), Qt::white);
        p.drawRect(QRect(3, 3, 5, 5));
    }
};

// a scroll area over the window's frame lines: the bars draw on them, the
// view starts inside them
class FrameScrollArea : public QScrollArea {
public:
    explicit FrameScrollArea(QWidget* parent) : QScrollArea(parent) { setViewportMargins(1, 1, 0, 0); }
};

// what the finder reads to list items: the system file's label names and
// 'SICN's, the finder's label colours, and each creator's own file
struct FinderData {
    happymac::hfs::Decompressors decompressors;
    std::map<std::string, std::pair<uint32_t, bool>> owners;  // creator: file, an application
    std::map<std::string, std::map<std::string, std::string>> kinds;  // creator: type to 'kind'
    std::array<std::string, 8> labels;  // by label number, mac roman
    std::array<QRgba64, 8> colours{};
    std::map<int16_t, std::array<uint8_t, 64>> sicns;
};

// a kind and where it sorts; by kind the 7.5.3 finder lists aliases,
// what the finder makes of a file, for its kind's text and its sort
enum KindRank { kRankAlias, kRankApplication, kRankDeskAccessory, kRankControlPanel, kRankDocument,
                kRankExtension, kRankFile, kRankOwnKind, kRankFolder, kRankSuitcase };
struct ItemKind {
    QString text;
    int rank = kRankDocument;
};

// by kind every kind sorts by its text, except that documents sort as
// "document" and extensions as "extension"; a 'kind' resource's kind ending
// in "document" is one (measured)
inline QString kindSortKey(const ItemKind& k) {
    if (k.rank == kRankDocument || k.text.endsWith(" document", Qt::CaseInsensitive)) return "document";
    if (k.rank == kRankExtension) return "extension";
    return k.text;
}

inline constexpr uint16_t kFinderIsAlias = 0x8000;  // IM VI 9-36

// an alias to a folder or disk is typed by what it names (IM VI 9-30)
inline bool folderAliasType(const std::string& t) {
    return t == "fdrp" || t == "trsh" || t == "drop" || t.rfind("fa", 0) == 0;
}
// a finder flags' label, bits 1 to 3 (IM VI 9-36)
inline int labelOf(const Entry& e) { return (e.finderFlags() >> 1) & 7; }

// the icons of one folder
class IconView : public QWidget {
public:
    IconView(FolderWindow* owner, QWidget* parent);
    void reload();
    std::vector<uint32_t> selection() const { return {selected_.begin(), selected_.end()}; }
    // what the zoom box sizes the window to
    QSize contentsSize() const { return contents_; }
    void select(uint32_t id) { selected_ = {id}; update(); }
    // where an item's icon and name are, empty if not here
    QRect itemRect(uint32_t id) const;
    void selectAll();
    void startRename();
    // every icon to the grid; in name order, or the view's order KEY
    // 0: the finder's clean up; a list's order: every icon on the grid in that order
    void cleanUp(int key = 0);
    // the folder coordinates at the view's top left, and where frScroll is inside it
    QPoint origin() const { return origin_; }
    QPoint startOffset() const { return start_ - origin_; }
    // a point in the view as the browser places items: from frScroll, kept inside the view
    QPoint toWindow(QPoint p) const { return QPoint(std::max(p.x(), 0), std::max(p.y(), 0)) - startOffset(); }
    // where an item is drawn, in the folder's coordinates (icon views)
    std::optional<QPoint> shownAt(uint32_t id) const {
        if (list_) return std::nullopt;
        for (const Item& it : items_)
            if (it.entry.id == id) return it.at + origin_;
        return std::nullopt;
    }
    // a list: by name, date, size, kind or label; its order is frView's high byte
    bool isList() const { return list_; }
    int sortKey() const { return view_ >> 8; }
    // how far the columns right of the names have moved for open folders
    int columnShift() const { return shift_; }
    // open or close a folder in the list, as its triangle does
    void setExpanded(uint32_t folder, bool open);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dropEvent(QDropEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    struct Item {
        Entry entry;
        QPoint at;  // the icon's top left
        QImage normal, selected;
        bool open = false;  // its window is open; in a list, its triangle
        int size = kIconSize;
        QRect iconRect() const { return QRect(at, QSize(size, size)); }
        QRect labelRect;
        // what a list shows and sorts by
        ItemKind kind;
        int label = 0;
        uint64_t bytes = 0;  // both forks' blocks, as get info counts
        QString shownName;  // cut to the name column
        int depth = 0;  // folders opened in the list above it
    };
    int itemAt(const QPoint& p) const;
    void layoutItems();
    void layoutList();
    void paintList(QPainter& p);
    // items in a view's order (measured: by size largest first, folders
    // last; by date newest first; by label menu order, none last)
    std::vector<Item*> ordered(int key);
    static void sortItems(std::vector<Item*>& items, int key);
    // where a folder's triangle is, open or closed
    QRect triangleRect(const Item& it) const;
    int iconSize() const { return small_ ? kSmallIconSize : kIconSize; }
    // the grid's n-th cell in the folder's coordinates: by icon across, a row
    // ending at the window's right edge; by small icon down, a column ending at
    // its bottom (measured)
    QPoint gridCell(int n, int perLine) const {
        if (small_) return QPoint((n / perLine) * kSmallCellWidth, (n % perLine) * kSmallCellHeight);
        return QPoint((n % perLine) * kCellWidth, (n / perLine) * kCellHeight);
    }
    int gridLine() const;
    // an item's name beside or under its icon at a point of the view; for
    // placing, as wide as the finder measures it, else as this host draws it
    QRect labelRectAt(const Item& it, QPoint at, bool asDrawn = false) const;
    // put items on the first cells where icon and name clear those taken
    // line: cells to a row or column, the view's own when 0
    std::vector<QPoint> onGrid(const std::vector<const Item*>& items, std::vector<QRect> taken, int line = 0) const;

    FolderWindow* owner_;
    bool small_ = false;  // the folder is viewed by small icon
    bool list_ = false;
    bool disk_ = false;  // the disk's own window
    uint16_t view_ = kViewByIcon;
    int shift_ = 0;
    QPoint start_;   // frScroll: the window's own top left
    QPoint origin_;  // the view's top left, above and left of it for icons there
    QSize contents_{1, 1};  // what every icon and name needs
    std::vector<Item> items_;
    std::set<uint32_t> selected_;
    QPoint pressAt_;
    bool pressed_ = false, banding_ = false;
    QRect band_;
    QPointer<QLineEdit> editor_;
};

// --- the browser: one disk image ---

class DiskBrowser : public QObject {
public:
    using InUse = std::function<QString(const QString& path)>;  // empty: not in use

    // open a path in finder windows, or tell the user why not
    static void open(QWidget* parent, const QString& path, InUse inUse);

    struct VolumeHandle {
        std::unique_ptr<happymac::hfs::Volume> volume;
        std::unique_ptr<happymac::hfs::VolumeIcons> icons;
        bool iconsStale = false;
        std::shared_ptr<FinderData> finder;
        bool floppy = false;
        bool compactDisc = false;
    };

    int serial() const { return serial_; }
    QString path() const { return path_; }
    // the file the disk is saved to (a cue sheet's bin)
    QString storagePath() const { return QString::fromStdString(file_->storagePath()); }
    bool readOnly() const { return !readOnlyReason_.isEmpty(); }
    QString readOnlyReason() const { return readOnlyReason_; }
    int volumeCount() const { return int(volumes_.size()); }
    // new hfs plus names are written in the script the names are shown in
    happymac::hfs::Volume& volume(int v) {
        auto& vol = *volumes_[size_t(v)].volume;
        vol.setNameEncoding(nameEncoding_);
        return vol;
    }
    // small: the 16-pixel icon
    QImage iconFor(int v, const Entry& e, bool selected, bool small = false);
    // a list view's icon: the system's 'SICN' for what the item is
    QImage listIcon(int v, const Entry& e, bool selected);
    // the finder's kind, as list views and get info show it
    ItemKind kindOf(int v, const Entry& e);
    // a label's name and colour; none for label 0
    QString labelName(int v, int label);
    QColor labelColour(int v, int label);
    // a folder's view: as its frView says, or as chosen on a locked disk
    uint16_t viewOf(int v, const Entry& folder) const {
        auto it = views_.find({v, folder.id});
        return it != views_.end() ? it->second : folderView(folder);
    }
    bool viewChosen(int v, uint32_t folder) const { return views_.count({v, folder}) != 0; }
    // window: a folder with none yet gets one, as when the finder's view menu is used
    void setView(QWidget* parent, int v, uint32_t folder, uint16_t view, bool window = true);
    // a folder's first window, its enclosing one's moved by offset
    void giveWindow(int v, const Entry& folder, std::array<uint8_t, 16>& info, int offset);
    // an alias file's original, sought as the alias manager seeks it; none if lost
    std::optional<std::pair<int, uint32_t>> resolve(int v, const Entry& alias);
    // "Disk : Folder : Name", the original's path as get info writes it
    QString originalPath(int v, const Entry& alias);
    // open as the finder would: a folder's window, an alias's original, a file's info
    void openItem(QWidget* from, int v, uint32_t id);
    // get info comments, kept in the desktop database; none on a disk without one
    std::optional<QString> commentOf(int v, uint32_t id);
    bool setComment(QWidget* parent, int v, uint32_t id, const QString& text);
    void openFolder(int v, uint32_t folder, QWidget* beside = nullptr);
    // open an item's folder and select it there
    void reveal(int v, uint32_t id, QWidget* beside = nullptr);
    // the find window, every volume by name
    void showFind(QWidget* beside, const QString& text = QString());
    void showInfo(int v, uint32_t id);
    bool isOpen(int v, uint32_t folder) const;
    void windowClosed(int v, uint32_t folder);
    // after a change: rewrite the file and redraw
    bool commit(QWidget* parent);
    void refreshAll();

    // actions, each written at once
    void newFolder(QWidget* parent, int v, uint32_t into, QPoint at);
    void remove(QWidget* parent, int v, const std::vector<uint32_t>& ids);
    bool rename(QWidget* parent, int v, uint32_t id, const QString& name);
    void moveItems(QWidget* parent, int v, const std::vector<uint32_t>& ids, uint32_t into,
                   std::optional<QPoint> at, QPoint offset);
    void setPositions(int v, const std::vector<std::pair<uint32_t, QPoint>>& positions);
    // positions in the folder's own coordinates, as they are (above or left of its start too)
    void setLocations(int v, const std::vector<std::pair<uint32_t, QPoint>>& locations);
    void copyFrom(QWidget* parent, DiskBrowser& from, int fromVolume,
                  const std::vector<uint32_t>& ids, int v, uint32_t into, std::optional<QPoint> at);
    void importHost(QWidget* parent, const QStringList& paths, int v, uint32_t into,
                    std::optional<QPoint> at);
    void exportTo(QWidget* parent, int v, const std::vector<uint32_t>& ids);
    // macBinary overrides the remembered drag setting
    QStringList exportForDrag(int v, const std::vector<uint32_t>& ids,
                              std::optional<bool> macBinary = std::nullopt);
    void duplicate(QWidget* parent, int v, const std::vector<uint32_t>& ids);

    // the names' script: the system script the user chooses (IM VI 9-38)
    // an hfs plus record names its own (TN1150)
    uint32_t nameEncoding() const { return nameEncoding_; }
    // remember: keep the choice for this disk
    void setNameEncoding(uint32_t encoding, bool remember = true);
    // until chosen, the script is guessed from the disk
    bool automaticEncoding() const { return automaticEncoding_; }
    // why the automatic choice is what it is
    QString automaticReason() const { return automaticReason_; }
    // forget the choice and guess again
    void setAutomaticEncoding();
    uint32_t encodingOf(const Entry& e) const {
        if (e.extraFinderInfo[8] & 0x80)
            if (auto s = happymac::mactext::forScript(e.extraFinderInfo[8] & 0x7F)) return *s;
        if (e.textEncoding && *e.textEncoding != happymac::mactext::kRoman &&
            happymac::mactext::known(*e.textEncoding))
            return *e.textEncoding;
        return nameEncoding_;
    }
    QString nameOf(const Entry& e) const { return fromMac(e.name, encodingOf(e)); }
    // text that is not a name, in the system script
    QString text(const std::string& mac) const { return fromMac(mac, nameEncoding_); }
    std::string macName(const QString& s, size_t limit = happymac::hfs::kMaxNameBytes) const {
        return toMac(s, limit, nameEncoding_);
    }

    static DiskBrowser* bySerial(int serial);

private:
    DiskBrowser() : serial_(++nextSerial()) { registry()[serial_] = this; }
    ~DiskBrowser() override { registry().erase(serial_); }
    static int& nextSerial() { static int n = 0; return n; }
    static std::map<int, DiskBrowser*>& registry() { static std::map<int, DiskBrowser*> r; return r; }

    enum class Clash { Replace, Skip, Stop };
    Clash askClash(QWidget* parent, const std::string& name, bool folder);
    // "replace all" ticked: the rest of this copy or move replaces unasked
    bool replaceAll_ = false;

    // --- copy progress ---
    // a bar over the bytes of one copy, shown if it takes a while
    // the bar counts bytes; VERB names each step ("Copying \"NAME\"")
    void beginProgress(QWidget* parent, const QString& title, uint64_t bytes,
                       const QString& verb = "Copying");
    // before each item; false once cancel is pressed
    bool progressStep(const QString& name, uint64_t bytes);
    void endProgress() { progress_.reset(); }
    // a message during a copy goes over the bar: the bar is shown
    // first, or its own timer would show it later on top of the message
    QWidget* over(QWidget* parent) const {
        if (!progress_) return parent;
        if (!progress_->isVisible()) progress_->show();
        return progress_.get();
    }
    struct ProgressScope {
        DiskBrowser* browser;
        ~ProgressScope() { browser->endProgress(); }
    };
    uint64_t treeBytes(happymac::hfs::Volume& vol, uint32_t id) const;
    std::unique_ptr<QProgressDialog> progress_;
    uint64_t progressDone_ = 0;
    uint64_t progressTotal_ = 0;
    QString progressVerb_;
    // delete a tree a leaf at a time, one step each; false stops
    bool removeTree(QWidget* parent, int v, uint32_t id);
    // copy one host path into a folder; false stops everything
    bool importOne(QWidget* parent, const QString& path, int v, uint32_t into,
                   std::optional<QPoint> at, const QSet<QString>& companions);
    bool copyTree(QWidget* parent, happymac::hfs::Volume& from, uint32_t id, int v,
                  uint32_t into, std::optional<QPoint> at, const std::string& name);
    bool writeHost(QWidget* parent, int v, uint32_t id, const QString& dir, int format);
    void placeAt(int v, uint32_t id, std::optional<QPoint> at);
    void writeLocation(int v, uint32_t id, std::optional<QPoint> location);
    FinderData& finderData(int v);
    std::map<std::pair<int, uint32_t>, uint16_t> views_;

    int serial_;
    QString path_;
    std::unique_ptr<happymac::hfs::DiskFile> file_;
    std::vector<VolumeHandle> volumes_;
    std::map<std::pair<int, uint32_t>, QPointer<FolderWindow>> windows_;
    std::map<std::pair<int, uint32_t>, QPointer<QWidget>> infos_;
    QPointer<FindWindow> find_;
    QString readOnlyReason_;
    InUse inUse_;
    QDateTime loadedStamp_;
    std::unique_ptr<QTemporaryDir> dragDir_;
    uint32_t nameEncoding_ = happymac::mactext::kRoman;
    bool automaticEncoding_ = true;
    QString automaticReason_;
    void guessEncoding();
};

// --- a folder's window ---

class FolderWindow : public ClassicWindow {
public:
    FolderWindow(DiskBrowser* b, int v, uint32_t folder)
        : ClassicWindow(true, true), browser_(b), volume_(v), folder_(folder) {
        scroll_ = new FrameScrollArea(this);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setWidgetResizable(false);
        scroll_->setVerticalScrollBar(new ClassicScrollBar(Qt::Vertical, scroll_));
        scroll_->setHorizontalScrollBar(new ClassicScrollBar(Qt::Horizontal, scroll_));
        scroll_->setStyleSheet(kScrollStyle);
        scroll_->setCornerWidget(new GrowBoxCorner(scroll_));
        // what the view leaves uncovered is white, whatever the host's theme
        QPalette white = scroll_->viewport()->palette();
        white.setColor(QPalette::Window, Qt::white);
        white.setColor(QPalette::Base, Qt::white);
        scroll_->viewport()->setPalette(white);
        scroll_->viewport()->setAutoFillBackground(true);
        scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        view_ = new IconView(this, scroll_);
        scroll_->setWidget(view_);
        // a list's column titles move with it across
        connect(scroll_->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { update(); });
        view_->setFocus();
        reload();
    }

    DiskBrowser* browser() const { return browser_; }
    int volumeIndex() const { return volume_; }
    uint32_t folder() const { return folder_; }
    IconView* view() const { return view_; }
    // both scroll bars to their ends (a script's check)
    void scrollToEnd() {
        scroll_->horizontalScrollBar()->setValue(scroll_->horizontalScrollBar()->maximum());
        scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
    }
    QSize viewportSize() const { return scroll_->viewport()->size(); }
    // select an item and scroll it into view
    void reveal(uint32_t id) {
        view_->select(id);
        const QRect r = view_->itemRect(id);
        if (r.isValid()) scroll_->ensureVisible(r.center().x(), r.center().y(), r.width() / 2 + 8, r.height() / 2 + 8);
        view_->setFocus();
    }

    void reload() {
        auto& vol = browser_->volume(volume_);
        const auto e = vol.entry(folder_);
        if (!e) { close(); return; }
        setTitle(browser_->nameOf(*e));
        int count = 0;
        for (const auto& c : vol.children(folder_))
            if (!(c.finderFlags() & happymac::hfs::kFinderIsInvisible) && !finderOwnsFolder(c)) ++count;
        info_[0] = QString("%1 item%2").arg(count).arg(count == 1 ? "" : "s");
        info_[1] = finderSize(vol.filesBytes()) + " in disk";
        info_[2] = finderSize(vol.freeBytes()) + " available";
        const bool wasList = view_->isList();
        reloadView();
        if (view_->isList() != wasList) {
            // the header's height changed the viewport: size the view to the new one
            placeScroll();
            scrollPlaced_ = false;
            reloadView();
        }
        update();
    }

protected:
    // the bars lie on the frame and the header's second line, sharing them (measured)
    int headerHeight() const { return view_->isList() ? kListHeader : kInfoHeight + kHeaderLines; }
    void placeScroll() {
        const int top = contentRect().top() + headerHeight() - 1;
        scroll_->setGeometry(0, top, width() - 1, height() - 1 - top);
    }
    void resizeEvent(QResizeEvent*) override {
        placeScroll();
        reloadView();
    }
    void showEvent(QShowEvent* e) override {
        ClassicWindow::showEvent(e);
        reloadView();
    }
    // the view opens at the folder's frScroll, which icons above or left of
    // it can be scrolled back to; later the same place stays in view
    void reloadView() {
        const QPoint before = view_->origin();
        view_->reload();
        auto* h = scroll_->horizontalScrollBar();
        auto* v = scroll_->verticalScrollBar();
        if (!scrollPlaced_) {
            h->setValue(view_->startOffset().x());
            v->setValue(view_->startOffset().y());
            scrollPlaced_ = isVisible();
        } else if (const QPoint d = before - view_->origin(); !d.isNull()) {
            h->setValue(h->value() + d.x());
            v->setValue(v->value() + d.y());
        }
    }
    // a list has column titles in place of the info line; no info line (measured)
    void paintTitles(QPainter& p) {
        const QRect c = contentRect();
        const QFontMetrics fm(p.font());
        // titles sit over their columns, which start at the window's left edge
        const int shift = -scroll_->horizontalScrollBar()->value();
        p.save();
        p.setClipRect(c);
        struct Title { const char* text; int x; bool right; int key; };
        const Title titles[] = {{"Name", kNameX, false, kViewByName >> 8},
                                {"Size", kSizeRight, true, kViewBySize >> 8},
                                {"Kind", kKindX, false, kViewByKind >> 8},
                                {"Label", kLabelX, false, kViewByLabel >> 8},
                                {"Last Modified", kDateX, false, kViewByDate >> 8}};
        for (const Title& t : titles) {
            const int w = fm.horizontalAdvance(t.text);
            // columns right of the names move over for open folders
            const int moved = t.key == kViewByName >> 8 ? 0 : view_->columnShift();
            const int x = (t.right ? t.x - w : t.x) + shift + moved;
            p.drawText(QPoint(x, c.top() + kTitleBaseline), t.text);
            // the order's column is underlined
            if (t.key == view_->sortKey()) p.drawLine(x, c.top() + kTitleUnderline, x + w - 1, c.top() + kTitleUnderline);
        }
        p.restore();
        p.drawLine(c.left(), c.top() + kListHeader - 3, c.right(), c.top() + kListHeader - 3);
        p.drawLine(c.left(), c.top() + kListHeader - 1, c.right(), c.top() + kListHeader - 1);
    }
    void paintContent(QPainter& p) override {
        const QRect c = contentRect();
        const QFont f = labelFont();
        p.setFont(f);
        p.setPen(Qt::black);
        if (view_->isList()) { paintTitles(p); return; }
        const QRect line(c.left() + 6, c.top(), c.width() - 12, kInfoHeight);
        int left = line.left();
        if (browser_->readOnly()) {
            // the finder's lock: a padlock left of the info line
            const QRect body(left + 1, line.center().y() - 1, 8, 6);
            p.drawRect(body);
            p.drawArc(QRect(left + 2, line.center().y() - 6, 6, 9), 0, 180 * 16);
            left += 14;
        }
        p.drawText(QRect(left, line.top(), line.width(), line.height()), Qt::AlignVCenter | Qt::AlignLeft, info_[0]);
        p.drawText(line, Qt::AlignCenter, info_[1]);
        p.drawText(line, Qt::AlignVCenter | Qt::AlignRight, info_[2]);
        const int y = c.top() + kInfoHeight;
        p.drawLine(c.left(), y, c.right(), y);
        p.drawLine(c.left(), y + 2, c.right(), y + 2);
    }
    void zoom() override {
        // zoom between the user's size and one showing every icon
        if (!zoomed_.isValid()) {
            zoomed_ = geometry();
            const QSize want = view_->contentsSize() +
                               QSize(2 + kScrollBar, kTitleHeight + headerHeight() + kScrollBar + 1);
            const QRect avail = screen()->availableGeometry();
            QRect g(geometry().topLeft(), QSize(std::clamp(want.width(), 200, avail.width()),
                                                std::clamp(want.height(), 120, avail.height())));
            if (g.right() > avail.right()) g.moveRight(avail.right());
            if (g.bottom() > avail.bottom()) g.moveBottom(avail.bottom());
            setGeometry(g);
        } else {
            setGeometry(zoomed_);
            zoomed_ = QRect();
        }
    }
    void closeEvent(QCloseEvent* e) override {
        browser_->windowClosed(volume_, folder_);
        e->accept();
    }

private:
    DiskBrowser* browser_;
    int volume_;
    uint32_t folder_;
    FrameScrollArea* scroll_;
    IconView* view_;
    bool scrollPlaced_ = false;  // the view has been put at frScroll
    QString info_[3];
    QRect zoomed_;
};

// --- IconView ---

inline IconView::IconView(FolderWindow* owner, QWidget* parent) : QWidget(parent), owner_(owner) {
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, Qt::white);
    setPalette(pal);
}

inline void IconView::reload() {
    DiskBrowser* b = owner_->browser();
    auto& vol = b->volume(owner_->volumeIndex());
    items_.clear();
    if (auto f = vol.entry(owner_->folder())) {
        origin_ = start_ = viewOrigin(*f);
        disk_ = f->id == happymac::hfs::kRootFolderId;
        view_ = b->viewOf(owner_->volumeIndex(), *f);
        // a folder the finder never gave a window opens by icon, whatever its frView (measured)
        if (!disk_ && !hasWindowRect(*f) && !b->viewChosen(owner_->volumeIndex(), f->id)) view_ = kViewByIcon;
        small_ = viewShown(view_, disk_) == 1;
        list_ = viewShown(view_, disk_) >= 2;
    }
    auto itemFor = [&](const Entry& e) {
        Item it;
        it.entry = e;
        it.kind = b->kindOf(owner_->volumeIndex(), e);
        it.label = labelOf(e);
        it.bytes = uint64_t(e.dataPhysical) + e.resourcePhysical;
        return it;
    };
    auto shown = [](const Entry& e) {
        return !(e.finderFlags() & happymac::hfs::kFinderIsInvisible) && !finderOwnsFolder(e);
    };
    if (list_) {
        // each folder's items in the view's order, an open folder's under it
        std::function<void(uint32_t, int)> level = [&](uint32_t folder, int depth) {
            std::vector<Item> here;
            for (const Entry& e : vol.children(folder))
                if (shown(e)) here.push_back(itemFor(e));
            std::vector<Item*> order;
            for (Item& it : here) order.push_back(&it);
            sortItems(order, sortKey());
            for (Item* it : order) {
                it->depth = depth;
                it->size = kSmallIconSize;
                it->normal = b->listIcon(owner_->volumeIndex(), it->entry, false);
                it->selected = b->listIcon(owner_->volumeIndex(), it->entry, true);
                if (it->entry.folder && b->isOpen(owner_->volumeIndex(), it->entry.id)) {
                    // a folder with its window open: its 'SICN' opened (measured)
                    const QColor ink = it->label ? b->labelColour(owner_->volumeIndex(), it->label) : QColor(Qt::black);
                    const QImage shape = it->normal;
                    it->normal = openImage(shape, false, ink);
                    it->selected = openImage(shape, true, ink);
                }
                const uint32_t id = it->entry.id;
                // a folder opened in its parent's list has $10 in its frView (measured)
                const bool open = it->entry.folder && (b->viewOf(owner_->volumeIndex(), it->entry) & kListOpened);
                it->open = open;
                items_.push_back(std::move(*it));
                if (open) level(id, depth + 1);
            }
        };
        level(owner_->folder(), 0);
    }
    for (const Entry& e : list_ ? std::vector<Entry>() : vol.children(owner_->folder())) {
        if (!shown(e)) continue;
        Item it = itemFor(e);
        it.at = placed(e) ? QPoint(e.locationH(), e.locationV()) - origin_ : QPoint(-1, -1);
        it.open = e.folder && b->isOpen(owner_->volumeIndex(), e.id);
        // by small icon each file's own 16-pixel icon; 'SICN' is not one (IM VI 13-10)
        it.size = iconSize();
        it.normal = b->iconFor(owner_->volumeIndex(), e, false, small_);
        it.selected = b->iconFor(owner_->volumeIndex(), e, true, small_);
        if (it.open) {
            // its own icon's shape, opened
            const QColor ink = it.label ? b->labelColour(owner_->volumeIndex(), it.label) : QColor(Qt::black);
            const QImage shape = it.normal;
            it.normal = openImage(shape, false, ink);
            it.selected = openImage(shape, true, ink);
        }
        items_.push_back(std::move(it));
    }
    if (editor_) { editor_->hide(); editor_->deleteLater(); }
    std::set<uint32_t> keep;
    for (const Item& it : items_)
        if (selected_.count(it.entry.id)) keep.insert(it.entry.id);
    selected_ = keep;
    layoutItems();
    update();
}

inline int IconView::gridLine() const {
    const QSize view = owner_->viewportSize();
    if (small_) return std::max(1, (start_.y() + view.height()) / kSmallCellHeight);
    return std::max(1, (start_.x() + view.width()) / kCellWidth);
}

inline QRect IconView::labelRectAt(const Item& it, QPoint at, bool asDrawn) const {
    const QFontMetrics fm(labelFont());
    const DiskBrowser* b = owner_->browser();
    // other scripts' finders measure in their own fonts, not held here
    const bool roman = b->encodingOf(it.entry) == happymac::mactext::kRoman;
    const int w = (asDrawn || !roman ? fm.horizontalAdvance(b->nameOf(it.entry))
                                     : geneva9Width(it.entry.name)) + 4;
    // by icon the name is under it; by small icon to its right
    if (small_) return QRect(at.x() + it.size + 1, at.y() + (it.size - fm.height() - 1) / 2, w, fm.height() + 1);
    return QRect(at.x() + it.size / 2 - w / 2, at.y() + it.size + 2, w, fm.height() + 1);
}

inline std::vector<QPoint> IconView::onGrid(const std::vector<const Item*>& items, std::vector<QRect> taken, int wanted) const {
    // a wide name passes over the cells beside it, and the next item goes on
    // past it (measured)
    std::vector<QPoint> out;
    const int line = wanted ? wanted : gridLine();
    int n = 0;
    for (const Item* it : items) {
        for (;; ++n) {
            const QPoint at = gridCell(n, line) - origin_;
            const QRect r = QRect(at, QSize(it->size, it->size)) | labelRectAt(*it, at);
            bool clash = false;
            for (const QRect& t : taken) clash = clash || t.intersects(r);
            if (!clash) { out.push_back(at); taken.push_back(r); ++n; break; }
        }
    }
    return out;
}

inline QRect IconView::itemRect(uint32_t id) const {
    for (const Item& it : items_)
        if (it.entry.id == id) return it.iconRect() | it.labelRect;
    return QRect();
}

inline std::vector<IconView::Item*> IconView::ordered(int key) {
    std::vector<Item*> out;
    for (Item& it : items_) out.push_back(&it);
    sortItems(out, key);
    return out;
}

inline void IconView::sortItems(std::vector<Item*>& out, int key) {
    // catalog order is name order; ties keep it
    auto by = [&](auto less) { std::stable_sort(out.begin(), out.end(), less); };
    if (key == kViewByDate >> 8)
        by([](const Item* a, const Item* c) { return a->entry.modified > c->entry.modified; });
    else if (key == kViewBySize >> 8)
        by([](const Item* a, const Item* c) {
            if (a->entry.folder != c->entry.folder) return c->entry.folder;
            return !a->entry.folder && a->bytes > c->bytes;
        });
    else if (key == kViewByKind >> 8)
        by([](const Item* a, const Item* c) {
            const int k = kindSortKey(a->kind).compare(kindSortKey(c->kind), Qt::CaseInsensitive);
            if (k) return k < 0;
            return a->kind.text.compare(c->kind.text, Qt::CaseInsensitive) < 0;
        });
    else if (key == kViewByLabel >> 8)
        by([](const Item* a, const Item* c) {
            // the label menu runs from 7 down to 1; none comes last
            return a->label > c->label;
        });
}

inline void IconView::layoutList() {
    // rows from the top in the view's order; columns from the window's
    // edge, which is one pixel left of this view
    // an open folder's items are 24 in a level, and the deepest level shown
    // moves every column right of the names as far (measured)
    const QFontMetrics fm(labelFont());
    int deepest = 0;
    for (const Item& it : items_) deepest = std::max(deepest, it.depth);
    shift_ = deepest * kListIndent;
    int y = 0;
    for (Item& it : items_) {
        const int in = it.depth * kListIndent;
        it.at = QPoint(kListIconX - 1 + in, y);
        it.shownName = elided(fm, owner_->browser()->nameOf(it.entry), kNameRight + shift_ - kNameX - in);
        // the name's highlight: a pixel either side, rows 1 to 12 (measured)
        it.labelRect = QRect(kNameX - 2 + in, y + 1, fm.horizontalAdvance(it.shownName) + 2, 12);
        y += kRowHeight;
    }
    contents_ = QSize(kListRight - 1 + shift_, std::max(y, 1));
    const QSize view = owner_->viewportSize();
    resize(std::max(view.width(), contents_.width()), std::max(view.height(), contents_.height()));
}

// a folder's disclosure triangle, pointing right, or down when open: a black
// outline round a checkerboard of white and the window's lilac (measured, gamma undone)
// a list's triangle: a colour icon of white, $9999FF and black whose every
// colour takes a label's tint, as a 'cicn''s does; never darkened (measured)
inline void drawTriangle(QPainter& p, QPoint at, bool open, const QColor& label = QColor()) {
    constexpr int kHalf = 5;
    QColor white = Qt::white, dot(0x99, 0x99, 0xFF);
    if (label.isValid() && colourShown()) {
        white = onScreen(tinted(white, true, label));
        dot = onScreen(tinted(dot, false, label));
    }
    for (int r = 0; r <= 2 * kHalf; ++r) {
        const int edge = std::min(r, 2 * kHalf - r);
        for (int x = 0; x <= edge; ++x) {
            QColor c = Qt::black;
            if (x > 0 && x < edge)
                c = colourShown() && ((x + r) & 1) ? dot : white;
            // open: the same triangle turned, its long edge on top
            if (open) p.fillRect(at.x() + r, at.y() + x, 1, 1, c);
            else p.fillRect(at.x() + x, at.y() + r, 1, 1, c);
        }
    }
}

inline void IconView::setExpanded(uint32_t folder, bool open) {
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    const auto e = b->volume(v).entry(folder);
    if (!e || !e->folder) return;
    const uint16_t view = b->viewOf(v, *e);
    b->setView(this, v, folder, open ? uint16_t(view | kListOpened) : uint16_t(view & ~kListOpened), false);
}

inline QRect IconView::triangleRect(const Item& it) const {
    if (!it.entry.folder) return QRect();
    if (it.open) return QRect(kOpenTriangleX - 1, it.at.y() + kOpenTriangleTop, 11, 6);
    return QRect(kTriangleX - 1, it.at.y() + kTriangleTop, 6, 11);
}

inline void IconView::paintList(QPainter& p) {
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    const QFont plain = labelFont();
    QFont italic = plain;
    italic.setItalic(true);  // an alias's name (measured)
    const QFontMetrics fm(plain);
    const qreal dpr = devicePixelRatioF();
    const QString dash = finderDash();
    for (const Item& it : items_) {
        const int y = it.at.y();
        const bool sel = selected_.count(it.entry.id);
        if (it.entry.folder)
            drawTriangle(p, triangleRect(it).topLeft(), it.open,
                         it.label ? b->labelColour(v, it.label) : QColor());
        drawIconPixels(p, it.at, sel ? it.selected : it.normal, dpr);
        const int base = y + kRowBaseline;
        p.setFont(it.entry.finderFlags() & kFinderIsAlias ? italic : plain);
        if (sel) {
            p.fillRect(it.labelRect, Qt::black);
            p.setPen(Qt::white);
        } else {
            p.setPen(Qt::black);
        }
        p.drawText(QPoint(kNameX - 1 + it.depth * kListIndent, base), it.shownName);
        p.setFont(plain);
        p.setPen(Qt::black);
        const int s = shift_ - 1;  // the window's edge is a pixel left of this view
        const QString size = it.entry.folder ? dash : finderSize(it.bytes);
        p.drawText(QPoint(kSizeRight + s - fm.horizontalAdvance(size), base), size);
        p.drawText(QPoint(kKindX + s, base), elided(fm, it.kind.text, kKindRight - kKindX));
        const QString label = it.label ? b->labelName(v, it.label) : dash;
        p.drawText(QPoint(kLabelX + s, base), elided(fm, label, kDateX - kLabelX - 4));
        p.drawText(QPoint(kDateX + s, base), macListDate(it.entry.modified));
    }
}

inline void IconView::layoutItems() {
    if (list_) { layoutList(); return; }
    // unplaced icons go on the grid in name order
    const QFontMetrics fm(labelFont());
    std::vector<QRect> taken;
    std::vector<const Item*> loose;
    for (Item& it : items_) {
        if (placed(it.entry)) taken.push_back(QRect(it.at, QSize(it.size, it.size)) | labelRectAt(it, it.at));
        else loose.push_back(&it);
    }
    const std::vector<QPoint> at = onGrid(loose, taken);
    for (size_t i = 0; i < loose.size(); ++i) const_cast<Item*>(loose[i])->at = at[i];
    // icons above or left of the window's start widen the view that way, as
    // the finder's scroll bars reach them (mac os 8.1, measured)
    QRect reach(0, 0, 1, 1);
    for (Item& it : items_) reach |= QRect(it.at, QSize(it.size, it.size)) | labelRectAt(it, it.at);
    const QPoint widen(reach.left() < 0 ? reach.left() - 8 : 0, reach.top() < 0 ? reach.top() - 8 : 0);
    origin_ += widen;
    QRect bounds(0, 0, 1, 1);
    for (Item& it : items_) {
        it.at -= widen;
        it.labelRect = labelRectAt(it, it.at, true);
        bounds |= it.iconRect() | it.labelRect;
    }
    contents_ = QSize(bounds.right() + 8, bounds.bottom() + 8);
    const QSize view = owner_->viewportSize();
    resize(std::max(view.width(), bounds.right() + 8), std::max(view.height(), bounds.bottom() + 8));
}

inline void IconView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::white);
    p.setFont(labelFont());
    const qreal dpr = devicePixelRatioF();
    if (list_) paintList(p);
    else for (const Item& it : items_) {
        const bool sel = selected_.count(it.entry.id);
        drawIconPixels(p, it.at, sel ? it.selected : it.normal, dpr);
        if (sel) {
            p.fillRect(it.labelRect, Qt::black);
            p.setPen(Qt::white);
        } else {
            p.setPen(Qt::black);
        }
        p.drawText(it.labelRect, Qt::AlignCenter, owner_->browser()->nameOf(it.entry));
    }
    if (banding_) {
        QPen pen(Qt::black);
        pen.setStyle(Qt::DotLine);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRect(band_.normalized());
    }
}

inline int IconView::itemAt(const QPoint& p) const {
    for (int i = int(items_.size()) - 1; i >= 0; --i)
        if (items_[size_t(i)].iconRect().contains(p) || items_[size_t(i)].labelRect.contains(p)) return i;
    return -1;
}

inline void IconView::mousePressEvent(QMouseEvent* e) {
    setFocus();
    if (editor_) editor_->clearFocus();
    const int i = itemAt(e->pos());
    if (e->button() == Qt::RightButton) {
        if (i >= 0 && !selected_.count(items_[size_t(i)].entry.id)) selected_ = {items_[size_t(i)].entry.id};
        if (i < 0) selected_.clear();
        update();
        return;
    }
    // a folder's triangle opens or closes it in the list, selecting nothing (measured)
    if (list_ && e->button() == Qt::LeftButton)
        for (const Item& it : items_)
            if (it.entry.folder && triangleRect(it).adjusted(-1, -1, 1, 1).contains(e->pos())) {
                setExpanded(it.entry.id, !it.open);  // reloads this view
                return;
            }
    pressAt_ = e->pos();
    pressed_ = true;
    if (i < 0) {
        if (!(e->modifiers() & Qt::ShiftModifier)) selected_.clear();
        banding_ = true;
        band_ = QRect(e->pos(), QSize(0, 0));
    } else {
        const uint32_t id = items_[size_t(i)].entry.id;
        if (e->modifiers() & Qt::ShiftModifier) {
            if (!selected_.erase(id)) selected_.insert(id);
        } else if (!selected_.count(id)) {
            selected_ = {id};
        }
    }
    update();
}

inline void IconView::mouseMoveEvent(QMouseEvent* e) {
    if (!pressed_) return;
    if (banding_) {
        band_ = QRect(pressAt_, e->pos()).normalized();
        for (const Item& it : items_)
            if (band_.intersects(it.iconRect()) || (list_ && band_.intersects(it.labelRect)))
                selected_.insert(it.entry.id);
        update();
        return;
    }
    if ((e->pos() - pressAt_).manhattanLength() < QApplication::startDragDistance() || selected_.empty())
        return;
    pressed_ = false;
    // a drag carries items, and host copies for other targets
    DiskBrowser* b = owner_->browser();
    auto* mime = new QMimeData;
    QStringList ids;
    for (uint32_t id : selected_) ids << QString::number(id);
    mime->setData(kItemsMime, QString("%1 %2 %3 %4,%5 %6")
                                  .arg(b->serial()).arg(owner_->volumeIndex()).arg(owner_->folder())
                                  .arg(pressAt_.x()).arg(pressAt_.y()).arg(ids.join(','))
                                  .toUtf8());
    QList<QUrl> urls;
    for (const QString& f : b->exportForDrag(owner_->volumeIndex(), selection()))
        urls << QUrl::fromLocalFile(f);
    mime->setUrls(urls);
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    const int i = itemAt(pressAt_);
    if (i >= 0) {
        drag->setPixmap(QPixmap::fromImage(items_[size_t(i)].selected));
        drag->setHotSpot(pressAt_ - items_[size_t(i)].at);
    }
    drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
}

inline void IconView::mouseReleaseEvent(QMouseEvent*) {
    pressed_ = false;
    if (banding_) { banding_ = false; update(); }
}

inline void IconView::mouseDoubleClickEvent(QMouseEvent* e) {
    const int i = itemAt(e->pos());
    if (i < 0) return;
    owner_->browser()->openItem(owner_, owner_->volumeIndex(), items_[size_t(i)].entry.id);
}

inline void IconView::selectAll() {
    for (const Item& it : items_) selected_.insert(it.entry.id);
    update();
}

inline void IconView::cleanUp(int key) {
    if (list_) return;
    if (key < (kViewByName >> 8)) {
        // the finder's clean up (measured): items on a grid point stay; the
        // others, in name order, go to the nearest point, a tie upward and
        // leftward; one whose point is taken goes a cell up, else down, left, right
        const int cw = small_ ? kSmallCellWidth : kCellWidth, ch = small_ ? kSmallCellHeight : kCellHeight;
        auto floorDiv = [](int n, int d) { return n >= 0 ? n / d : -((-n + d - 1) / d); };
        auto nearest = [&](int x, int c) { return floorDiv(2 * x + c - 1, 2 * c) * c; };
        std::set<std::pair<int, int>> taken;
        std::vector<std::pair<uint32_t, QPoint>> moved, loose;
        const std::vector<Item*> order = ordered(kViewByName >> 8);
        for (const Item* it : order) {
            const QPoint at = placed(it->entry) ? QPoint(it->entry.locationH(), it->entry.locationV()) : it->at + origin_;
            if (at.x() % cw == 0 && at.y() % ch == 0 && taken.insert({at.x(), at.y()}).second) continue;
            loose.push_back({it->entry.id, at});
        }
        for (const auto& [id, at] : loose) {
            const int x = nearest(at.x(), cw), y = nearest(at.y(), ch);
            const QPoint tries[] = {{x, y}, {x, y - ch}, {x, y + ch}, {x - cw, y}, {x + cw, y}};
            bool done = false;
            for (const QPoint& t : tries)
                if (!done && taken.insert({t.x(), t.y()}).second) { moved.push_back({id, t}); done = true; }
            // past those four the finder's choice is not measured: the first
            // free cell in the grid's own order
            const int line = gridLine();
            for (int n = 0; !done; ++n) {
                const QPoint t = gridCell(n, line);
                if (taken.insert({t.x(), t.y()}).second) { moved.push_back({id, t}); done = true; }
            }
        }
        owner_->browser()->setLocations(owner_->volumeIndex(), moved);
        return;
    }
    std::vector<const Item*> all;
    for (const Item* it : ordered(key)) all.push_back(it);
    // clean up by an order: a row by icon goes on while an icon still fits
    // inside the window, not its whole cell (measured once)
    const int line = small_ ? 0 : std::max(1, (start_.x() + owner_->viewportSize().width() - kIconSize) / kCellWidth + 1);
    const std::vector<QPoint> at = onGrid(all, {}, line);
    std::vector<std::pair<uint32_t, QPoint>> placed;
    for (size_t i = 0; i < all.size(); ++i) placed.push_back({all[i]->entry.id, toWindow(at[i])});
    owner_->browser()->setPositions(owner_->volumeIndex(), placed);
}

inline void IconView::startRename() {
    if (selected_.size() != 1 || owner_->browser()->readOnly()) return;
    const uint32_t id = *selected_.begin();
    auto it = std::find_if(items_.begin(), items_.end(), [&](const Item& x) { return x.entry.id == id; });
    if (it == items_.end()) return;
    auto* edit = new QLineEdit(owner_->browser()->nameOf(it->entry), this);
    edit->setFont(labelFont());
    edit->setFrame(false);
    edit->setAlignment(list_ ? Qt::AlignLeft : Qt::AlignCenter);
    edit->setStyleSheet("QLineEdit { border: 1px solid black; background: white; color: black; }");
    const int w = std::max(it->labelRect.width() + 30, 90);
    if (list_) edit->setGeometry(it->labelRect.left(), it->labelRect.top() - 1, w, it->labelRect.height() + 3);
    else edit->setGeometry(it->labelRect.center().x() - w / 2, it->labelRect.top() - 1, w, it->labelRect.height() + 3);
    edit->selectAll();
    edit->show();
    edit->setFocus();
    editor_ = edit;
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    auto done = std::make_shared<bool>(false);
    auto finish = [this, edit, b, v, id, done, original = b->nameOf(it->entry)](bool keep) {
        if (*done) return;
        *done = true;
        const QString text = edit->text();
        edit->deleteLater();
        if (keep && text != original) b->rename(this, v, id, text);
    };
    connect(edit, &QLineEdit::returnPressed, edit, [finish] { finish(true); });
    connect(edit, &QLineEdit::editingFinished, edit, [finish] { finish(true); });
    auto* escape = new QAction(edit);
    escape->setShortcut(Qt::Key_Escape);
    escape->setShortcutContext(Qt::WidgetShortcut);
    connect(escape, &QAction::triggered, edit, [finish] { finish(false); });
    edit->addAction(escape);
}

inline void IconView::keyPressEvent(QKeyEvent* e) {
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        if (!selected_.empty()) b->remove(owner_, v, selection());
    } else if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_F2) {
        startRename();
    } else if (e->matches(QKeySequence::SelectAll)) {
        selectAll();
    } else if (e->key() == Qt::Key_I && (e->modifiers() & Qt::ControlModifier)) {
        for (uint32_t id : selection()) b->showInfo(v, id);
    } else if (e->key() == Qt::Key_O && (e->modifiers() & Qt::ControlModifier)) {
        for (uint32_t id : selection()) b->openItem(owner_, v, id);
    } else if (e->key() == Qt::Key_F && (e->modifiers() & Qt::ControlModifier)) {
        b->showFind(owner_);
    } else if (e->key() == Qt::Key_N && (e->modifiers() & Qt::ControlModifier)) {
        b->newFolder(owner_, v, owner_->folder(), QPoint());
    } else if (e->key() == Qt::Key_D && (e->modifiers() & Qt::ControlModifier)) {
        b->duplicate(owner_, v, selection());
    } else if (e->key() == Qt::Key_Up && (e->modifiers() & Qt::ControlModifier)) {
        if (owner_->folder() != happymac::hfs::kRootFolderId)
            if (auto en = b->volume(v).entry(owner_->folder())) b->openFolder(v, en->parent, owner_);
    } else if (e->matches(QKeySequence::Close)) {
        owner_->close();
    } else {
        QWidget::keyPressEvent(e);
    }
}

// the list views, in the finder's menu order (measured)
inline const std::pair<const char*, uint16_t> kListViews[] = {
    {"Name", kViewByName}, {"Size", kViewBySize}, {"Kind", kViewByKind}, {"Label", kViewByLabel}, {"Date", kViewByDate}};

// a drag out: macbinary, or the data fork alone; remembered
inline bool dragAsMacBinary() { return programSettings().value("DiskBrowser/dragMacBinary", true).toBool(); }

inline void addDragFormatToggle(QMenu& menu) {
    QAction* a = menu.addAction("Drag Out with MacBinary (.bin) for Resource Forks");
    a->setCheckable(true);
    a->setChecked(dragAsMacBinary());
    QObject::connect(a, &QAction::toggled,
                     [](bool on) { programSettings().setValue("DiskBrowser/dragMacBinary", on); });
}

// windows and icons in black and white or in colour, for every open disk
inline void addColourChoice(QMenu& menu) {
    QMenu* look = menu.addMenu("Windows and Icons");
    for (const bool colour : {false, true}) {
        QAction* a = look->addAction(colour ? "Color" : "Black and White", [colour] {
            colourShown() = colour;
            programSettings().setValue("DiskBrowser/colour", colour);
            for (QWidget* w : QApplication::topLevelWidgets()) {
                if (auto* f = dynamic_cast<FolderWindow*>(w)) f->reload();
                for (QWidget* child : w->findChildren<QWidget*>()) child->update();
                w->update();
            }
        });
        a->setCheckable(true);
        a->setChecked(colourShown() == colour);
    }
}

inline void IconView::contextMenuEvent(QContextMenuEvent* e) {
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    const bool ro = b->readOnly();
    QMenu menu(this);
    const QPoint at = toWindow(e->pos());
    if (!selected_.empty()) {
        const auto ids = selection();
        menu.addAction("Open", [=, this] {
            for (uint32_t id : ids) b->openItem(owner_, v, id);
        });
        menu.addAction("Get Info", [=, this] { for (uint32_t id : ids) b->showInfo(v, id); });
        menu.addSeparator();
        menu.addAction("Copy to This Computer...", [=, this] { b->exportTo(owner_, v, ids); });
        addDragFormatToggle(menu);
        if (!ro) {
            menu.addAction("Duplicate", [=, this] { b->duplicate(owner_, v, ids); });
            if (ids.size() == 1) menu.addAction("Rename", [this] { startRename(); });
            menu.addSeparator();
            menu.addAction("Delete...", [=, this] { b->remove(owner_, v, ids); });
        }
    } else {
        if (!ro) {
            menu.addAction("New Folder", [=, this] { b->newFolder(owner_, v, owner_->folder(), at); });
            menu.addAction("Add Files...", [=, this] {
                const QStringList files = whileMachineRuns([&] { return QFileDialog::getOpenFileNames(
                    owner_, "Add Files to " + b->nameOf(*b->volume(v).entry(owner_->folder()))); });
                if (!files.isEmpty()) b->importHost(owner_, files, v, owner_->folder(), at);
            });
            menu.addAction("Add a Folder...", [=, this] {
                const QString dir = whileMachineRuns(
                    [&] { return QFileDialog::getExistingDirectory(owner_, "Add a Folder"); });
                if (!dir.isEmpty()) b->importHost(owner_, {dir}, v, owner_->folder(), at);
            });
            if (!list_) {
                menu.addSeparator();
                menu.addAction("Clean Up", [this] { cleanUp(); });
                // the finder's "Clean Up by" (its STR# 3000)
                QMenu* by = menu.addMenu("Clean Up by");
                for (const auto& [name, view] : kListViews)
                    by->addAction(name, [this, view = view] { cleanUp(view >> 8); });
            }
        }
        menu.addAction("Select All", [this] { selectAll(); });
        // the finder's view menu, written to the folder as it writes it
        QMenu* views = menu.addMenu("View");
        const std::pair<const char*, uint16_t> iconViews[] = {
            {"by Small Icon", kViewBySmallIcon}, {"by Icon", disk_ ? kViewByIconOnDisk : kViewByIcon}};
        auto addView = [&](const QString& name, uint16_t view) {
            QAction* a = views->addAction(name, [=, this] { b->setView(owner_, v, owner_->folder(), view); });
            a->setCheckable(true);
            a->setChecked(viewShown(view_, disk_) == viewShown(view, disk_));
        };
        for (const auto& [name, view] : iconViews) addView(name, view);
        for (const auto& [name, view] : kListViews) addView(QString("by ") + name, view);
        if (owner_->folder() == happymac::hfs::kRootFolderId) {
            // what the finder shows on its desktop and in its trash
            menu.addSeparator();
            for (const char* special : {"Desktop Folder", "Trash"})
                if (auto f = b->volume(v).find(happymac::hfs::kRootFolderId, special); f && f->folder) {
                    const uint32_t fid = f->id;
                    menu.addAction(std::string(special) == "Trash" ? "Open Trash" : "Open Desktop Items",
                                   [=, this] { b->openFolder(v, fid, owner_); });
                }
        }
        if (owner_->folder() != happymac::hfs::kRootFolderId)
            menu.addAction("Open Enclosing Folder", [=, this] {
                if (auto en = b->volume(v).entry(owner_->folder())) b->openFolder(v, en->parent, owner_);
            });
        menu.addSeparator();
        addDragFormatToggle(menu);
        menu.addAction("Close Window", [this] { owner_->close(); });
    }
    menu.addSeparator();
    menu.addAction("Find...\tCtrl+F", [=, this] { b->showFind(owner_); });
    addColourChoice(menu);
    // names are in: the reading macintosh's script; automatic until chosen
    QMenu* language = menu.addMenu("Change text encoding to...");
    language->setToolTipsVisible(true);
    QString automatic = "Automatic";
    if (b->automaticEncoding())
        for (const auto& enc : happymac::mactext::encodings())
            if (enc.value == b->nameEncoding()) automatic = QString("Automatic (%1)").arg(enc.name);
    QAction* autoAction = language->addAction(automatic, [b] { b->setAutomaticEncoding(); });
    autoAction->setCheckable(true);
    autoAction->setChecked(b->automaticEncoding());
    if (b->automaticEncoding()) autoAction->setToolTip(b->automaticReason());
    language->addSeparator();
    for (const auto& enc : happymac::mactext::encodings()) {
        QAction* a = language->addAction(enc.name, [b, value = enc.value] { b->setNameEncoding(value); });
        a->setCheckable(true);
        a->setChecked(!b->automaticEncoding() && enc.value == b->nameEncoding());
    }
    menu.exec(e->globalPos());
}

inline void IconView::dragEnterEvent(QDragEnterEvent* e) {
    if (owner_->browser()->readOnly()) return;
    if (e->mimeData()->hasFormat(kItemsMime) || e->mimeData()->hasUrls()) e->acceptProposedAction();
}

inline void IconView::dragMoveEvent(QDragMoveEvent* e) {
    if (owner_->browser()->readOnly()) return;
    e->acceptProposedAction();
}

inline void IconView::dropEvent(QDropEvent* e) {
    DiskBrowser* b = owner_->browser();
    const int v = owner_->volumeIndex();
    const QPoint pos = e->position().toPoint();
    // a drop on a folder icon goes in; elsewhere, here at the point
    uint32_t into = owner_->folder();
    // a list has no places
    std::optional<QPoint> at;
    if (!list_) at = toWindow(pos - QPoint(iconSize() / 2, iconSize() / 2));
    const int i = itemAt(pos);
    if (i >= 0 && items_[size_t(i)].entry.folder) {
        into = items_[size_t(i)].entry.id;
        at.reset();
    }
    if (e->mimeData()->hasFormat(kItemsMime)) {
        const QStringList f = QString::fromUtf8(e->mimeData()->data(kItemsMime)).split(' ');
        if (f.size() < 5) return;
        DiskBrowser* from = DiskBrowser::bySerial(f[0].toInt());
        const int fromVolume = f[1].toInt();
        const uint32_t fromFolder = f[2].toUInt();
        const QStringList press = f[3].split(',');
        const QPoint pressAt(press.value(0).toInt(), press.value(1).toInt());
        std::vector<uint32_t> ids;
        for (const QString& s : f[4].split(',')) ids.push_back(s.toUInt());
        if (!from) return;
        if (std::find(ids.begin(), ids.end(), into) != ids.end()) return;  // onto itself
        if (from == b && fromVolume == v) {
            if (into == fromFolder && list_) {
                // into the list's own folder: only items from its open folders move
                std::vector<uint32_t> out;
                for (const uint32_t id : ids)
                    if (auto en = b->volume(v).entry(id); en && en->parent != into) out.push_back(id);
                if (!out.empty()) b->moveItems(owner_, v, out, into, std::nullopt, QPoint());
            } else if (into == fromFolder && at) {
                // moved within the window: every selected icon
                std::vector<std::pair<uint32_t, QPoint>> placed;
                const QPoint delta = pos - pressAt;
                for (const Item& it : items_)
                    if (std::find(ids.begin(), ids.end(), it.entry.id) != ids.end())
                        placed.push_back({it.entry.id, toWindow(it.at + delta)});
                b->setPositions(v, placed);
            } else {
                b->moveItems(owner_, v, ids, into, at, pos - pressAt);
            }
        } else {
            b->copyFrom(owner_, *from, fromVolume, ids, v, into, at);
        }
        e->acceptProposedAction();
        return;
    }
    QStringList paths;
    for (const QUrl& u : e->mimeData()->urls())
        if (u.isLocalFile()) paths << u.toLocalFile();
    if (!paths.isEmpty()) {
        e->acceptProposedAction();
        b->importHost(owner_, paths, v, into, at);
    }
}

// a system 7 push button; room kept for the default ring
class ClassicButton : public QPushButton {
public:
    explicit ClassicButton(const QString& text, QWidget* parent = nullptr) : QPushButton(text, parent) {
        setFont(titleFont());
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_Hover, false);
    }
    QSize sizeHint() const override {
        const QFontMetrics fm(font());
        return QSize(std::max(58, fm.horizontalAdvance(text()) + 20) + 2 * kRing, 20 + 2 * kRing);
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(rect(), Qt::white);
        const QRect body = rect().adjusted(kRing, kRing, -kRing - 1, -kRing - 1);
        if (isDefault() && isEnabled()) {
            QPen ring(Qt::black, 3);
            ring.setJoinStyle(Qt::RoundJoin);
            p.setPen(ring);
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(1.5, 1.5, -2.5, -2.5), 7, 7);
        }
        const bool pressed = isDown() && isEnabled();
        p.setPen(QPen(Qt::black, 0));
        p.setBrush(pressed ? Qt::black : Qt::white);
        p.drawRoundedRect(body, 4, 4);
        p.setPen(!isEnabled() ? QColor(0x80, 0x80, 0x80) : pressed ? Qt::white : Qt::black);
        p.setFont(font());
        p.drawText(body, Qt::AlignCenter, text());
    }

private:
    static constexpr int kRing = 4;  // the default ring's width and the gap inside it
};

// --- get info ---

class InfoWindow : public ClassicWindow {
public:
    InfoWindow(DiskBrowser* b, int v, uint32_t id) : ClassicWindow(false, false), browser_(b), volume_(v), id_(id) {
        auto& vol = b->volume(v);
        const auto e = vol.entry(id);
        if (!e) return;
        setTitle(b->nameOf(*e) + " Info");
        auto* grid = new QGridLayout;
        grid->setContentsMargins(12, kTitleHeight + 10, 14, 12);
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(5);
        const QFont label = labelFont();
        QFont bold = label;
        bold.setBold(true);

        auto* icon = new QLabel;
        icon->setPixmap(QPixmap::fromImage(b->iconFor(v, *e, false)));
        name_ = new QLineEdit(b->nameOf(*e));
        name_->setFont(titleFont());
        name_->setReadOnly(b->readOnly());
        name_->setStyleSheet("QLineEdit { border: 1px solid black; background: white; color: black; }");
        grid->addWidget(icon, 0, 0);
        grid->addWidget(name_, 0, 1);
        int row = 1;
        auto add = [&](const QString& k, QWidget* value) {
            auto* key = new QLabel(k);
            key->setFont(bold);
            key->setAlignment(Qt::AlignRight | Qt::AlignTop);
            grid->addWidget(key, row, 0);
            grid->addWidget(value, row, 1);
            ++row;
        };
        auto text = [&](const QString& s) {
            auto* l = new QLabel(s);
            l->setFont(label);
            l->setWordWrap(true);
            l->setTextInteractionFlags(Qt::TextSelectableByMouse);
            return l;
        };
        add("Kind:", text(b->kindOf(v, *e).text));
        if (e->folder) {
            uint64_t bytes = 0, physical = 0;
            int items = 0;
            for (uint32_t d : vol.descendants(id)) {
                const auto de = vol.entry(d);
                if (!de) continue;
                ++items;
                bytes += de->dataLength + de->resourceLength;
                physical += de->dataPhysical + de->resourcePhysical;
            }
            add("Size:", text(QString("%1 on disk (%2 bytes used), for %3 item%4")
                                  .arg(finderSize(physical)).arg(QLocale(QLocale::English).toString(qulonglong(bytes)))
                                  .arg(items).arg(items == 1 ? "" : "s")));
        } else {
            add("Size:", text(QString("%1 on disk (%2 bytes used)")
                                  .arg(finderSize(uint64_t(e->dataPhysical) + e->resourcePhysical))
                                  .arg(QLocale(QLocale::English).toString(qulonglong(e->dataLength) + e->resourceLength))));
        }
        add("Where:", text(whereOf(*b, vol, *e)));
        grid->addItem(new QSpacerItem(1, 6), row++, 0);
        // abbreviated, as the system 7.5.3 finder's get info writes them (measured)
        add("Created:", text(macListDate(e->created)));
        add("Modified:", text(macListDate(e->modified)));
        if (!e->folder) {
            const happymac::hfs::ResourceFork fork(vol.readFork(id, happymac::hfs::Fork::Resource));
            if (auto vers = fork.find("vers", 1); vers && vers->size() > 7) {
                // 'vers': version, region, short and long strings (IM VI 9-29)
                const uint8_t shortLength = (*vers)[6];
                if (size_t(7) + shortLength < vers->size()) {
                    const uint8_t longLength = (*vers)[7 + shortLength];
                    const size_t at = 8 + shortLength;
                    if (at + longLength <= vers->size())
                        add("Version:", text(b->text(std::string(reinterpret_cast<const char*>(vers->data() + at), longLength))));
                }
            }
            type_ = new QLineEdit(fromMac(e->type()));
            creator_ = new QLineEdit(fromMac(e->creator()));
            for (QLineEdit* l : {type_, creator_}) {
                l->setFont(label);
                l->setMaxLength(4);
                l->setFixedWidth(56);
                l->setReadOnly(b->readOnly());
                l->setStyleSheet("QLineEdit { border: 1px solid black; background: white; color: black; }");
            }
            auto* tc = new QWidget;
            auto* tcl = new QHBoxLayout(tc);
            tcl->setContentsMargins(0, 0, 0, 0);
            tcl->addWidget(type_);
            auto* cl = new QLabel("Creator:");
            cl->setFont(bold);
            tcl->addWidget(cl);
            tcl->addWidget(creator_);
            tcl->addStretch(1);
            add("Type:", tc);
        }
        const bool alias = !e->folder && (e->finderFlags() & kFinderIsAlias);
        if (alias) {
            const QString original = b->originalPath(v, *e);
            add("Original:", text(original.isEmpty() ? QString("(not found)") : original));
        }
        // the comment box under its title, across the window (measured)
        if (const auto comment = b->commentOf(v, id)) {
            auto* title = new QLabel("Comments:");
            title->setFont(bold);
            grid->addWidget(title, row++, 0, 1, 2);
            comment_ = new QPlainTextEdit(*comment);
            comment_->setFont(label);
            comment_->setFixedHeight(56);
            comment_->setReadOnly(b->readOnly());
            comment_->setStyleSheet("QPlainTextEdit { border: 1px solid black; background: white; color: black; }");
            grid->addWidget(comment_, row++, 0, 1, 2);
            shownComment_ = *comment;
        }
        auto* bottom = new QHBoxLayout;
        if (!e->folder) {
            locked_ = new QCheckBox("Locked");
            locked_->setFont(label);
            locked_->setChecked(e->locked);
            locked_->setEnabled(!b->readOnly());
            bottom->addWidget(locked_);
        }
        bottom->addStretch(1);
        if (alias) {
            auto* find = new ClassicButton("Find Original");
            const Entry self = *e;
            connect(find, &QPushButton::clicked, this, [b, v, self, this] {
                if (const auto found = b->resolve(v, self)) b->reveal(found->first, found->second, this);
                else b->openItem(this, v, self.id);  // says the original is lost
            });
            find->setEnabled(b->resolve(v, *e).has_value());
            bottom->addWidget(find);
        }
        grid->addLayout(bottom, row++, 0, 1, 2);
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
        box->addLayout(grid);
        box->addStretch(1);
        setMinimumWidth(320);
        adjustSize();
    }

protected:
    void closeEvent(QCloseEvent* ev) override {
        // the finder takes info changes when the window closes
        if (!browser_->readOnly()) apply();
        ev->accept();
    }

private:
    static QString whereOf(const DiskBrowser& b, happymac::hfs::Volume& vol, const Entry& e) {
        if (e.id == happymac::hfs::kRootFolderId) return "on this computer";
        QStringList parts;
        for (uint32_t p = e.parent; p >= happymac::hfs::kRootFolderId;) {
            const auto pe = vol.entry(p);
            if (!pe) break;
            parts.prepend(b.nameOf(*pe));
            if (p == happymac::hfs::kRootFolderId) break;
            p = pe->parent;
        }
        return parts.join(": ") + ":";
    }

    void apply() {
        auto& vol = browser_->volume(volume_);
        auto e = vol.entry(id_);
        if (!e) return;
        bool changed = false;
        std::string why;
        if (type_ && creator_) {
            auto four = [](const QString& s) {
                std::string m = toMac(s, 4);
                m.resize(4, ' ');
                return m;
            };
            const std::string t = four(type_->text()), c = four(creator_->text());
            if (t != e->type() || c != e->creator()) {
                auto info = e->finderInfo;
                std::memcpy(&info[0], t.data(), 4);
                std::memcpy(&info[4], c.data(), 4);
                changed |= vol.setFinderInfo(id_, info, &why);
            }
        }
        if (locked_ && locked_->isChecked() != e->locked) changed |= vol.setLocked(id_, locked_->isChecked(), &why);
        if (changed) browser_->commit(nullptr);
        if (comment_ && comment_->toPlainText() != shownComment_) {
            browser_->setComment(nullptr, volume_, id_, comment_->toPlainText());
            shownComment_ = comment_->toPlainText();
        }
        if (name_->text() != browser_->nameOf(*e)) browser_->rename(nullptr, volume_, id_, name_->text());
    }

    DiskBrowser* browser_;
    int volume_;
    uint32_t id_;
    QLineEdit* name_ = nullptr;
    QLineEdit* type_ = nullptr;
    QLineEdit* creator_ = nullptr;
    QCheckBox* locked_ = nullptr;
    QPlainTextEdit* comment_ = nullptr;
    QString shownComment_;
};

// --- find ---

// "Disk:Folder:", an item's path as the finder writes it
inline QString enclosingPath(const DiskBrowser& b, happymac::hfs::Volume& vol, const Entry& e) {
    QStringList parts;
    for (uint32_t p = e.parent; p >= happymac::hfs::kRootFolderId;) {
        const auto pe = vol.entry(p);
        if (!pe) break;
        parts.prepend(b.nameOf(*pe));
        if (p == happymac::hfs::kRootFolderId) break;
        p = pe->parent;
    }
    return parts.join(":") + ":";
}

// list column titles in the finder's manner
class ClassicHeader : public QHeaderView {
public:
    explicit ClassicHeader(QWidget* parent) : QHeaderView(Qt::Horizontal, parent) {
        setFont(labelFont());
        setStretchLastSection(true);
        setSectionsClickable(false);
        setHighlightSections(false);
        setFixedHeight(QFontMetrics(labelFont()).height() + 7);
    }

protected:
    void paintEvent(QPaintEvent* e) override {
        {
            QPainter p(viewport());
            p.fillRect(viewport()->rect(), Qt::white);
        }
        QHeaderView::paintEvent(e);
        QPainter p(viewport());
        p.setPen(QPen(Qt::black, 0));
        p.drawLine(0, viewport()->height() - 1, viewport()->width(), viewport()->height() - 1);
    }
    void paintSection(QPainter* p, const QRect& r, int section) const override {
        p->save();
        p->fillRect(r, Qt::white);
        p->setPen(Qt::black);
        p->setFont(font());
        p->drawText(r.adjusted(4 + (section == 0 ? kSmallIconSize + 6 : 0), 0, -2, -1),
                    Qt::AlignVCenter | Qt::AlignLeft, model()->headerData(section, orientation()).toString());
        p->restore();
    }
};

// find: names containing the words, compared as the file manager does
// invisible items are not listed
class FindWindow : public ClassicWindow {
public:
    FindWindow(DiskBrowser* b) : ClassicWindow(false, false), browser_(b) {
        setTitle("Find");
        const QFont label = labelFont();
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(12, kTitleHeight + 10, 14, 12);
        box->setSpacing(6);
        auto* row = new QHBoxLayout;
        auto* prompt = new QLabel("Find items whose name contains:");
        prompt->setFont(label);
        text_ = new QLineEdit;
        text_->setFont(label);
        text_->setStyleSheet("QLineEdit { border: 1px solid black; background: white; color: black;"
                             " selection-background-color: black; selection-color: white; }");
        go_ = new ClassicButton("Find");
        auto* go = go_;
        row->addWidget(prompt);
        row->addWidget(text_, 1);
        row->addWidget(go);
        box->addLayout(row);
        list_ = new QTreeWidget;
        list_->setHeader(new ClassicHeader(list_));
        list_->setVerticalScrollBar(new ClassicScrollBar(Qt::Vertical, list_));
        list_->setHorizontalScrollBar(new ClassicScrollBar(Qt::Horizontal, list_));
        list_->setColumnCount(2);
        list_->setHeaderLabels({"Name", "Where"});
        list_->setRootIsDecorated(false);
        list_->setUniformRowHeights(true);
        list_->setFont(label);
        list_->setIconSize(QSize(kSmallIconSize, kSmallIconSize));
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        list_->setStyleSheet(QString("QTreeWidget { border: 1px solid black; background: white; color: black; }"
                                     " QTreeWidget::item { border: none; }"
                                     " QTreeWidget::item:selected { background: black; color: white; }") +
                             kScrollStyle);
        list_->setColumnWidth(0, 200);
        box->addWidget(list_, 1);
        auto* bottom = new QHBoxLayout;
        status_ = new QLabel;
        status_->setFont(label);
        open_ = new ClassicButton("Open");
        reveal_ = new ClassicButton("Show in Folder");
        bottom->addWidget(status_, 1);
        bottom->addWidget(reveal_);
        bottom->addWidget(open_);
        box->addLayout(bottom);
        resize(520, 340);
        connect(go, &QPushButton::clicked, this, [this] { search(); });
        connect(text_, &QLineEdit::returnPressed, this, [this] { search(); });
        connect(open_, &QPushButton::clicked, this, [this] { act(false); });
        connect(reveal_, &QPushButton::clicked, this, [this] { act(true); });
        connect(list_, &QTreeWidget::itemDoubleClicked, this, [this] { act(false); });
        connect(list_, &QTreeWidget::currentItemChanged, this, [this] { updateButtons(); });
        updateButtons();
    }

    void setText(const QString& t) { text_->setText(t); focusText(); }
    void focusText() { text_->selectAll(); text_->setFocus(); }
    // search again after the disk changed
    void refresh() { if (searched_) search(); }
    void search() {
        searched_ = true;
        list_->clear();
        const QString typed = text_->text();
        if (typed.isEmpty()) { status_->setText(QString()); updateButtons(); return; }
        // roman names by the file manager's table; others by character
        const auto want = happymac::macroman::fromUtf8(typed.toUtf8().toStdString());
        const std::string needle = want ? folded(*want) : std::string();
        int found = 0;
        bool more = false;
        for (int v = 0; v < browser_->volumeCount() && !more; ++v) {
            auto& vol = browser_->volume(v);
            for (uint32_t id : vol.descendants(happymac::hfs::kRootFolderId)) {
                const auto e = vol.entry(id);
                if (!e || (e->finderFlags() & happymac::hfs::kFinderIsInvisible) || finderOwnsFolder(*e)) continue;
                const bool roman = browser_->encodingOf(*e) == happymac::mactext::kRoman;
                if (roman ? (!want || folded(e->name).find(needle) == std::string::npos)
                          : !browser_->nameOf(*e).contains(typed, Qt::CaseInsensitive))
                    continue;
                if (found == kMostResults) { more = true; break; }
                auto* item = new QTreeWidgetItem({browser_->nameOf(*e), enclosingPath(*browser_, vol, *e)});
                item->setIcon(0, QIcon(QPixmap::fromImage(browser_->iconFor(v, *e, false, true))));
                item->setData(0, Qt::UserRole, v);
                item->setData(0, Qt::UserRole + 1, uint(id));
                list_->addTopLevelItem(item);
                ++found;
            }
        }
        list_->sortItems(0, Qt::AscendingOrder);
        status_->setText(more ? QString("The first %1 items found").arg(found)
                              : QString("%1 item%2 found").arg(found).arg(found == 1 ? "" : "s"));
        if (found) list_->setCurrentItem(list_->topLevelItem(0));
        updateButtons();
    }
    // the selected match, opened or revealed
    void act(bool reveal) {
        QTreeWidgetItem* item = list_->currentItem();
        if (!item) return;
        const int v = item->data(0, Qt::UserRole).toInt();
        const uint32_t id = item->data(0, Qt::UserRole + 1).toUInt();
        const auto e = browser_->volume(v).entry(id);
        if (!e) { search(); return; }  // gone since the search
        if (reveal) browser_->reveal(v, id, this);
        else if (e->folder) browser_->openFolder(v, id, this);
        else browser_->showInfo(v, id);
    }
    QTreeWidget* results() const { return list_; }

private:
    static constexpr int kMostResults = 2000;
    static std::string folded(const std::string& mac) {
        std::string out = mac;
        for (char& c : out) c = char(happymac::hfs::kUpperText[uint8_t(c)]);
        return out;
    }
    void updateButtons() {
        const bool any = list_->currentItem() != nullptr;
        open_->setEnabled(any);
        reveal_->setEnabled(any);
        // the default is find until there is a match
        go_->setDefault(!any);
        open_->setDefault(any);
    }

    DiskBrowser* browser_;
    QLineEdit* text_;
    QTreeWidget* list_;
    QLabel* status_;
    QPushButton* go_;
    QPushButton* open_;
    QPushButton* reveal_;
    bool searched_ = false;
};

// --- DiskBrowser ---

inline DiskBrowser* DiskBrowser::bySerial(int serial) {
    auto it = registry().find(serial);
    return it == registry().end() ? nullptr : it->second;
}

inline void DiskBrowser::open(QWidget* parent, const QString& path, InUse inUse) {
    // one browser per file: opening again brings it forward
    for (auto& [serial, b] : registry())
        if (QFileInfo(b->path_) == QFileInfo(path)) {
            for (auto& [key, w] : b->windows_)
                if (w) { w->raise(); w->activateWindow(); }
            return;
        }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(parent, "Disk Browser", QString("%1 could not be opened.").arg(QDir::toNativeSeparators(path)));
        return;
    }
    const QByteArray bytes = f.readAll();
    f.close();
    std::string why;
    auto file = happymac::hfs::DiskFile::fromBytes(path.toStdString(),
                                                   std::vector<uint8_t>(bytes.begin(), bytes.end()), &why);
    if (!file) {
        QMessageBox::warning(parent, "Disk Browser", QString::fromStdString(why));
        return;
    }
    auto* b = new DiskBrowser;
    b->path_ = path;
    if (const QVariant e = rememberedNameEncodings().value(QFileInfo(path).absoluteFilePath()); e.isValid())
        if (happymac::mactext::known(e.toUInt())) {
            b->nameEncoding_ = e.toUInt();
            b->automaticEncoding_ = false;
        }
    b->inUse_ = std::move(inUse);
    b->file_ = std::make_unique<happymac::hfs::DiskFile>(std::move(*file));
    b->loadedStamp_ = QFileInfo(b->storagePath()).lastModified();
    if (b->inUse_) {
        const QString user = b->inUse_(path);
        if (!user.isEmpty())
            b->readOnlyReason_ = QString("The disk is read-only as \"%1\" is using this disk, to write to it, shut down the machine.").arg(user);
    }
    const bool floppy = !b->file_->partitioned();
    QStringList refused;
    for (const auto& p : b->file_->partitions()) {
        std::string reason;
        auto v = happymac::hfs::Volume::open(&b->file_->blocks(), p.offset, p.length, &reason, p.name);
        if (!v) { refused << QString::fromStdString(reason); continue; }
        VolumeHandle h;
        h.volume = std::make_unique<happymac::hfs::Volume>(std::move(*v));
        h.floppy = floppy;
        h.compactDisc = b->file_->compactDisc();
        if (h.volume->shortImage() && b->readOnlyReason_.isEmpty())
            b->readOnlyReason_ = "The image is read-only due to the file being truncated (Reason: the blocks at the end of the disk were not saved).";
        b->volumes_.push_back(std::move(h));
    }
    if (b->volumes_.empty() && happymac::hfs::iso9660(b->file_->blocks())) {
        // iso 9660 is not read: refused rather than shown
        QMessageBox::warning(parent, "Disk Browser",
                             "The Disk Browser does not support this type of file system! Ensure you are trying to open a CD-ROM image with an HFS volume.");
        b->deleteLater();
        return;
    }
    if (b->volumes_.empty()) {
        const bool floppySized = b->file_->blocks().size() == 819200 || b->file_->blocks().size() == 1474560 ||
                                 b->file_->container() == happymac::hfs::DiskFile::Container::DiskCopy42;
        if (floppy && floppySized && !b->readOnly() &&
            QMessageBox::question(parent, "Disk Browser",
                                  QString("This disk is unreadable:\n%1\n\nDo you want to initialize it?")
                                      .arg(refused.value(0)),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes) {
            bool ok = false;
            const QString name = QInputDialog::getText(parent, "Disk Browser", "Name:", QLineEdit::Normal,
                                                       "untitled", &ok);
            if (ok && !name.isEmpty()) {
                auto& blocks = b->file_->blocks();
                std::string reason;
                if (happymac::hfs::Volume::initialize(&blocks, 0, blocks.size(), b->macName(name, 27), &reason)) {
                    auto v = happymac::hfs::Volume::open(&blocks, 0, blocks.size(), &reason);
                    if (v) {
                        VolumeHandle h;
                        h.volume = std::make_unique<happymac::hfs::Volume>(std::move(*v));
                        h.floppy = true;
                        b->volumes_.push_back(std::move(h));
                        b->commit(parent);
                    }
                }
            }
        } else {
            QMessageBox::warning(parent, "Disk Browser",
                                 refused.isEmpty() ? QString("This disk has no Macintosh volume on it.")
                                                   : refused.join("\n"));
        }
        if (b->volumes_.empty()) { b->deleteLater(); return; }
    }
    if (b->automaticEncoding_) b->guessEncoding();
    for (int v = 0; v < int(b->volumes_.size()); ++v) b->openFolder(v, happymac::hfs::kRootFolderId, parent);
    if (b->readOnly()) {
        auto it = b->windows_.begin();
        QMessageBox::information(it != b->windows_.end() && it->second ? static_cast<QWidget*>(it->second.data()) : parent,
                                 "Disk Browser", b->readOnlyReason_);
    }
}

inline QImage DiskBrowser::iconFor(int v, const Entry& e, bool selected, bool small) {
    VolumeHandle& h = volumes_[size_t(v)];
    if (!h.icons || h.iconsStale) {
        h.icons = std::make_unique<happymac::hfs::VolumeIcons>(*h.volume);
        h.iconsStale = false;
    }
    IconInk ink;
    ink.selected = selected;
    if (labelOf(e)) ink.label = labelColour(v, labelOf(e));
    if (auto own = h.icons->familyFor(e)) return small ? smallIconImage(*own, ink) : iconImage(*own, ink);
    // an application's alias looks as the application does, a folder's as a folder
    const bool alias = !e.folder && (e.finderFlags() & kFinderIsAlias);
    const bool folderAlias = alias && folderAliasType(e.type());
    if (alias && e.type() == "adrp") {
        Entry application = e;
        std::memcpy(application.finderInfo.data(), "APPL", 4);
        if (auto app = h.icons->familyFor(application))
            return small ? smallIconImage(*app, ink) : iconImage(*app, ink);
    }
    // the system file's defaults, as the finder draws them; a floppy's too
    std::optional<happymac::hfs::IconFamily> standard;
    if (folderAlias) standard = h.icons->systemFamily(happymac::hfs::kGenericFolderIcon);
    else if (alias && e.type() == "adrp") standard = h.icons->systemFamily(happymac::hfs::kGenericApplicationIcon);
    else if (e.id != happymac::hfs::kRootFolderId) standard = h.icons->genericFor(e);
    else if (h.floppy) standard = h.icons->systemFamily(happymac::hfs::kFloppyIcon);
    if (standard) return small ? smallIconImage(*standard, ink) : iconImage(*standard, ink);
    Generic g = Generic::Document;
    if (e.id == happymac::hfs::kRootFolderId)
        g = h.compactDisc ? Generic::CompactDisc : h.floppy ? Generic::Floppy : Generic::HardDisk;
    else if (e.folder || folderAlias) g = Generic::Folder;
    else if (e.type() == "APPL" || (alias && e.type() == "adrp")) g = Generic::Application;
    else if (e.type() == "zsys" || e.type() == "FNDR" || e.type() == "INIT" || e.type() == "cdev" ||
             e.type() == "gbly" || e.type() == "rdev" || e.type() == "PRER")
        g = Generic::System;
    return small ? shallowImage(genericSmallIcon(g).data(), kSmallIconSize, ink)
                 : shallowImage(genericIcon(g).data(), kIconSize, ink);
}

inline FinderData& DiskBrowser::finderData(int v) {
    VolumeHandle& h = volumes_[size_t(v)];
    if (h.finder) return *h.finder;
    using happymac::hfs::Fork;
    using happymac::hfs::ResourceFork;
    auto d = std::make_shared<FinderData>();
    auto& vol = *h.volume;
    d->decompressors = happymac::hfs::systemDecompressors(vol);
    // a disk without them: system 7.5.3's 'lstr' -16392 to -16385, the finder's 'pltt' 128
    static const char* const kNames[8] = {"None",     "Project 2",   "Project 1", "Personal",
                                          "Cool",     "In Progress", "Hot",       "Essential"};
    static const uint32_t kColours[8] = {0x000000, 0x562C05, 0x006411, 0x0000D4,
                                         0x02ABEA, 0xF20884, 0xDD0806, 0xFF6402};
    for (int i = 0; i < 8; ++i) { d->labels[size_t(i)] = kNames[i]; d->colours[size_t(i)] = QColor(QRgb(kColours[i])).rgba64(); }
    if (const uint32_t blessed = vol.blessedFolder()) {
        for (const Entry& c : vol.children(blessed)) {
            if (c.folder) continue;
            if (c.type() == "zsys") {
                const ResourceFork rf(vol.readFork(c.id, Fork::Resource), &d->decompressors);
                for (int i = 0; i < 8; ++i)
                    if (auto s = rf.find("lstr", int16_t(-16392 + i)); s && !s->empty())
                        d->labels[size_t(i)] = std::string(s->begin() + 1, s->begin() + 1 + std::min<size_t>((*s)[0], s->size() - 1));
                for (const int16_t id : rf.ids("SICN"))
                    if (auto s = rf.find("SICN", id); s && s->size() >= 64)
                        std::copy(s->begin(), s->begin() + 64, d->sicns[id].begin());
            } else if (c.type() == "FNDR") {
                // 'pltt': a count, then 16-byte entries from offset 16 (IM VI 20-14)
                const ResourceFork rf(vol.readFork(c.id, Fork::Resource), &d->decompressors);
                if (auto p = rf.find("pltt", 128); p && p->size() >= 16)
                    for (size_t k = 0, n = size_t((*p)[0] << 8 | (*p)[1]); k < n && k < 7; ++k) {
                        const size_t at = 16 + 16 * k;
                        if (at + 6 > p->size()) break;
                        auto word = [&](size_t o) { return quint16((*p)[at + o] << 8 | (*p)[at + o + 1]); };
                        d->colours[k + 1] = QRgba64::fromRgba64(word(0), word(2), word(4), 0xFFFF);
                    }
            }
        }
    }
    // each creator's application, else a file with its bundle (the desktop database's view)
    for (const uint32_t id : vol.descendants(happymac::hfs::kRootFolderId)) {
        const auto e = vol.entry(id);
        if (!e || e->folder) continue;
        const bool app = e->type() == "APPL";
        if (!app && !(e->finderFlags() & happymac::hfs::kFinderHasBundle)) continue;
        auto it = d->owners.find(e->creator());
        if (it == d->owners.end() || (app && !it->second.second)) d->owners[e->creator()] = {id, app};
    }
    h.finder = d;
    return *d;
}

inline ItemKind DiskBrowser::kindOf(int v, const Entry& e) {
    if (e.id == happymac::hfs::kRootFolderId) return {"disk", kRankFolder};
    if (e.folder) return {"folder", kRankFolder};
    if (e.finderFlags() & kFinderIsAlias) return {"alias", kRankAlias};
    // the 7.5.3 finder's words for these types (measured)
    const std::string t = e.type();
    if (t == "APPL") return {"application program", kRankApplication};
    if (t == "dfil") return {"desk accessory", kRankDeskAccessory};
    if (t == "cdev") return {"control panel", kRankControlPanel};
    if (t == "INIT" || t == "thng" || t == "fext" || t == "adev") return {"system extension", kRankExtension};
    if (t == "RDEV" || t == "PRER" || t == "PRES") return {"Chooser extension", kRankExtension};
    if (t == "zsys") return {"suitcase", kRankSuitcase};
    if (t == "FFIL") return {"font suitcase", kRankSuitcase};
    if (t == "DFIL") return {"desk accessory suitcase", kRankSuitcase};
    // the system's own files are only files
    if (e.creator() == "MACS") return {"file", kRankFile};
    FinderData& d = finderData(v);
    auto& vol = volume(v);
    const auto owner = d.owners.find(e.creator());
    if (owner != d.owners.end()) {
        // the owner's 'kind': signature, region, 2 bytes, a count, then
        // type and string, each padded to even (measured)
        auto k = d.kinds.find(e.creator());
        if (k == d.kinds.end()) {
            std::map<std::string, std::string> names;
            const happymac::hfs::ResourceFork rf(vol.readFork(owner->second.first, happymac::hfs::Fork::Resource),
                                                 &d.decompressors);
            for (const int16_t id : rf.ids("kind")) {
                const auto r = rf.find("kind", id);
                if (!r || r->size() < 10) continue;
                const size_t n = size_t((*r)[8] << 8 | (*r)[9]);
                size_t p = 10;
                for (size_t i = 0; i < n && p + 5 <= r->size(); ++i) {
                    const std::string type(r->begin() + long(p), r->begin() + long(p) + 4);
                    const size_t len = (*r)[p + 4];
                    if (p + 5 + len > r->size()) break;
                    names.emplace(type, std::string(r->begin() + long(p) + 5, r->begin() + long(p + 5 + len)));
                    p += 5 + len;
                    if (p & 1) ++p;
                }
            }
            k = d.kinds.emplace(e.creator(), std::move(names)).first;
        }
        if (auto own = k->second.find(t); own != k->second.end()) return {text(own->second), kRankOwnKind};
    }
    const bool pad = e.finderFlags() & happymac::hfs::kFinderIsStationery;
    if (owner != d.owners.end())
        if (const auto a = vol.entry(owner->second.first))
            return {nameOf(*a) + (pad ? " stationery pad" : " document"), kRankDocument};
    return {pad ? "stationery pad" : "document", kRankDocument};
}

inline QString DiskBrowser::labelName(int v, int label) {
    if (label <= 0 || label > 7) return QString();
    return text(finderData(v).labels[size_t(label)]);
}

inline QColor DiskBrowser::labelColour(int v, int label) {
    if (label <= 0 || label > 7) return QColor(Qt::black);
    return QColor(finderData(v).colours[size_t(label)]);
}

inline QImage DiskBrowser::listIcon(int v, const Entry& e, bool selected) {
    namespace hfs = happymac::hfs;
    const std::string t = e.type();
    const bool alias = e.finderFlags() & kFinderIsAlias;
    const bool folderAlias = alias && folderAliasType(t);
    int16_t id = hfs::kGenericDocumentIcon;
    Generic g = Generic::Document;
    // the system's icon ids (icons.h); which one each kind gets is measured
    if (e.folder || folderAlias) { id = hfs::kGenericFolderIcon; g = Generic::Folder; }
    else if (t == "APPL" || (alias && t == "adrp")) { id = hfs::kGenericApplicationIcon; g = Generic::Application; }
    else if (t == "dfil") id = -3991;  // genericDeskAccessoryIconResource
    else if (t == "FFIL" || t == "DFIL") id = -3970;  // genericSuitcaseIconResource
    else if (t == "zsys") id = -3969;  // genericMoverObjectIconResource
    else if (e.finderFlags() & hfs::kFinderIsStationery) id = -3985;  // genericStationeryIconResource
    FinderData& d = finderData(v);
    IconInk ink;
    ink.selected = selected;
    if (labelOf(e)) ink.label = labelColour(v, labelOf(e));
    if (auto s = d.sicns.find(id); s != d.sicns.end()) return sicnImage(s->second, ink);
    return shallowImage(genericSmallIcon(g).data(), kSmallIconSize, ink);
}

inline void DiskBrowser::giveWindow(int v, const Entry& folder, std::array<uint8_t, 16>& info, int offset) {
    // the nearest enclosing window, moved down and right by offset
    for (auto p = volume(v).entry(folder.parent); p; p = volume(v).entry(p->parent)) {
        if (hasWindowRect(*p)) {
            for (int i = 0; i < 4; ++i) {
                const int at = int16_t(p->finderInfo[size_t(2 * i)] << 8 | p->finderInfo[size_t(2 * i + 1)]) + offset;
                info[size_t(2 * i)] = uint8_t(at >> 8);
                info[size_t(2 * i + 1)] = uint8_t(at);
            }
            break;
        }
        if (p->id == happymac::hfs::kRootFolderId) break;
    }
    info[8] |= uint8_t(happymac::hfs::kFinderHasBeenInited >> 8);
    // unplaced in its own folder stays unplaced (measured: inited, at (-1, -1))
    if (!(folder.finderFlags() & happymac::hfs::kFinderHasBeenInited))
        for (size_t i = 10; i < 14; ++i) info[i] = 0xFF;
    auto extra = folder.extraFinderInfo;
    if (std::all_of(extra.begin(), extra.begin() + 4, [](uint8_t x) { return x == 0; })) {
        extra[0] = uint8_t(kDefaultScrollV >> 8); extra[1] = uint8_t(kDefaultScrollV);
        extra[2] = uint8_t(kDefaultScrollH >> 8); extra[3] = uint8_t(kDefaultScrollH);
        volume(v).setExtraFinderInfo(folder.id, extra);
    }
}

inline void DiskBrowser::setView(QWidget* parent, int v, uint32_t folder, uint16_t view, bool window) {
    views_[{v, folder}] = view;
    if (!readOnly())
        if (auto e = volume(v).entry(folder)) {
            auto info = e->finderInfo;
            info[14] = uint8_t(view >> 8);
            info[15] = uint8_t(view);
            // a folder never opened is given its enclosing folder's window, as the
            // finder gives it when its view is chosen (measured)
            if (window && folder != happymac::hfs::kRootFolderId && !hasWindowRect(*e)) giveWindow(v, *e, info, 0);
            std::string why;
            if (volume(v).setFinderInfo(folder, info, &why)) {
                if (commit(parent)) views_.erase({v, folder});
                return;
            }
        }
    refreshAll();
}

inline bool DiskBrowser::isOpen(int v, uint32_t folder) const {
    auto it = windows_.find({v, folder});
    return it != windows_.end() && it->second;
}

inline void DiskBrowser::openFolder(int v, uint32_t folder, QWidget* beside) {
    auto it = windows_.find({v, folder});
    if (it != windows_.end() && it->second) {
        it->second->show();
        it->second->raise();
        it->second->activateWindow();
        return;
    }
    auto* w = new FolderWindow(this, v, folder);
    windows_[{v, folder}] = w;
    // where the finder last had this window: frRect
    const auto e = volume(v).entry(folder);
    QRect frame(0, 0, 0, 0);
    if (e) {
        const auto& fi = e->finderInfo;
        const int top = int16_t(fi[0] << 8 | fi[1]), left = int16_t(fi[2] << 8 | fi[3]);
        const int bottom = int16_t(fi[4] << 8 | fi[5]), right = int16_t(fi[6] << 8 | fi[7]);
        if (right - left >= 100 && bottom - top >= 60 && top >= 0 && left >= 0)
            frame = QRect(left, top - kTitleHeight, right - left + 3, bottom - top + kTitleHeight + 2);
    }
    QScreen* screen = beside ? beside->screen() : QGuiApplication::primaryScreen();
    const QRect avail = screen->availableGeometry();
    if (frame.isValid() && frame.width() > 0) {
        w->resize(frame.size());
        w->move(avail.topLeft() + frame.topLeft() + QPoint(40, 40));
    } else {
        w->resize(380, 260);
        if (beside) w->move(beside->frameGeometry().topLeft() + QPoint(24, 24));
    }
    w->show();
    w->activateWindow();
    refreshAll();  // the parent's icon is now the open folder's
}

inline void DiskBrowser::windowClosed(int v, uint32_t folder) {
    windows_.erase({v, folder});
    // the disk's window closing closes every window it has
    if (folder == happymac::hfs::kRootFolderId) {
        for (auto& [key, w] : std::map<std::pair<int, uint32_t>, QPointer<FolderWindow>>(windows_))
            if (key.first == v && w) w->close();
        for (auto& [key, w] : std::map<std::pair<int, uint32_t>, QPointer<QWidget>>(infos_))
            if (key.first == v && w) w->close();
    }
    bool any = false;
    for (auto& [key, w] : windows_) any = any || w;
    if (!any) {
        for (auto& [key, w] : std::map<std::pair<int, uint32_t>, QPointer<QWidget>>(infos_))
            if (w) w->close();
        if (find_) find_->close();
        deleteLater();
    }
    else QTimer::singleShot(0, this, [this] { refreshAll(); });
}

// --- aliases ---

// an alias record's fields: the alias manager's private record, version 2
struct AliasRecord {
    bool folder = false;
    std::string volume;
    uint32_t volumeCreated = 0;
    uint32_t parent = 0, id = 0;  // $FFFFFFFF in a minimal alias
    std::string name;
    std::string path;  // absolute, colons between names
};

inline std::optional<AliasRecord> parseAlias(const std::vector<uint8_t>& r) {
    // fixed fields, then tagged data: what, length, bytes padded to even
    constexpr size_t kAliasSize = 4, kKind = 8, kVolumeName = 10, kVolumeCreated = 38,
                     kParent = 46, kFileName = 50, kFileNumber = 114, kVariable = 150;
    constexpr int16_t kAbsolutePath = 2, kEnd = -1;
    auto word = [&](size_t at) { return uint16_t(r[at] << 8 | r[at + 1]); };
    auto lng = [&](size_t at) { return uint32_t(word(at)) << 16 | word(at + 2); };
    if (r.size() < kVariable) return std::nullopt;
    const size_t size = std::min<size_t>(r.size(), word(kAliasSize));
    AliasRecord a;
    a.folder = word(kKind) == 1;
    a.volume.assign(reinterpret_cast<const char*>(&r[kVolumeName + 1]), std::min<size_t>(r[kVolumeName], 27));
    a.volumeCreated = lng(kVolumeCreated);
    a.parent = lng(kParent);
    a.name.assign(reinterpret_cast<const char*>(&r[kFileName + 1]), std::min<size_t>(r[kFileName], 63));
    a.id = lng(kFileNumber);
    for (size_t at = kVariable; at + 4 <= size;) {
        const int16_t what = int16_t(word(at));
        const size_t length = word(at + 2);
        if (what == kEnd || at + 4 + length > size) break;
        if (what == kAbsolutePath) a.path.assign(reinterpret_cast<const char*>(&r[at + 4]), length);
        at += 4 + ((length + 1) & ~size_t(1));
    }
    return a;
}

inline std::optional<std::pair<int, uint32_t>> DiskBrowser::resolve(int v, const Entry& alias) {
    if (alias.folder || !(alias.finderFlags() & kFinderIsAlias)) return std::nullopt;
    const happymac::hfs::ResourceFork fork(volume(v).readFork(alias.id, happymac::hfs::Fork::Resource));
    const auto bytes = fork.find("alis", 0);
    const auto a = bytes ? parseAlias(*bytes) : std::nullopt;
    if (!a) return std::nullopt;
    // the volume by name and date, then by date, then by name (alias manager)
    int at = -1;
    for (int pass = 0; pass < 3 && at < 0; ++pass)
        for (int i = 0; i < volumeCount() && at < 0; ++i) {
            const bool named = happymac::hfs::compareNames(volume(i).name(), a->volume) == 0;
            const bool dated = volume(i).created() == a->volumeCreated;
            if (pass == 0 ? named && dated : pass == 1 ? dated : named) at = i;
        }
    if (at < 0) return std::nullopt;
    auto& vol = volume(at);
    constexpr uint32_t kUnknown = 0xFFFFFFFF;
    auto kindMatches = [&](const std::optional<Entry>& t) { return t && t->folder == a->folder; };
    // the item by its number, by name in its folder, then by its path
    if (a->id != kUnknown)
        if (auto t = vol.entry(a->id); kindMatches(t)) return std::make_pair(at, t->id);
    if (a->parent != kUnknown)
        if (auto t = vol.find(a->parent, a->name); kindMatches(t)) return std::make_pair(at, t->id);
    std::optional<Entry> t = vol.entry(happymac::hfs::kRootFolderId);
    const QStringList parts = QString::fromLatin1(a->path.c_str()).split(':', Qt::SkipEmptyParts);
    for (int i = 1; i < parts.size() && t; ++i)
        t = vol.find(t->id, parts[i].toLatin1().toStdString());
    if (parts.size() > 0 && kindMatches(t)) return std::make_pair(at, t->id);
    return std::nullopt;
}

inline QString DiskBrowser::originalPath(int v, const Entry& alias) {
    const auto found = resolve(v, alias);
    if (!found) return QString();
    QStringList parts;
    auto& vol = volume(found->first);
    for (uint32_t p = found->second;;) {
        const auto e = vol.entry(p);
        if (!e) break;
        parts.prepend(nameOf(*e));
        if (p == happymac::hfs::kRootFolderId) break;
        p = e->parent;
    }
    // a space each side of the colons, unlike where (measured)
    return parts.join(" : ");
}

inline void DiskBrowser::openItem(QWidget* from, int v, uint32_t id) {
    const auto e = volume(v).entry(id);
    if (!e) return;
    if (e->folder) { openFolder(v, id, from); return; }
    if (!(e->finderFlags() & kFinderIsAlias)) { showInfo(v, id); return; }
    const auto found = resolve(v, *e);
    if (!found) {
        // the finder's words and stop alert, its curly quotes in mac roman
        QMessageBox::critical(from, "Disk Browser",
                                 "The alias " + fromMac("\xD2") + nameOf(*e) + fromMac("\xD3") +
                                     " could not be opened, because the original item could not be found.");
        return;
    }
    openItem(from, found->first, found->second);
}

// --- comments ---

// the desktop database's comment records (its manager's private equates)
constexpr uint8_t kCommentKeyLength = 5, kCommentKeyType = 3;
constexpr size_t kMaxCommentBytes = 199;

inline std::optional<uint32_t> desktopDatabase(happymac::hfs::Volume& vol) {
    // mac os 8.1 keeps one on hfs plus volumes too
    if (vol.format() == happymac::hfs::Format::Mfs) return std::nullopt;
    const auto e = vol.find(happymac::hfs::kRootFolderId, "Desktop DB");
    if (!e || e->folder || e->type() != "BTFL" || e->creator() != "DMGR") return std::nullopt;
    return e->id;
}

// the desktop file of system 6, and of system 7 on volumes under 2 MB (IM VI 9-45);
// its comments are 'FCMT' resources
inline std::optional<uint32_t> desktopFile(happymac::hfs::Volume& vol) {
    if (vol.format() != happymac::hfs::Format::Hfs) return std::nullopt;
    const auto e = vol.find(happymac::hfs::kRootFolderId, "Desktop");
    if (!e || e->folder || e->type() != "FNDR" || e->creator() != "ERIK") return std::nullopt;
    return e->id;
}

// an item's comment id: fdComment or frComment in its extra finder info (IM IV-105)
constexpr size_t kCommentIdAt = 10;
inline int16_t commentId(const happymac::hfs::Entry& e) {
    return int16_t(e.extraFinderInfo[kCommentIdAt] << 8 | e.extraFinderInfo[kCommentIdAt + 1]);
}
inline bool setCommentId(happymac::hfs::Volume& vol, const happymac::hfs::Entry& e, int16_t id, std::string* why) {
    auto info = e.extraFinderInfo;
    info[kCommentIdAt] = uint8_t(uint16_t(id) >> 8);
    info[kCommentIdAt + 1] = uint8_t(id);
    return vol.setExtraFinderInfo(e.id, info, why);
}

inline std::vector<uint8_t> commentKey(uint32_t id) {
    return {kCommentKeyLength, kCommentKeyType, uint8_t(id >> 24), uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id)};
}

// an item's comment as the disk holds it; none without a desktop database or
// system 6's desktop file
inline std::optional<std::string> macComment(happymac::hfs::Volume& vol, uint32_t id) {
    const auto db = desktopDatabase(vol);
    if (!db) {
        const auto desk = desktopFile(vol);
        if (!desk) return std::nullopt;
        const auto e = vol.entry(id);
        if (!e || !commentId(*e)) return std::string();
        const happymac::hfs::ResourceFork fork(vol.readFork(*desk, happymac::hfs::Fork::Resource));
        const auto r = fork.find("FCMT", commentId(*e));
        if (!r || r->empty()) return std::string();
        return std::string(reinterpret_cast<const char*>(r->data() + 1), std::min<size_t>((*r)[0], r->size() - 1));
    }
    const auto key = commentKey(id);
    for (const auto& r : happymac::hfs::treeLeafRecords(vol.readFork(*db, happymac::hfs::Fork::Data)))
        if (r.size() > key.size() && std::equal(key.begin(), key.end(), r.begin())) {
            const size_t length = std::min<size_t>(r[key.size()], r.size() - key.size() - 1);
            return std::string(reinterpret_cast<const char*>(&r[key.size() + 1]), length);
        }
    return std::string();
}

// put in, change or (empty) take out an item's comment record
inline bool writeComment(happymac::hfs::Volume& vol, uint32_t id, const std::string& mac, std::string* why) {
    const auto db = desktopDatabase(vol);
    if (!db) {
        const auto desk = desktopFile(vol);
        const auto e = vol.entry(id);
        if (!desk || !e) { if (why) *why = "The disk has no desktop database."; return false; }
        const auto bytes = vol.readFork(*desk, happymac::hfs::Fork::Resource);
        int16_t cid = commentId(*e);
        std::optional<std::vector<uint8_t>> data;
        if (!mac.empty()) {
            // the finder keeps an item's id; a new one is any id still free, as
            // the resource manager's UniqueID gives (IM I-121; measured)
            if (cid <= 0) {
                const auto used = happymac::hfs::ResourceFork(bytes).ids("FCMT");
                do cid = int16_t(QRandomGenerator::global()->bounded(1, 32768));
                while (std::find(used.begin(), used.end(), cid) != used.end());
            }
            data = std::vector<uint8_t>{uint8_t(mac.size())};
            data->insert(data->end(), mac.begin(), mac.end());
        } else if (cid == 0) {
            return true;
        }
        // a comment is purgeable; one emptied is taken out and its id cleared (measured)
        constexpr uint8_t kPurgeable = 0x20;
        const auto rebuilt = happymac::hfs::withResource(bytes, "FCMT", cid, data, kPurgeable);
        if (!rebuilt) { if (why) *why = "The desktop file is damaged."; return false; }
        if (!vol.rewriteFork(*desk, happymac::hfs::Fork::Resource, *rebuilt, why)) return false;
        return setCommentId(vol, *e, mac.empty() ? 0 : cid, why);
    }
    const auto file = vol.readFork(*db, happymac::hfs::Fork::Data);
    auto records = happymac::hfs::treeLeafRecords(file);
    const auto key = commentKey(id);
    auto same = [&](const std::vector<uint8_t>& r) {
        return r.size() >= key.size() && std::equal(key.begin(), key.end(), r.begin());
    };
    records.erase(std::remove_if(records.begin(), records.end(), same), records.end());
    if (!mac.empty()) {
        std::vector<uint8_t> r = key;
        r.push_back(uint8_t(mac.size()));
        r.insert(r.end(), mac.begin(), mac.end());
        if (r.size() & 1) r.push_back(0);
        // keys sort by type, then byte by byte (the manager's key compare)
        auto keyLess = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
            return std::lexicographical_compare(a.begin() + 1, a.begin() + 1 + a[0], b.begin() + 1, b.begin() + 1 + b[0]);
        };
        records.insert(std::upper_bound(records.begin(), records.end(), r, keyLess), r);
    }
    const auto rebuilt = happymac::hfs::rebuildTreeFile(file, records);
    if (!rebuilt) { if (why) *why = "The desktop database is full."; return false; }
    return vol.rewriteFork(*db, happymac::hfs::Fork::Data, *rebuilt, why);
}

inline std::optional<QString> DiskBrowser::commentOf(int v, uint32_t id) {
    const auto mac = macComment(volume(v), id);
    if (!mac) return std::nullopt;
    return text(*mac);
}

inline bool DiskBrowser::setComment(QWidget* parent, int v, uint32_t id, const QString& comment) {
    if ((!desktopDatabase(volume(v)) && !desktopFile(volume(v))) || readOnly()) return false;
    std::string why;
    if (!writeComment(volume(v), id, toMac(comment, kMaxCommentBytes, nameEncoding_), &why)) {
        QMessageBox::warning(parent, "Disk Browser", "The comment could not be saved: " + QString::fromStdString(why));
        return false;
    }
    return commit(parent);
}

inline void DiskBrowser::showInfo(int v, uint32_t id) {
    auto it = infos_.find({v, id});
    if (it != infos_.end() && it->second) { it->second->raise(); it->second->activateWindow(); return; }
    auto* w = new InfoWindow(this, v, id);
    infos_[{v, id}] = w;
    w->show();
}

inline void DiskBrowser::setNameEncoding(uint32_t encoding, bool remember) {
    if (!happymac::mactext::known(encoding)) return;
    if (encoding == nameEncoding_ && (!remember || !automaticEncoding_)) return;
    nameEncoding_ = encoding;
    if (!remember) { refreshAll(); return; }
    // a choice is kept even when roman
    automaticEncoding_ = false;
    QVariantMap m = rememberedNameEncodings();
    m[QFileInfo(path_).absoluteFilePath()] = uint(encoding);
    programSettings().setValue("DiskBrowser/nameEncodings", m);
    refreshAll();
}

inline void DiskBrowser::setAutomaticEncoding() {
    QVariantMap m = rememberedNameEncodings();
    m.remove(QFileInfo(path_).absoluteFilePath());
    programSettings().setValue("DiskBrowser/nameEncodings", m);
    automaticEncoding_ = true;
    guessEncoding();
    refreshAll();
}

inline void DiskBrowser::guessEncoding() {
    nameEncoding_ = happymac::mactext::kRoman;
    automaticReason_ = "An error occurred when detecting script type (not found), using Roman as a fallback, text may look garbled!";
    for (const auto& h : volumes_) {
        if (auto g = happymac::hfs::guessNameEncoding(*h.volume)) {
            nameEncoding_ = g->encoding;
            automaticReason_ = QString::fromStdString(g->reason) + ".";
            break;
        }
    }
    happymac::Log::info("browser", "names read as encoding " + std::to_string(nameEncoding_) + ": " +
                             automaticReason_.toStdString());
}

inline void DiskBrowser::refreshAll() {
    // a copy: windows close themselves as folders go
    const auto windows = windows_;
    for (const auto& [key, w] : windows)
        if (w) w->reload();
    if (find_) find_->refresh();
}

inline void DiskBrowser::reveal(int v, uint32_t id, QWidget* beside) {
    const auto e = volume(v).entry(id);
    if (!e) return;
    if (id == happymac::hfs::kRootFolderId) { openFolder(v, id, beside); return; }
    openFolder(v, e->parent, beside);
    auto w = windows_.find({v, e->parent});
    if (w != windows_.end() && w->second) w->second->reveal(id);
}

inline void DiskBrowser::showFind(QWidget* beside, const QString& text) {
    if (!find_) {
        find_ = new FindWindow(this);
        if (beside) find_->move(beside->frameGeometry().topLeft() + QPoint(30, 30));
    }
    find_->show();
    find_->raise();
    find_->activateWindow();
    if (!text.isEmpty()) {
        find_->setText(text);
        find_->search();
    } else {
        find_->focusText();
    }
}

// the bar counts kilobytes: an int holds 2 TB of them
constexpr uint64_t kProgressUnit = 1024;
// a copy quicker than this shows no bar
constexpr int kProgressDelayMs = 500;
// the image is saved this much at a time
constexpr size_t kSaveChunk = 4u << 20;

inline bool DiskBrowser::commit(QWidget* parent) {
    for (auto& h : volumes_) {
        h.iconsStale = true;
        h.finder.reset();
    }
    if (QFileInfo(storagePath()).lastModified() != loadedStamp_) {
        QMessageBox::warning(over(parent), "Disk Browser",
                             "The disk image was modified by another program since it was last opened by the Disk Browser, so it was unable to save. Please close the disk's windows and open it again.");
        readOnlyReason_ = "The disk image was modified by another program.";
        refreshAll();
        return false;
    }
    if (inUse_) {
        const QString user = inUse_(path_);
        if (!user.isEmpty()) {
            QMessageBox::warning(over(parent), "Disk Browser",
                                 QString("The machine \"%1\" started using this disk and is now locked, so the change was not saved.").arg(user));
            readOnlyReason_ = QString("%1 is using this disk.").arg(user);
            refreshAll();
            return false;
        }
    }
    std::string why;
    const auto bytes = file_->toBytes(&why);
    if (!bytes) {
        // the image cannot hold the change: nothing is written
        QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
        readOnlyReason_ = QString::fromStdString(why);
        refreshAll();
        return false;
    }
    const std::vector<uint8_t>& out = *bytes;
    QSaveFile f(storagePath());
    // written in pieces under a bar; the change is made, so no cancel
    QProgressDialog saving(QString("Saving \"%1\"").arg(QFileInfo(path_).fileName()), QString(), 0,
                           int(std::max<uint64_t>(1, out.size() / kSaveChunk)), over(parent));
    saving.setWindowTitle("Save");
    saving.setWindowModality(Qt::ApplicationModal);
    saving.setMinimumDuration(kProgressDelayMs);
    saving.setMinimumWidth(360);
    bool written = f.open(QIODevice::WriteOnly);
    for (size_t at = 0; written && at < out.size(); at += kSaveChunk) {
        const qint64 n = qint64(std::min<size_t>(kSaveChunk, out.size() - at));
        written = f.write(reinterpret_cast<const char*>(out.data() + at), n) == n;
        saving.setValue(int(at / kSaveChunk));
    }
    saving.reset();
    if (!written || !f.commit()) {
        QMessageBox::warning(over(parent), "Disk Browser",
                             QString("The disk image could not be saved: %1").arg(f.errorString()));
        return false;
    }
    loadedStamp_ = QFileInfo(storagePath()).lastModified();
    refreshAll();
    return true;
}

inline void DiskBrowser::placeAt(int v, uint32_t id, std::optional<QPoint> at) {
    // at is from the window's start (frScroll); kept in folder coordinates; none leaves it unplaced
    auto e = volume(v).entry(id);
    if (!e) return;
    auto parent = volume(v).entry(e->parent);
    if (!at) { writeLocation(v, id, std::nullopt); return; }
    writeLocation(v, id, *at + (parent ? viewOrigin(*parent) : QPoint()));
}

inline void DiskBrowser::writeLocation(int v, uint32_t id, std::optional<QPoint> location) {
    // fdLocation in the folder's coordinates; none leaves it unplaced
    auto e = volume(v).entry(id);
    if (!e) return;
    auto info = e->finderInfo;
    const QPoint p = location.value_or(QPoint(0, 0));
    info[10] = uint8_t(p.y() >> 8); info[11] = uint8_t(p.y());
    info[12] = uint8_t(p.x() >> 8); info[13] = uint8_t(p.x());
    if (location) info[8] |= uint8_t(happymac::hfs::kFinderHasBeenInited >> 8);
    else info[8] &= uint8_t(~(happymac::hfs::kFinderHasBeenInited >> 8));
    volume(v).setFinderInfo(id, info);
}

inline void DiskBrowser::setLocations(int v, const std::vector<std::pair<uint32_t, QPoint>>& locations) {
    if (readOnly()) return;
    for (const auto& [id, at] : locations) writeLocation(v, id, at);
    commit(nullptr);
}

inline void DiskBrowser::setPositions(int v, const std::vector<std::pair<uint32_t, QPoint>>& positions) {
    if (readOnly()) return;
    for (const auto& [id, at] : positions) placeAt(v, id, at);
    commit(nullptr);
}

inline void DiskBrowser::newFolder(QWidget* parent, int v, uint32_t into, QPoint at) {
    if (readOnly()) return;
    std::string name = "untitled folder";
    for (int n = 1; volume(v).find(into, name); ++n) name = "untitled folder " + std::to_string(n);
    std::string why;
    auto id = volume(v).createFolder(into, name, &why);
    if (!id) { QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why)); return; }
    // in a list it is left unplaced, at (-1, -1) (measured)
    const auto f = volume(v).entry(into);
    const bool list = f && (into == happymac::hfs::kRootFolderId || hasWindowRect(*f) || views_.count({v, into})) &&
                      viewShown(viewOf(v, *f), into == happymac::hfs::kRootFolderId) >= 2;
    placeAt(v, *id, at.isNull() || list ? std::optional<QPoint>() : std::optional<QPoint>(at));
    // as the finder makes one: its folder's window moved 16 down and right, and
    // its folder's view (measured)
    if (auto e = volume(v).entry(*id)) {
        auto info = e->finderInfo;
        giveWindow(v, *e, info, kNewWindowOffset);
        if (f) {
            uint16_t view = uint16_t(viewOf(v, *f) & ~kListOpened);
            if (view == kViewByIconOnDisk) view = kViewByIcon;  // zero is not a folder's view
            info[14] = uint8_t(view >> 8);
            info[15] = uint8_t(view);
        }
        volume(v).setFinderInfo(*id, info);
    }
    // frPutAway: the folder it was made in (measured)
    if (auto e = volume(v).entry(*id)) {
        auto extra = e->extraFinderInfo;
        for (int i = 0; i < 4; ++i) extra[size_t(12 + i)] = uint8_t(into >> (24 - 8 * i));
        volume(v).setExtraFinderInfo(*id, extra);
    }
    if (commit(parent)) {
        auto w = windows_.find({v, into});
        // one made with no point goes on the first free cell, and is kept there (measured)
        if (w != windows_.end() && w->second && at.isNull() && !list)
            if (const auto shown = w->second->view()->shownAt(*id)) {
                writeLocation(v, *id, *shown);
                commit(parent);
            }
        if (w != windows_.end() && w->second) {
            w->second->view()->select(*id);
            w->second->view()->startRename();
        }
    }
}

inline void DiskBrowser::remove(QWidget* parent, int v, const std::vector<uint32_t>& ids) {
    if (readOnly() || ids.empty()) return;
    QString what;
    if (ids.size() == 1) {
        const auto e = volume(v).entry(ids[0]);
        what = QString("\"%1\"").arg(e ? nameOf(*e) : QString());
    } else {
        what = QString("these %1 items").arg(ids.size());
    }
    bool locked = false;
    for (uint32_t id : ids) {
        auto e = volume(v).entry(id);
        locked = locked || (e && e->locked);
    }
    const QString lockNote = !locked          ? QString()
                             : ids.size() == 1 ? QString("\n\nThis item is locked.")
                                               : QString("\n\nOne or more items may be locked.");
    if (QMessageBox::question(parent, "Disk Browser",
                              QString("Are you sure you want to delete %1 from the disk? This cannot be undone.%2").arg(what, lockNote),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    // the bar counts items: each one is a catalog change, whatever its size
    uint64_t items = 0;
    for (uint32_t id : ids) items += volume(v).descendants(id).size() + 1;
    {
        beginProgress(parent, "Delete", items * kProgressUnit, "Deleting");
        ProgressScope scope{this};
        for (uint32_t id : ids)
            if (!removeTree(parent, v, id)) break;
    }
    commit(parent);
}

inline bool DiskBrowser::removeTree(QWidget* parent, int v, uint32_t id) {
    const auto e = volume(v).entry(id);
    if (!e) return true;
    if (e->folder)
        for (const Entry& c : volume(v).children(id))
            if (!removeTree(parent, v, c.id)) return false;
    if (!progressStep(nameOf(*e), kProgressUnit)) return false;
    auto info = infos_.find({v, id});
    if (info != infos_.end() && info->second) info->second->close();
    auto w = windows_.find({v, id});
    if (w != windows_.end() && w->second) w->second->close();
    std::string why;
    if (!volume(v).remove(id, &why)) {
        QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
        return false;
    }
    return true;
}

inline bool DiskBrowser::rename(QWidget* parent, int v, uint32_t id, const QString& name) {
    if (readOnly()) return false;
    const size_t limit = id == happymac::hfs::kRootFolderId ? happymac::hfs::kMaxVolumeNameBytes
                                                             : happymac::hfs::kMaxNameBytes;
    // in the encoding the item's name is shown in
    const auto e = volume(v).entry(id);
    const uint32_t encoding = e ? encodingOf(*e) : nameEncoding_;
    auto mac = happymac::mactext::fromUtf8(encoding, name.toUtf8().toStdString());
    std::string why;
    if (!mac) why = "That name has a character the Macintosh does not have in this language.";
    else if (mac->size() > limit)
        why = "File name too long! Please limit the file name to be less than  " + std::to_string(limit) + " characters.";
    else if (volume(v).rename(id, *mac, &why)) return commit(parent);
    QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
    refreshAll();
    return false;
}

inline void DiskBrowser::moveItems(QWidget* parent, int v, const std::vector<uint32_t>& ids, uint32_t into,
                                   std::optional<QPoint> at, QPoint) {
    if (readOnly()) return;
    std::string why;
    int n = 0;
    for (uint32_t id : ids) {
        auto e = volume(v).entry(id);
        if (!e || e->parent == into) continue;
        if (!volume(v).move(id, into, &why)) {
            QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
            break;
        }
        placeAt(v, id, at ? std::optional<QPoint>(*at + QPoint(n * 12, n * 12)) : std::nullopt);
        ++n;
    }
    commit(parent);
}

// --- copy progress ---

inline void DiskBrowser::beginProgress(QWidget* parent, const QString& title, uint64_t bytes,
                                       const QString& verb) {
    progressVerb_ = verb;
    progressDone_ = 0;
    progressTotal_ = bytes;
    progress_ = std::make_unique<QProgressDialog>(QString(), "Cancel", 0,
                                                  int(std::max<uint64_t>(1, bytes / kProgressUnit)), parent);
    progress_->setWindowTitle(title);
    progress_->setWindowModality(Qt::ApplicationModal);
    progress_->setMinimumDuration(kProgressDelayMs);
    progress_->setAutoClose(false);
    progress_->setAutoReset(false);
    progress_->setMinimumWidth(360);
    progress_->setValue(0);
}

inline bool DiskBrowser::progressStep(const QString& name, uint64_t bytes) {
    if (!progress_) return true;
    if (progress_->wasCanceled()) return false;
    progress_->setLabelText(QString("%1 \"%2\"").arg(progressVerb_, name));
    progress_->setValue(int(progressDone_ / kProgressUnit));  // what is done before this one
    progressDone_ = std::min(progressTotal_, progressDone_ + bytes);
    QApplication::processEvents();
    return !progress_->wasCanceled();
}

inline uint64_t DiskBrowser::treeBytes(happymac::hfs::Volume& vol, uint32_t id) const {
    std::vector<uint32_t> all = vol.descendants(id);
    all.push_back(id);
    uint64_t total = 0;
    for (uint32_t a : all)
        if (auto e = vol.entry(a)) total += e->dataLength + e->resourceLength;
    return total;
}

inline DiskBrowser::Clash DiskBrowser::askClash(QWidget* parent, const std::string& name, bool folder) {
    if (replaceAll_) return Clash::Replace;
    QMessageBox box(QMessageBox::Question, "Disk Browser",
                    QString("An item named \"%1\" already exists in this location. Do you want to replace "
                            "it with the one you are moving?%2")
                        .arg(text(name), folder ? "\n\nEverything in the folder will be replaced." : ""),
                    QMessageBox::NoButton, over(parent));
    auto* replace = box.addButton("Replace", QMessageBox::AcceptRole);
    auto* skip = box.addButton("Skip", QMessageBox::RejectRole);
    box.addButton("Stop", QMessageBox::DestructiveRole);
    auto* all = new QCheckBox("Replace all");
    box.setCheckBox(all);
    box.exec();
    if (box.clickedButton() == replace) {
        replaceAll_ = all->isChecked();
        return Clash::Replace;
    }
    if (box.clickedButton() == skip) return Clash::Skip;
    return Clash::Stop;
}

inline bool DiskBrowser::copyTree(QWidget* parent, happymac::hfs::Volume& from, uint32_t id, int v,
                                  uint32_t into, std::optional<QPoint> at, const std::string& name) {
    const auto e = from.entry(id);
    if (!e) return true;
    if (!progressStep(text(name), e->dataLength + e->resourceLength)) return false;
    auto& to = volume(v);
    if (auto existing = to.find(into, name)) {
        switch (askClash(parent, name, existing->folder)) {
            case Clash::Skip: return true;
            case Clash::Stop: return false;
            case Clash::Replace: {
                std::string why;
                if (!to.remove(existing->id, &why)) {
                    QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
                    return false;
                }
            }
        }
    }
    std::string why;
    std::optional<uint32_t> made;
    if (e->folder) {
        made = to.createFolder(into, name, &why);
        if (made) {
            auto info = e->finderInfo;
            to.setFinderInfo(*made, info);
            for (const Entry& c : from.children(id))
                if (!copyTree(parent, from, c.id, v, *made, std::nullopt, c.name)) return false;
        }
    } else {
        happymac::hfs::NewFile f;
        f.name = name;
        f.finderInfo = e->finderInfo;
        f.extraFinderInfo = e->extraFinderInfo;
        f.data = from.readFork(id, happymac::hfs::Fork::Data);
        f.resource = from.readFork(id, happymac::hfs::Fork::Resource);
        f.created = e->created;
        f.modified = e->modified;
        made = to.createFile(into, f, &why);
        if (made && e->locked) to.setLocked(*made, true);
    }
    if (!made) {
        QMessageBox::warning(over(parent), "Disk Browser",
                             QString("\"%1\" could not be copied: %2").arg(text(name), QString::fromStdString(why)));
        return false;
    }
    // its comment goes with it, to another disk too (measured); a disk with no
    // desktop database keeps none; in a desktop file the copy's id is its own
    if (!desktopDatabase(to) && desktopFile(to))
        if (const auto copy = to.entry(*made); copy && commentId(*copy)) setCommentId(to, *copy, 0, nullptr);
    if (const auto comment = macComment(from, id); comment && !comment->empty() && (desktopDatabase(to) || desktopFile(to)))
        writeComment(to, *made, *comment, nullptr);
    if (at) placeAt(v, *made, at);
    else if (into != e->parent || &from != &to) placeAt(v, *made, std::nullopt);
    return true;
}

inline void DiskBrowser::copyFrom(QWidget* parent, DiskBrowser& from, int fromVolume,
                                  const std::vector<uint32_t>& ids, int v, uint32_t into,
                                  std::optional<QPoint> at) {
    if (readOnly()) return;
    replaceAll_ = false;
    uint64_t bytes = 0;
    for (uint32_t id : ids) bytes += treeBytes(from.volume(fromVolume), id);
    beginProgress(parent, "Copy", bytes);
    ProgressScope scope{this};
    int n = 0;
    for (uint32_t id : ids) {
        const auto e = from.volume(fromVolume).entry(id);
        if (!e) continue;
        if (!copyTree(parent, from.volume(fromVolume), id, v, into,
                      at ? std::optional<QPoint>(*at + QPoint(n * 12, n * 12)) : std::nullopt, e->name))
            break;
        ++n;
    }
    commit(parent);
}

inline void DiskBrowser::duplicate(QWidget* parent, int v, const std::vector<uint32_t>& ids) {
    if (readOnly()) return;
    replaceAll_ = false;
    uint64_t bytes = 0;
    for (uint32_t id : ids) bytes += treeBytes(volume(v), id);
    beginProgress(parent, "Duplicate", bytes);
    ProgressScope scope{this};
    for (uint32_t id : ids) {
        const auto e = volume(v).entry(id);
        if (!e || id == happymac::hfs::kRootFolderId) continue;
        // system 7: "NAME copy", then "NAME copy 1"...
        std::string name;
        for (int n = 0;; ++n) {
            const std::string suffix = n ? " copy " + std::to_string(n) : std::string(" copy");
            name = e->name.substr(0, happymac::hfs::kMaxNameBytes - suffix.size()) + suffix;
            if (!volume(v).find(e->parent, name)) break;
        }
        std::optional<QPoint> at;
        if (placed(*e))
            if (auto p = volume(v).entry(e->parent))
                at = QPoint(e->locationH() + 16, e->locationV() + 16) - viewOrigin(*p);
        if (!copyTree(parent, volume(v), id, v, e->parent, at, name)) break;
    }
    commit(parent);
}

inline bool DiskBrowser::importOne(QWidget* parent, const QString& path, int v, uint32_t into,
                                   std::optional<QPoint> at, const QSet<QString>& companions) {
    const QFileInfo fi(path);
    if (!progressStep(fi.fileName(), fi.isDir() ? 0 : uint64_t(fi.size()))) return false;
    auto& vol = volume(v);
    std::string why;
    if (fi.isDir()) {
        const std::string name = macName(fi.fileName());
        if (auto existing = vol.find(into, name)) {
            if (!existing->folder) {
                const Clash c = askClash(parent, name, false);
                if (c == Clash::Stop) return false;
                if (c == Clash::Skip) return true;
                vol.remove(existing->id);
            }
        }
        uint32_t folder = 0;
        if (auto existing = vol.find(into, name); existing && existing->folder) {
            folder = existing->id;
        } else {
            auto made = vol.createFolder(into, name, &why);
            if (!made) {
                QMessageBox::warning(over(parent), "Disk Browser",
                                     QString("\"%1\" could not be added: %2").arg(fi.fileName(), QString::fromStdString(why)));
                return false;
            }
            folder = *made;
            placeAt(v, folder, at);
        }
        QStringList children;
        QSet<QString> inner;
        for (const QFileInfo& c : QDir(path).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                                                           QDir::Name)) {
            children << c.absoluteFilePath();
        }
        for (const QString& c : children) inner.insert(c);
        for (const QString& c : children)
            if (!importOne(parent, c, v, folder, std::nullopt, inner)) return false;
        return true;
    }

    // a file; "NAME.rsrc" and "._NAME" companions go with it (appledouble)
    const QString base = fi.fileName();
    const QString dir = fi.absolutePath();
    auto exists = [&](const QString& name) { return QFileInfo::exists(dir + "/" + name); };
    if (base.endsWith(".rsrc", Qt::CaseInsensitive) && exists(base.left(base.size() - 5)) &&
        companions.contains(dir + "/" + base.left(base.size() - 5)))
        return true;
    if (base.startsWith("._") && exists(base.mid(2)) && companions.contains(dir + "/" + base.mid(2)))
        return true;
    if (base == ".DS_Store" || base.compare("desktop.ini", Qt::CaseInsensitive) == 0 ||
        base.compare("Thumbs.db", Qt::CaseInsensitive) == 0)
        return true;
    auto read = [](const QString& p) {
        QFile f(p);
        std::vector<uint8_t> out;
        if (!f.open(QIODevice::ReadOnly)) return out;
        const QByteArray b = f.readAll();
        return std::vector<uint8_t>(b.begin(), b.end());
    };
    const std::vector<uint8_t> bytes = read(path);
    std::optional<happymac::hfs::HostFile> h = happymac::hfs::parseAppleSingle(bytes);
    QString macName = base;
    if (h && !h->hasData) {
        // an appledouble header named for its data file
        if (base.endsWith(".rsrc", Qt::CaseInsensitive)) macName = base.left(base.size() - 5);
        else if (base.startsWith("._")) macName = base.mid(2);
        h->data = read(dir + "/" + macName);
        h->hasData = true;
    } else if (!h) {
        h = happymac::hfs::parseMacBinary(bytes);
        if (h) {
            if (macName.endsWith(".bin", Qt::CaseInsensitive)) macName.chop(4);
        } else {
            h = happymac::hfs::HostFile{};
            h->data = bytes;
            for (const QString& header : {dir + "/" + base + ".rsrc", dir + "/._" + base})
                if (QFileInfo::exists(header))
                    if (auto ad = happymac::hfs::parseAppleSingle(read(header))) {
                        h->resource = ad->resource;
                        h->finderInfo = ad->finderInfo;
                        h->extraFinderInfo = ad->extraFinderInfo;
                        h->created = ad->created;
                        h->modified = ad->modified;
                        h->locked = ad->locked;
                        break;
                    }
            // a plain text file gets teachtext's type and creator
            if (h->resource.empty() && h->finderInfo[0] == 0 && fi.suffix().compare("txt", Qt::CaseInsensitive) == 0)
                std::memcpy(h->finderInfo.data(), "TEXTttxt", 8);
        }
    }
    const std::string name = h->name.empty() ? this->macName(macName) : h->name;
    // a file arrives where dropped, not where it sat elsewhere
    for (int i = 10; i < 14; ++i) h->finderInfo[size_t(i)] = 0;
    h->finderInfo[9] &= uint8_t(~0x01);  // nor on its desktop: kIsOnDesk
    if (auto existing = vol.find(into, name)) {
        const Clash c = askClash(parent, name, existing->folder);
        if (c == Clash::Stop) return false;
        if (c == Clash::Skip) return true;
        if (!vol.remove(existing->id, &why)) {
            QMessageBox::warning(over(parent), "Disk Browser", QString::fromStdString(why));
            return false;
        }
    }
    happymac::hfs::NewFile f;
    f.name = name;
    f.finderInfo = h->finderInfo;
    f.extraFinderInfo = h->extraFinderInfo;
    f.data = std::move(h->data);
    f.resource = std::move(h->resource);
    const QDateTime epoch(QDate(1904, 1, 1), QTime(0, 0));
    f.created = h->created ? h->created : uint32_t(epoch.secsTo(fi.birthTime().isValid() ? fi.birthTime() : fi.lastModified()));
    f.modified = h->modified ? h->modified : uint32_t(epoch.secsTo(fi.lastModified()));
    auto made = vol.createFile(into, f, &why);
    if (!made) {
        QMessageBox::warning(over(parent), "Disk Browser",
                             QString("\"%1\" could not be added: %2").arg(text(name), QString::fromStdString(why)));
        return false;
    }
    placeAt(v, *made, at);
    // locked last: a locked file takes no further changes
    if (h->locked && !vol.setLocked(*made, true, &why)) {
        QMessageBox::warning(over(parent), "Disk Browser",
                             QString("\"%1\" could not be locked: %2").arg(text(name), QString::fromStdString(why)));
        return false;
    }
    return true;
}

inline void DiskBrowser::importHost(QWidget* parent, const QStringList& paths, int v, uint32_t into,
                                    std::optional<QPoint> at) {
    if (readOnly()) return;
    replaceAll_ = false;
    QSet<QString> all;
    for (const QString& p : paths) all.insert(QFileInfo(p).absoluteFilePath());
    uint64_t bytes = 0;
    for (const QString& p : paths) {
        const QFileInfo fi(p);
        if (!fi.isDir()) { bytes += uint64_t(fi.size()); continue; }
        QDirIterator it(p, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            bytes += uint64_t(it.fileInfo().size());
        }
    }
    beginProgress(parent, "Copy", bytes);
    ProgressScope scope{this};
    QApplication::setOverrideCursor(Qt::WaitCursor);
    int n = 0;
    for (const QString& p : paths) {
        QApplication::restoreOverrideCursor();
        const bool go = importOne(parent, QFileInfo(p).absoluteFilePath(), v, into,
                                  at ? std::optional<QPoint>(*at + QPoint(n * 12, n * 12)) : std::nullopt, all);
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (!go) break;
        ++n;
    }
    QApplication::restoreOverrideCursor();
    commit(parent);
}

// export formats; 0 macbinary with a resource fork, else the data
enum ExportFormat { kExportAuto = 0, kExportMacBinary, kExportAppleDouble, kExportAppleSingle, kExportData };

inline bool DiskBrowser::writeHost(QWidget* parent, int v, uint32_t id, const QString& dir, int format) {
    auto& vol = volume(v);
    const auto e = vol.entry(id);
    if (!e) return true;
    const QString name = hostName(e->name, encodingOf(*e));
    if (!progressStep(name, e->dataLength + e->resourceLength)) return false;
    if (e->folder) {
        const QString sub = dir + "/" + name;
        if (!QDir().mkpath(sub)) {
            QMessageBox::warning(over(parent), "Disk Browser", QString("%1 could not be made.").arg(QDir::toNativeSeparators(sub)));
            return false;
        }
        for (const Entry& c : vol.children(id))
            if (!writeHost(parent, v, c.id, sub, format)) return false;
        return true;
    }
    happymac::hfs::HostFile h;
    h.name = e->name;
    h.finderInfo = e->finderInfo;
    h.extraFinderInfo = e->extraFinderInfo;
    h.data = vol.readFork(id, happymac::hfs::Fork::Data);
    h.resource = vol.readFork(id, happymac::hfs::Fork::Resource);
    h.created = e->created;
    h.modified = e->modified;
    h.locked = e->locked;
    if (format == kExportAuto) format = h.resource.empty() ? kExportData : kExportMacBinary;
    auto write = [&](const QString& path, const std::vector<uint8_t>& bytes) {
        QSaveFile f(path);
        if (f.open(QIODevice::WriteOnly) &&
            f.write(reinterpret_cast<const char*>(bytes.data()), qint64(bytes.size())) == qint64(bytes.size()) &&
            f.commit())
            return true;
        QMessageBox::warning(over(parent), "Disk Browser",
                             QString("%1 could not be written: %2").arg(QDir::toNativeSeparators(path), f.errorString()));
        return false;
    };
    switch (format) {
        case kExportMacBinary: return write(dir + "/" + name + ".bin", happymac::hfs::makeMacBinary(h));
        case kExportAppleSingle: return write(dir + "/" + name + ".as", happymac::hfs::makeAppleSingle(h));
        case kExportAppleDouble:
            return write(dir + "/" + name, h.data) &&
                   write(dir + "/" + name + ".rsrc", happymac::hfs::makeAppleDouble(h));
        default: return write(dir + "/" + name, h.data);
    }
}

inline void DiskBrowser::exportTo(QWidget* parent, int v, const std::vector<uint32_t>& ids) {
    QDialog d(parent);
    d.setWindowTitle("Copy to This Computer");
    auto* lay = new QVBoxLayout(&d);
    auto* explain = new QLabel(
        "Files from a Macintosh contain resource forks and other info that may be dropped, how would you want to drag this file out?");
    explain->setWordWrap(true);
    lay->addWidget(explain);
    auto* format = new QComboBox;
    format->addItem("MacBinary (.bin), preserves resource forks and Finder information.", kExportAuto);
    format->addItem("MacBinary (.bin), for every file", kExportMacBinary);
    format->addItem("AppleDouble pair (NAME and NAME.rsrc)", kExportAppleDouble);
    format->addItem("AppleSingle (.as)", kExportAppleSingle);
    format->addItem("Data fork only, may drop additional info.", kExportData);
    QSettings s;
    format->setCurrentIndex(std::clamp(s.value("DiskBrowser/exportFormat", 0).toInt(), 0, format->count() - 1));
    lay->addWidget(format);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    lay->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted) return;
    s.setValue("DiskBrowser/exportFormat", format->currentIndex());
    const QString dir = whileMachineRuns([&] { return QFileDialog::getExistingDirectory(
        parent, "Copy to Which Folder?", s.value("DiskBrowser/exportDir").toString()); });
    if (dir.isEmpty()) return;
    s.setValue("DiskBrowser/exportDir", dir);
    uint64_t bytes = 0;
    for (uint32_t id : ids) bytes += treeBytes(volume(v), id);
    beginProgress(parent, "Copy", bytes);
    ProgressScope scope{this};
    for (uint32_t id : ids)
        if (!writeHost(parent, v, id, dir, format->currentData().toInt())) break;
}

inline QStringList DiskBrowser::exportForDrag(int v, const std::vector<uint32_t>& ids,
                                              std::optional<bool> asMacBinary) {
    // copies for a drag out; large selections use copy to this computer
    uint64_t total = 0;
    for (uint32_t id : ids) {
        std::vector<uint32_t> all = volume(v).descendants(id);
        all.push_back(id);
        for (uint32_t a : all)
            if (auto e = volume(v).entry(a)) total += e->dataLength + e->resourceLength;
    }
    if (total > 64ull * 1024 * 1024) return {};
    dragDir_ = std::make_unique<QTemporaryDir>();
    if (!dragDir_->isValid()) return {};
    QStringList out;
    const bool macBinary = asMacBinary.value_or(dragAsMacBinary());
    beginProgress(nullptr, "Copy", total);
    ProgressScope scope{this};
    for (uint32_t id : ids) {
        const auto e = volume(v).entry(id);
        if (!e) continue;
        if (!writeHost(nullptr, v, id, dragDir_->path(), macBinary ? kExportAuto : kExportData)) {
            if (progress_->wasCanceled()) return {};
            continue;
        }
        const QString name = hostName(e->name, encodingOf(*e));
        if (e->folder) { out << dragDir_->path() + "/" + name; continue; }
        const bool mb = macBinary && e->resourceLength > 0;
        out << dragDir_->path() + "/" + name + (mb ? ".bin" : "");
    }
    return out;
}

}  // namespace browser

}  // namespace
