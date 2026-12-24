// SPDX-License-Identifier: GPL-3.0-or-later
// Animated 3D files (glTF, FBX): nodes, skeletons, blend shapes and actions.
// The triangles keep their order in the hierarchy whatever the pose, so moving
// a character only means placing the vertices and growing the boxes again.
#pragma once
#include "Mesh.h"
#include <QImage>
#include <QMatrix4x4>
#include <QQuaternion>
#include <array>

namespace omc {

struct Rig {
    struct Node { int parent = -1; QString name; QVector3D t, s{1, 1, 1}; QQuaternion r; }; // parents come first
    struct Bone { int node = 0; QMatrix4x4 inverse; };        // vertex of the file -> space of the node
    struct Channel {
        enum What : uint8_t { Move, Turn, Scale, Shape };
        int node = 0; What what = Move;
        uint8_t mode = 1;                                     // 0 steps, 1 straight, 2 cubic
        int width = 3;                                        // numbers per key
        std::vector<float> times, values;
    };
    struct Action { QString name; double length = 0; std::vector<Channel> channels; };
    struct Shapes { int node = 0, first = 0, count = 0; std::vector<float> weights; std::vector<std::vector<QVector3D>> move, normal; }; // of a run of vertices

    std::vector<Node> nodes;
    std::vector<Bone> bones;
    std::vector<Action> actions;
    std::vector<Shapes> shapes;
    std::vector<QVector3D> v, n;
    std::vector<std::array<float, 2>> uv;
    std::vector<uint32_t> colour;                             // empty, or RGBA
    std::vector<std::array<uint16_t, 4>> joints;
    std::vector<std::array<float, 4>> weights;
    std::vector<uint32_t> tri;                                // three vertices each, in the order of the hierarchy once built
    std::vector<int> face;
    bool skeleton = false;                                    // some of it bends
    int root = -1;                                            // node that carries the character around
    QVector3D mid; float side = 1;                            // file -> unit object
};

struct RigFile {
    Rig rig;
    std::vector<RawMesh::Face> faces;
    std::vector<int> lookOf;                                  // of each face
    std::vector<FileMaterial> looks;                                  // textures are numbers in the list below
    std::vector<QImage> textures;
};
bool isRigFile(const QString &path);
bool readRig(const QString &path, RigFile &, QString *error);
std::shared_ptr<const Mesh> buildRig(RigFile &&);

// One action being played. from: the file it comes from, null for the mesh itself.
struct Playing { std::shared_ptr<const Mesh> from; int action = 0; double seconds = 0; bool loop = true; double weight = 1; };
// The mesh in the pose given by these actions, each one mixed over the ones before.
std::shared_ptr<const Mesh> posed(const std::shared_ptr<const Mesh> &, const std::vector<Playing> &, bool inPlace);

} // namespace omc
