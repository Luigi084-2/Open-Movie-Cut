// SPDX-License-Identifier: GPL-3.0-or-later
// 3D files, turned into what the ray tracer reads: triangles sorted in a
// bounding volume hierarchy, grouped by surface and by part.
#pragma once
#include "core/Object3D.h"
#include <QColor>
#include <QString>
#include <QStringList>
#include <QVector3D>
#include <array>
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

// Material found in a file. Numbers in tex: colour, bumps, rough and metal, light given off; -1 = none.
struct FileMaterial {
    Material base;
    float emissive[3] = {0, 0, 0};
    int tex[4] = {-1, -1, -1, -1};
    float cut = 0;                      // holes where the picture is more transparent than this
    float normal = 1;                   // strength of the bumps
    bool dark = false;                  // ignores the light: only gives its own
};

// What does not move with the pose: places in the pictures, colours, pictures.
struct Fixed {
    static constexpr int kExtra = 12;   // per triangle: uv (6), RGBA colour (3), texels per length, unused (2)
    std::vector<uint32_t> data;         // extras in the order of the triangles, then the textures
    struct Texture { size_t offset = 0; int w = 0, h = 0, levels = 0; };
    std::vector<Texture> textures;
    std::vector<FileMaterial> looks;
};
struct Rig;

struct Mesh {
    static constexpr int kNode = 8, kTri = 20;  // floats
    // kNode: min.xyz, first child or first triangle (int), max.xyz, triangle count (int, 0 = inner)
    // kTri: vertex, two edges, three normals, surface (int), has holes?
    std::vector<float> data;            // nodes, then triangles
    int nodes = 0, triangles = 0, triBase = 0;
    struct Surface { int part = 0; QColor colour; int look = -1; };
    std::vector<Surface> surfaces;
    int parts = 0;
    bool zUp = true;
    QVector3D size;                     // of the file, in its own unit
    QVector3D half;                     // half extents of the unit object (largest side = 1)
    std::shared_ptr<const Fixed> fixed; // files with textures or movements only
    std::shared_ptr<const Rig> rig;     // same
};

bool isModelFile(const QString &path);
QStringList modelExtensions();          // those this build can read
bool readModel(const QString &path, RawMesh &, QString *error);
bool readStep(const QString &path, RawMesh &, QString *error); // STEP, IGES, BREP
std::shared_ptr<const Mesh> buildMesh(RawMesh &&);
std::shared_ptr<const Mesh> loadMesh(const QString &path, QString *error = nullptr); // cached, thread safe
std::shared_ptr<const Mesh> loadMotion(const QString &path, QString *error = nullptr); // same, a file with movements only is fine too
QStringList actionsOf(const Mesh &);
// Nodes around boxes (min, max); order is rearranged the way the leaves need it.
std::vector<float> buildTree(const std::vector<std::array<float, 6>> &boxes, std::vector<uint32_t> &order);
std::shared_ptr<const Mesh> ballMesh(); // to show a material

} // namespace omc
