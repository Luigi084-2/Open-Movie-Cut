// SPDX-License-Identifier: GPL-3.0-or-later
// Draws a 3D object into a transparent picture of the size of the frame.
#pragma once
#include "core/Model.h"
#include "media/Mesh.h"
#include <QImage>
#include <QPointF>
#include <QThreadPool>
#include <atomic>
#include <optional>

namespace omc {

enum class Quality { Draft, Preview, Final };

// Where things are on screen: used to draw the handles and to know what is under the mouse.
struct View3D {
    QVector3D eye, right, up, forward;       // forward is as long as the camera distance
    QTransform toFrame;                      // view (x right, y up, height = 1) -> output pixels
    QMatrix4x4 object;                       // unit object -> world
    static View3D make(const Project &, const Clip &, QSize out, double frame);
    QVector3D ray(const QPointF &pixel) const; // direction, normalised
    std::optional<QPointF> project(const QVector3D &world) const;
};
struct Touch { int surface = -1, part = -1; QVector3D point; explicit operator bool() const { return surface >= 0; } };
Touch touch(const View3D &, const Mesh &, const QPointF &pixel);

class Renderer3D {
public:
    explicit Renderer3D(bool gpu = true);
    ~Renderer3D();
    // Null when cancelled or impossible.
    QImage render(const Project &, const Clip &, const std::shared_ptr<const Mesh> &, int64_t frame, QSize out, Quality, const std::atomic<bool> *cancel = nullptr);
    bool onGpu() const { return bool(m_gpu); }
private:
    struct Gpu3D;
    QImage cpu(const std::vector<float> &params, const Mesh &, QSize, const std::atomic<bool> *cancel);
    std::unique_ptr<Gpu3D> m_gpu;
    QThreadPool m_pool;
};

QImage materialBall(const Material &, int side); // for the list of materials
QImage modelPicture(const QString &path, QSize); // for the media library

} // namespace omc
