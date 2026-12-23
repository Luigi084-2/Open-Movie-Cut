// SPDX-License-Identifier: GPL-3.0-or-later
// Pictures that were never filmed: follows every pixel from one picture to the
// next with a neural network (RIFE), then draws what lies in between.
#pragma once
#include <QImage>
#include <QString>
#include <memory>
#include <mutex>

namespace omc {

class FrameGen {
public:
    // Loaded at the first call, shared by the whole program. Null when this build or this computer cannot do it.
    static std::shared_ptr<FrameGen> shared();
    static bool available();
    ~FrameGen();
    // Picture at t (0 = a, 1 = b). Same size and format as a and b. side: longest side given to
    // the network; the pictures themselves are always drawn at full size. After a cut: a or b.
    QImage between(const QImage &a, const QImage &b, double t, int side = 1920, bool sharp = true);
    bool fast() const;           // a real graphics card does the work
    QString device() const;
private:
    FrameGen();
    struct Impl;
    std::unique_ptr<Impl> d;
    std::mutex m_lock;           // one picture at a time
};

// Plain mix of two pictures.
QImage mixPictures(const QImage &a, const QImage &b, double t);

} // namespace omc
