// SPDX-License-Identifier: GPL-3.0-or-later
// 3D files, turned into what the ray tracer reads: triangles sorted in a
// bounding volume hierarchy, grouped by surface and by part.
#pragma once
#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector3D>
#include <functional>
#include <memory>
#include <vector>

namespace omc {

struct RawMesh {                        // what a file reader fills
    std::vector<QVector3D> v;           // three per triangle, unless index is used
    std::vector<uint32_t> index;
    std::vector<int> face;              // surface of each triangle, empty = found by angle
    struct Face { int part = 0; QColor colour; QString name; };
    std::vector<Face> faces;
    bool zUp = true;
};

struct Mesh {
    static constexpr int kNode = 8, kTri = 20;  // floats
    // kNode: min.xyz, first child or first triangle (int), max.xyz, triangle count (int, 0 = inner)
    // kTri: vertex, two edges, three normals, surface (int), unused
    std::vector<float> data;            // nodes, then triangles
    int nodes = 0, triangles = 0, triBase = 0;
    struct Surface { int part = 0; QColor colour; };
    std::vector<Surface> surfaces;
    int parts = 0;
    bool zUp = true;
    QVector3D size;                     // of the file, in its own unit
    QVector3D half;                     // half extents of the unit object (largest side = 1)
};

bool isModelFile(const QString &path);
QStringList modelExtensions();          // those this build can read
bool readModel(const QString &path, RawMesh &, QString *error);
bool readStep(const QString &path, RawMesh &, QString *error); // STEP, IGES, BREP
std::shared_ptr<const Mesh> buildMesh(RawMesh &&);
std::shared_ptr<const Mesh> loadMesh(const QString &path, QString *error = nullptr); // cached, thread safe
std::shared_ptr<const Mesh> ballMesh(); // to show a material

} // namespace omc
