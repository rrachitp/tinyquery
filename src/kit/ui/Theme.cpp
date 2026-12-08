#include "Theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QPainter>
#include <QPalette>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>
#include <QSvgRenderer>

namespace kit::ui {

ThemeManager& ThemeManager::instance() {
    static ThemeManager manager;
    return manager;
}

kit::theme::OsSignals ThemeManager::readOs() {
    kit::theme::OsSignals os;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    os.prefersDark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    os.prefersDark = QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
#ifdef Q_OS_WIN
    QSettings personalize(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)", QSettings::NativeFormat);
    if (personalize.contains("AppsUseLightTheme")) os.prefersDark = personalize.value("AppsUseLightTheme").toInt() == 0;
    QSettings dwm(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\DWM)", QSettings::NativeFormat);
    if (dwm.contains("AccentColor")) {
        const auto abgr = static_cast<quint32>(dwm.value("AccentColor").toLongLong());
        os.accent = ((abgr & 0xFFU) << 16) | (abgr & 0xFF00U) | ((abgr >> 16) & 0xFFU);
    }
    QSettings hc(R"(HKEY_CURRENT_USER\Control Panel\Accessibility\HighContrast)", QSettings::NativeFormat);
    os.highContrast = (hc.value("Flags", "0").toString().toInt() & 1) != 0;
    QSettings metrics(R"(HKEY_CURRENT_USER\Control Panel\Desktop\WindowMetrics)", QSettings::NativeFormat);
    os.reducedMotion = metrics.value("MinAnimate", "1").toString() == "0";
#endif
    return os;
}

void ThemeManager::refreshOs() {
    os_ = readOs();
    apply(prefs_);
}

QString ThemeManager::fontFamily() const {
    const auto families = QFontDatabase::families();
    for (const auto* name : {"Segoe UI Variable Text", "Segoe UI", "Inter", "Noto Sans", "Cantarell", "DejaVu Sans"}) {
        if (families.contains(QString::fromLatin1(name))) return QString::fromLatin1(name);
    }
    return QApplication::font().family();
}

void ThemeManager::apply(const kit::theme::Prefs& prefs) {
    static bool first = true;
    if (first) {
        os_ = readOs();
        first = false;
    }
    prefs_ = prefs;
    tokens_ = kit::theme::generate(kit::theme::resolve(prefs_, os_));

    QPalette p;
    p.setColor(QPalette::Window, color("surface"));
    p.setColor(QPalette::WindowText, color("on-surface"));
    p.setColor(QPalette::Base, color("surface-container-lowest"));
    p.setColor(QPalette::AlternateBase, color("surface-container"));
    p.setColor(QPalette::Text, color("on-surface"));
    p.setColor(QPalette::Button, color("surface-container-high"));
    p.setColor(QPalette::ButtonText, color("on-surface"));
    p.setColor(QPalette::Highlight, color("secondary-container"));
    p.setColor(QPalette::HighlightedText, color("on-secondary-container"));
    p.setColor(QPalette::ToolTipBase, color("inverse-surface"));
    p.setColor(QPalette::ToolTipText, color("inverse-on-surface"));
    p.setColor(QPalette::PlaceholderText, color("on-surface-variant"));
    p.setColor(QPalette::Link, color("primary"));
    p.setColor(QPalette::Disabled, QPalette::Text, color("outline"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, color("outline"));
    p.setColor(QPalette::Disabled, QPalette::WindowText, color("outline"));
    QApplication::setPalette(p);
    QFont font(fontFamily());
    font.setPointSizeF(10);
    QApplication::setFont(font);
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) app->setStyleSheet(styleSheet());
    emit changed();
}

QColor ThemeManager::color(const QString& role) const {
    const auto key = role.toStdString();
    if (role == "success") return toColor(tokens_.success.color);
    if (role == "on-success") return toColor(tokens_.success.onColor);
    if (role == "success-container") return toColor(tokens_.success.container);
    if (role == "on-success-container") return toColor(tokens_.success.onContainer);
    if (role == "warning") return toColor(tokens_.warning.color);
    if (role == "warning-container") return toColor(tokens_.warning.container);
    if (role == "on-warning-container") return toColor(tokens_.warning.onContainer);
    if (role == "danger") return toColor(tokens_.danger.color);
    if (role == "on-danger") return toColor(tokens_.danger.onColor);
    if (role.startsWith("series")) return toColor(tokens_.series[static_cast<std::size_t>(role.mid(6).toInt() & 3)]);
    const auto it = tokens_.roles.find(key);
    return it == tokens_.roles.end() ? QColor(Qt::magenta) : toColor(it->second);
}

QPixmap ThemeManager::pixmap(const char* path, const QColor& c, int size) const {
    const auto svg = QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path fill='%1' d='%2'/></svg>")
                         .arg(c.name(), QString::fromLatin1(path));
    QSvgRenderer renderer(svg.toUtf8());
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pm(QSize(size, size) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    renderer.render(&painter, QRectF(0, 0, size, size));
    return pm;
}

QIcon ThemeManager::icon(const char* path, const QString& role) const {
    QIcon icon;
    icon.addPixmap(pixmap(path, color(role), 20), QIcon::Normal);
    icon.addPixmap(pixmap(path, color("outline"), 20), QIcon::Disabled);
    return icon;
}

QString ThemeManager::styleSheet() const {
    auto c = [this](const char* role) { return color(QString::fromLatin1(role)).name(); };
    auto rgba = [this](const char* role, double alpha) {
        const auto col = color(QString::fromLatin1(role));
        return QStringLiteral("rgba(%1,%2,%3,%4)").arg(col.red()).arg(col.green()).arg(col.blue()).arg(alpha);
    };
    const int focus = tokens_.effective.boldFocus ? 3 : 2;
    const bool hc = tokens_.effective.contrastLevel >= 1.0;
    QString s;
    s += QStringLiteral("QWidget { color: %1; }\n").arg(c("on-surface"));
    s += QStringLiteral("QMainWindow, #page, QScrollArea, QScrollArea > QWidget > QWidget, QStackedWidget { background: %1; }\n")
             .arg(c("surface"));
    s += QStringLiteral("#rail { background: %1; }\n").arg(c("surface-container"));
    s += QStringLiteral("#card { background: %1; border: 1px solid %2; border-radius: 16px; }\n")
             .arg(c("surface-container-low"), hc ? c("outline") : c("outline-variant"));
    s += QStringLiteral("#well { background: %1; border-radius: 16px; }\n").arg(c("surface-container-highest"));
    s += QStringLiteral("#banner { background: %1; border-radius: 12px; } #banner QLabel { color: %2; }\n")
             .arg(c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral("QLabel[role='title'] { font-size: 20pt; font-weight: 600; }\n");
    s += QStringLiteral("QLabel[role='heading'] { font-size: 12.5pt; font-weight: 600; }\n");
    s += QStringLiteral("QLabel[role='stat'] { font-size: 19pt; font-weight: 600; }\n");
    s += QStringLiteral("QLabel[role='ok'] { color: %1; font-weight: 600; } QLabel[role='bad'] { color: %2; font-weight: 600; }\n")
             .arg(c("success"), c("danger"));
    s += QStringLiteral("QTreeWidget, QTreeView, QTableView, QListView { background: transparent; border: none; outline: none; }\n");
    s += QStringLiteral(
             "QTreeView::item, QTableView::item { padding: 3px 4px; } QTreeView::item:selected, QTableView::item:selected, "
             "QListView::item:selected { background: %1; color: %2; }\n")
             .arg(c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral("QTableView { gridline-color: %1; } QTableCornerButton::section { background: transparent; border: none; }\n")
             .arg(c("outline-variant"));
    s += QStringLiteral(
             "QProgressBar { background: %1; border: none; border-radius: 3px; max-height: 6px; text-align: center; color: transparent; } "
             "QProgressBar::chunk { background: %2; border-radius: 3px; }\n")
             .arg(c("surface-container-highest"), c("primary"));
    s += QStringLiteral(
             "QSplitter::handle { background: %1; } QSplitter::handle:horizontal { width: 1px; } QSplitter::handle:vertical { height: 1px; "
             "}\n")
             .arg(c("outline-variant"));
    s +=
        QStringLiteral(
            "QTabWidget::pane { border: none; } QTabBar::tab { background: transparent; color: %1; padding: 8px 16px; border: none; "
            "border-bottom: 3px solid transparent; font-weight: 600; } QTabBar::tab:selected { color: %2; border-bottom: 3px solid %2; }\n")
            .arg(c("on-surface-variant"), c("primary"));
    s += QStringLiteral(
             "QDoubleSpinBox { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; padding: 6px 10px; min-height: 22px; "
             "}\n")
             .arg(c("surface-container-lowest"), c("on-surface"), c("outline"));
    s += QStringLiteral(
             "QTextBrowser, QTextEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; padding: 6px; "
             "selection-background-color: %4; selection-color: %5; }\n")
             .arg(c("surface-container-lowest"), c("on-surface"), c("outline-variant"), c("primary"), c("on-primary"));
    s += QStringLiteral(
        "QTextEdit[role='mono'], QTextBrowser[role='mono'], QTableView[role='mono'] { font-family: 'Cascadia Mono', 'Consolas', 'DejaVu "
        "Sans Mono', monospace; }\n");
    s += QStringLiteral("QLabel[role='muted'] { color: %1; }\n").arg(c("on-surface-variant"));
    s += QStringLiteral("QLabel[role='caption'] { color: %1; font-size: 9pt; }\n").arg(c("on-surface-variant"));
    s += QStringLiteral(
        "QLabel[role='mono'], QPlainTextEdit[role='mono'] { font-family: 'Cascadia Mono', 'Consolas', 'DejaVu Sans Mono', monospace; }\n");
    s += QStringLiteral("QLabel[role='chip'] { background: %1; color: %2; border-radius: 6px; padding: 2px 8px; font-size: 9pt; }\n")
             .arg(c("surface-container-high"), c("on-surface-variant"));
    s += QStringLiteral(
             "QLabel[role='chip-on'] { background: %1; color: %2; border-radius: 6px; padding: 2px 8px; font-size: 9pt; font-weight: 600; "
             "}\n")
             .arg(c("primary-container"), c("on-primary-container"));
    s += QStringLiteral(
             "QPushButton { background: %1; color: %2; border: none; border-radius: 18px; padding: 0 16px; min-height: 36px; font-weight: "
             "600; }\n")
             .arg(c("surface-container-high"), c("on-surface"));
    s += QStringLiteral("QPushButton:hover { background: %1; }\n").arg(c("surface-container-highest"));
    s += QStringLiteral("QPushButton:focus { outline: none; border: %1px solid %2; }\n").arg(focus).arg(c("primary"));
    s += QStringLiteral("QPushButton[kind='filled'] { background: %1; color: %2; } QPushButton[kind='filled']:hover { background: %3; }\n")
             .arg(c("primary"), c("on-primary"), color("primary").lighter(dark() ? 108 : 112).name());
    s += QStringLiteral("QPushButton[kind='tonal'] { background: %1; color: %2; }\n")
             .arg(c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral("QPushButton[kind='outlined'] { background: transparent; color: %1; border: 1px solid %2; }\n")
             .arg(c("primary"), c("outline"));
    s += QStringLiteral("QPushButton[kind='outlined']:hover { background: %1; }\n").arg(rgba("primary", 0.08));
    s += QStringLiteral("QPushButton[kind='danger'] { background: %1; color: %2; }\n").arg(c("danger"), c("on-danger"));
    s += QStringLiteral(
        "QPushButton[kind='icon'] { background: transparent; border-radius: 18px; min-width: 36px; max-width: 36px; padding: 0; }\n");
    s += QStringLiteral("QPushButton[kind='icon']:hover { background: %1; }\n").arg(rgba("on-surface", 0.08));
    s += QStringLiteral("QPushButton[kind='icon']:checked { background: %1; }\n").arg(c("secondary-container"));
    s += QStringLiteral("QPushButton:disabled { background: %1; color: %2; }\n").arg(rgba("on-surface", 0.12), rgba("on-surface", 0.38));
    s += QStringLiteral("QPushButton[kind='icon']:disabled { background: transparent; }\n");
    s += QStringLiteral(
             "QPushButton[segment] { background: transparent; color: %1; border: 1px solid %2; border-radius: 0; min-height: 34px; "
             "padding: 0 14px; font-weight: 500; }\n")
             .arg(c("on-surface"), c("outline"));
    s += QStringLiteral(
        "QPushButton[segment='first'] { border-top-left-radius: 17px; border-bottom-left-radius: 17px; border-right: none; }\n");
    s += QStringLiteral("QPushButton[segment='middle'] { border-right: none; }\n");
    s += QStringLiteral("QPushButton[segment='last'] { border-top-right-radius: 17px; border-bottom-right-radius: 17px; }\n");
    s += QStringLiteral("QPushButton[segment]:checked { background: %1; color: %2; font-weight: 600; }\n")
             .arg(c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral("QPushButton[segment]:hover:!checked { background: %1; }\n").arg(rgba("on-surface", 0.08));
    s += QStringLiteral(
             "QLineEdit, QSpinBox, QComboBox, QPlainTextEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; "
             "padding: 6px 10px; min-height: 22px; selection-background-color: %4; selection-color: %5; }\n")
             .arg(c("surface-container-lowest"), c("on-surface"), c("outline"), c("primary"), c("on-primary"));
    s += QStringLiteral("QLineEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus { border: 2px solid %1; }\n")
             .arg(c("primary"));
    s += QStringLiteral(
             "QComboBox::drop-down { border: none; width: 24px; } QComboBox QAbstractItemView { background: %1; color: %2; "
             "selection-background-color: %3; selection-color: %4; border-radius: 8px; }\n")
             .arg(c("surface-container-high"), c("on-surface"), c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral(
             "QCheckBox { spacing: 10px; } QCheckBox::indicator { width: 18px; height: 18px; border-radius: 4px; border: 2px solid %1; "
             "background: transparent; }\n")
             .arg(c("on-surface-variant"));
    const auto checkDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(checkDir);
    const auto checkPath = checkDir + QStringLiteral("/check-") + color("on-primary").name().mid(1) + QStringLiteral(".svg");
    if (!QFile::exists(checkPath)) {
        QFile file(checkPath);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QStringLiteral("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'><path fill='%1' d='M9 16.2 4.8 12l-1.4 "
                                      "1.4L9 19 21 7l-1.4-1.4z'/></svg>")
                           .arg(color("on-primary").name())
                           .toUtf8());
        }
    }
    s += QStringLiteral("QCheckBox::indicator:checked { background: %1; border-color: %1; image: url(%2); }\n")
             .arg(c("primary"), QDir::fromNativeSeparators(checkPath));
    s += QStringLiteral(
             "QSlider::groove:horizontal { height: 4px; background: %1; border-radius: 2px; } QSlider::sub-page:horizontal { background: "
             "%2; border-radius: 2px; }\n")
             .arg(c("surface-container-highest"), c("primary"));
    s += QStringLiteral("QSlider::handle:horizontal { background: %1; width: 18px; height: 18px; margin: -7px 0; border-radius: 9px; }\n")
             .arg(c("primary"));
    s += QStringLiteral(
             "QListWidget, QTableWidget, QTreeWidget { background: transparent; border: none; outline: none; alternate-background-color: "
             "%1; gridline-color: transparent; }\n")
             .arg(rgba("on-surface", 0.03));
    s += QStringLiteral(
             "QListWidget::item, QTableWidget::item { padding: 2px 6px; border-radius: 6px; } QListWidget::item:selected, "
             "QTableWidget::item:selected { background: %1; color: %2; }\n")
             .arg(c("secondary-container"), c("on-secondary-container"));
    s += QStringLiteral("QListWidget::item:hover:!selected, QTableWidget::item:hover:!selected { background: %1; }\n")
             .arg(rgba("on-surface", 0.06));
    s += QStringLiteral("QHeaderView::section { background: transparent; color: %1; border: none; padding: 4px 6px; font-weight: 600; }\n")
             .arg(c("on-surface-variant"));
    s += QStringLiteral("QToolTip { background: %1; color: %2; border: none; border-radius: 6px; padding: 6px 8px; }\n")
             .arg(c("inverse-surface"), c("inverse-on-surface"));
    s += QStringLiteral(
             "QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; } QScrollBar::handle:vertical { background: %1; "
             "border-radius: 3px; min-height: 32px; }\n")
             .arg(rgba("on-surface", 0.28));
    s += QStringLiteral(
             "QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; } QScrollBar::handle:horizontal { background: "
             "%1; border-radius: 3px; min-width: 32px; }\n")
             .arg(rgba("on-surface", 0.28));
    s += QStringLiteral(
        "QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page { background: none; border: none; width: "
        "0; height: 0; }\n");
    s += QStringLiteral(
             "QMenu { background: %1; color: %2; border-radius: 8px; padding: 6px; } QMenu::item { padding: 6px 18px; border-radius: 6px; "
             "} QMenu::item:selected { background: %3; color: %4; }\n")
             .arg(c("surface-container-high"), c("on-surface"), c("secondary-container"), c("on-secondary-container"));
    return s;
}

}  // namespace kit::ui
