#pragma once

#include <QButtonGroup>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QVariantAnimation>
#include <QWidget>
#include <functional>
#include <vector>

namespace kit::ui {

QLabel* label(const QString& text, const char* role = nullptr, QWidget* parent = nullptr);
QPushButton* button(const QString& text, const char* icon, const char* kind, QWidget* parent = nullptr);
QPushButton* iconButton(const char* icon, const QString& tooltip, QWidget* parent = nullptr);
QFrame* card(QWidget* parent = nullptr);
QWidget* cardWithTitle(const QString& title, QWidget* body, QWidget* headerRight = nullptr, QWidget* parent = nullptr);
QWidget* emptyState(const char* icon, const QString& title, const QString& hint, QWidget* parent = nullptr);
void refreshIcons(QWidget* root);

class Segmented : public QWidget {
    Q_OBJECT

public:
    Segmented(const QStringList& labels, int selected, QWidget* parent = nullptr);
    void setSelected(int index);
    [[nodiscard]] int selected() const;

signals:
    void changed(int index);

private:
    QButtonGroup group_;
};

class NavRail : public QWidget {
    Q_OBJECT

public:
    struct Entry {
        QString key;
        QString label;
        const char* icon;
        const char* activeIcon;
    };

    NavRail(std::vector<Entry> entries, QWidget* footer, QWidget* parent = nullptr);
    void select(const QString& key);

signals:
    void selected(const QString& key);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    [[nodiscard]] int indexAt(QPoint p) const;
    [[nodiscard]] QRect itemRect(int index) const;

    std::vector<Entry> entries_;
    int current_ = 0;
    int hover_ = -1;
    double pillY_ = 0;
    bool keyboardFocus_ = false;
    QVariantAnimation animation_;
};

class Toast : public QWidget {
    Q_OBJECT

public:
    enum class Kind { Info, Success, Warning, Error };
    explicit Toast(QWidget* parent);
    void show(const QString& text, Kind kind = Kind::Info);

protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void reposition();
    QString text_;
    Kind kind_ = Kind::Info;
    QTimer* timer_;
};

class SwatchButton : public QPushButton {
    Q_OBJECT

public:
    SwatchButton(QColor color, const QString& name, QWidget* parent = nullptr);
    void setSelectedSwatch(bool selected);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QColor color_;
    bool selected_ = false;
};

}  // namespace kit::ui
