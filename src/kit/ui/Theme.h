#pragma once

#include <QColor>
#include <QIcon>
#include <QObject>
#include <QString>

#include "kit/theme/theme.h"

namespace kit::ui {

class ThemeManager : public QObject {
    Q_OBJECT

public:
    static ThemeManager& instance();

    void apply(const kit::theme::Prefs& prefs);
    void refreshOs();
    [[nodiscard]] const kit::theme::Tokens& tokens() const { return tokens_; }
    [[nodiscard]] const kit::theme::OsSignals& os() const { return os_; }
    [[nodiscard]] QColor color(const QString& role) const;
    [[nodiscard]] static QColor toColor(kit::mcu::Argb argb) { return QColor::fromRgb(argb); }
    [[nodiscard]] QIcon icon(const char* path, const QString& role = QStringLiteral("on-surface-variant")) const;
    [[nodiscard]] QPixmap pixmap(const char* path, const QColor& color, int size) const;
    [[nodiscard]] bool dark() const { return tokens_.effective.dark; }
    [[nodiscard]] bool motion() const { return tokens_.effective.motion; }
    [[nodiscard]] QString fontFamily() const;

signals:
    void changed();

private:
    ThemeManager() = default;
    [[nodiscard]] QString styleSheet() const;
    static kit::theme::OsSignals readOs();

    kit::theme::Prefs prefs_;
    kit::theme::OsSignals os_;
    kit::theme::Tokens tokens_;
};

}  // namespace kit::ui
