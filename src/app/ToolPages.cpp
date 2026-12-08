#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QUrl>
#include <QVBoxLayout>
#include <atomic>
#include <memory>
#include <mutex>

#include "MainWindow.h"
#include "Pages.h"
#include "core/bench.h"
#include "kit/ui/Icons.h"

namespace tqapp {

using namespace kit::icons;

BenchPage::BenchPage(MainWindow* window) : window_(window) {
    rows_ = new QComboBox();
    rows_->addItems({QStringLiteral("10,000"), QStringLiteral("50,000"), QStringLiteral("100,000"), QStringLiteral("250,000")});
    rows_->setCurrentIndex(1);
    runButton_ = kit::ui::button(tr("Run benchmark"), Lightning, "filled");
    status_ = kit::ui::label(tr("Runs against a temporary file on disk, so commit times include a real fsync."), "muted");
    status_->setWordWrap(true);
    chart_ = new kit::ui::BarChart();
    chart_->setMinimumHeight(320);
    table_ = new QTableWidget();
    table_->setColumnCount(3);
    table_->setHorizontalHeaderLabels({tr("Workload"), tr("Operations / s"), tr("Time (ms)")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setMinimumHeight(330);
    auto* controls = kit::ui::hstack({kit::ui::label(tr("Rows per table")), rows_, runButton_}, 12);
    auto* page = kit::ui::scrollPage(
        tr("Benchmarks"),
        tr("Bulk inserts, fsync'd commits, rowid and index lookups, a full scan with GROUP BY, range scans and a join. "
           "The README compares the same workload with SQLite on the same machine."),
        {kit::ui::cardWithTitle(tr("Run"), kit::ui::vstack({controls, status_}, 10)),
         kit::ui::cardWithTitle(tr("Throughput (operations per second)"), chart_), kit::ui::cardWithTitle(tr("Results"), table_)});
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(page);
    connect(runButton_, &QPushButton::clicked, this, &BenchPage::run);
    connect(window_, &MainWindow::busyChanged, runButton_, [this](bool busy) { runButton_->setEnabled(!busy); });
}

void BenchPage::run() {
    if (window_->busy()) return;
    const std::size_t rows = QList<std::size_t>{10000, 50000, 100000, 250000}.value(rows_->currentIndex(), 50000);
    auto results = std::make_shared<std::vector<tq::BenchResult>>();
    auto error = std::make_shared<QString>();
    status_->setText(tr("Running… this takes a few seconds."));
    window_->runAsync(
        [rows, results, error] {
            try {
                *results = tq::runBenchmarks(rows, {});
            } catch (const std::exception& e) {
                *error = QString::fromUtf8(e.what());
            }
        },
        [this, results, error, rows] {
            if (!error->isEmpty()) {
                status_->setText(tr("Benchmark failed: %1").arg(*error));
                return;
            }
            std::vector<kit::ui::Bar> bars;
            table_->setRowCount(static_cast<int>(results->size()));
            for (std::size_t i = 0; i < results->size(); ++i) {
                const auto& b = (*results)[i];
                bars.push_back(
                    {QString::fromStdString(b.name), b.opsPerSecond, QLocale().toString(b.opsPerSecond, 'f', 0), static_cast<int>(i % 4)});
                table_->setItem(static_cast<int>(i), 0, new QTableWidgetItem(QString::fromStdString(b.name)));
                auto* ops = new QTableWidgetItem(QLocale().toString(b.opsPerSecond, 'f', 0));
                ops->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table_->setItem(static_cast<int>(i), 1, ops);
                auto* ms = new QTableWidgetItem(QLocale().toString(b.ms, 'f', 1));
                ms->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                table_->setItem(static_cast<int>(i), 2, ms);
            }
            table_->resizeColumnToContents(0);
            chart_->setBars(bars);
            status_->setText(tr("Finished with %L1 rows per table.").arg(rows));
        });
}

ConformancePage::ConformancePage(MainWindow* window) : window_(window) {
    folder_ = new QLineEdit();
    QString defaultDir = QCoreApplication::applicationDirPath() + QStringLiteral("/conformance");
    if (!QDir(defaultDir).exists()) defaultDir = QStringLiteral(TQ_SOURCE_SLT_DIR);
    folder_->setText(QDir::toNativeSeparators(defaultDir));
    auto* browse = kit::ui::button(tr("Browse…"), Folder, "outlined");
    runButton_ = kit::ui::button(tr("Run tests"), Play, "filled");
    status_ = kit::ui::label(
        tr("Runs every *.test file in the folder (recursively) with the sqllogictest format SQLite uses to test itself."), "muted");
    status_->setWordWrap(true);
    total_ = new kit::ui::StatTile(tr("Records passed"));
    queries_ = new kit::ui::StatTile(tr("Queries passed"));
    time_ = new kit::ui::StatTile(tr("Time"));
    chart_ = new kit::ui::BarChart();
    chart_->setMinimumHeight(200);
    failures_ = new QPlainTextEdit();
    failures_->setReadOnly(true);
    failures_->setProperty("role", "mono");
    failures_->setMinimumHeight(160);
    failures_->setPlaceholderText(tr("Failures appear here."));
    auto* controls = kit::ui::hstack({folder_, browse, runButton_}, 8, false);
    auto* page = kit::ui::scrollPage(
        tr("Conformance tests"),
        tr("The bundled files are select1–5 from SQLite's sqllogictest suite (10,706 records). Point this at a full checkout of the suite "
           "to run "
           "millions more; see tools/fetch_sqllogictest.*."),
        {kit::ui::cardWithTitle(tr("Test files"), kit::ui::vstack({controls, status_}, 10)),
         kit::ui::hstack({total_, queries_, time_}, 10, false), kit::ui::cardWithTitle(tr("Pass rate per file (%)"), chart_),
         kit::ui::cardWithTitle(tr("Failures"), failures_)});
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(page);
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, tr("Folder with .test files"), folder_->text());
        if (!dir.isEmpty()) folder_->setText(QDir::toNativeSeparators(dir));
    });
    connect(runButton_, &QPushButton::clicked, this, &ConformancePage::run);
    connect(window_, &MainWindow::busyChanged, runButton_, [this](bool busy) { runButton_->setEnabled(!busy); });
}

void ConformancePage::run() {
    if (window_->busy()) return;
    QStringList files;
    QDir dir(QDir::fromNativeSeparators(folder_->text()));
    std::function<void(const QDir&)> collect = [&](const QDir& d) {
        for (const auto& f : d.entryInfoList({QStringLiteral("*.test")}, QDir::Files, QDir::Name)) files << f.absoluteFilePath();
        for (const auto& sub : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) collect(QDir(sub.absoluteFilePath()));
    };
    collect(dir);
    if (files.isEmpty()) {
        status_->setText(tr("No .test files in that folder."));
        return;
    }
    auto reports = std::make_shared<std::vector<tq::SltReport>>();
    auto error = std::make_shared<QString>();
    status_->setText(tr("Running %n file(s)…", nullptr, static_cast<int>(files.size())));
    window_->runAsync(
        [files, reports, error] {
            try {
                for (const auto& f : files) reports->push_back(tq::runSlt(QDir::toNativeSeparators(f).toStdString(), 5));
            } catch (const std::exception& e) {
                *error = QString::fromUtf8(e.what());
            }
        },
        [this, reports, error, dir] {
            std::uint64_t records = 0;
            std::uint64_t passed = 0;
            std::uint64_t queries = 0;
            std::uint64_t queriesPassed = 0;
            double secs = 0;
            std::vector<kit::ui::Bar> bars;
            QString fails;
            for (const auto& r : *reports) {
                records += r.records();
                passed += r.passed();
                queries += r.queries;
                queriesPassed += r.queriesPassed;
                secs += r.seconds;
                const auto name = dir.relativeFilePath(QString::fromStdString(r.file));
                const double pct = r.records() == 0 ? 100.0 : 100.0 * static_cast<double>(r.passed()) / static_cast<double>(r.records());
                if (bars.size() < 40)
                    bars.push_back({name, pct, QStringLiteral("%1%").arg(pct, 0, 'f', pct < 100 ? 2 : 0), pct >= 100 ? 0 : 2});
                for (const auto& f : r.failures) fails += name + QStringLiteral(": ") + QString::fromStdString(f) + QStringLiteral("\n\n");
            }
            chart_->setBars(bars);
            chart_->setMinimumHeight(30 * static_cast<int>(bars.size()) + 10);
            total_->setValue(QStringLiteral("%L1 / %L2").arg(passed).arg(records),
                             QStringLiteral("%1%").arg(
                                 records == 0 ? 0.0 : 100.0 * static_cast<double>(passed) / static_cast<double>(records), 0, 'f', 2));
            queries_->setValue(QStringLiteral("%L1 / %L2").arg(queriesPassed).arg(queries));
            time_->setValue(QStringLiteral("%1 s").arg(secs, 0, 'f', 1));
            failures_->setPlainText(fails.isEmpty() ? tr("No failures.") : fails);
            status_->setText(error->isEmpty() ? tr("Done: %n file(s).", nullptr, static_cast<int>(reports->size()))
                                              : tr("Stopped: %1").arg(*error));
        });
}

SettingsPage::SettingsPage(MainWindow* window) {
    auto* appearance = new kit::ui::AppearanceSettings(window, this);
    auto* checkpoint = new QSpinBox();
    checkpoint->setRange(10, 100000);
    checkpoint->setValue(window->settings().value("engine/autoCheckpoint", 1000).toInt());
    checkpoint->setSuffix(tr(" frames"));
    checkpoint->setMaximumWidth(180);
    auto apply = [window, checkpoint] {
        window->settings().setValue("engine/autoCheckpoint", checkpoint->value());
        if (window->db() != nullptr) window->db()->storage().setAutoCheckpoint(static_cast<std::uint32_t>(checkpoint->value()));
    };
    connect(checkpoint, &QSpinBox::valueChanged, this, apply);
    connect(window, &MainWindow::databaseChanged, this, apply);
    auto* openFolder = kit::ui::button(tr("Open data folder"), Folder, "outlined");
    connect(openFolder, &QPushButton::clicked, this,
            [] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(MainWindow::sampleDatabasePath()).absolutePath())); });
    auto* engine = kit::ui::cardWithTitle(
        tr("Engine"),
        kit::ui::vstack({kit::ui::formRow(tr("Automatic checkpoint after"), checkpoint,
                                          tr("When the write-ahead log reaches this many frames and no reader is active, committed pages "
                                             "are copied back into the database file.")),
                         openFolder},
                        14));
    auto* aboutText =
        kit::ui::label(tr("tinyquery %1 · a SQL database engine written from scratch in C++20 · MIT licence · © 2026 rrachitp\n"
                          "Shortcuts: Ctrl+Enter run · Ctrl+1–7 pages · Ctrl+T light/dark")
                           .arg(QStringLiteral(TINYQUERY_VERSION)),
                       "caption");
    aboutText->setWordWrap(true);
    auto* page = kit::ui::scrollPage(
        tr("Settings"), tr("Changes apply right away and are saved automatically."),
        {appearance->appearanceCard(), appearance->accessibilityCard(), engine, kit::ui::cardWithTitle(tr("About"), aboutText)});
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(page);
}

}  // namespace tqapp
