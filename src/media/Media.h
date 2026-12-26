// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Ff.h"
#include "SoundSource.h"
#include "core/Model.h"
#include <QImage>
#include <functional>
#include <future>
#include <memory>
#include <vector>

namespace omc {

// Reads the properties of a file. Returns false if it holds nothing usable.
bool probeMedia(const QString &path, MediaItem &out, QString *error);
bool looksLikeMedia(const QString &path);
QString mediaFileFilter();
// Still images, orientation applied, at most maxSide pixels on the long side.
// 16 bits per channel when the file has more than 8.
QImage loadStill(const QString &path, int maxSide);
// Numbered pictures (shot.0001.exr, shot.0002.exr…): the first of them, or empty when the file is alone.
QString sequenceStart(const QString &path, int *count = nullptr);
bool probeSequence(const QString &path, Rational fps, MediaItem &out, QString *error);
void setGpuDecoding(bool);
bool gpuDecoding();

// Frame-accurate video reader. Not thread-safe; owned by one thread at a time.
class VideoDecoder {
public:
    // A picture file is read as a sequence, unless `still`.
    explicit VideoDecoder(const QString &path, int threads = 0, bool still = false);
    bool valid() const { return m_codec != nullptr; }
    // The picture shown at time t (seconds), fitted inside maxSize. deep: 16 bits
    // per channel if the file has more than 8.
    QImage frameAt(double t, QSize maxSize, bool deep = false);
    // Same, and the picture that comes next in the file. part: where t falls between the two, 0..1.
    // The second one is null when there is nothing to put in between.
    QImage pairAt(double t, QSize maxSize, bool deep, QImage &after, double &part);
    // Same as pairAt, for a clip played backwards: a group of pictures is read forwards, then kept.
    QImage backwardsAt(double t, QSize maxSize, bool deep, QImage &after, double &part);
    bool holds(double t) const { return m_back.holds(t); }
    // Next picture in file order, for transcoding. False at the end.
    bool next(QImage &out, double &time, QSize maxSize);
    double position() const { return m_curTime; }
private:
    bool decodeNext();   // fills m_next
    bool seek(double t);
    bool open(const QString &path, bool still, bool gpu);
    QImage convert(const AVFrame *, QSize maxSize, bool deep);
    QImage convertLight(const AVFrame *, QSize size); // floating point, linear
    bool usesGpu() const { return m_hw != AV_PIX_FMT_NONE; }
    ff::Format m_fmt; ff::Codec m_codec; ff::Sws m_sws;
    ff::Frame m_cur, m_next; ff::Packet m_pkt;
    int m_stream = -1, m_rotation = 0;
    double m_tb = 0, m_t0 = 0, m_curTime = -1, m_nextTime = -1, m_step = 0.04;
    bool m_eof = false, m_flushing = false, m_haveCur = false, m_haveNext = false;
    int m_swsKey[7] = {};
    AVPixelFormat m_hw = AV_PIX_FMT_NONE; ff::Buffer m_device;
    int m_threads;
    // Pictures for backwardsAt. The group before is read ahead, by another decoder.
    struct Group { std::vector<std::pair<double, QImage>> pictures; double end = 0; QSize size; bool deep = false; bool holds(double t) const { return !pictures.empty() && t + 0.002 >= pictures.front().first && t < end; } };
    Group group(double t, QSize maxSize, bool deep);
    QString m_path; bool m_still = false;
    Group m_back;
    std::unique_ptr<VideoDecoder> m_helper; std::future<Group> m_before; // in this order: the work ends before its decoder goes
    QImage m_ahead; double m_aheadTime = -1; QSize m_aheadSize; bool m_aheadDeep = false;
    QImage m_last; double m_lastTime = -1; QSize m_lastSize; bool m_lastDeep = false;
};

// Sample-accurate audio reader: stereo, 64-bit float. At the native rate of the
// file, samples come out bit for bit; otherwise SoX resamples in high quality.
class AudioDecoder : public SoundSource {
public:
    AudioDecoder(const QString &path, int rate, bool best = true);
    bool valid() const { return m_codec != nullptr; }
    // Interleaved stereo from sample position pos; missing samples are silent.
    void read(int64_t pos, int frames, double *out) override;
private:
    bool decodeMore();
    void seek(int64_t pos);
    ff::Format m_fmt; ff::Codec m_codec; ff::Swr m_swr;
    ff::Frame m_frame; ff::Packet m_pkt;
    int m_stream = -1;
    double m_tb = 0, m_t0 = 0;
    std::vector<double> m_fifo; int64_t m_fifoPos = 0; // position of m_fifo[0]
    bool m_eof = false, m_flushing = false, m_sync = true;
    int m_rate; bool m_best;
    int m_inRate = 0, m_inFmt = -1, m_inCh = 0;
};

// Peak envelope for waveforms: kPeaksPerSecond values in 0..1.
constexpr int kPeaksPerSecond = 100;
std::vector<float> computePeaks(const QString &path, double duration, const std::function<bool()> &cancelled);

} // namespace omc
