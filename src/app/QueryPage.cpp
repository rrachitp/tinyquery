#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QVBoxLayout>
#include <memory>

#include "MainWindow.h"
#include "Pages.h"
#include "SampleData.h"
#include "core/parser.h"
#include "kit/ui/Icons.h"
#include "kit/ui/Theme.h"

namespace tqapp {

using kit::ui::ThemeManager;
using namespace kit::icons;

SqlHighlighter::SqlHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {
    connect(&ThemeManager::instance(), &ThemeManager::changed, this, &QSyntaxHighlighter::rehighlight);
}

void SqlHighlighter::highlightBlock(const QString& text) {
    auto& theme = ThemeManager::instance();
    QTextCharFormat kw;
    kw.setForeground(theme.color("primary"));
    kw.setFontWeight(QFont::DemiBold);
    QTextCharFormat str;
    str.setForeground(theme.color("series2"));
    QTextCharFormat num;
    num.setForeground(theme.color("tertiary"));
    QTextCharFormat comment;
    comment.setForeground(theme.color("outline"));
    comment.setFontItalic(true);
    static const QRegularExpression word(QStringLiteral("\\b[A-Za-z_]+\\b"));
    for (auto it = word.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        if (tq::isKeyword(m.captured().toUpper().toStdString()))
            setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), kw);
    }
    static const QRegularExpression number(QStringLiteral("\\b\\d+(\\.\\d+)?\\b"));
    for (auto it = number.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), num);
    }
    static const QRegularExpression quoted(QStringLiteral("'([^']|'')*'?"));
    for (auto it = quoted.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        setFormat(static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()), str);
    }
    const auto dash = text.indexOf(QStringLiteral("--"));
    if (dash >= 0) setFormat(static_cast<int>(dash), static_cast<int>(text.size() - dash), comment);
}

void fillTable(QTableWidget* table, const std::vector<std::string>& columns, const std::vector<tq::Row>& rows, int maxRows) {
    auto& theme = ThemeManager::instance();
    table->setUpdatesEnabled(false);
    table->clear();
    table->setColumnCount(static_cast<int>(columns.size()));
    QStringList headers;
    for (const auto& c : columns) headers << QString::fromStdString(c);
    table->setHorizontalHeaderLabels(headers);
    const int n = std::min(static_cast<int>(rows.size()), maxRows);
    table->setRowCount(n);
    for (int r = 0; r < n; ++r) {
        const auto& row = rows[static_cast<std::size_t>(r)];
        for (int c = 0; c < static_cast<int>(row.size()) && c < table->columnCount(); ++c) {
            const auto& v = row[static_cast<std::size_t>(c)];
            auto* item = new QTableWidgetItem(QString::fromStdString(v.display()));
            if (v.isNull()) {
                item->setForeground(theme.color("outline"));
                QFont f = item->font();
                f.setItalic(true);
                item->setFont(f);
            } else if (v.isNumeric()) {
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            table->setItem(r, c, item);
        }
    }
    table->resizeColumnsToContents();
    for (int c = 0; c < table->columnCount(); ++c) table->setColumnWidth(c, std::min(table->columnWidth(c) + 16, 360));
    table->setUpdatesEnabled(true);
}

QueryPage::QueryPage(MainWindow* window) : window_(window) {
    setObjectName("page");
    dbLabel_ = kit::ui::label(QString(), "chip");
    auto* open = kit::ui::button(tr("Open…"), Folder, "outlined");
    auto* create = kit::ui::button(tr("New…"), DocumentAdd, "outlined");
    auto* sample = kit::ui::button(tr("Sample"), Database, "text");
    examples_ = new QComboBox();
    examples_->addItem(tr("Example queries…"));
    for (const auto& [title, sql] : exampleQueries()) examples_->addItem(QString::fromUtf8(title));
    examples_->setMinimumWidth(280);

    editor_ = new QPlainTextEdit();
    editor_->setProperty("role", "mono");
    editor_->setPlaceholderText(tr("Write SQL here. Ctrl+Enter runs it."));
    editor_->setTabStopDistance(28);
    new SqlHighlighter(editor_->document());
    QFont mono(QStringLiteral("Cascadia Mono"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSizeF(10.5);
    editor_->setFont(mono);

    runButton_ = kit::ui::button(tr("Run"), Play, "filled");
    runButton_->setToolTip(tr("Run (Ctrl+Enter)"));
    explainButton_ = kit::ui::button(tr("Explain"), Flowchart, "tonal");
    analyzeButton_ = kit::ui::button(tr("Explain analyze"), Gauge, "tonal");
    stopButton_ = kit::ui::button(tr("Stop"), Stop, "outlined");
    stopButton_->setEnabled(false);

    table_ = new QTableWidget();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->setDefaultSectionSize(26);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->setSelectionBehavior(QAbstractItemView::SelectItems);
    message_ = kit::ui::label(tr("Run a query to see results."), "muted");
    message_->setWordWrap(true);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    stats_ = kit::ui::label(QString(), "caption");

    history_ = new QListWidget();
    tables_ = new QListWidget();
    history_->setToolTip(tr("Double-click to load a previous query"));
    tables_->setToolTip(tr("Double-click to preview a table"));

    auto* editorCard = kit::ui::card();
    auto* el = new QVBoxLayout(editorCard);
    el->setContentsMargins(16, 14, 16, 14);
    el->setSpacing(10);
    el->addWidget(kit::ui::hstack({dbLabel_, open, create, sample, examples_}, 8));
    el->addWidget(editor_, 1);
    el->addWidget(kit::ui::hstack({runButton_, explainButton_, analyzeButton_, stopButton_}, 8));

    auto* resultCard = kit::ui::card();
    auto* rl = new QVBoxLayout(resultCard);
    rl->setContentsMargins(16, 12, 16, 12);
    rl->setSpacing(8);
    auto* resultHeader = new QHBoxLayout();
    resultHeader->addWidget(kit::ui::label(tr("Results"), "heading"));
    resultHeader->addStretch();
    resultHeader->addWidget(stats_);
    rl->addLayout(resultHeader);
    rl->addWidget(message_);
    rl->addWidget(table_, 1);

    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(editorCard);
    split->addWidget(resultCard);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setChildrenCollapsible(false);

    auto* side = new QWidget();
    side->setFixedWidth(250);
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setSpacing(12);
    sl->addWidget(kit::ui::cardWithTitle(tr("Tables"), tables_), 1);
    sl->addWidget(kit::ui::cardWithTitle(tr("History"), history_), 1);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(24, 20, 24, 20);
    root->setSpacing(16);
    root->addWidget(split, 1);
    root->addWidget(side);

    auto* shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Return")), this);
    connect(shortcut, &QShortcut::activated, this, [this] { run(); });
    connect(runButton_, &QPushButton::clicked, this, [this] { run(); });
    connect(explainButton_, &QPushButton::clicked, this, [this] { run(true, false); });
    connect(analyzeButton_, &QPushButton::clicked, this, [this] { run(true, true); });
    connect(stopButton_, &QPushButton::clicked, this, [this] {
        if (window_->db() != nullptr) window_->db()->interrupt();
    });
    connect(examples_, &QComboBox::activated, this, [this](int i) {
        if (i <= 0) return;
        setSql(QString::fromUtf8(exampleQueries()[static_cast<std::size_t>(i - 1)].second));
        examples_->setCurrentIndex(0);
    });
    connect(history_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) { setSql(item->data(Qt::UserRole).toString()); });
    connect(tables_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        setSql(QStringLiteral("SELECT * FROM %1 LIMIT 100;").arg(item->text()));
        run();
    });
    connect(open, &QPushButton::clicked, this, [this] {
        const auto path =
            QFileDialog::getOpenFileName(this, tr("Open database"), QString(), tr("tinyquery databases (*.tq);;All files (*)"));
        if (!path.isEmpty()) window_->openDatabase(path);
    });
    connect(create, &QPushButton::clicked, this, [this] {
        const auto path =
            QFileDialog::getSaveFileName(this, tr("New database"), QStringLiteral("database.tq"), tr("tinyquery databases (*.tq)"));
        if (path.isEmpty()) return;
        QFile::remove(path);
        QFile::remove(path + QStringLiteral("-wal"));
        if (window_->openDatabase(path)) window_->toast(tr("Created %1").arg(QFileInfo(path).fileName()), kit::ui::Toast::Kind::Success);
    });
    connect(sample, &QPushButton::clicked, this, [this] { window_->openSample(); });
    connect(window_, &MainWindow::busyChanged, this, &QueryPage::setBusy);
    connect(window_, &MainWindow::databaseChanged, this, [this] {
        dbLabel_->setText(QFileInfo(window_->dbPath()).fileName());
        dbLabel_->setToolTip(window_->dbPath());
    });
    setSql(QString::fromUtf8(exampleQueries()[0].second));
}

void QueryPage::setSql(const QString& sql) {
    editor_->setPlainText(sql);
}

void QueryPage::setBusy(bool busy) {
    runButton_->setEnabled(!busy);
    explainButton_->setEnabled(!busy);
    analyzeButton_->setEnabled(!busy);
    stopButton_->setEnabled(busy);
    if (busy) message_->setText(tr("Running…"));
}

void QueryPage::refreshTables() {
    tables_->clear();
    if (window_->db() == nullptr || window_->busy()) return;
    try {
        for (const auto& t : window_->db()->tableNames()) tables_->addItem(QString::fromStdString(t));
    } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch) shown on the next query
    }
}

void QueryPage::run(bool explain, bool analyze) {
    auto* db = window_->db();
    if (db == nullptr || window_->busy()) return;
    QString text =
        editor_->textCursor().hasSelection() ? editor_->textCursor().selectedText().replace(QChar(0x2029), '\n') : editor_->toPlainText();
    if (text.trimmed().isEmpty()) return;
    struct Outcome {
        std::vector<tq::Result> results;
        QString error;
        int failedAt = -1;
    };
    auto out = std::make_shared<Outcome>();
    std::vector<std::string> stmts;
    try {
        stmts = tq::splitStatements(text.toStdString());
    } catch (const std::exception& e) {
        message_->setText(QString::fromUtf8(e.what()));
        return;
    }
    if (explain) {
        if (stmts.size() != 1) {
            message_->setText(tr("Explain works on a single SELECT statement."));
            return;
        }
        stmts[0] = (analyze ? "EXPLAIN ANALYZE " : "EXPLAIN ") + stmts[0];
    }
    window_->runAsync(
        [db, stmts, out] {
            for (std::size_t i = 0; i < stmts.size(); ++i) {
                try {
                    out->results.push_back(db->execute(stmts[i]));
                } catch (const std::exception& e) {
                    out->error = QString::fromUtf8(e.what());
                    out->failedAt = static_cast<int>(i);
                    return;
                }
            }
        },
        [this, out, text, explain, analyze] {
            auto* item = new QListWidgetItem(text.simplified().left(80));
            item->setData(Qt::UserRole, text);
            item->setToolTip(text);
            history_->insertItem(0, item);
            while (history_->count() > 40) delete history_->takeItem(history_->count() - 1);
            bool changed = false;
            const tq::Result* last = nullptr;
            const tq::Result* lastQuery = nullptr;
            double ms = 0;
            QStringList messages;
            for (const auto& r : out->results) {
                ms += r.ms;
                if (r.kind != tq::Result::Kind::Query && r.kind != tq::Result::Kind::Explain) changed = true;
                if (!r.message.empty() && r.kind != tq::Result::Kind::Explain) messages << QString::fromStdString(r.message);
                last = &r;
                if (r.kind == tq::Result::Kind::Query || r.kind == tq::Result::Kind::Explain) lastQuery = &r;
            }
            if (lastQuery != nullptr) {
                if (explain) {
                    table_->clear();
                    table_->setRowCount(0);
                    table_->setColumnCount(0);
                    messages << (analyze ? tr("Plan with actual row counts is on the Plan page (%1).")
                                               .arg(QString::fromStdString(lastQuery->message))
                                         : tr("The plan is on the Plan page."));
                } else {
                    fillTable(table_, lastQuery->columns, lastQuery->rows);
                    if (lastQuery->rows.size() > 5000) messages << tr("Showing the first 5,000 of %L1 rows.").arg(lastQuery->rows.size());
                }
                if (lastQuery->plan) window_->showPlan(*lastQuery->plan, lastQuery->analyzed || (explain && analyze), text);
                stats_->setText(
                    tr("%L1 rows · %2 ms · %L3 rows read").arg(lastQuery->rows.size()).arg(ms, 0, 'f', 2).arg(lastQuery->rowsRead));
                if (explain) window_->navigate(QStringLiteral("plan"));
            } else if (last != nullptr) {
                table_->clear();
                table_->setRowCount(0);
                table_->setColumnCount(0);
                stats_->setText(tr("%1 ms").arg(ms, 0, 'f', 2));
            }
            if (!out->error.isEmpty()) {
                messages << tr("Error in statement %1: %2").arg(out->failedAt + 1).arg(out->error);
                window_->toast(out->error, kit::ui::Toast::Kind::Error);
            }
            message_->setText(messages.isEmpty() ? tr("Done.") : messages.join(QStringLiteral("\n")));
            message_->setProperty("role", out->error.isEmpty() ? "muted" : "bad");
            message_->style()->unpolish(message_);
            message_->style()->polish(message_);
            if (changed) emit window_->dataChanged();
        });
}

}  // namespace tqapp
