// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QImage>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace omc {

// Real-time playback. Pictures are rendered ahead of time by a worker thread,
// sound is mixed by another one, and the sound card is the master clock:
// late pictures are dropped, never the sound.
class Playback : public QObject {
    Q_OBJECT
public:
    explicit Playback(std::function<Snapshot()> source, QObject *parent = nullptr);
    ~Playback() override;
    bool playing() const { return m_playing; }
    int64_t position() const { return m_position; }
    QString backend() const;
    void setPreviewHeight(int h); // 0 = project size
    void setExclusive(bool on) { if (on != m_exclusive) { pause(); m_exclusive = on; } } // sound card without any system mixer
public slots:
    void play();
    void pause();
    void toggle() { m_playing ? pause() : play(); }
    void seek(qint64 frame);
    void refresh();               // the project changed
signals:
    void frameReady(const QImage &, qint64 frame);
    void positionChanged(qint64 frame);
    void playingChanged(bool);
    void levels(float left, float right);
    void backendReady(const QString &);
    void outputReady(const QString &rate); // what the sound card really runs at; empty = no card
private:
    struct Audio;
    void renderLoop();
    void audioLoop(int64_t startSample);
    void startAudio();
    void stopAudio();
    double clockFrame() const;
    void tick();
    QSize outSize(const Project &) const;

    std::function<Snapshot()> m_source;
    std::unique_ptr<Audio> m_audio;
    std::thread m_render, m_mix;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    struct Ready { int64_t frame; QImage image; };
    std::deque<Ready> m_ready;
    int64_t m_want = 0;           // still frame requested while paused
    std::atomic<bool> m_dirty{true}; // also stops the refining of a 3D object
    bool m_quit = false;
    uint64_t m_generation = 0;    // bumped by seeks and edits
    bool m_exclusive = false;
    int64_t m_next = 0;           // next frame to render while playing
    std::atomic<bool> m_playing{false};
    std::atomic<int64_t> m_position{0};
    std::atomic<int64_t> m_startFrame{0};
    std::atomic<int> m_height{540};
    QString m_backend;
    QTimer m_timer;
};

} // namespace omc
