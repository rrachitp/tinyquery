#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QMainWindow>
#include <QSettings>
#include <QStackedWidget>
#include <functional>
#include <vector>

#include "Widgets.h"
#include "kit/theme/theme.h"

namespace kit::ui {

// Theme preferences stored in QSettings under "theme/".
kit::theme::Prefs loadThemePrefs(QSettings& settings);
void saveThemePrefs(QSettings& settings, const kit::theme::Prefs& prefs);

// Gives the process its own taskbar identity (Windows only; no-op elsewhere).
void setAppUserModelId(const QString& id);

// Paints the native title bar to match the theme (Windows 11 DWM; no-op elsewhere).
void applyTitleBar(QWidget* window);

// A scrollable page with a title, a subtitle and a column of cards.
QWidget* scrollPage(const QString& title, const QString& subtitle, const QList<QWidget*>& cards, int maxWidth = 980);

// Labelled form row: title, control and an optional hint.
QWidget* formRow(const QString& title, QWidget* control, const QString& hint = {});
QWidget* vstack(const QList<QWidget*>& items, int spacing = 16);
QWidget* hstack(const QList<QWidget*>& items, int spacing = 8, bool stretch = true);

// Stat tile: big number with a caption.
class StatTile : public QFrame {
    Q_OBJECT

public:
    StatTile(const QString& caption, const QString& value = QStringLiteral("–"), QWidget* parent = nullptr);
    void setValue(const QString& value, const QString& hint = {});

private:
    QLabel* value_;
    QLabel* hint_;
};

class Shell : public QMainWindow {
    Q_OBJECT

public:
    Shell(const QString& title, QSettings& settings, QWidget* parent = nullptr);

    void addPage(const QString& key, const QString& label, const char* icon, const char* activeIcon, QWidget* page);
    void navigate(const QString& key);
    [[nodiscard]] QString currentPage() const { return current_; }
    [[nodiscard]] QWidget* page(const QString& key) const;
    void toast(const QString& text, Toast::Kind kind = Toast::Kind::Info);
    [[nodiscard]] QString lastToast() const { return lastToast_; }

    [[nodiscard]] kit::theme::Prefs& prefs() { return prefs_; }
    void applyPrefs();  // saves and re-themes the app
    void toggleDark();
    [[nodiscard]] QSettings& settings() { return settings_; }

signals:
    void pageChanged(const QString& key);

protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void buildRail();
    void themeChanged();

    QSettings& settings_;
    kit::theme::Prefs prefs_;
    struct PageInfo {
        QString key;
        QString label;
        const char* icon;
        const char* activeIcon;
        QWidget* widget;
    };
    std::vector<PageInfo> pages_;
    NavRail* rail_ = nullptr;
    QWidget* body_;
    QStackedWidget* stack_;
    QPushButton* themeToggle_;
    Toast* toast_;
    QString current_;
    QString lastToast_;
};

// The Appearance and Accessibility cards used on every app's Settings page.
class AppearanceSettings : public QWidget {
    Q_OBJECT

public:
    explicit AppearanceSettings(Shell* shell, QWidget* parent = nullptr);
    [[nodiscard]] QWidget* appearanceCard() const { return appearance_; }
    [[nodiscard]] QWidget* accessibilityCard() const { return accessibility_; }

private:
    void change(const std::function<void(kit::theme::Prefs&)>& fn);
    void sync();
    void buildPreview();

    Shell* shell_;
    QWidget* appearance_;
    QWidget* accessibility_;
    Segmented* mode_;
    QLabel* modeNote_;
    QList<SwatchButton*> swatches_;
    QLineEdit* hex_;
    QPushButton* pick_;
    QCheckBox* windowsAccent_;
    Segmented* style_;
    QWidget* preview_;
    Segmented* contrast_;
    Segmented* motion_;
    QComboBox* vision_;
    QCheckBox* bold_;
    bool syncing_ = false;
};

}  // namespace kit::ui
