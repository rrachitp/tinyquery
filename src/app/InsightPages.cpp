#include <QHBoxLayout>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "MainWindow.h"
#include "Pages.h"
#include "kit/ui/Icons.h"
#include "kit/ui/Theme.h"

namespace tqapp {

using kit::ui::ThemeManager;
using namespace kit::icons;

namespace {
constexpr double kBoxW = 250;
constexpr double kBoxH = 78;
constexpr double kGapX = 22;
constexpr double kGapY = 30;

QString rowsText(double v) {
    if (v >= 1e6) return QString::number(v / 1e6, 'f', 1) + "M";
    if (v >= 1e4) return QString::number(v / 1e3, 'f', 1) + "k";
    return QString::number(std::llround(v));
}

QString stripeRole(const std::string& op) {
    if (op == "SCAN") return QStringLiteral("series2");
    if (op == "SEARCH") return QStringLiteral("success");
    if (op.find("JOIN") != std::string::npos || op == "NESTED LOOP") return QStringLiteral("primary");
    if (op.find("AGGREGATE") != std::string::npos || op == "SORT" || op == "DISTINCT") return QStringLiteral("tertiary");
    return QStringLiteral("outline");
}
}  // namespace

PlanView::PlanView(QWidget* parent) : QWidget(parent) {
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

double PlanView::layout(const tq::PlanNode& n, double x, double y, int parent) {
    const int idx = static_cast<int>(boxes_.size());
    boxes_.push_back({QRectF(), &n, parent});
    double used = 0;
    for (const auto& c : n.children) used += layout(c, x + used, y + kBoxH + kGapY, idx);
    const double w = std::max(used, kBoxW + kGapX);
    const double cx = x + w / 2;
    boxes_[static_cast<std::size_t>(idx)].rect = QRectF(cx - kBoxW / 2, y, kBoxW, kBoxH);
    return w;
}

void PlanView::setPlan(const tq::PlanNode& plan, bool analyzed) {
    plan_ = plan;
    analyzed_ = analyzed;
    hasPlan_ = true;
    boxes_.clear();
    const double w = layout(plan_, 12, 12, -1);
    double h = 0;
    for (const auto& b : boxes_) h = std::max(h, b.rect.bottom());
    size_ = QSize(static_cast<int>(w + 24), static_cast<int>(h + 24));
    scale_ = 1;
    setFixedSize(scaledSize());
    update();
}

void PlanView::fitTo(const QSize& available) {
    if (!hasPlan_) return;
    const double sx = static_cast<double>(available.width()) / size_.width();
    const double sy = static_cast<double>(available.height()) / size_.height();
    scale_ = std::clamp(std::min(sx, sy), 0.55, 1.0);
    setFixedSize(scaledSize());
    update();
}

void PlanView::paintEvent(QPaintEvent*) {
    if (!hasPlan_) return;
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale_, scale_);
    p.setPen(QPen(theme.color("outline"), 1.4));
    for (const auto& b : boxes_) {
        if (b.parent < 0) continue;
        const auto& parent = boxes_[static_cast<std::size_t>(b.parent)].rect;
        QPainterPath path(QPointF(b.rect.center().x(), b.rect.top()));
        const QPointF end(parent.center().x(), parent.bottom());
        path.cubicTo(QPointF(b.rect.center().x(), b.rect.top() - kGapY / 2), QPointF(end.x(), end.y() + kGapY / 2), end);
        p.drawPath(path);
    }
    QFont title = font();
    title.setWeight(QFont::DemiBold);
    QFont small = font();
    small.setPointSizeF(8.5);
    for (const auto& b : boxes_) {
        const auto& n = *b.node;
        p.setPen(QPen(theme.color("outline-variant"), 1));
        p.setBrush(theme.color("surface-container-high"));
        p.drawRoundedRect(b.rect, 12, 12);
        p.setPen(Qt::NoPen);
        p.setBrush(theme.color(stripeRole(n.op)));
        p.drawRoundedRect(QRectF(b.rect.left() + 6, b.rect.top() + 10, 4, b.rect.height() - 20), 2, 2);
        p.setFont(title);
        p.setPen(theme.color("on-surface"));
        p.drawText(b.rect.adjusted(18, 8, -10, 0), Qt::AlignLeft | Qt::AlignTop, QString::fromStdString(n.op));
        p.setFont(small);
        p.setPen(theme.color("on-surface-variant"));
        const auto detail = QFontMetrics(small).elidedText(QString::fromStdString(n.detail), Qt::ElideRight, static_cast<int>(kBoxW - 30));
        p.drawText(b.rect.adjusted(18, 30, -10, 0), Qt::AlignLeft | Qt::AlignTop, detail);
        QString rows = tr("est %1 rows").arg(rowsText(n.estRows));
        bool off = false;
        if (analyzed_) {
            const double actual = static_cast<double>(n.rows);
            rows += tr("  ·  actual %1").arg(rowsText(actual));
            if (n.loops > 1) rows += tr(" (%1 loops)").arg(n.loops);
            const double ratio = (actual + 1) / (n.estRows * static_cast<double>(std::max<std::uint64_t>(1, n.loops)) + 1);
            off = ratio > 10 || ratio < 0.1;
        }
        p.setPen(off ? theme.color("warning") : theme.color("on-surface-variant"));
        p.drawText(b.rect.adjusted(18, 50, -10, 0), Qt::AlignLeft | Qt::AlignTop, rows);
        if (analyzed_) {
            p.setPen(theme.color("on-surface-variant"));
            p.drawText(b.rect.adjusted(18, 50, -10, -8), Qt::AlignRight | Qt::AlignBottom, QStringLiteral("%1 ms").arg(n.ms, 0, 'f', 2));
        }
    }
}

PlanPage::PlanPage(MainWindow*) {
    setObjectName("page");
    view_ = new PlanView();
    auto* scroll = new QScrollArea();
    scroll_ = scroll;
    scroll->setWidget(view_);
    scroll->setWidgetResizable(false);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    text_ = new QPlainTextEdit();
    text_->setReadOnly(true);
    text_->setProperty("role", "mono");
    text_->setMaximumHeight(120);
    sql_ = kit::ui::label(QString(), "caption");
    sql_->setWordWrap(true);
    hint_ = kit::ui::label(QString(), "muted");
    hint_->setWordWrap(true);
    empty_ = kit::ui::emptyState(
        Flowchart, tr("No plan yet"),
        tr("Run a SELECT on the Query page. Use Explain analyze to compare the optimizer's estimates with real row counts."));
    content_ = new QWidget();
    auto* cl = new QVBoxLayout(content_);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->setSpacing(12);
    auto* treeCard = kit::ui::cardWithTitle(tr("Query plan"), scroll);
    cl->addWidget(treeCard, 1);
    cl->addWidget(kit::ui::cardWithTitle(tr("As text"), text_));
    content_->hide();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 24);
    root->setSpacing(10);
    root->addWidget(kit::ui::label(tr("Plan"), "title"));
    root->addWidget(hint_);
    root->addWidget(sql_);
    root->addWidget(empty_, 1);
    root->addWidget(content_, 1);
    hint_->setText(
        tr("Rows flow from the bottom to the top. Green = index search, orange = full scan, blue = join. Estimates far from the actual "
           "count are shown in the warning colour."));
}

void PlanPage::setPlan(const tq::PlanNode& plan, bool analyzed, const QString& sql) {
    view_->setPlan(plan, analyzed);
    view_->fitTo(scroll_->viewport()->size() - QSize(4, 4));
    text_->setPlainText(QString::fromStdString(plan.text(analyzed)));
    sql_->setText(sql.simplified().left(300));
    empty_->hide();
    content_->show();
}

void PlanPage::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    view_->fitTo(scroll_->viewport()->size() - QSize(4, 4));
}

// ---------------------------------------------------------------------------------------------

SchemaPage::SchemaPage(MainWindow* window) : window_(window) {
    setObjectName("page");
    tree_ = new QTreeWidget();
    tree_->setHeaderLabels({tr("Name"), tr("Kind"), tr("Entries")});
    tree_->setRootIsDecorated(true);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    tree_->header()->setStretchLastSection(false);
    title_ = kit::ui::label(tr("Select a table"), "heading");
    sql_ = new QPlainTextEdit();
    sql_->setReadOnly(true);
    sql_->setProperty("role", "mono");
    sql_->setMaximumHeight(110);
    entries_ = new kit::ui::StatTile(tr("Entries"));
    depth_ = new kit::ui::StatTile(tr("B+tree depth"));
    pages_ = new kit::ui::StatTile(tr("Pages (leaf / interior / overflow)"));
    fill_ = new kit::ui::StatTile(tr("Leaf fill"));
    preview_ = new QTableWidget();
    preview_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    preview_->setAlternatingRowColors(true);
    preview_->verticalHeader()->setDefaultSectionSize(24);
    auto* refreshButton = kit::ui::button(tr("Refresh"), ArrowSync, "text");
    auto* analyze = kit::ui::button(tr("Analyze"), DataBar, "tonal");
    analyze->setToolTip(tr("Collect statistics so the planner can estimate rows better"));

    auto* left = kit::ui::cardWithTitle(tr("Objects"), tree_, refreshButton);
    left->setFixedWidth(400);
    auto* detail = kit::ui::card();
    auto* dl = new QVBoxLayout(detail);
    dl->setContentsMargins(20, 16, 20, 16);
    dl->setSpacing(12);
    dl->addWidget(kit::ui::hstack({title_, analyze}, 12));
    dl->addWidget(kit::ui::hstack({entries_, depth_, pages_, fill_}, 10, false));
    dl->addWidget(sql_);
    dl->addWidget(kit::ui::label(tr("First 100 rows"), "caption"));
    dl->addWidget(preview_, 1);

    auto* row = new QHBoxLayout();
    row->setSpacing(16);
    row->addWidget(left);
    row->addWidget(detail, 1);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 24, 28, 24);
    root->setSpacing(14);
    root->addWidget(kit::ui::label(tr("Schema"), "title"));
    root->addLayout(row, 1);
    connect(refreshButton, &QPushButton::clicked, this, &SchemaPage::refresh);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr) showItem(item->text(0));
    });
    connect(analyze, &QPushButton::clicked, this, [this] {
        if (window_->db() == nullptr || window_->busy()) return;
        try {
            const auto r = window_->db()->execute("ANALYZE");
            window_->toast(QString::fromStdString(r.message), kit::ui::Toast::Kind::Success);
            refresh();
        } catch (const std::exception& e) {
            window_->toast(QString::fromUtf8(e.what()), kit::ui::Toast::Kind::Error);
        }
    });
}

void SchemaPage::refresh() {
    if (window_->db() == nullptr || window_->busy()) return;
    const auto current = tree_->currentItem() != nullptr ? tree_->currentItem()->text(0) : QString();
    try {
        items_ = window_->db()->schema(true);
    } catch (const std::exception& e) {
        window_->toast(QString::fromUtf8(e.what()), kit::ui::Toast::Kind::Error);
        return;
    }
    tree_->clear();
    std::map<std::string, QTreeWidgetItem*> tables;
    QTreeWidgetItem* select = nullptr;
    for (const auto& s : items_) {
        if (s.kind == "index") continue;
        auto* item = new QTreeWidgetItem({QString::fromStdString(s.name), QString::fromStdString(s.kind),
                                          s.kind == "view" ? QStringLiteral("–") : QLocale().toString(static_cast<qulonglong>(s.entries))});
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        tree_->addTopLevelItem(item);
        tables[s.name] = item;
        if (QString::fromStdString(s.name) == current || select == nullptr) select = item;
    }
    for (const auto& s : items_) {
        if (s.kind != "index") continue;
        auto it = tables.find(s.table);
        if (it == tables.end()) continue;
        auto* item = new QTreeWidgetItem(
            it->second, {QString::fromStdString(s.name), tr("index"), QLocale().toString(static_cast<qulonglong>(s.entries))});
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        if (QString::fromStdString(s.name) == current) select = item;
    }
    tree_->expandAll();
    if (select != nullptr) tree_->setCurrentItem(select);
}

void SchemaPage::showItem(const QString& name) {
    for (const auto& s : items_) {
        if (QString::fromStdString(s.name) != name) continue;
        title_->setText(name + QStringLiteral(" · ") + QString::fromStdString(s.kind));
        sql_->setPlainText(QString::fromStdString(s.sql));
        const bool tree = s.kind != "view";
        entries_->setValue(tree ? QLocale().toString(static_cast<qulonglong>(s.entries)) : QStringLiteral("–"));
        depth_->setValue(tree ? QString::number(s.tree.depth) : QStringLiteral("–"));
        pages_->setValue(tree ? QStringLiteral("%1 / %2 / %3").arg(s.tree.leaves).arg(s.tree.interior).arg(s.tree.overflow)
                              : QStringLiteral("–"));
        fill_->setValue(tree ? QStringLiteral("%1%").arg(std::lround(s.tree.leafFill() * 100)) : QStringLiteral("–"));
        if (s.kind == "index") {
            preview_->clear();
            preview_->setRowCount(0);
            preview_->setColumnCount(0);
            return;
        }
        try {
            const auto r = window_->db()->execute("SELECT * FROM \"" + s.name + "\" LIMIT 100");
            fillTable(preview_, r.columns, r.rows);
        } catch (const std::exception& e) {
            preview_->clear();
            window_->toast(QString::fromUtf8(e.what()), kit::ui::Toast::Kind::Error);
        }
        return;
    }
}

// ---------------------------------------------------------------------------------------------

namespace {
constexpr int kCell = 11;
constexpr int kStep = 13;
}  // namespace

PageMap::PageMap(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Preferred);
    sp.setHeightForWidth(true);
    setSizePolicy(sp);
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

void PageMap::setPages(std::vector<tq::PageInfo> pages, std::vector<std::uint32_t> walPages) {
    pages_ = std::move(pages);
    inWal_.assign(pages_.size(), false);
    for (auto p : walPages)
        if (p >= 1 && p <= pages_.size()) inWal_[p - 1] = true;
    owners_.clear();
    for (const auto& p : pages_) {
        const auto o = QString::fromStdString(p.owner);
        if (!o.isEmpty() && o != "free" && o != "header" && o != "schema" && std::find(owners_.begin(), owners_.end(), o) == owners_.end())
            owners_.push_back(o);
    }
    updateGeometry();
    update();
}

int PageMap::heightForWidth(int w) const {
    const int perRow = std::max(1, (w - 4) / kStep);
    const int rows = (static_cast<int>(pages_.size()) + perRow - 1) / perRow;
    return std::max(60, rows * kStep + 8);
}

QSize PageMap::sizeHint() const {
    return {600, heightForWidth(600)};
}

int PageMap::colorIndex(const QString& owner) const {
    const auto it = std::find(owners_.begin(), owners_.end(), owner);
    return it == owners_.end() ? 0 : static_cast<int>(it - owners_.begin()) % 4;
}

QColor PageMap::colorFor(const tq::PageInfo& p) const {
    auto& theme = ThemeManager::instance();
    if (p.owner == "free" || p.owner.empty()) return theme.color("surface-container-highest");
    if (p.owner == "header") return theme.color("outline");
    if (p.owner == "schema") return theme.color("inverse-surface");
    if (p.type == tq::PageType::Overflow) return theme.color("warning");
    const auto idx = static_cast<int>(std::find(owners_.begin(), owners_.end(), QString::fromStdString(p.owner)) - owners_.begin());
    QColor c = theme.color(QStringLiteral("series%1").arg(idx % 4));
    if (p.type == tq::PageType::IndexLeaf || p.type == tq::PageType::IndexInterior) c = c.darker(135);
    // Emptier pages are drawn lighter.
    const QColor bg = theme.color("surface-container-low");
    const double f = 0.35 + 0.65 * std::clamp(p.fill, 0.0, 1.0);
    return QColor::fromRgbF(static_cast<float>(bg.redF() + (c.redF() - bg.redF()) * f),
                            static_cast<float>(bg.greenF() + (c.greenF() - bg.greenF()) * f),
                            static_cast<float>(bg.blueF() + (c.blueF() - bg.blueF()) * f));
}

void PageMap::paintEvent(QPaintEvent*) {
    auto& theme = ThemeManager::instance();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int perRow = std::max(1, (width() - 4) / kStep);
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        const int x = 2 + static_cast<int>(i % static_cast<std::size_t>(perRow)) * kStep;
        const int y = 2 + static_cast<int>(i / static_cast<std::size_t>(perRow)) * kStep;
        p.setPen(Qt::NoPen);
        p.setBrush(colorFor(pages_[i]));
        p.drawRoundedRect(QRectF(x, y, kCell, kCell), 2.5, 2.5);
        if (inWal_[i]) {
            p.setPen(QPen(theme.color("on-surface"), 1.4));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(x + 0.7, y + 0.7, kCell - 1.4, kCell - 1.4), 2.5, 2.5);
        }
    }
}

void PageMap::mouseMoveEvent(QMouseEvent* event) {
    const int perRow = std::max(1, (width() - 4) / kStep);
    const int col = (static_cast<int>(event->position().x()) - 2) / kStep;
    const int row = (static_cast<int>(event->position().y()) - 2) / kStep;
    const auto i = static_cast<std::size_t>(row * perRow + col);
    if (col < 0 || col >= perRow || row < 0 || i >= pages_.size()) {
        QToolTip::hideText();
        return;
    }
    const auto& pg = pages_[i];
    static const char* names[] = {"", "table leaf", "table interior", "index leaf", "index interior"};
    QString type = pg.owner == "free"                  ? tr("free page")
                   : pg.owner == "header"              ? tr("database header")
                   : pg.type == tq::PageType::Overflow ? tr("overflow")
                                                       : QString::fromLatin1(names[std::min<int>(static_cast<int>(pg.type), 4)]);
    QToolTip::showText(event->globalPosition().toPoint(),
                       tr("Page %1 · %2 · %3\n%4% used%5")
                           .arg(i + 1)
                           .arg(QString::fromStdString(pg.owner), type)
                           .arg(std::lround(pg.fill * 100))
                           .arg(inWal_[i] ? tr(" · newest version is in the WAL") : QString()),
                       this);
}

StoragePage::StoragePage(MainWindow* window) : window_(window) {
    pages_ = new kit::ui::StatTile(tr("Database pages"));
    free_ = new kit::ui::StatTile(tr("Free pages"));
    wal_ = new kit::ui::StatTile(tr("WAL frames"));
    hit_ = new kit::ui::StatTile(tr("Page cache hit rate"));
    commits_ = new kit::ui::StatTile(tr("Commits (session)"));
    checkpoints_ = new kit::ui::StatTile(tr("Checkpoints"));
    map_ = new PageMap();
    trees_ = new kit::ui::BarChart();
    legend_ = kit::ui::label(QString(), "caption");
    legend_->setWordWrap(true);
    auto* refreshButton = kit::ui::button(tr("Refresh"), ArrowSync, "text");
    auto* checkpoint = kit::ui::button(tr("Checkpoint now"), Save, "tonal");
    checkpoint->setToolTip(tr("Copy committed pages from the write-ahead log into the database file"));
    auto* tiles = kit::ui::hstack({pages_, free_, wal_, hit_, commits_, checkpoints_}, 10, false);
    auto* page = kit::ui::scrollPage(
        tr("Storage"),
        tr("Every 4 KiB page of the database file. Tables and their indexes get their own colour (indexes darker); "
           "lighter cells are emptier. Outlined cells have a newer version in the write-ahead log that readers see "
           "until the next checkpoint."),
        {tiles, kit::ui::cardWithTitle(tr("Page map"), kit::ui::vstack({map_, legend_}, 8), kit::ui::hstack({refreshButton, checkpoint})),
         kit::ui::cardWithTitle(tr("Pages per b-tree"), trees_)},
        1200);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(page);
    connect(refreshButton, &QPushButton::clicked, this, &StoragePage::refresh);
    connect(checkpoint, &QPushButton::clicked, this, [this] {
        if (window_->db() == nullptr || window_->busy()) return;
        try {
            const auto r = window_->db()->execute("CHECKPOINT");
            window_->toast(QString::fromStdString(r.message), kit::ui::Toast::Kind::Success);
        } catch (const std::exception& e) {
            window_->toast(QString::fromUtf8(e.what()), kit::ui::Toast::Kind::Error);
        }
        refresh();
    });
}

void StoragePage::refresh() {
    auto* db = window_->db();
    if (db == nullptr || window_->busy()) return;
    try {
        auto pages = db->pageMap();
        const auto st = db->storage().stats();
        std::size_t freePages = 0;
        std::map<std::string, int> perOwner;
        for (const auto& p : pages) {
            if (p.owner == "free")
                ++freePages;
            else if (p.owner != "header")
                perOwner[p.owner]++;
        }
        pages_->setValue(QLocale().toString(static_cast<qulonglong>(pages.size())),
                         tr("%1 MiB").arg(static_cast<double>(pages.size()) * tq::kPageSize / (1024.0 * 1024.0), 0, 'f', 1));
        free_->setValue(QLocale().toString(static_cast<qulonglong>(freePages)));
        wal_->setValue(QLocale().toString(st.walFrames), tr("%1 distinct pages").arg(st.walPagesDistinct));
        const auto total = st.cacheHits + st.cacheMisses;
        hit_->setValue(total == 0
                           ? QStringLiteral("–")
                           : QStringLiteral("%1%").arg(100.0 * static_cast<double>(st.cacheHits) / static_cast<double>(total), 0, 'f', 1),
                       tr("%L1 reads").arg(total));
        commits_->setValue(QLocale().toString(static_cast<qulonglong>(st.commits)));
        checkpoints_->setValue(QLocale().toString(static_cast<qulonglong>(st.checkpoints)),
                               st.checkpointsSkipped > 0 ? tr("%1 skipped (readers active)").arg(st.checkpointsSkipped) : QString());
        map_->setPages(std::move(pages), db->storage().walPages());
        std::vector<std::pair<std::string, int>> sorted(perOwner.begin(), perOwner.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        std::vector<kit::ui::Bar> bars;
        for (std::size_t i = 0; i < sorted.size() && i < 10; ++i)
            bars.push_back({QString::fromStdString(sorted[i].first), static_cast<double>(sorted[i].second),
                            QLocale().toString(sorted[i].second), map_->colorIndex(QString::fromStdString(sorted[i].first))});
        trees_->setBars(bars);
        trees_->setMinimumHeight(30 * static_cast<int>(bars.size()) + 10);
        legend_->setText(tr("Black = schema table · grey = header · warning colour = overflow pages · empty = free list"));
    } catch (const std::exception& e) {
        window_->toast(QString::fromUtf8(e.what()), kit::ui::Toast::Kind::Error);
    }
}

}  // namespace tqapp
