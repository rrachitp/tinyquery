// Off-screen smoke test: the window opens with a sample database, runs queries and shows every page.
#include <QApplication>
#include <QTemporaryDir>
#include <QtTest>

#include "MainWindow.h"
#include "Pages.h"
#include "SampleData.h"

class AppSmoke : public QObject {
    Q_OBJECT

private slots:
    void runsQueriesAndShowsEveryPage() {
        QTemporaryDir dir;
        QSettings settings(dir.path() + "/s.ini", QSettings::IniFormat);
        const auto path = dir.path() + "/shop.tq";
        {
            auto db = tq::Database::open(path.toStdString());
            tqapp::createSampleData(*db, 200, 1000);
        }
        settings.setValue("db/last", path);
        tqapp::MainWindow w(settings, false);
        w.show();
        QCOMPARE(w.dbPath(), path);
        w.queryPage()->setSql("SELECT city, count(*) FROM customers GROUP BY city ORDER BY 2 DESC;");
        w.queryPage()->run();
        QVERIFY(w.queryPage()->resultRows() > 0);
        w.queryPage()->setSql("SELECT * FROM nope;");
        w.queryPage()->run();
        QVERIFY(w.queryPage()->message().contains("no such table"));
        w.queryPage()->setSql(QString::fromUtf8(tqapp::exampleQueries()[0].second));
        w.queryPage()->run(true, true);
        QCOMPARE(w.currentPage(), QString("plan"));
        for (const auto& page : {"query", "plan", "schema", "storage", "bench", "tests", "settings"}) {
            w.navigate(page);
            QApplication::processEvents();
            QCOMPARE(w.currentPage(), QString(page));
        }
        w.toggleDark();
        QApplication::processEvents();
        w.queryPage()->setSql("CREATE TABLE extra(x); INSERT INTO extra VALUES(1),(2);");
        w.queryPage()->run();
        QVERIFY(w.queryPage()->message().contains("2 rows inserted"));
    }
};

QTEST_MAIN(AppSmoke)
#include "app_smoke_test.moc"
