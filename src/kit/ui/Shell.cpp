#include "Shell.h"

#include <QApplication>
#include <QColorDialog>
#include <QEvent>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>
#include <algorithm>

#include "Icons.h"
#include "Theme.h"

#ifdef Q_OS_WIN
#include <dwmapi.h>
#include <shobjidl.h>
#endif

namespace kit::ui {

using namespace kit::theme;

namespace {
template <typename E>
E clampEnum(int v, E lo, E hi) {
    return static_cast<E>(std::clamp(v, static_cast<int>(lo), static_cast<int>(hi)));
}
}  // namespace

Prefs loadThemePrefs(QSettings& s) {
    Prefs p;
    p.mode = clampEnum(s.value("theme/mode", 0).toInt(), Mode::System, Mode::Dark);
    p.seedSource = clampEnum(s.value("theme/seedSource", 0).toInt(), SeedSource::Preset, SeedSource::WindowsAccent);
    if (const auto seed = parseHex(s.value("theme/seed", "#2563EB").toString().toStdString())) p.seed = *seed;
    p.style = clampEnum(s.value("theme/style", 0).toInt(), Style::Tonal, Style::Monochrome);
    p.contrast = clampEnum(s.value("theme/contrast", 0).toInt(), Contrast::System, Contrast::High);
    p.motion = clampEnum(s.value("theme/motion", 0).toInt(), Motion::System, Motion::None);
    p.boldFocus = s.value("theme/boldFocus", false).toBool();
    p.colorVision = clampEnum(s.value("theme/colorVision", 0).toInt(), ColorVision::Default, ColorVision::Tritan);
    return p;
}

void saveThemePrefs(QSettings& s, const Prefs& p) {
    s.setValue("theme/mode", static_cast<int>(p.mode));
    s.setValue("theme/seedSource", static_cast<int>(p.seedSource));
    s.setValue("theme/seed", QString::fromStdString(toHex(p.seed)));
    s.setValue("theme/style", static_cast<int>(p.style));
    s.setValue("theme/contrast", static_cast<int>(p.contrast));
    s.setValue("theme/motion", static_cast<int>(p.motion));
    s.setValue("theme/boldFocus", p.boldFocus);
    s.setValue("theme/colorVision", static_cast<int>(p.colorVision));
    s.sync();
}

void setAppUserModelId(const QString& id) {
#ifdef Q_OS_WIN
    SetCurrentProcessExplicitAppUserModelID(reinterpret_cast<PCWSTR>(id.utf16()));
#else
    Q_UNUSED(id);
#endif
}

void applyTitleBar(QWidget* window) {
#ifdef Q_OS_WIN
    auto& theme = ThemeManager::instance();
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    const BOOL dark = theme.dark() ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));  // DWMWA_USE_IMMERSIVE_DARK_MODE
    const auto bg = theme.color("surface-container");
    const COLORREF caption = RGB(bg.red(), bg.green(), bg.blue());
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));  // DWMWA_CAPTION_COLOR
    const auto fg = theme.color("on-surface");
    const COLORREF text = RGB(fg.red(), fg.green(), fg.blue());
    DwmSetWindowAttribute(hwnd, 36, &text, sizeof(text));  // DWMWA_TEXT_COLOR
#else
    Q_UNUSED(window);
#endif
}

QWidget* formRow(const QString& title, QWidget* control, const QString& hint) {
    auto* w = new QWidget();
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(6);
    l->addWidget(label(title));
    l->addWidget(control);
    if (!hint.isEmpty()) {
        auto* h = label(hint, "caption");
        h->setWordWrap(true);
        l->addWidget(h);
    }
    return w;
}

QWidget* vstack(const QList<QWidget*>& items, int spacing) {
    auto* w = new QWidget();
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(spacing);
    for (auto* i : items) l->addWidget(i);
    return w;
}

QWidget* hstack(const QList<QWidget*>& items, int spacing, bool stretch) {
    auto* w = new QWidget();
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(spacing);
    for (auto* i : items) l->addWidget(i);
    if (stretch) l->addStretch();
    return w;
}

QWidget* scrollPage(const QString& title, const QString& subtitle, const QList<QWidget*>& cards, int maxWidth) {
    auto* content = new QWidget();
    content->setMaximumWidth(maxWidth);
    auto* cl = new QVBoxLayout(content);
    cl->setContentsMargins(28, 24, 28, 28);
    cl->setSpacing(16);
    cl->addWidget(label(title, "title"));
    if (!subtitle.isEmpty()) {
        auto* s = label(subtitle, "muted");
        s->setWordWrap(true);
        cl->addWidget(s);
    }
    for (auto* c : cards) cl->addWidget(c);
    cl->addStretch();
    auto* holder = new QWidget();
    holder->setObjectName("page");
    auto* hl = new QHBoxLayout(holder);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->addWidget(content);
    hl->addStretch();
    auto* scroll = new QScrollArea();
    scroll->setWidget(holder);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget();
    page->setObjectName("page");
    auto* root = new QVBoxLayout(page);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(scroll);
    return page;
}

StatTile::StatTile(const QString& caption, const QString& value, QWidget* parent) : QFrame(parent) {
    setObjectName("card");
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(16, 12, 16, 12);
    l->setSpacing(2);
    l->addWidget(label(caption, "caption"));
    value_ = label(value, "stat");
    l->addWidget(value_);
    hint_ = label(QString(), "caption");
    hint_->setVisible(false);
    l->addWidget(hint_);
    setMinimumWidth(140);
}

void StatTile::setValue(const QString& value, const QString& hint) {
    value_->setText(value);
    hint_->setText(hint);
    hint_->setVisible(!hint.isEmpty());
}

Shell::Shell(const QString& title, QSettings& settings, QWidget* parent) : QMainWindow(parent), settings_(settings) {
    setWindowTitle(title);
    prefs_ = loadThemePrefs(settings_);
    ThemeManager::instance().apply(prefs_);
    body_ = new QWidget(this);
    body_->setObjectName("page");
    stack_ = new QStackedWidget(body_);
    themeToggle_ = iconButton(icons::Moon, tr("Switch light/dark (Ctrl+T)"));
    connect(themeToggle_, &QPushButton::clicked, this, &Shell::toggleDark);
    setCentralWidget(body_);
    toast_ = new Toast(body_);
    auto* toggle = new QShortcut(QKeySequence(QStringLiteral("Ctrl+T")), this);
    connect(toggle, &QShortcut::activated, this, &Shell::toggleDark);
    for (int i = 1; i <= 9; ++i) {
        auto* sc = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(i)), this);
        connect(sc, &QShortcut::activated, this, [this, i] {
            if (static_cast<std::size_t>(i) <= pages_.size()) navigate(pages_[static_cast<std::size_t>(i - 1)].key);
        });
    }
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &Shell::themeChanged);
    resize(1320, 860);
    setMinimumSize(980, 640);
}

void Shell::buildRail() {
    std::vector<NavRail::Entry> entries;
    for (const auto& p : pages_) entries.push_back({p.key, p.label, p.icon, p.activeIcon});
    if (rail_ != nullptr) {
        themeToggle_->setParent(nullptr);
        delete rail_;
    }
    rail_ = new NavRail(entries, themeToggle_, body_);
    connect(rail_, &NavRail::selected, this, &Shell::navigate);
    delete body_->layout();
    auto* layout = new QHBoxLayout(body_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(rail_);
    layout->addWidget(stack_, 1);
    if (!current_.isEmpty()) rail_->select(current_);
}

void Shell::addPage(const QString& key, const QString& label, const char* icon, const char* activeIcon, QWidget* page) {
    pages_.push_back({key, label, icon, activeIcon, page});
    stack_->addWidget(page);
    buildRail();
    if (current_.isEmpty()) navigate(key);
    refreshIcons(this);
}

QWidget* Shell::page(const QString& key) const {
    for (const auto& p : pages_)
        if (p.key == key) return p.widget;
    return nullptr;
}

void Shell::navigate(const QString& key) {
    for (const auto& p : pages_) {
        if (p.key != key) continue;
        current_ = key;
        stack_->setCurrentWidget(p.widget);
        rail_->select(key);
        emit pageChanged(key);
        return;
    }
}

void Shell::toast(const QString& text, Toast::Kind kind) {
    lastToast_ = text;
    toast_->show(text, kind);
}

void Shell::applyPrefs() {
    saveThemePrefs(settings_, prefs_);
    ThemeManager::instance().apply(prefs_);
}

void Shell::toggleDark() {
    prefs_.mode = ThemeManager::instance().dark() ? Mode::Light : Mode::Dark;
    applyPrefs();
}

void Shell::themeChanged() {
    const bool dark = ThemeManager::instance().dark();
    themeToggle_->setProperty("iconPath", QString::fromLatin1(dark ? icons::Sun : icons::Moon));
    refreshIcons(this);
    if (isVisible()) applyTitleBar(this);
}

void Shell::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    themeChanged();
}

void Shell::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::ThemeChange) {
        // Windows switched light/dark or accent: re-read the OS signals once the event settles.
        static bool busy = false;
        if (!busy && event->type() == QEvent::ThemeChange) {
            busy = true;
            ThemeManager::instance().refreshOs();
            busy = false;
        }
    }
}

AppearanceSettings::AppearanceSettings(Shell* shell, QWidget* parent) : QWidget(parent), shell_(shell) {
    hide();
    const auto& t = shell->prefs();
    mode_ = new Segmented({tr("Light"), tr("Dark"), tr("System")}, t.mode == Mode::Light ? 0 : t.mode == Mode::Dark ? 1 : 2);
    modeNote_ = label(QString(), "caption");
    auto* swatchRow = new QWidget();
    auto* swatchLayout = new QHBoxLayout(swatchRow);
    swatchLayout->setContentsMargins(0, 0, 0, 0);
    swatchLayout->setSpacing(2);
    for (const auto& preset : presets()) {
        auto* swatch = new SwatchButton(ThemeManager::toColor(preset.argb), QString::fromLatin1(preset.name));
        swatches_ << swatch;
        swatchLayout->addWidget(swatch);
        const auto argb = preset.argb;
        connect(swatch, &QPushButton::clicked, this, [this, argb] {
            change([argb](Prefs& p) {
                p.seed = argb;
                p.seedSource = SeedSource::Preset;
            });
        });
    }
    swatchLayout->addStretch();
    swatchRow->setFixedHeight(44);
    hex_ = new QLineEdit();
    hex_->setPlaceholderText(QStringLiteral("#2563EB"));
    hex_->setMaximumWidth(130);
    hex_->setAccessibleName(tr("Custom colour as hex"));
    pick_ = button(tr("Custom…"), icons::Color, "outlined");
    windowsAccent_ = new QCheckBox(tr("Use my Windows accent colour"));
    auto* customRow = hstack({pick_, hex_, windowsAccent_}, 12);
    customRow->setMinimumHeight(44);
    style_ =
        new Segmented({tr("Tonal"), tr("Vibrant"), tr("Muted"), tr("Expressive"), tr("Faithful"), tr("Mono")}, static_cast<int>(t.style));
    preview_ = new QWidget();
    new QHBoxLayout(preview_);
    preview_->layout()->setContentsMargins(0, 0, 0, 0);
    appearance_ = cardWithTitle(
        tr("Appearance"),
        vstack({formRow(tr("Theme"), vstack({mode_, modeNote_}, 6)), formRow(tr("Accent colour"), vstack({swatchRow, customRow}, 6)),
                formRow(tr("Palette style"), style_, tr("Every colour is generated from your accent with Material You's colour science.")),
                formRow(tr("Generated palette"), preview_)},
               18));

    contrast_ = new Segmented({tr("System"), tr("Standard"), tr("Medium"), tr("High")}, static_cast<int>(t.contrast));
    motion_ = new Segmented({tr("System"), tr("Full"), tr("Reduced"), tr("Off")}, static_cast<int>(t.motion));
    vision_ = new QComboBox();
    vision_->addItems({tr("Default colours"), tr("Red-weak (protan)"), tr("Green-weak (deutan)"), tr("Blue-weak (tritan)")});
    vision_->setCurrentIndex(static_cast<int>(t.colorVision));
    vision_->setMaximumWidth(260);
    bold_ = new QCheckBox(tr("Bold focus ring"));
    accessibility_ = cardWithTitle(
        tr("Accessibility"),
        vstack({formRow(tr("Contrast"), contrast_, tr("System follows Windows high-contrast settings.")),
                formRow(tr("Motion"), motion_, tr("System follows Windows animation settings.")),
                formRow(tr("Colour vision"), vision_, tr("Changes status and chart colours. Statuses also always show a word.")), bold_},
               18));

    connect(mode_, &Segmented::changed, this, [this](int i) {
        change([i](Prefs& p) { p.mode = i == 0 ? Mode::Light : i == 1 ? Mode::Dark : Mode::System; });
    });
    connect(style_, &Segmented::changed, this, [this](int i) { change([i](Prefs& p) { p.style = static_cast<Style>(i); }); });
    connect(contrast_, &Segmented::changed, this, [this](int i) { change([i](Prefs& p) { p.contrast = static_cast<Contrast>(i); }); });
    connect(motion_, &Segmented::changed, this, [this](int i) { change([i](Prefs& p) { p.motion = static_cast<Motion>(i); }); });
    connect(vision_, &QComboBox::currentIndexChanged, this,
            [this](int i) { change([i](Prefs& p) { p.colorVision = static_cast<ColorVision>(std::max(0, i)); }); });
    connect(bold_, &QCheckBox::toggled, this, [this](bool on) { change([on](Prefs& p) { p.boldFocus = on; }); });
    connect(windowsAccent_, &QCheckBox::toggled, this,
            [this](bool on) { change([on](Prefs& p) { p.seedSource = on ? SeedSource::WindowsAccent : SeedSource::Preset; }); });
    connect(pick_, &QPushButton::clicked, this, [this] {
        const auto chosen = QColorDialog::getColor(ThemeManager::instance().color("primary"), this, tr("Custom accent colour"));
        if (!chosen.isValid()) return;
        const auto argb = 0xFF000000U | static_cast<kit::mcu::Argb>(chosen.rgb() & 0xFFFFFFU);
        change([argb](Prefs& p) {
            p.seed = argb;
            p.seedSource = SeedSource::Custom;
        });
    });
    connect(hex_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (QString(text).remove('#').trimmed().size() != 6) return;
        if (const auto argb = parseHex(text.toStdString())) {
            change([argb](Prefs& p) {
                p.seed = *argb;
                p.seedSource = SeedSource::Custom;
            });
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &AppearanceSettings::sync);
    sync();
}

void AppearanceSettings::change(const std::function<void(Prefs&)>& fn) {
    if (syncing_) return;
    fn(shell_->prefs());
    shell_->applyPrefs();
}

void AppearanceSettings::buildPreview() {
    auto* layout = preview_->layout();
    while (auto* item = layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    auto& theme = ThemeManager::instance();
    const QList<std::pair<QString, std::pair<QString, QString>>> roles = {
        {tr("Primary"), {"primary", "on-primary"}},
        {tr("Container"), {"primary-container", "on-primary-container"}},
        {tr("Secondary"), {"secondary-container", "on-secondary-container"}},
        {tr("Tertiary"), {"tertiary-container", "on-tertiary-container"}},
        {tr("Surface"), {"surface-container-highest", "on-surface"}},
        {tr("Error"), {"danger", "on-danger"}},
        {tr("Success"), {"success", "on-success"}}};
    for (const auto& [name, pair] : roles) {
        auto* chip = new QLabel(name);
        chip->setAlignment(Qt::AlignCenter);
        chip->setFixedSize(92, 40);
        chip->setStyleSheet(QStringLiteral("background:%1;color:%2;border-radius:10px;font-size:9pt;")
                                .arg(theme.color(pair.first).name(), theme.color(pair.second).name()));
        layout->addWidget(chip);
    }
    for (int i = 0; i < 4; ++i) {
        auto* dot = new QLabel();
        dot->setFixedSize(16, 40);
        dot->setStyleSheet(QStringLiteral("background:%1;border-radius:8px;").arg(theme.color(QStringLiteral("series%1").arg(i)).name()));
        dot->setToolTip(tr("Chart series %1").arg(i + 1));
        layout->addWidget(dot);
    }
    static_cast<QHBoxLayout*>(layout)->addStretch();
}

void AppearanceSettings::sync() {
    syncing_ = true;
    const auto& t = shell_->prefs();
    auto& theme = ThemeManager::instance();
    mode_->setSelected(t.mode == Mode::Light ? 0 : t.mode == Mode::Dark ? 1 : 2);
    modeNote_->setText(tr("Following your system: %1.").arg(theme.dark() ? tr("dark") : tr("light")));
    modeNote_->setVisible(t.mode == Mode::System);
    for (int i = 0; i < swatches_.size(); ++i)
        swatches_[i]->setSelectedSwatch(t.seedSource == SeedSource::Preset && presets()[static_cast<std::size_t>(i)].argb == t.seed);
    if (!hex_->hasFocus()) hex_->setText(t.seedSource == SeedSource::Custom ? QString::fromStdString(toHex(t.seed)) : QString());
    windowsAccent_->setEnabled(theme.os().accent.has_value());
    windowsAccent_->setToolTip(theme.os().accent ? QString() : tr("No system accent colour is available."));
    windowsAccent_->setChecked(t.seedSource == SeedSource::WindowsAccent);
    style_->setSelected(static_cast<int>(t.style));
    contrast_->setSelected(static_cast<int>(t.contrast));
    motion_->setSelected(static_cast<int>(t.motion));
    vision_->setCurrentIndex(static_cast<int>(t.colorVision));
    bold_->setChecked(t.boldFocus);
    buildPreview();
    refreshIcons(appearance_);
    syncing_ = false;
}

}  // namespace kit::ui
