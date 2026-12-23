// SPDX-License-Identifier: GPL-3.0-or-later
// Moving pictures for the studio. Each feed has its own thread and always
// offers its latest picture, so a slow camera never holds back the rest.
#pragma once
#include "LiveModel.h"
#include <QImage>
#include <atomic>
#include <mutex>
#include <thread>

namespace omc {

class Feed {
public:
    // project: the timeline being edited, for SourceKind::Project without a file.
    static std::shared_ptr<Feed> open(const LiveSource &, const LiveSetup &, Snapshot project);
    static QString identity(const LiveSource &, const LiveSetup &); // two sources with the same one share a feed
    virtual ~Feed() = default;
    QImage picture() const { std::lock_guard l(m_mutex); return m_picture; }
    QString error() const { std::lock_guard l(m_mutex); return m_error; }
    Snapshot movie() const { return m_movie; }      // has sound
    int64_t startUs() const { return m_startUs; }
protected:
    void show(QImage im) { std::lock_guard l(m_mutex); m_picture = std::move(im); m_error.clear(); }
    void complain(const QString &e) { std::lock_guard l(m_mutex); m_error = e; }
    mutable std::mutex m_mutex;
    QImage m_picture;
    QString m_error;
    Snapshot m_movie;
    int64_t m_startUs = 0;
};

int64_t liveNow(); // microseconds, common clock of the studio

struct CaptureChoice { QString target, label; };
QList<CaptureChoice> screenChoices();
QList<CaptureChoice> windowChoices();
QList<CaptureChoice> cameraChoices();

} // namespace omc
