#include "MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include "Pages.h"
#include "SampleData.h"
#include "kit/ui/Icons.h"

static void initTinyqueryResources() {
    Q_INIT_RESOURCE(resources);
}

namespace tqapp {

using namespace kit::icons;

MainWindow::MainWindow(QSettings& settings, bool threaded, QWidget* parent)
    : kit::ui::Shell(QStringLiteral("tinyquery"), settings, parent), threaded_(threaded) {
    initTinyqueryResources();
    setWindowIcon(QIcon(QStringLiteral(":/icon.png")));
    query_ = new QueryPage(this);
    plan_ = new PlanPage(this);
    schema_ = new SchemaPage(this);
    storage_ = new StoragePage(this);
    bench_ = new BenchPage(this);
    conformance_ = new ConformancePage(this);
    settingsPage_ = new SettingsPage(this);
    addPage(QStringLiteral("query"), tr("Query"), Code, CodeFilled, query_);
    addPage(QStringLiteral("plan"), tr("Plan"), Flowchart, FlowchartFilled, plan_);
    addPage(QStringLiteral("schema"), tr("Schema"), Table, TableFilled, schema_);
    addPage(QStringLiteral("storage"), tr("Storage"), Grid, GridFilled, storage_);
    addPage(QStringLiteral("bench"), tr("Bench"), Gauge, Gauge, bench_);
    addPage(QStringLiteral("tests"), tr("Tests"), Beaker, BeakerFilled, conformance_);
    addPage(QStringLiteral("settings"), tr("Settings"), Settings, SettingsFilled, settingsPage_);
    connect(this, &kit::ui::Shell::pageChanged, this, [this](const QString& key) {
        if (busy_) return;
        if (key == "schema") schema_->refresh();
        if (key == "storage") storage_->refresh();
    });
    connect(this, &MainWindow::dataChanged, this, [this] {
        query_->refreshTables();
        if (currentPage() == "schema") schema_->refresh();
        if (currentPage() == "storage") storage_->refresh();
    });
    connect(this, &MainWindow::databaseChanged, this, [this] { emit dataChanged(); });
    const auto last = settings.value("db/last").toString();
    if (last.isEmpty() || !QFileInfo::exists(last) || !openDatabase(last)) openSample();
    navigate(QStringLiteral("query"));
}

MainWindow::~MainWindow() {
    if (worker_ != nullptr) {
        if (db_) db_->interrupt();
        worker_->wait();
    }
}

QString MainWindow::sampleDatabasePath() {
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/sample.tq");
}

bool MainWindow::openDatabase(const QString& path) {
    if (busy_) return false;
    try {
        db_.reset();
        db_ = tq::Database::open(QDir::toNativeSeparators(path).toStdString());
        path_ = path;
        settings().setValue("db/last", path);
        setWindowTitle(QStringLiteral("tinyquery — %1").arg(QFileInfo(path).fileName()));
        emit databaseChanged();
        return true;
    } catch (const std::exception& e) {
        toast(tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), QString::fromUtf8(e.what())), kit::ui::Toast::Kind::Error);
        return false;
    }
}

void MainWindow::openSample() {
    const auto path = sampleDatabasePath();
    const bool fresh = !QFileInfo::exists(path);
    if (!openDatabase(path)) return;
    if (fresh || db_->tableNames().empty()) {
        try {
            createSampleData(*db_);
            emit dataChanged();
        } catch (const std::exception& e) {
            toast(tr("Could not create the sample database: %1").arg(QString::fromUtf8(e.what())), kit::ui::Toast::Kind::Error);
        }
    }
}

void MainWindow::runAsync(std::function<void()> work, std::function<void()> done) {
    if (busy_) return;
    busy_ = true;
    emit busyChanged(true);
    if (!threaded_) {
        work();
        busy_ = false;
        emit busyChanged(false);
        done();
        return;
    }
    worker_ = QThread::create(std::move(work));
    connect(worker_, &QThread::finished, this, [this, done = std::move(done)] {
        worker_->deleteLater();
        worker_ = nullptr;
        busy_ = false;
        emit busyChanged(false);
        done();
    });
    worker_->start();
}

void MainWindow::showPlan(const tq::PlanNode& plan, bool analyzed, const QString& sql) {
    plan_->setPlan(plan, analyzed, sql);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (worker_ != nullptr && db_) {
        db_->interrupt();
        worker_->wait();
    }
    kit::ui::Shell::closeEvent(event);
}

}  // namespace tqapp
