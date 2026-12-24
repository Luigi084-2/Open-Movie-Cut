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
#include <vector>

namespace omc {

enum class Quality { Draft, Preview, Final };

// Where things are on screen: used to draw the handles and to know what is under the mouse.
struct View3D {
    QVector3D eye, right, up, forward;       // forward is as long as the camera distance
    QTransform toFrame;                      // view (x right, y up, height = 1) -> output pixels
    QMatrix4x4 object;                       // unit object -> world, for the object asked for
    static View3D make(const Project &, const Clip &, QSize out, double frame, int actor = 0);
    QVector3D ray(const QPointF &pixel) const; // direction, normalised
    std::optional<QPointF> project(const QVector3D &world) const;
};
// The objects of a clip as they are at a frame: the main one, then the others. Some may be missing.
using Meshes = std::vector<std::shared_ptr<const Mesh>>;
Meshes sceneMeshes(const Project &, const Clip &, double frame);
bool sceneMoves(const Clip &, const Meshes &);  // something changes with time by itself

struct Touch { int surface = -1, part = -1, actor = 0; QVector3D point; explicit operator bool() const { return surface >= 0; } };
Touch touch(const View3D &, const Mesh &, const QPointF &pixel);
Touch touch(const Project &, const Clip &, const Meshes &, QSize out, const QTransform &toOut, double frame, const QPointF &pixel); // the nearest object

class Renderer3D {
public:
    explicit Renderer3D(bool gpu = true);
    ~Renderer3D();
    // Null when cancelled or impossible.
    QImage render(const Project &, const Clip &, const Meshes &, int64_t frame, QSize out, Quality, const std::atomic<bool> *cancel = nullptr);
    QImage render(const Project &p, const Clip &c, const std::shared_ptr<const Mesh> &m, int64_t f, QSize out, Quality q, const std::atomic<bool> *cancel = nullptr) { return render(p, c, Meshes{m}, f, out, q, cancel); }
    bool onGpu() const { return bool(m_gpu); }
private:
    struct Gpu3D;
    struct Geometry;
    static std::vector<float> sceneParams(const Object3D &, const View3D &, const Meshes &, const Geometry &, Quality, double t, double fps, double shutter);
    QImage cpu(const std::vector<float> &params, const Geometry &, QSize, const std::atomic<bool> *cancel);
    std::unique_ptr<Geometry> m_flat;        // for the processor, all in one piece
    std::vector<float> m_flatData;
    std::unique_ptr<Gpu3D> m_gpu;
    QThreadPool m_pool;
};

QImage materialBall(const Material &, int side); // for the list of materials
QImage modelPicture(const QString &path, QSize); // for the media library

} // namespace omc
