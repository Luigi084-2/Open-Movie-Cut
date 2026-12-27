// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"
#include "Theme.h"
#include "engine/Exporter.h"
#include "media/Ff.h"
#include <cmath>
#include <QApplication>
#include <QCommandLineParser>
#include <QFileOpenEvent>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QSettings>
#include <QTextStream>
#include <QTimer>
#include <QTranslator>

using namespace omc;

// macOS gives the files opened from the Finder this way, not on the command line.
class Application : public QApplication {
public:
    using QApplication::QApplication;
    void setWindow(MainWindow *w) { m_window = w; if (!m_waiting.isEmpty()) open(); }
    bool event(QEvent *e) override
    {
        if (e->type() != QEvent::FileOpen) return QApplication::event(e);
        if (const QString f = static_cast<QFileOpenEvent *>(e)->file(); !f.isEmpty()) {
            if (m_waiting.isEmpty() && m_window) QTimer::singleShot(0, this, &Application::open); // several files come one by one
            m_waiting << f;
        }
        return true;
    }
private:
    void open() { const QStringList l = std::exchange(m_waiting, {}); if (m_window && !l.isEmpty()) m_window->importFiles(l); }
    QStringList m_waiting;
    MainWindow *m_window = nullptr;
};

// open-movie-cut project.omc --export movie.mp4 [--encoder h264_nvenc]
static int exportFromCommandLine(const QString &project, const QString &out, const QString &encoder, double fps)
{
    QTextStream err(stderr);
    Project p; QString e;
    if (!Document::read(project, p, &e)) { err << e << Qt::endl; return 1; }
    ExportSettings s;
    s.path = out; s.width = p.width; s.height = p.height;
    if (!encoder.isEmpty()) s.encoder = encoder;
    if (fps > 0) s.fps = {int(std::lround(std::clamp(fps, 1.0, double(kMaxFps)) * 1000)), 1000};
    const QString ext = QFileInfo(out).suffix().toLower();
    s.video = QStringList{"mp4", "mov", "mkv"}.contains(ext);
    for (const char *q : {"seq_png", "seq_tiff", "seq_exr"}) if (ext == sequenceSuffix(q)) { s.video = true; s.encoder = q; } // numbered pictures
    for (const char *c : {"aac", "mp3", "opus", "flac", "pcm"}) if (SoundCodec::find(c)->fits(ext)) { s.audioCodec = c; break; }
    Exporter x;
    QObject::connect(&x, &Exporter::progress, &x, [&](qint64 d, qint64 t, double fps) { err << '\r' << d << '/' << t << "  " << int(fps) << " fps   " << Qt::flush; }, Qt::DirectConnection);
    const bool ok = x.run(p, s, &e);
    err << Qt::endl << (ok ? QString("OK") : e) << Qt::endl;
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    Application app(argc, argv);
    QApplication::setOrganizationName("Open-Movie-Cut");
    QApplication::setApplicationName("Open-Movie-Cut");
    QApplication::setApplicationVersion(OMC_VERSION);
    QApplication::setDesktopFileName("open-movie-cut");
    av_log_set_level(qEnvironmentVariableIsSet("OMC_DEBUG") ? AV_LOG_INFO : AV_LOG_FATAL);

    QCommandLineParser args;
    args.addHelpOption(); args.addVersionOption();
    args.addPositionalArgument("files", "Project (.omc) or media files");
    const QCommandLineOption fr("fps", "Pictures per second of the exported film; the missing ones are generated", "number"), ex("export", "Export the project without opening a window", "file"), en("encoder", "Encoder name (see FFmpeg)", "name");
    args.addOptions({ex, en, fr});
    args.process(app);
    const auto files = args.positionalArguments();
    if (args.isSet(ex)) return files.isEmpty() ? 1 : exportFromCommandLine(files.first(), args.value(ex), args.value(en), args.value(fr).toDouble());

    QTranslator tr, qtTr;
    const QString lang = QSettings().value("language").toString();
    const QLocale loc = lang.isEmpty() ? QLocale::system() : QLocale(lang);
    if (tr.load(loc, "omc", "_", ":/i18n")) app.installTranslator(&tr);
    if (qtTr.load(loc, "qtbase", "_", QLibraryInfo::path(QLibraryInfo::TranslationsPath)) || qtTr.load(loc, "qtbase", "_", QCoreApplication::applicationDirPath() + "/../Resources/translations") || qtTr.load(loc, "qt", "_", QCoreApplication::applicationDirPath() + "/translations"))
        app.installTranslator(&qtTr);
    theme::apply(app);
    app.setWindowIcon(QIcon(":/open-movie-cut.svg"));

    MainWindow w;
    w.show();
    if (!files.isEmpty()) w.importFiles(files);
    else w.offerRecovery();
    w.resumeAfterUpdate(files.isEmpty());
    app.setWindow(&w);
    const int code = app.exec();
    app.setWindow(nullptr);
    return code;
}
