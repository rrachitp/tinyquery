#include "Widgets.h"

#include <QFocusEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QVBoxLayout>

#include "Icons.h"
#include "Theme.h"

namespace kit::ui {

QLabel* label(const QString& text, const char* role, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    if (role != nullptr) l->setProperty("role", role);
    l->setTextInteractionFlags(Qt::NoTextInteraction);
    return l;
}

QPushButton* button(const QString& text, const char* icon, const char* kind, QWidget* parent) {
    auto* b = new QPushButton(text, parent);
    if (kind != nullptr) b->setProperty("kind", kind);
    if (icon != nullptr) {
        b->setProperty("iconPath", QString::fromLatin1(icon));
        b->setIconSize(QSize(18, 18));
    }
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QPushButton* iconButton(const char* icon, const QString& tooltip, QWidget* parent) {
    auto* b = button(QString(), icon, "icon", parent);
    b->setToolTip(tooltip);
    b->setAccessibleName(tooltip);
    b->setFixedSize(36, 36);
    return b;
}

void refreshIcons(QWidget* root) {
    auto& theme = ThemeManager::instance();
    for (auto* b : root->findChildren<QPushButton*>()) {
        const auto path = b->property("iconPath").toString();
        if (path.isEmpty()) continue;
        const auto kind = b->property("kind").toString();
        QString role = "on-surface-variant";
        if (kind == "filled")
            role = "on-primary";
        else if (kind == "tonal")
            role = "on-secondary-container";
        else if (kind == "outlined")
            role = "primary";
        else if (kind == "danger")
            role = "on-danger";
        else if (kind.isEmpty())
            role = "on-surface";
        if (b->isCheckable() && b->isChecked()) role = "on-secondary-container";
        b->setIcon(theme.icon(path.toLatin1().constData(), role));
    }
}

QFrame* card(QWidget* parent) {
    auto* f = new QFrame(parent);
    f->setObjectName("card");
    return f;
}

QWidget* cardWithTitle(const QString& title, QWidget* body, QWidget* headerRight, QWidget* parent) {
    auto* f = card(parent);
    auto* layout = new QVBoxLayout(f);
    layout->setContentsMargins(20, 16, 20, 18);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout();
    header->addWidget(label(title, "heading"));
    header->addStretch();
    if (headerRight != nullptr) header->addWidget(headerRight);
    layout->addLayout(header);
    layout->addWidget(body, 1);
    return f;
}

QWidget* emptyState(const char* icon, const QString& title, const QString& hint, QWidget* parent) {
    auto* w = new QWidget(parent);
    auto* layout = new QVBoxLayout(w);
    layout->setAlignment(Qt::AlignCenter);
    layout->setSpacing(8);
    auto* badge = new QLabel(w);
    badge->setFixedSize(64, 64);
    badge->setAlignment(Qt::AlignCenter);
    badge->setProperty("emptyIcon", QString::fromLatin1(icon));
    auto& theme = ThemeManager::instance();
    auto paint = [badge, icon, &theme] {
        QPixmap pm(64 * 2, 64 * 2);
        pm.setDevicePixelRatio(2);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(theme.color("secondary-container"));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(0, 0, 64, 64));
        p.drawPixmap(18, 18, theme.pixmap(icon, theme.color("on-secondary-container"), 28));
        badge->setPixmap(pm);
    };
    paint();
    QObject::connect(&theme, &ThemeManager::changed, badge, paint);
    layout->addWidget(badge, 0, Qt::AlignHCenter);
    auto* t = label(title, "heading", w);
    t->setAlignment(Qt::AlignCenter);
    layout->addWidget(t);
    auto* h = label(hint, "muted", w);
    h->setAlignment(Qt::AlignCenter);
    h->setWordWrap(true);
    h->setFixedWidth(380);
    layout->addWidget(h, 0, Qt::AlignHCenter);
    return w;
}

Segmented::Segmented(const QStringList& labels, int selected, QWidget* parent) : QWidget(parent) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    for (int i = 0; i < labels.size(); ++i) {
        auto* b = new QPushButton(labels[i], this);
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setProperty("segment", labels.size() == 1 ? "last" : (i == 0 ? "first" : (i == labels.size() - 1 ? "last" : "middle")));
        group_.addButton(b, i);
        layout->addWidget(b);
    }
    layout->addStretch();
    group_.setExclusive(true);
    setSelected(selected);
    connect(&group_, &QButtonGroup::idClicked, this, &Segmented::changed);
}

void Segmented::setSelected(int index) {
    if (auto* b = group_.button(index)) b->setChecked(true);
}

int Segmented::selected() const {
    return group_.checkedId();
}

namespace {
constexpr int RailWidth = 88;
constexpr int ItemHeight = 64;
constexpr int Top = 12;
}  // namespace

NavRail::NavRail(std::vector<Entry> entries, QWidget* footer, QWidget* parent) : QWidget(parent), entries_(std::move(entries)) {
    setObjectName("rail");
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(RailWidth);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName("Navigation");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 16);
    layout->addStretch();
    layout->addWidget(footer, 0, Qt::AlignHCenter);
    animation_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        pillY_ = v.toDouble();
        update();
    });
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

QRect NavRail::itemRect(int index) const {
    return {0, Top + index * ItemHeight, RailWidth, ItemHeight};
}

int NavRail::indexAt(QPoint p) const {
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        if (itemRect(i).contains(p)) return i;
    }
    return -1;
}

void NavRail::select(const QString& key) {
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        if (entries_[static_cast<std::size_t>(i)].key != key) continue;
        const double target = itemRect(i).top() + 6;
        current_ = i;
        if (ThemeManager::instance().motion() && isVisible()) {
            animation_.stop();
            animation_.setDuration(250);
            animation_.setStartValue(pillY_);
            animation_.setEndValue(target);
            animation_.start();
        } else {
            pillY_ = target;
        }
        update();
        return;
    }
}

void NavRail::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(theme.color("secondary-container"));
    p.drawRoundedRect(QRectF((RailWidth - 56) / 2.0, pillY_, 56, 32), 16, 16);
    QFont small = font();
    small.setPointSizeF(8.5);
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        const auto& e = entries_[static_cast<std::size_t>(i)];
        const auto r = itemRect(i);
        const bool active = i == current_;
        if (i == hover_ && !active) {
            p.setBrush(theme.color("on-surface").lighter(100));
            p.setOpacity(0.08);
            p.drawRoundedRect(QRectF((RailWidth - 56) / 2.0, r.top() + 6, 56, 32), 16, 16);
            p.setOpacity(1);
        }
        const auto iconColor = active ? theme.color("on-secondary-container") : theme.color("on-surface-variant");
        p.drawPixmap((RailWidth - 22) / 2, r.top() + 11, theme.pixmap(active ? e.activeIcon : e.icon, iconColor, 22));
        small.setWeight(active ? QFont::DemiBold : QFont::Medium);
        p.setFont(small);
        p.setPen(active ? theme.color("on-surface") : theme.color("on-surface-variant"));
        p.drawText(QRect(r.left(), r.top() + 42, r.width(), 18), Qt::AlignHCenter | Qt::AlignTop, e.label);
        p.setPen(Qt::NoPen);
    }
    if (keyboardFocus_ && hasFocus()) {
        p.setPen(QPen(theme.color("primary"), ThemeManager::instance().tokens().effective.boldFocus ? 3 : 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(itemRect(current_).adjusted(10, 4, -10, -4), 12, 12);
    }
}

void NavRail::mousePressEvent(QMouseEvent* event) {
    const int i = indexAt(event->position().toPoint());
    if (i >= 0) emit selected(entries_[static_cast<std::size_t>(i)].key);
}

void NavRail::mouseMoveEvent(QMouseEvent* event) {
    const int i = indexAt(event->position().toPoint());
    if (i != hover_) {
        hover_ = i;
        setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void NavRail::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    hover_ = -1;
    update();
}

void NavRail::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    keyboardFocus_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    update();
}

void NavRail::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    keyboardFocus_ = false;
    update();
}

void NavRail::keyPressEvent(QKeyEvent* event) {
    const int count = static_cast<int>(entries_.size());
    if (event->key() == Qt::Key_Down)
        emit selected(entries_[static_cast<std::size_t>((current_ + 1) % count)].key);
    else if (event->key() == Qt::Key_Up)
        emit selected(entries_[static_cast<std::size_t>((current_ + count - 1) % count)].key);
    else
        QWidget::keyPressEvent(event);
}

Toast::Toast(QWidget* parent) : QWidget(parent), timer_(new QTimer(this)) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    hide();
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &QWidget::hide);
    parent->installEventFilter(this);
}

void Toast::show(const QString& text, Kind kind) {
    text_ = text;
    kind_ = kind;
    setAccessibleName(text);
    reposition();
    raise();
    QWidget::show();
    update();
    timer_->start(3500);
}

bool Toast::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) reposition();
    return QWidget::eventFilter(watched, event);
}

void Toast::reposition() {
    const QFontMetrics fm(font());
    const int w = std::min(parentWidget()->width() - 48, fm.horizontalAdvance(text_) + 72);
    resize(w, 48);
    move((parentWidget()->width() - w) / 2, parentWidget()->height() - 48 - 28);
}

void Toast::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(theme.color("inverse-surface"));
    p.drawRoundedRect(rect(), 10, 10);
    const char* icon = icons::Info;
    if (kind_ == Kind::Success)
        icon = icons::Success;
    else if (kind_ == Kind::Warning)
        icon = icons::Warning;
    else if (kind_ == Kind::Error)
        icon = icons::Error;
    p.drawPixmap(16, 14, theme.pixmap(icon, theme.color("inverse-primary"), 20));
    p.setPen(theme.color("inverse-on-surface"));
    p.drawText(rect().adjusted(48, 0, -16, 0), Qt::AlignVCenter | Qt::AlignLeft,
               fontMetrics().elidedText(text_, Qt::ElideRight, width() - 64));
}

SwatchButton::SwatchButton(QColor color, const QString& name, QWidget* parent) : QPushButton(parent), color_(color) {
    setFixedSize(40, 40);
    setToolTip(name);
    setAccessibleName(name + " accent");
    setCursor(Qt::PointingHandCursor);
    setStyleSheet("QPushButton { background: transparent; border: none; min-height: 0; padding: 0; }");
}

void SwatchButton::setSelectedSwatch(bool selected) {
    selected_ = selected;
    update();
}

void SwatchButton::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (selected_ || hasFocus()) {
        p.setPen(QPen(theme.color("on-surface"), 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QRectF(2, 2, 36, 36));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(color_);
    p.drawEllipse(QRectF(6, 6, 28, 28));
    if (selected_) p.drawPixmap(10, 10, theme.pixmap("M9 16.2 4.8 12l-1.4 1.4L9 19 21 7l-1.4-1.4z", Qt::white, 20));
}

}  // namespace kit::ui
