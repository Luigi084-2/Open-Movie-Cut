// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioInput.h"
#include "media/Ff.h"
#ifdef Q_OS_MACOS
#include "MacCapture.h"
#endif
#include <atomic>
#include <cmath>
#include <vector>
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#include "miniaudio.h"

namespace omc {
namespace {

struct Context {
    ma_context c{};
    bool ok = false;
    Context() { ok = ma_context_init(nullptr, 0, nullptr, &c) == MA_SUCCESS; }
    ~Context() { if (ok) ma_context_uninit(&c); }
};

bool isMonitor(const char *name) { return QString::fromUtf8(name).startsWith("Monitor of "); } // PulseAudio and PipeWire

template <class F> void each(Context &x, F f) // f(info, playback)
{
    ma_device_info *out, *in;
    ma_uint32 no, ni;
    if (!x.ok || ma_context_get_devices(&x.c, &out, &no, &in, &ni) != MA_SUCCESS) return;
    for (ma_uint32 i = 0; i < no; ++i) f(out[i], true);
    for (ma_uint32 i = 0; i < ni; ++i) f(in[i], false);
}

} // namespace

SoundDevices SoundDevices::list()
{
    Context x;
    SoundDevices l;
    each(x, [&](const ma_device_info &i, bool out) {
#ifdef Q_OS_MACOS
        if (out) return;                             // everything the computer plays, whatever the output
#endif
        if (out) l.outputs << QString::fromUtf8(i.name);
        else if (!isMonitor(i.name)) l.microphones << QString::fromUtf8(i.name);
    });
    return l;
}

struct AudioInput::Impl {
    static constexpr uint64_t kSize = 1 << 17;       // frames, more than a second at any usual rate
    std::vector<float> ring = std::vector<float>(kSize * 2);
    std::atomic<uint64_t> written{0}, taken{0};
    Context context;
    ma_device device{};
    bool open = false;
    int rate = kRate;
    ff::Swr swr;
    bool primed = false;
    double level = 0, speed = 1;                     // average waiting, in seconds
    int since = 0;
    std::vector<float> in;
    std::vector<double> fifo;
#ifdef Q_OS_MACOS
    std::unique_ptr<MacCapture> computer;            // last: stops before the rest goes away
#endif

    static void callback(ma_device *dev, void *, const void *input, ma_uint32 n)
    {
        if (input) static_cast<Impl *>(dev->pUserData)->push(static_cast<const float *>(input), n);
    }
    void push(const float *p, uint32_t n)
    {
        const uint64_t w = written.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < n; ++i) { const size_t k = size_t((w + i) % kSize) * 2; ring[k] = p[i * 2]; ring[k + 1] = p[i * 2 + 1]; }
        written.store(w + n, std::memory_order_release);
    }
    void prepare()
    {
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        SwrContext *s = nullptr;
        if (swr_alloc_set_opts2(&s, &st, AV_SAMPLE_FMT_DBL, kRate, &st, AV_SAMPLE_FMT_FLT, rate, 0, nullptr) < 0) return;
        swr.reset(s);
        av_opt_set_int(s, "filter_size", 64, 0); av_opt_set_int(s, "phase_shift", 12, 0); av_opt_set_double(s, "cutoff", 0.97, 0);
        av_opt_set_int(s, "linear_interp", 1, 0); av_opt_set_int(s, "exact_rational", 0, 0);
        av_opt_set_int(s, "flags", SWR_FLAG_RESAMPLE, 0); // always through the resampler, so that its speed can be adjusted
        if (swr_init(s) < 0) swr.reset();
    }
};

AudioInput::AudioInput(int rate) : d(std::make_unique<Impl>()) { d->rate = rate; d->prepare(); }

AudioInput::AudioInput(const QString &name, bool desktop) : d(std::make_unique<Impl>())
{
#ifdef Q_OS_MACOS
    if (desktop) {
        MacCapture::Wanted w;
        w.kind = MacCapture::Kind::Sound; w.cursor = false;
        d->prepare();
        d->computer = std::make_unique<MacCapture>(w, MacCapture::Picture(), [i = d.get()](const float *p, int n) { i->push(p, uint32_t(n)); });
        return;
    }
#endif
#ifdef Q_OS_WIN
    const bool loopback = desktop;
#else
    const bool loopback = false;                     // the "monitor" of an output is an ordinary input there
#endif
    ma_device_id id{};
    bool found = false;
    QString wanted = name;
    if (desktop && !loopback) {
        if (name.isEmpty()) each(d->context, [&](const ma_device_info &i, bool out) { if (out && i.isDefault) wanted = QString::fromUtf8(i.name); });
        wanted = "Monitor of " + wanted;
    }
    each(d->context, [&](const ma_device_info &i, bool out) { if (!found && out == loopback && !wanted.isEmpty() && QString::fromUtf8(i.name) == wanted) { id = i.id; found = true; } });
    if (!d->context.ok || (desktop && !loopback && !found) || (!name.isEmpty() && !found)) return;
    ma_device_config c = ma_device_config_init(loopback ? ma_device_type_loopback : ma_device_type_capture);
    c.capture.pDeviceID = found ? &id : nullptr;
    c.capture.format = ma_format_f32; c.capture.channels = 2; c.sampleRate = 0; // the rate of the card
    c.periodSizeInMilliseconds = 10; c.dataCallback = Impl::callback; c.pUserData = d.get();
    if (ma_device_init(&d->context.c, &c, &d->device) != MA_SUCCESS) return;
    d->rate = int(d->device.sampleRate);
    d->prepare();
    d->open = true;
    if (ma_device_start(&d->device) != MA_SUCCESS) { ma_device_uninit(&d->device); d->open = false; }
}

AudioInput::~AudioInput() { if (d->open) ma_device_uninit(&d->device); }
bool AudioInput::ok() const
{
#ifdef Q_OS_MACOS
    if (d->computer) return d->computer->running();
#endif
    return d->open;
}
double AudioInput::speed() const { return d->speed; }
void AudioInput::push(const float *p, int n) { d->push(p, uint32_t(n)); }

void AudioInput::read(double *out, int n)
{
    constexpr double kTarget = 0.035;                // waiting sound: survives the usual hiccups
    std::fill(out, out + n * 2, 0.0);
    if (!d->swr) return;
    const uint64_t w = d->written.load(std::memory_order_acquire);
    uint64_t r = d->taken;
    double wait = double(w - r) / d->rate + double(d->fifo.size() / 2) / kRate;
    if (!d->primed) {
        if (wait < kTarget) return;
        d->primed = true; d->level = kTarget; d->since = 0;
        r = w - uint64_t(kTarget * d->rate); d->fifo.clear();
    } else if (wait > 0.25) {                        // the computer froze: catch up at once
        r = w - uint64_t(kTarget * d->rate); d->fifo.clear(); wait = d->level = kTarget;
    }
    // Slow control: at most 0.4 %, far below what the ear can notice.
    d->level += (wait - d->level) * 0.01;
    if ((d->since += n) >= kRate / 10) {
        d->since = 0;
        const double fix = std::clamp((d->level - kTarget) * 0.25, -0.004, 0.004); // > 0: too much waiting, play faster
        d->speed = 1 + fix;
        swr_set_compensation(d->swr.get(), -int(std::lround(fix * kRate)), kRate);
    }
    while (d->fifo.size() < size_t(n) * 2) {
        const uint32_t k = uint32_t(std::min<uint64_t>(w - r, uint64_t(d->rate) / 100));
        if (!k) break;
        d->in.resize(size_t(k) * 2);
        for (uint32_t i = 0; i < k; ++i) { const size_t j = size_t((r + i) % Impl::kSize) * 2; d->in[i * 2] = d->ring[j]; d->in[i * 2 + 1] = d->ring[j + 1]; }
        r += k;
        const int room = int(int64_t(k) * kRate / d->rate) + 256;
        const size_t had = d->fifo.size();
        d->fifo.resize(had + size_t(room) * 2);
        uint8_t *o[1] = {reinterpret_cast<uint8_t *>(d->fifo.data() + had)};
        const uint8_t *p[1] = {reinterpret_cast<const uint8_t *>(d->in.data())};
        const int got = swr_convert(d->swr.get(), o, room, p, int(k));
        d->fifo.resize(had + size_t(std::max(0, got)) * 2);
    }
    d->taken = r;
    const size_t have = std::min(d->fifo.size(), size_t(n) * 2);
    std::copy_n(d->fifo.begin(), have, out);
    d->fifo.erase(d->fifo.begin(), d->fifo.begin() + ptrdiff_t(have));
    if (have < size_t(n) * 2) d->primed = false;     // ran dry: start again with a full margin
}

} // namespace omc
