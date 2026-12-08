#pragma once

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QSyntaxHighlighter>
#include <QTableWidget>
#include <QTreeWidget>
#include <QWidget>

#include "core/database.h"
#include "core/slt.h"
#include "kit/ui/Charts.h"
#include "kit/ui/Shell.h"

namespace tqapp {

class MainWindow;

class SqlHighlighter : public QSyntaxHighlighter {
public:
    explicit SqlHighlighter(QTextDocument* doc);

protected:
    void highlightBlock(const QString& text) override;
};

// Fills a table widget with result rows (NULL shown muted, numbers right-aligned).
void fillTable(QTableWidget* table, const std::vector<std::string>& columns, const std::vector<tq::Row>& rows, int maxRows = 5000);

class QueryPage : public QWidget {
    Q_OBJECT

public:
    explicit QueryPage(MainWindow* window);
    void setSql(const QString& sql);
    void run(bool explain = false, bool analyze = false);
    [[nodiscard]] QString sql() const { return editor_->toPlainText(); }
    [[nodiscard]] int resultRows() const { return table_->rowCount(); }
    [[nodiscard]] QString message() const { return message_->text(); }
    void refreshTables();

private:
    void setBusy(bool busy);
    MainWindow* window_;
    QLabel* dbLabel_;
    QPlainTextEdit* editor_;
    QTableWidget* table_;
    QLabel* message_;
    QLabel* stats_;
    QPushButton* runButton_;
    QPushButton* explainButton_;
    QPushButton* analyzeButton_;
    QPushButton* stopButton_;
    QListWidget* history_;
    QListWidget* tables_;
    QComboBox* examples_;
};

// Draws a query plan as a tree of cards with estimated and actual row counts.
class PlanView : public QWidget {
    Q_OBJECT

public:
    explicit PlanView(QWidget* parent = nullptr);
    void setPlan(const tq::PlanNode& plan, bool analyzed);
    void fitTo(const QSize& available);  // shrinks the drawing (down to 55%) so the tree fits
    [[nodiscard]] QSize sizeHint() const override { return scaledSize(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    struct Box {
        QRectF rect;
        const tq::PlanNode* node;
        int parent;
    };
    double layout(const tq::PlanNode& n, double x, double y, int parent);
    tq::PlanNode plan_;
    bool analyzed_ = false;
    bool hasPlan_ = false;
    [[nodiscard]] QSize scaledSize() const { return {static_cast<int>(size_.width() * scale_), static_cast<int>(size_.height() * scale_)}; }
    std::vector<Box> boxes_;
    QSize size_{600, 300};
    double scale_ = 1;
};

class PlanPage : public QWidget {
    Q_OBJECT

public:
    explicit PlanPage(MainWindow* window);
    void setPlan(const tq::PlanNode& plan, bool analyzed, const QString& sql);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    class QScrollArea* scroll_ = nullptr;
    PlanView* view_;
    QPlainTextEdit* text_;
    QLabel* sql_;
    QLabel* hint_;
    QWidget* empty_;
    QWidget* content_;
};

class SchemaPage : public QWidget {
    Q_OBJECT

public:
    explicit SchemaPage(MainWindow* window);
    void refresh();

private:
    void showItem(const QString& name);
    MainWindow* window_;
    QTreeWidget* tree_;
    QPlainTextEdit* sql_;
    kit::ui::StatTile* entries_;
    kit::ui::StatTile* depth_;
    kit::ui::StatTile* pages_;
    kit::ui::StatTile* fill_;
    QTableWidget* preview_;
    QLabel* title_;
    std::vector<tq::TableSummary> items_;
};

class PageMap : public QWidget {
    Q_OBJECT

public:
    explicit PageMap(QWidget* parent = nullptr);
    void setPages(std::vector<tq::PageInfo> pages, std::vector<std::uint32_t> walPages);
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int w) const override;
    [[nodiscard]] int colorIndex(const QString& owner) const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    [[nodiscard]] QColor colorFor(const tq::PageInfo& p) const;
    std::vector<tq::PageInfo> pages_;
    std::vector<bool> inWal_;
    std::vector<QString> owners_;
};

class StoragePage : public QWidget {
    Q_OBJECT

public:
    explicit StoragePage(MainWindow* window);
    void refresh();

private:
    MainWindow* window_;
    kit::ui::StatTile* pages_;
    kit::ui::StatTile* free_;
    kit::ui::StatTile* wal_;
    kit::ui::StatTile* hit_;
    kit::ui::StatTile* commits_;
    kit::ui::StatTile* checkpoints_;
    PageMap* map_;
    kit::ui::BarChart* trees_;
    QLabel* legend_;
};

class BenchPage : public QWidget {
    Q_OBJECT

public:
    explicit BenchPage(MainWindow* window);
    void run();

private:
    MainWindow* window_;
    QComboBox* rows_;
    QPushButton* runButton_;
    QLabel* status_;
    kit::ui::BarChart* chart_;
    QTableWidget* table_;
};

class ConformancePage : public QWidget {
    Q_OBJECT

public:
    explicit ConformancePage(MainWindow* window);
    void run();
    [[nodiscard]] QString folder() const { return folder_->text(); }

private:
    MainWindow* window_;
    QLineEdit* folder_;
    QPushButton* runButton_;
    QLabel* status_;
    kit::ui::StatTile* total_;
    kit::ui::StatTile* queries_;
    kit::ui::StatTile* time_;
    kit::ui::BarChart* chart_;
    QPlainTextEdit* failures_;
};

class SettingsPage : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPage(MainWindow* window);
};

}  // namespace tqapp
