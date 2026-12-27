// SPDX-License-Identifier: GPL-3.0-or-later
#include "FrameGen.h"
#include "MoltenVk.h"
#include "core/Parallel.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#ifdef OMC_FRAMEGEN
#include <gpu.h>
#include <layer.h>
#include <net.h>
#include <pipeline.h>
#endif

namespace omc {

template <class T> static void mixRows(const QImage &a, const QImage &b, QImage &o, float t)
{
    uchar *bits = o.bits(); const auto stride = o.bytesPerLine();
    parallelFor(a.height(), [&](int y) {
        const T *p = reinterpret_cast<const T *>(a.constScanLine(y)), *q = reinterpret_cast<const T *>(b.constScanLine(y));
        T *d = reinterpret_cast<T *>(bits + y * stride);
        for (int x = 0; x < a.width() * 4; ++x) d[x] = T(float(p[x]) + (float(q[x]) - float(p[x])) * t + .5f);
    });
}

QImage mixPictures(const QImage &a, const QImage &b, double t)
{
    if (a.isNull() || a.size() != b.size() || a.format() != b.format()) return t < .5 ? a : b;
    QImage o(a.size(), a.format());
    if (o.isNull()) return a;
    if (a.depth() == 64) mixRows<quint16>(a, b, o, float(t)); else mixRows<uchar>(a, b, o, float(t));
    return o;
}

#ifdef OMC_FRAMEGEN

namespace {

// Moves a picture along a field of vectors. After "warp" of rife-ncnn-vulkan, MIT licence, (c) nihui.
const char kWarp[] = R"(#version 450
layout (binding = 0) readonly buffer image_blob { sfp image_data[]; };
layout (binding = 1) readonly buffer flow_blob { sfp flow_data[]; };
layout (binding = 2) writeonly buffer top_blob { sfp top_data[]; };
layout (push_constant) uniform parameter { int w; int h; int c; int cstep; int flowstep; int outstep; } p;
void main()
{
    ivec3 g = ivec3(gl_GlobalInvocationID);
    if (g.x >= p.w || g.y >= p.h || g.z >= p.c) return;
    int i = g.y * p.w + g.x;
    float x = clamp(float(g.x) + float(buffer_ld1(flow_data, i)), 0.0, float(p.w - 1));
    float y = clamp(float(g.y) + float(buffer_ld1(flow_data, p.flowstep + i)), 0.0, float(p.h - 1));
    int x0 = int(x); int y0 = int(y); int x1 = min(x0 + 1, p.w - 1); int y1 = min(y0 + 1, p.h - 1);
    float a = x - float(x0); float b = y - float(y0);
    int o = g.z * p.cstep;
    float v = mix(mix(float(buffer_ld1(image_data, o + y0 * p.w + x0)), float(buffer_ld1(image_data, o + y0 * p.w + x1)), a),
                  mix(float(buffer_ld1(image_data, o + y1 * p.w + x0)), float(buffer_ld1(image_data, o + y1 * p.w + x1)), a), b);
    buffer_st1(top_data, g.z * p.outstep + i, afp(v));
}
)";

class Warp : public ncnn::Layer {
public:
    Warp() { support_vulkan = true; support_packing = false; support_vulkan_packing = false; }
    int create_pipeline(const ncnn::Option &opt) override
    {
        if (!vkdev || !opt.use_vulkan_compute) return 0;
        std::vector<uint32_t> code;
        if (const int r = ncnn::compile_spirv_module(kWarp, int(sizeof kWarp - 1), opt, code)) return r;
        m_pipe = new ncnn::Pipeline(vkdev);
        m_pipe->set_optimal_local_size_xyz(8, 8, 1);
        return m_pipe->create(code.data(), code.size() * 4, {});
    }
    int destroy_pipeline(const ncnn::Option &) override { delete m_pipe; m_pipe = nullptr; return 0; }
    int forward(const std::vector<ncnn::Mat> &in, std::vector<ncnn::Mat> &out, const ncnn::Option &opt) const override
    {
        const ncnn::Mat &im = in[0], &flow = in[1];
        const int w = im.w, h = im.h, n = im.c;
        out[0].create(w, h, n, 4u, opt.blob_allocator);
        if (out[0].empty()) return -100;
        const float *fx = flow.channel(0), *fy = flow.channel(1);
        parallelFor(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                const float sx = std::clamp(float(x) + fx[i], 0.f, float(w - 1)), sy = std::clamp(float(y) + fy[i], 0.f, float(h - 1));
                const int x0 = int(sx), y0 = int(sy), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
                const float a = sx - float(x0), b = sy - float(y0);
                for (int c = 0; c < n; ++c) {
                    const float *r0 = im.channel(c).row(y0), *r1 = im.channel(c).row(y1);
                    float *o = const_cast<float *>(static_cast<const float *>(out[0].channel(c)));
                    o[i] = (r0[x0] * (1 - a) + r0[x1] * a) * (1 - b) + (r1[x0] * (1 - a) + r1[x1] * a) * b;
                }
            }
        }, opt.num_threads);
        return 0;
    }
    int forward(const std::vector<ncnn::VkMat> &in, std::vector<ncnn::VkMat> &out, ncnn::VkCompute &cmd, const ncnn::Option &opt) const override
    {
        const ncnn::VkMat &im = in[0], &flow = in[1];
        out[0].create(im.w, im.h, im.c, im.elemsize, im.elempack, opt.blob_vkallocator);
        if (out[0].empty()) return -100;
        std::vector<ncnn::vk_constant_type> k(6);
        k[0].i = im.w; k[1].i = im.h; k[2].i = im.c; k[3].i = int(im.cstep); k[4].i = int(flow.cstep); k[5].i = int(out[0].cstep);
        cmd.record_pipeline(m_pipe, {im, flow, out[0]}, k, out[0]);
        return 0;
    }
private:
    ncnn::Pipeline *m_pipe = nullptr;
};
ncnn::Layer *makeWarp(void *) { return new Warp; }

QString modelFolder()
{
    const QString here = QCoreApplication::applicationDirPath();
    for (const QString &d : {here + "/models", here + "/../models", here + "/../Resources/models", QStringLiteral(OMC_MODEL_DIR)})
        if (QFile::exists(d + "/flownet.bin") && QFile::exists(d + "/flownet.param")) return d;
    return {};
}

// Copy of a picture for the network: three planes, 0..1.
ncnn::Mat planes(const QImage &im, int w, int h)
{
    const QImage s = im.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
    ncnn::Mat m(w, h, 3);
    if (m.empty() || s.isNull()) return {};
    for (int c = 0; c < 3; ++c) for (int y = 0; y < h; ++y) {
        const uchar *p = s.constScanLine(y) + c;
        float *o = m.channel(c).row(y);
        for (int x = 0; x < w; ++x) o[x] = float(p[x * 4]) / 255.f;
    }
    return m;
}

struct Px { float v[4]; };

template <class T> Px bilinear(const uchar *bits, qsizetype stride, int w, int h, float x, float y)
{
    x = std::clamp(x, 0.f, float(w - 1)); y = std::clamp(y, 0.f, float(h - 1));
    const int i = std::min(int(x), std::max(0, w - 2)), j = std::min(int(y), std::max(0, h - 2)), r = w > 1 ? 4 : 0;
    const float a = x - float(i), b = y - float(j);
    const T *p = reinterpret_cast<const T *>(bits + j * stride) + i * 4, *q = h > 1 ? reinterpret_cast<const T *>(bits + (j + 1) * stride) + i * 4 : p;
    Px o;
    for (int c = 0; c < 4; ++c) o.v[c] = (float(p[c]) * (1 - a) + float(p[c + r]) * a) * (1 - b) + (float(q[c]) * (1 - a) + float(q[c + r]) * a) * b;
    return o;
}

// Catmull-Rom: as sharp as the pictures around, so that real and drawn ones cannot be told apart in motion.
template <class T> Px cubic(const uchar *bits, qsizetype stride, int w, int h, float x, float y)
{
    const float fx = std::floor(x), fy = std::floor(y), a = x - fx, b = y - fy;
    const int i = int(fx), j = int(fy);
    if (i < 1 || j < 1 || i + 2 >= w || j + 2 >= h) return bilinear<T>(bits, stride, w, h, x, y);
    auto weights = [](float t, float k[4]) {
        k[0] = ((-.5f * t + 1) * t - .5f) * t; k[1] = (1.5f * t - 2.5f) * t * t + 1; k[2] = ((-1.5f * t + 2) * t + .5f) * t; k[3] = (.5f * t - .5f) * t * t;
    };
    float u[4], v[4]; weights(a, u); weights(b, v);
    Px o{{0, 0, 0, 0}};
    for (int r = 0; r < 4; ++r) {
        const T *p = reinterpret_cast<const T *>(bits + (j - 1 + r) * stride) + (i - 1) * 4;
        for (int c = 0; c < 4; ++c) o.v[c] += v[r] * (float(p[c]) * u[0] + float(p[c + 4]) * u[1] + float(p[c + 8]) * u[2] + float(p[c + 12]) * u[3]);
    }
    constexpr float top = sizeof(T) == 1 ? 255.f : 65535.f;
    for (float &c : o.v) c = std::clamp(c, 0.f, top);
    return o;
}

} // namespace

struct FrameGen::Impl {
    std::vector<uint32_t> weights; // the network reads them in place: must outlive it
    ncnn::Net net;
    bool gpu = false, real = false, ok = false;
    QString name;
    struct Prepared { qint64 key = 0; int w = 0, h = 0; ncnn::Mat m; } ready[2]; // the next picture becomes the previous one

    bool load(bool vulkan)
    {
        const QString dir = modelFolder();
        QFile p(dir + "/flownet.param");
        if (dir.isEmpty() || !p.open(QIODevice::ReadOnly)) return false;
        net.clear();
        net.opt = {};
        net.opt.num_threads = int(std::max(1u, std::thread::hardware_concurrency()));
        net.opt.use_vulkan_compute = vulkan;
        net.opt.use_fp16_arithmetic = false; // the vectors need the precision
        if (vulkan) net.set_vulkan_device(ncnn::get_default_gpu_index());
        if (net.register_custom_layer("rife.Warp", makeWarp)) return false;
        if (net.load_param_mem(p.readAll().constData())) return false;
        QFile b(dir + "/flownet.bin");
        if (!b.open(QIODevice::ReadOnly)) return false;
        const QByteArray bytes = b.readAll();
        weights.assign(size_t(bytes.size()) / 4 + 1, 0);
        std::memcpy(weights.data(), bytes.constData(), size_t(bytes.size()));
        if (net.load_model(reinterpret_cast<const unsigned char *>(weights.data())) != size_t(bytes.size())) return false;
        gpu = vulkan;
        return true;
    }
    const ncnn::Mat &prepared(const QImage &im, int w, int h, const QImage &other)
    {
        for (auto &r : ready) if (r.key == im.cacheKey() && r.w == w && r.h == h) return r.m;
        auto &r = ready[0].key == other.cacheKey() ? ready[1] : ready[0];
        r = {im.cacheKey(), w, h, planes(im, w, h)};
        return r.m;
    }
    bool vectors(const ncnn::Mat &a, const ncnn::Mat &b, float t, ncnn::Mat &flow, ncnn::Mat &mask)
    {
        ncnn::Mat time(a.w, a.h, 1);
        if (a.empty() || b.empty() || time.empty()) return false;
        time.fill(t);
        auto e = net.create_extractor();
        // Names inside the model: both vector fields, and which side to trust.
        return !e.input("in0", a) && !e.input("in1", b) && !e.input("in2", time) && !e.extract("327", flow) && !e.extract("332", mask)
            && flow.w == a.w && flow.h == a.h && flow.c == 4 && mask.w == a.w && mask.h == a.h;
    }
};

// Destroyed with the application, before the graphics driver goes away.
static std::shared_ptr<FrameGen> &instance() { static std::shared_ptr<FrameGen> i; return i; }

FrameGen::FrameGen() : d(std::make_unique<Impl>())
{
    bool vulkan = false;
    const QByteArray driver = QFile::encodeName(moltenVk());
    if (!qEnvironmentVariableIsSet("OMC_CPU") && ncnn::create_gpu_instance(driver.isEmpty() ? nullptr : driver.constData()) == 0 && ncnn::get_gpu_count() > 0) {
        const auto &g = ncnn::get_gpu_info(ncnn::get_default_gpu_index());
        d->real = g.type() != 3; // 3: a processor pretending to be a card
        vulkan = d->real || qEnvironmentVariableIsSet("OMC_VULKAN_SOFTWARE");
        if (vulkan) d->name = QString::fromUtf8(g.device_name());
    }
    d->ok = vulkan && d->load(true);
    if (!d->ok) { d->real = false; d->name = QStringLiteral("CPU"); d->ok = d->load(false); }
}

FrameGen::~FrameGen() { for (auto &r : d->ready) r = {}; d->net.clear(); }

std::shared_ptr<FrameGen> FrameGen::shared()
{
    static std::mutex m;
    static bool tried = false;
    std::lock_guard l(m);
    if (!tried) {
        tried = true;
        auto g = std::shared_ptr<FrameGen>(new FrameGen);
        if (g->d->ok) instance() = g;
        qAddPostRoutine([] { instance().reset(); ncnn::destroy_gpu_instance(); });
    }
    return instance();
}

bool FrameGen::available() { return !modelFolder().isEmpty(); }
bool FrameGen::fast() const { return d->real; }
QString FrameGen::device() const { return d->name; }

QImage FrameGen::between(const QImage &a, const QImage &b, double at, int side, bool sharp)
{
    if (at <= 0 || b.isNull()) return a;
    if (at >= 1 || a.isNull()) return b;
    if (a.size() != b.size() || a.format() != b.format() || a.width() < 16 || a.height() < 16) return at < .5 ? a : b;
    const float t = float(at);
    const int w = a.width(), h = a.height();
    // The network works on multiples of 32: the picture is stretched to fit, and the vectors back.
    const double k = std::min(1.0, double(side) / std::max(w, h));
    const int nw = std::max(64, int(std::ceil(w * k / 32 - 1e-6)) * 32), nh = std::max(64, int(std::ceil(h * k / 32 - 1e-6)) * 32);
    ncnn::Mat flow, mask;
    {
        std::lock_guard l(m_lock);
        const ncnn::Mat pa = d->prepared(a, nw, nh, b), pb = d->prepared(b, nw, nh, a);
        if (!d->vectors(pa, pb, t, flow, mask)) {
            // The card gave up (memory, driver): the processor takes over for good.
            if (!d->gpu) return mixPictures(a, b, at);
            d->real = false; d->name = QStringLiteral("CPU");
            if (!d->load(false) || !d->vectors(pa, pb, t, flow, mask)) return mixPictures(a, b, at);
        }
    }
    const float sx = float(w) / float(nw), sy = float(h) / float(nh);
    const float *f[4], *m = mask.channel(0);
    for (int c = 0; c < 4; ++c) f[c] = flow.channel(c);
    const bool deep = a.depth() == 64;
    const uchar *A = a.constBits(), *B = b.constBits();
    const auto stA = a.bytesPerLine(), stB = b.bytesPerLine();
    const float full = deep ? 65535.f : 255.f;
    auto pick = [deep](const uchar *p, qsizetype st, int W, int H, float x, float y) { return deep ? bilinear<quint16>(p, st, W, H, x, y) : bilinear<uchar>(p, st, W, H, x, y); };

    // Do both sides show the same thing once moved? If not this is a cut, not a movement.
    double moved = 0, still = 0; int n = 0;
    for (int y = 4; y < nh; y += 8) for (int x = 4; x < nw; x += 8) {
        const size_t i = size_t(y) * size_t(nw) + size_t(x);
        const float X = float(x) * sx, Y = float(y) * sy;
        const Px p = pick(A, stA, w, h, X + f[0][i] * sx, Y + f[1][i] * sy), q = pick(B, stB, w, h, X + f[2][i] * sx, Y + f[3][i] * sy), p0 = pick(A, stA, w, h, X, Y), q0 = pick(B, stB, w, h, X, Y);
        for (int c = 0; c < 3; ++c) { moved += std::abs(p.v[c] - q.v[c]); still += std::abs(p0.v[c] - q0.v[c]); }
        n += 3;
    }
    moved /= std::max(1, n) * double(full); still /= std::max(1, n) * double(full);
    if (moved > .07 && moved > still * .55) return at < .5 ? a : b;

    QImage o(a.size(), a.format());
    if (o.isNull()) return a;
    uchar *bits = o.bits(); const auto stride = o.bytesPerLine();
    auto rows = [&]<class T>(T) {
        parallelFor(h, [&](int y) {
            const float fy = std::clamp((float(y) + .5f) / sy - .5f, 0.f, float(nh - 1));
            const int j = std::min(int(fy), nh - 2); const float v = fy - float(j);
            const T *pa = reinterpret_cast<const T *>(A + y * stA), *pb = reinterpret_cast<const T *>(B + y * stB);
            T *out = reinterpret_cast<T *>(bits + y * stride);
            for (int x = 0; x < w; ++x, pa += 4, pb += 4, out += 4) {
                // Nothing moves here: the pixels are kept, not redrawn.
                float diff = 0; for (int c = 0; c < 4; ++c) diff = std::max(diff, std::abs(float(pa[c]) - float(pb[c])));
                diff /= full;
                const float change = std::clamp((diff - .006f) / .012f, 0.f, 1.f);
                Px s; for (int c = 0; c < 4; ++c) s.v[c] = float(pa[c]) + (float(pb[c]) - float(pa[c])) * t;
                if (change > 0) {
                    const float fx = std::clamp((float(x) + .5f) / sx - .5f, 0.f, float(nw - 1));
                    const int i = std::min(int(fx), nw - 2); const float u = fx - float(i);
                    const size_t at0 = size_t(j) * size_t(nw) + size_t(i), at1 = at0 + size_t(nw);
                    auto get = [&](const float *g) { return (g[at0] * (1 - u) + g[at0 + 1] * u) * (1 - v) + (g[at1] * (1 - u) + g[at1 + 1] * u) * v; };
                    const float X0 = float(x) + get(f[0]) * sx, Y0 = float(y) + get(f[1]) * sy, X1 = float(x) + get(f[2]) * sx, Y1 = float(y) + get(f[3]) * sy, k = get(m);
                    const Px p = sharp ? cubic<T>(A, stA, w, h, X0, Y0) : bilinear<T>(A, stA, w, h, X0, Y0);
                    const Px q = sharp ? cubic<T>(B, stB, w, h, X1, Y1) : bilinear<T>(B, stB, w, h, X1, Y1);
                    for (int c = 0; c < 4; ++c) { const float z = q.v[c] + (p.v[c] - q.v[c]) * k; s.v[c] += (z - s.v[c]) * change; }
                }
                for (int c = 0; c < 4; ++c) out[c] = T(std::min(s.v[c], s.v[3]) + .5f); // premultiplied
            }
        });
    };
    if (deep) rows(quint16()); else rows(uchar());
    return o;
}

#else
struct FrameGen::Impl {};
FrameGen::FrameGen() {}
FrameGen::~FrameGen() {}
std::shared_ptr<FrameGen> FrameGen::shared() { return {}; }
bool FrameGen::available() { return false; }
bool FrameGen::fast() const { return false; }
QString FrameGen::device() const { return {}; }
QImage FrameGen::between(const QImage &a, const QImage &b, double t, int, bool) { return mixPictures(a, b, t); }
#endif

} // namespace omc
