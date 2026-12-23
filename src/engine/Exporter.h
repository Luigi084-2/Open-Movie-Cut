// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QObject>
#include <atomic>
#include <thread>
#include <vector>

namespace omc {

struct EncoderInfo {
    QString id;     // FFmpeg name, e.g. h264_nvenc
    QString label;
    bool gpu = false;
    bool tenBits = false;
};

// Editing formats: heavy files, always 10 bits.
inline bool masterCodec(const QString &id) { return id.startsWith("prores") || id.startsWith("dnxhr"); }

// Numbered pictures in a folder: seq_png, seq_tiff, seq_exr.
inline bool sequenceCodec(const QString &id) { return id.startsWith("seq_"); }
inline QString sequenceSuffix(const QString &id) { return id == "seq_exr" ? "exr" : id == "seq_tiff" ? "tif" : "png"; }
// Folder where the pictures of "/x/film.png" go: /x/film
QString sequenceFolder(const QString &path);

// Encoders that really open on this machine (tried in parallel; may take a second).
std::vector<EncoderInfo> availableEncoders();

// Sound codecs. Compressed ones are the default; lossless is a choice.
struct SoundCodec {
    const char *id;              // aac, mp3, opus, flac, alac, pcm, float
    bool lossless;
    const char *containers;      // file extensions that can hold it
    static const SoundCodec *find(const QString &id);
    bool fits(const QString &extension) const;
    int rate(int wanted) const;  // nearest rate the codec accepts
};

struct ExportSettings {
    int depth = 8;               // 8 or 10 bits per channel
    QString range = "sdr";       // sdr, hlg or pq; the last two need an HDR project and 10 bits
    bool subtitleFile = false;   // subtitles in a separate .srt file instead of in the picture
    bool video = true;           // false: sound file only
    QString audioCodec = "aac";
    int audioBits = 24;          // lossless codecs: 16, 24 or 32
    int audioRate = 0;           // 0: project rate
    QString path;
    QString encoder = "libx264";
    int width = 1920, height = 1080;
    bool alpha = false;          // numbered pictures: keep what is empty transparent
    int quality = 20;            // constant quality, lower is better (H.264 scale)
    int audioKbps = 256;         // compressed codecs
    Rational fps{0, 1};          // pictures per second; 0: those of the project
    Fill fill = Fill::Generate;  // with another fps: what goes between the pictures of the files
    int64_t from = 0, to = 0;    // frames, to = 0: whole project
};

// Four-stage pipeline: decode -> composite -> convert -> encode, one thread per
// stage, each of them multithreaded internally.
class Exporter : public QObject {
    Q_OBJECT
public:
    explicit Exporter(QObject *parent = nullptr) : QObject(parent) {}
    ~Exporter() override;
    void start(Snapshot, ExportSettings);
    void cancel() { m_cancel = true; }
    bool running() const { return m_running; }
    // Synchronous version, also used by the command line and the tests.
    bool run(const Project &, ExportSettings, QString *error);
    static bool writePicture(const QImage &, const QString &path, bool alpha, bool hdr); // 16 bits; .exr: linear light
signals:
    void progress(qint64 done, qint64 total, double fps);
    void finished(bool ok, const QString &error);
private:
    bool runSequence(Project, ExportSettings, QString *error);
    std::thread m_thread;
    std::atomic<bool> m_cancel{false}, m_running{false};
};

} // namespace omc
