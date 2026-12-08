#pragma once

#include <QSettings>
#include <QThread>
#include <functional>
#include <memory>

#include "core/database.h"
#include "kit/ui/Shell.h"

namespace tqapp {

class QueryPage;
class PlanPage;
class SchemaPage;
class StoragePage;
class BenchPage;
class ConformancePage;
class SettingsPage;

class MainWindow : public kit::ui::Shell {
    Q_OBJECT

public:
    MainWindow(QSettings& settings, bool threaded = true, QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openDatabase(const QString& path);
    void openSample();
    [[nodiscard]] tq::Database* db() const { return db_.get(); }
    [[nodiscard]] QString dbPath() const { return path_; }
    [[nodiscard]] bool busy() const { return busy_; }
    // Runs `work` off the UI thread (or inline when not threaded) and then `done` on the UI thread.
    void runAsync(std::function<void()> work, std::function<void()> done);
    void showPlan(const tq::PlanNode& plan, bool analyzed, const QString& sql);
    [[nodiscard]] QueryPage* queryPage() const { return query_; }
    [[nodiscard]] static QString sampleDatabasePath();

signals:
    void databaseChanged();
    void dataChanged();
    void busyChanged(bool busy);

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    std::unique_ptr<tq::Database> db_;
    QString path_;
    bool threaded_;
    bool busy_ = false;
    QThread* worker_ = nullptr;
    QueryPage* query_;
    PlanPage* plan_;
    SchemaPage* schema_;
    StoragePage* storage_;
    BenchPage* bench_;
    ConformancePage* conformance_;
    SettingsPage* settingsPage_;
};

}  // namespace tqapp
