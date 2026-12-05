#ifndef QUIRE_VERSION
#define QUIRE_VERSION "0.3.36"
#endif
#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QByteArray>
#include <QList>
#include <QTimer>
#include <QFontDatabase>
#include <QDir>
#include <QStandardPaths>
#include <QIODevice>
#include <cstdio>
#include <cstring>
#include "QuireFrame.h"
#include "ScrivenerImport.h"

static bool isExistingFile(const QByteArray &path)
{
    return !path.isEmpty() && QFileInfo::exists(QString::fromLocal8Bit(path))
           && QFileInfo(QString::fromLocal8Bit(path)).isFile();
}

static bool isExistingDir(const QByteArray &path)
{
    return !path.isEmpty() && QFileInfo(QString::fromLocal8Bit(path)).isDir();
}

static QByteArray firstExistingFile(const QList<QByteArray> &paths)
{
    for (const QByteArray &p : paths) {
        if (isExistingFile(p))
            return p;
    }
    return {};
}

static QByteArray firstExistingDir(const QList<QByteArray> &paths)
{
    for (const QByteArray &p : paths) {
        if (isExistingDir(p))
            return p;
    }
    return {};
}



static void setupAppImageFontconfig()
{
    const QByteArray appdir = qgetenv("APPDIR");
    if (appdir.isEmpty())
        return;
    const QString conf = QString::fromLocal8Bit(appdir)
        + QStringLiteral("/usr/share/fonts/truetype/gelasio/fonts.conf");
    if (QFileInfo::exists(conf) && qgetenv("FONTCONFIG_FILE").isEmpty())
        qputenv("FONTCONFIG_FILE", conf.toLocal8Bit());
}

static void setupBundledFonts()
{
    // Prefer AppImage-shipped Gelasio; else extract OFL faces from qrc for fontconfig + Qt.
    QString fontDir;
    const QByteArray appdir = qgetenv("APPDIR");
    if (!appdir.isEmpty()) {
        const QString candidate = QString::fromLocal8Bit(appdir)
            + QStringLiteral("/usr/share/fonts/truetype/gelasio");
        if (QFileInfo::exists(candidate + QStringLiteral("/Gelasio-Regular.ttf")))
            fontDir = candidate;
    }
#ifdef Q_OS_WIN
    // Portable Windows folder ships the Gelasio faces next to Quire.exe.
    if (fontDir.isEmpty()) {
        const QString candidate = QCoreApplication::applicationDirPath()
            + QStringLiteral("/fonts/gelasio");
        if (QFileInfo::exists(candidate + QStringLiteral("/Gelasio-Regular.ttf")))
            fontDir = candidate;
    }
#endif
    if (fontDir.isEmpty()) {
        fontDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QStringLiteral("/fonts/gelasio");
        QDir().mkpath(fontDir);
        const QStringList faces = {
            QStringLiteral("Gelasio-Regular.ttf"),
            QStringLiteral("Gelasio-Italic.ttf"),
            QStringLiteral("Gelasio-Bold.ttf"),
            QStringLiteral("Gelasio-BoldItalic.ttf"),
            QStringLiteral("OFL.txt"),
        };
        for (const QString &name : faces) {
            const QString dest = fontDir + QLatin1Char('/') + name;
            if (QFileInfo::exists(dest))
                continue;
            QFile in(QStringLiteral(":/fonts/gelasio/") + name);
            if (!in.open(QIODevice::ReadOnly))
                continue;
            QFile out(dest);
            if (out.open(QIODevice::WriteOnly))
                out.write(in.readAll());
        }
    }

#ifndef Q_OS_WIN  // fontconfig is Linux-only; Windows uses addApplicationFont below
    const QString confPath = fontDir + QStringLiteral("/fonts.conf");
    {
        QFile conf(confPath);
        if (conf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QByteArray xml;
            xml += "<?xml version=\"1.0\"?>\n";
            xml += "<!DOCTYPE fontconfig SYSTEM \"urn:fontconfig:fonts.dtd\">\n";
            xml += "<fontconfig>\n";
            xml += "  <include ignore_missing=\"yes\">/etc/fonts/fonts.conf</include>\n";
            xml += "  <dir>" + fontDir.toUtf8() + "</dir>\n";
            xml += "  <alias binding=\"same\">\n";
            xml += "    <family>Georgia</family>\n";
            xml += "    <prefer><family>Gelasio</family></prefer>\n";
            xml += "  </alias>\n";
            xml += "  <match target=\"pattern\">\n";
            xml += "    <test qual=\"any\" name=\"family\"><string>Georgia</string></test>\n";
            xml += "    <edit name=\"family\" mode=\"prepend\" binding=\"strong\">";
            xml += "<string>Gelasio</string></edit>\n";
            xml += "  </match>\n";
            xml += "</fontconfig>\n";
            conf.write(xml);
        }
    }
    if (QFileInfo::exists(confPath))
        qputenv("FONTCONFIG_FILE", confPath.toLocal8Bit());
#endif

    const QStringList ttf = {
        QStringLiteral("Gelasio-Regular.ttf"),
        QStringLiteral("Gelasio-Italic.ttf"),
        QStringLiteral("Gelasio-Bold.ttf"),
        QStringLiteral("Gelasio-BoldItalic.ttf"),
    };
    int ok = 0;
    for (const QString &name : ttf) {
        const QString path = fontDir + QLatin1Char('/') + name;
        if (QFontDatabase::addApplicationFont(path) >= 0)
            ++ok;
        else if (QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/gelasio/") + name) >= 0)
            ++ok;
    }
    qputenv("QUIRE_GELASIO_FACES", QByteArray::number(ok));
}

static void setupWebEnginePrefix()
{
    const QByteArray appdir = qgetenv("APPDIR");
    if (!appdir.isEmpty()) {
        const QByteArray process = firstExistingFile({
            appdir + "/usr/lib/qt6/libexec/QtWebEngineProcess",
            appdir + "/usr/bin/QtWebEngineProcess",
        });
        if (!process.isEmpty()) {
            const QByteArray resources = firstExistingDir({
                appdir + "/usr/share/qt6/resources",
                appdir + "/usr/lib/qt6/resources",
                appdir + "/usr/resources",
            });
            qputenv("QTWEBENGINEPROCESS_PATH", process);
            if (!resources.isEmpty())
                qputenv("QTWEBENGINE_RESOURCES_PATH", resources);
            qputenv("QTWEBENGINE_LOCALES_PATH",
                    appdir + "/usr/share/qt6/translations/qtwebengine_locales");
            qputenv("QTWEBENGINE_DISABLE_SANDBOX", "1");
            return;
        }
    }

    const QByteArray already = qgetenv("QTWEBENGINEPROCESS_PATH");
    if (isExistingFile(already))
        return;

    const QByteArray home = qgetenv("HOME");
    if (home.isEmpty())
        return;

    const QByteArray prefix = home + "/.local/opt/qt6-webengine/usr";
    const QByteArray process = prefix + "/lib/qt6/libexec/QtWebEngineProcess";
    if (!isExistingFile(process))
        return;

    qputenv("QTWEBENGINEPROCESS_PATH", process);
    qputenv("QTWEBENGINE_RESOURCES_PATH", prefix + "/share/qt6/resources");
    qputenv("QTWEBENGINE_LOCALES_PATH", prefix + "/share/qt6/translations/qtwebengine_locales");
    qputenv("QTWEBENGINE_DISABLE_SANDBOX", "1");

    const QByteArray extraLib = prefix + "/lib/x86_64-linux-gnu";
    const QByteArray old = qgetenv("LD_LIBRARY_PATH");
    qputenv("LD_LIBRARY_PATH", old.isEmpty() ? extraLib : extraLib + ":" + old);
}


static void ensureSpellcheckDictionariesPath(int argc, char *argv[])
{
    if (!qEnvironmentVariableIsEmpty("QTWEBENGINE_DICTIONARIES_PATH"))
        return;

    const QByteArray appdir = qgetenv("APPDIR");
    if (!appdir.isEmpty()) {
        const QString p = QString::fromLocal8Bit(appdir)
            + QStringLiteral("/usr/share/qtwebengine_dictionaries");
        if (QDir(p).exists()) {
            qputenv("QTWEBENGINE_DICTIONARIES_PATH", QFile::encodeName(p));
            return;
        }
    }

    const QString homeLocal = QDir::homePath()
        + QStringLiteral("/.local/share/qtwebengine_dictionaries");
    if (QFileInfo::exists(homeLocal + QStringLiteral("/en-US.bdic"))) {
        qputenv("QTWEBENGINE_DICTIONARIES_PATH", QFile::encodeName(homeLocal));
        return;
    }

    if (argc > 0) {
        const QString beside = QFileInfo(QString::fromLocal8Bit(argv[0])).absolutePath()
            + QStringLiteral("/qtwebengine_dictionaries");
        if (QFileInfo::exists(beside + QStringLiteral("/en-US.bdic"))) {
            qputenv("QTWEBENGINE_DICTIONARIES_PATH", QFile::encodeName(beside));
            return;
        }
    }
}

// lite: low-RAM QtWebEngine defaults (Qt 6.4 / Chromium 102). Disable with
// --full or QUIRE_FULL=1 (or WEBENGINE_FULL=1). Flags already present are not duplicated.
static void applyLiteWebEngineFlags(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i)
        if (qstrcmp(argv[i], "--full") == 0)
            return;
    if (qEnvironmentVariableIntValue("QUIRE_FULL") || qEnvironmentVariableIntValue("WEBENGINE_FULL"))
        return;
    QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    const char *lite[] = {
        "--renderer-process-limit=1",
        "--disable-background-networking",
        "--js-flags=--max-old-space-size=128",
    };
    for (const char *f : lite) {
        const QByteArray key = QByteArray(f).split('=').first();
        if (!flags.contains(key))
            flags += (flags.isEmpty() ? "" : " ") + QByteArray(f);
    }
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
}

int main(int argc, char *argv[])
{
    // --version: print and exit before any GUI, display or WebEngine setup.
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::fprintf(stdout, "Quire %s\n", QUIRE_VERSION);
            return 0;
        }
    }
    applyLiteWebEngineFlags(argc, argv);
    bool listen = false;
    bool importScriv = false;
    bool compileOneShot = false;
    bool printProof = false;
    QByteArray importIn;
    QByteArray importOut;
    QByteArray compileDir;
    QByteArray printProofDir;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            std::fprintf(stdout, "Usage: Quire [--version] [--listen] [--compile DIR] [--print-proof DIR] [--import-scriv IN.scriv OUT.qr]\n");
            std::fprintf(stdout, "  --listen   load editor, compile Kindle DOCX fixture, print health, quit\n");
            std::fprintf(stdout, "  --compile DIR   open DIR, compileToDisk, print epub/xhtml/heading1, quit\n");
            std::fprintf(stdout, "  --print-proof DIR   open DIR, build lean print HTML + PDF proof, quit\n");
            std::fprintf(stdout, "  --import-scriv IN.scriv OUT.qr   copy Scrivener binder into a new .qr and exit\n");
            return 0;
        }
        if (std::strcmp(argv[i], "--listen") == 0) {
            listen = true;
            continue;
        }
        if (std::strcmp(argv[i], "--compile") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Quire: --compile requires DIR\n");
                return 1;
            }
            compileOneShot = true;
            compileDir = argv[++i];
            continue;
        }
        if (std::strcmp(argv[i], "--print-proof") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Quire: --print-proof requires DIR\n");
                return 1;
            }
            printProof = true;
            printProofDir = argv[++i];
            continue;
        }
        if (std::strcmp(argv[i], "--import-scriv") == 0) {
            if (i + 2 >= argc) {
                std::fprintf(stderr, "Quire: --import-scriv requires IN.scriv and OUT.qr\n");
                return 1;
            }
            importScriv = true;
            importIn = argv[++i];
            importOut = argv[++i];
            continue;
        }
    }

    setupWebEnginePrefix();
    setupAppImageFontconfig();

    if (listen && !importScriv) {
        const QByteArray we = qgetenv("QTWEBENGINEPROCESS_PATH");
        std::fprintf(stdout, "webengine: %s\n", we.isEmpty() ? "(unset)" : we.constData());
        std::fflush(stdout);
    }

    ensureSpellcheckDictionariesPath(argc, argv);
    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    {   // Bundled PDF helpers (poppler pdfinfo/pdfseparate/pdfunite, Ghostscript as gs.exe).
        const QString tools = QCoreApplication::applicationDirPath() + QStringLiteral("/tools");
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", QDir::toNativeSeparators(tools).toLocal8Bit() + ';'
                        + QDir::toNativeSeparators(tools + QStringLiteral("/gs/bin")).toLocal8Bit()
                        + (path.isEmpty() ? QByteArray() : ';' + path));
    }
#endif
    setupBundledFonts();
    app.setApplicationName(QStringLiteral("Quire"));
    app.setApplicationVersion(QStringLiteral(QUIRE_VERSION));
    app.setOrganizationName(QStringLiteral("Sociopathletic"));
    app.setOrganizationDomain(QStringLiteral("sociopathletic.com"));

    if (importScriv) {
        ScrivenerImportResult result;
        const QString inPath = QString::fromLocal8Bit(importIn);
        const QString outPath = QString::fromLocal8Bit(importOut);
        const bool ok = ScrivenerImport::importProject(inPath, outPath, &result);
        const QString inName = result.inName.isEmpty() ? QFileInfo(inPath).fileName() : result.inName;
        const QString outName = result.outName.isEmpty() ? QFileInfo(outPath).fileName() : result.outName;
        std::fprintf(stdout,
                     "import-scriv: in=%s  out=%s  scenes=%d  folders=%d  notes=%d  health: %s\n",
                     qPrintable(inName), qPrintable(outName), result.scenes, result.folders,
                     result.notes, ok ? "ok" : "fail");
        if (!result.error.isEmpty())
            std::fprintf(stderr, "import-scriv-error: %s\n", qPrintable(result.error));
        std::fflush(stdout);
        std::fflush(stderr);
        return ok ? 0 : 1;
    }

    QuireFrame frame;
    if (compileOneShot) {
        return frame.runHeadlessCompile(QString::fromLocal8Bit(compileDir));
    }
    if (printProof) {
        return frame.runPrintProof(QString::fromLocal8Bit(printProofDir));
    }
    frame.show();
    frame.raise();
    frame.activateWindow();

    if (listen) {
        QTimer::singleShot(30000, &app, []() {
            std::fprintf(stdout, "health: timeout\n");
            std::fflush(stdout);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}