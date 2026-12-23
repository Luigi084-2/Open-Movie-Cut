// SPDX-License-Identifier: GPL-3.0-or-later
// One destination of the encoded picture and sound: a file or a server.
// A slow or broken server never holds back the others.
#pragma once
#include "media/Ff.h"
extern "C" {
#include <libavcodec/bsf.h>
}
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace omc {

class Sink {
public:
    enum class State { Connecting, Running, Retrying, Failed, Stopped };
    struct Stats { State state; double kbps; int64_t bytes; int lost; double seconds; QString error; };
    // params: as given by the encoders, copied. A file gives up on an error, a server is called again.
    Sink(QString url, QString format, bool file, const AVCodecContext *video, const AVCodecContext *audio);
    ~Sink();                                  // writes what is waiting, then closes
    void push(const AVPacket *, bool video);  // time base of its encoder
    void close();                             // writes what is waiting; stats() stays readable
    Stats stats() const;
    const QString &url() const { return m_url; }
private:
    struct Entry { ff::Packet p; bool video; };
    void run();
    bool session();                           // false: stop for good
    static int interrupted(void *);
    QString m_url, m_format;
    bool m_file;
    AVCodecParameters *m_par[2]{};
    AVRational m_tb[2]{};
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Entry> m_queue;
    int64_t m_waiting = 0, m_limit = 0;       // bytes
    bool m_needKey = true, m_end = false;
    std::atomic<int64_t> m_deadline{0};       // of the network operation in progress
    std::atomic<State> m_state{State::Connecting};
    std::atomic<int64_t> m_bytes{0}, m_begun{0};
    std::atomic<int> m_lost{0};
    std::atomic<double> m_kbps{0};
    QString m_error;
    std::thread m_thread;
};

} // namespace omc
