// SPDX-License-Identifier: GPL-3.0-or-later
// The live studio: assembles the scene at a steady pace, mixes the sound,
// encodes once and sends the result to any number of destinations.
#pragma once
#include "AudioInput.h"
#include "Feed.h"
#include "Sink.h"
#include "render/Compositor.h"
#include <QHash>
#include <QObject>
#include <QTimer>
#include <condition_variable>
#include <map>

namespace omc {

struct LiveLevels { QHash<QString, QPair<float, float>> channels; float left = 0, right = 0; }; // peaks by input id; the mix
struct LiveStats {
    double fps = 0, renderMs = 0;
    int late = 0, dropped = 0;               // pictures not drawn in time; not encoded in time
    struct Out { QString name; Sink::Stats s; };
    std::vector<Out> live;
    std::optional<Sink::Stats> record;
};

class LiveEngine : public QObject {
    Q_OBJECT
public:
    explicit LiveEngine(QObject *parent = nullptr, bool devices = true); // devices = false: sound comes from input() only
    ~LiveEngine() override;
    void setSetup(LiveSnapshot, Snapshot timeline = {});
    void show(const QString &scene, bool animated = true);
    QString scene() const;
    void restart(const QString &source);     // a movie, from its first picture; a capture, opened again

    struct Target { QString name, url; };    // complete address, key included
    bool goLive(const std::vector<Target> &, QString *error);
    void endLive();
    bool record(const QString &path, QString *error);
    void endRecord();                        // recorded() follows
    bool live() const { return !m_live.empty(); }
    bool recording() const { return bool(m_file); }
    LiveStats stats();
    LiveLevels levels();                     // since the last call
    QString error(const QString &source) const;
    QSizeF size(const QString &source) const; // of its picture, empty when it has none
    AudioInput *input(const QString &id);    // for the tests
    QString backend() const { return m_backend; }
signals:
    void picture(const QImage &);
    void recorded(const QString &path, const QString &error);
private:
    struct Encoding;
    void pictures();
    void sound();
    void sync(const QString &coming = {}); // coming: scene about to be shown                             // opens and closes what the scenes need
    bool startEncoding(QString *error);
    void stopEncodingIfIdle();
    std::vector<Item> layers(const LiveSetup &, const QString &scene);
    QImage compose(const LiveSetup &, const QString &scene, QSize);

    const bool m_devices;
    mutable std::mutex m_mutex;              // guards what follows
    LiveSnapshot m_setup;
    Snapshot m_timeline;
    QString m_scene, m_previous; int64_t m_changed = 0;
    std::map<QString, std::shared_ptr<Feed>> m_feeds;       // by identity
    std::map<QString, std::shared_ptr<AudioInput>> m_inputs; // by id + device
    LiveLevels m_levels;
    std::shared_ptr<Encoding> m_encoding;
    std::vector<std::pair<QString, std::shared_ptr<Sink>>> m_live;
    std::shared_ptr<Sink> m_file;
    QHash<QString, QPair<QString, int64_t>> m_broken;
    std::shared_ptr<void> m_cache;

    std::atomic<bool> m_quit{false};
    std::atomic<int64_t> m_start{0};
    std::atomic<double> m_fps{0}, m_ms{0};
    std::atomic<int> m_late{0}, m_dropped{0};
    std::unique_ptr<Compositor> m_comp;
    QString m_backend;
    QTimer m_check;
    std::thread m_video, m_audio;
};

} // namespace omc
