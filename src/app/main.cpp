#include <QApplication>
#include <QDir>
#include <QTemporaryDir>

#include "MainWindow.h"
#include "Pages.h"
#include "SampleData.h"
#include "kit/ui/Shell.h"
#include "kit/ui/Theme.h"

namespace {

void settle() {
    for (int i = 0; i < 8; ++i) QApplication::processEvents();
}

// Renders the README screenshots (light and dark) with the sample database.
int renderScreenshots(const QString& outDir) {
    QTemporaryDir temp;
    QSettings settings(temp.path() + QStringLiteral("/settings.ini"), QSettings::IniFormat);
    settings.setValue("theme/motion", 3);
    settings.setValue("db/last", temp.path() + QStringLiteral("/shop.tq"));
    QDir().mkpath(outDir);
    {
        auto db = tq::Database::open((temp.path() + QStringLiteral("/shop.tq")).toStdString());
        tqapp::createSampleData(*db);
    }
    tqapp::MainWindow window(settings, false);
    window.resize(1360, 860);
    window.show();
    settle();
    window.queryPage()->setSql(QString::fromUtf8(tqapp::exampleQueries()[0].second));
    window.queryPage()->run();
    window.queryPage()->run(true, true);
    settle();
    for (const auto mode : {kit::theme::Mode::Light, kit::theme::Mode::Dark}) {
        window.prefs().mode = mode;
        window.prefs().seed = mode == kit::theme::Mode::Light ? 0xFF2563EB : 0xFF0D9488;
        window.applyPrefs();
        settle();
        const auto suffix = mode == kit::theme::Mode::Light ? QStringLiteral("light") : QStringLiteral("dark");
        for (const auto& page : {QStringLiteral("query"), QStringLiteral("plan"), QStringLiteral("schema"), QStringLiteral("storage")}) {
            window.navigate(page);
            settle();
            window.grab().save(QStringLiteral("%1/%2-%3.png").arg(outDir, page, suffix));
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication::setApplicationName(QStringLiteral("tinyquery"));
    QApplication::setOrganizationName(QStringLiteral("rrachitp"));
    QApplication::setApplicationVersion(QStringLiteral(TINYQUERY_VERSION));
    kit::ui::setAppUserModelId(QStringLiteral("rrachitp.tinyquery"));
    QApplication app(argc, argv);
    QApplication::setStyle(QStringLiteral("Fusion"));
    const auto args = QApplication::arguments();
    const auto shots = args.indexOf(QStringLiteral("--screenshots"));
    if (shots >= 0 && shots + 1 < args.size()) return renderScreenshots(args[shots + 1]);

    QSettings settings;
    tqapp::MainWindow window(settings);
    window.show();
    for (int i = 1; i < args.size(); ++i) {
        if (!args[i].startsWith("--") && QFileInfo(args[i]).isFile()) {
            window.openDatabase(args[i]);
            break;
        }
    }
    return QApplication::exec();
}
