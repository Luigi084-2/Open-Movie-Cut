// SPDX-License-Identifier: GPL-3.0-or-later
#include "Rig.h"
#include "Media.h"
#include "core/Parallel.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QUrl>
#include <algorithm>
#include <cgltf.h>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <ufbx.h>
#include <unordered_map>

namespace omc {

static QString say(const char *s) { return QCoreApplication::translate("Mesh", s); }
bool isRigFile(const QString &path) { const QString e = QFileInfo(path).suffix().toLower(); return e == "glb" || e == "gltf" || e == "fbx"; }

static QColor srgb(double r, double g, double b)
{
    auto e = [](double v) { v = std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 1.0); return float(v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055); };
    return QColor::fromRgbF(e(r), e(g), e(b));
}
static uint32_t packed(float r, float g, float b)
{
    const QColor c = srgb(r, g, b);
    return uint32_t(c.red()) | uint32_t(c.green()) << 8 | uint32_t(c.blue()) << 16 | 0xff000000u;
}

static QImage picture(const QByteArray &d)
{
    return QImage::fromData(d);
}
static QImage pictureFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QImage i = QImage::fromData(f.readAll());
    if (!i.isNull()) return i;
    return VideoDecoder(path, 0, true).frameAt(0, {4096, 4096}, false); // TGA, DDS, PSD…
}
// Files travel from one computer to another: looks next to the model as well.
static QString findPicture(const QDir &dir, const QStringList &names, const QString &model)
{
    for (QString n : names) {
        if (n.isEmpty()) continue;
        n.replace('\\', '/');
        const QString base = n.section('/', -1);
        for (const QString &c : {n, dir.filePath(n), dir.filePath(base), dir.filePath("textures/" + base), dir.filePath("Textures/" + base), dir.filePath("../textures/" + base), dir.filePath("../Textures/" + base),
                                 dir.filePath(QFileInfo(model).completeBaseName() + ".fbm/" + base)})
            if (QFileInfo(c).isFile()) return c;
    }
    return {};
}

// ---------------------------------------------------------------- glTF

namespace {
struct Gltf {
    cgltf_data *d = nullptr;
    ~Gltf() { if (d) cgltf_free(d); }
};
cgltf_result readFile(const cgltf_memory_options *, const cgltf_file_options *, const char *path, cgltf_size *size, void **data)
{
    QFile f(QString::fromUtf8(path));
    if (!f.open(QIODevice::ReadOnly)) return cgltf_result_file_not_found;
    const cgltf_size n = *size ? *size : cgltf_size(f.size());
    void *p = std::malloc(n ? n : 1);
    if (!p) return cgltf_result_out_of_memory;
    if (cgltf_size(f.read(static_cast<char *>(p), qint64(n))) != n) { std::free(p); return cgltf_result_data_too_short; }
    *size = n; *data = p;
    return cgltf_result_success;
}
void freeFile(const cgltf_memory_options *, const cgltf_file_options *, void *data, cgltf_size) { std::free(data); }

std::vector<float> numbers(const cgltf_accessor *a)
{
    if (!a) return {};
    std::vector<float> v(cgltf_accessor_unpack_floats(a, nullptr, 0));
    v.resize(cgltf_accessor_unpack_floats(a, v.data(), v.size()));
    for (auto &x : v) if (!std::isfinite(x)) x = 0;
    return v;
}
} // namespace

static bool readGltf(const QString &path, const QByteArray &bytes, RigFile &out, QString *error)
{
    auto fail = [&](const char *e) { if (error) *error = say(e); return false; };
    const char *damaged = QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged.");
    Gltf g;
    cgltf_options opt = {};
    opt.file.read = readFile; opt.file.release = freeFile;
    if (cgltf_parse(&opt, bytes.constData(), cgltf_size(bytes.size()), &g.d) != cgltf_result_success) return fail(damaged);
    cgltf_data *d = g.d;
    for (cgltf_size i = 0; i < d->extensions_required_count; ++i) {
        const QByteArrayView e(d->extensions_required[i]);
        if (e == QByteArrayView("KHR_draco_mesh_compression") || e == QByteArrayView("EXT_meshopt_compression") || e == QByteArrayView("KHR_meshopt_compression"))
            return fail(QT_TRANSLATE_NOOP("Mesh", "This 3D file is compressed (Draco or Meshopt). Export it again without compression."));
    }
    if (const auto r = cgltf_load_buffers(&opt, d, path.toUtf8().constData()); r != cgltf_result_success)
        return fail(r == cgltf_result_file_not_found ? QT_TRANSLATE_NOOP("Mesh", "The .bin file that goes with this 3D file is missing. Keep them in the same folder, or use a .glb file.") : damaged);
    if (cgltf_validate(d) != cgltf_result_success) return fail(damaged);
    Rig &rig = out.rig;

    // Nodes, parents first.
    std::vector<int> number(d->nodes_count, -1);
    std::vector<char> shown(d->nodes_count, 0);
    auto add = [&](auto &self, const cgltf_node *n, int parent, bool show, int depth) -> void {
        const size_t i = size_t(n - d->nodes);
        if (number[i] >= 0 || depth > 512) return;
        number[i] = int(rig.nodes.size()); shown[i] = show;
        Rig::Node k;
        k.parent = parent; k.name = QString::fromUtf8(n->name ? n->name : "");
        if (n->has_matrix) {
            const float *m = n->matrix; // by columns
            QVector3D a(m[0], m[1], m[2]), b(m[4], m[5], m[6]), c(m[8], m[9], m[10]);
            k.t = {m[12], m[13], m[14]};
            k.s = {a.length(), b.length(), c.length()};
            if (QVector3D::dotProduct(QVector3D::crossProduct(a, b), c) < 0) k.s.setX(-k.s.x());
            if (k.s.x() != 0) a /= k.s.x();
            if (k.s.y() != 0) b /= k.s.y();
            if (k.s.z() != 0) c /= k.s.z();
            const float r[9] = {a.x(), b.x(), c.x(), a.y(), b.y(), c.y(), a.z(), b.z(), c.z()};
            k.r = QQuaternion::fromRotationMatrix(QMatrix3x3(r)).normalized();
        } else {
            if (n->has_translation) k.t = {n->translation[0], n->translation[1], n->translation[2]};
            if (n->has_rotation) k.r = QQuaternion(n->rotation[3], n->rotation[0], n->rotation[1], n->rotation[2]).normalized();
            if (n->has_scale) k.s = {n->scale[0], n->scale[1], n->scale[2]};
        }
        const int me = number[i];
        rig.nodes.push_back(k);
        for (cgltf_size c = 0; c < n->children_count; ++c) self(self, n->children[c], me, show, depth + 1);
    };
    const cgltf_scene *scene = d->scene ? d->scene : d->scenes_count ? d->scenes : nullptr;
    if (scene) for (cgltf_size i = 0; i < scene->nodes_count; ++i) add(add, scene->nodes[i], -1, true, 0);
    for (cgltf_size i = 0; i < d->nodes_count; ++i) if (!d->nodes[i].parent) add(add, &d->nodes[i], -1, !scene, 0); // bones may live outside of the scene

    // Materials.
    std::map<const cgltf_image *, int> images;
    std::vector<const cgltf_image *> list;
    auto texture = [&](const cgltf_texture_view &v) {
        const cgltf_image *im = v.texture ? v.texture->image ? v.texture->image : v.texture->has_webp ? v.texture->webp_image : nullptr : nullptr;
        if (!im) return -1;
        const auto [it, fresh] = images.try_emplace(im, int(list.size()));
        if (fresh) list.push_back(im);
        return it->second;
    };
    for (cgltf_size i = 0; i < d->materials_count; ++i) {
        const cgltf_material &m = d->materials[i];
        FileMaterial l;
        double alpha = 1;
        if (m.has_pbr_metallic_roughness) {
            const auto &p = m.pbr_metallic_roughness;
            l.base.colour = srgb(p.base_color_factor[0], p.base_color_factor[1], p.base_color_factor[2]); alpha = p.base_color_factor[3];
            l.base.metal = p.metallic_factor; l.base.rough = p.roughness_factor;
            l.tex[0] = texture(p.base_color_texture); l.tex[2] = texture(p.metallic_roughness_texture);
        } else if (m.has_pbr_specular_glossiness) {
            const auto &p = m.pbr_specular_glossiness;
            l.base.colour = srgb(p.diffuse_factor[0], p.diffuse_factor[1], p.diffuse_factor[2]); alpha = p.diffuse_factor[3];
            l.base.rough = 1 - p.glossiness_factor * (p.specular_glossiness_texture.texture ? 0.5 : 1); l.tex[0] = texture(p.diffuse_texture);
        }
        l.tex[1] = texture(m.normal_texture); l.normal = m.normal_texture.texture ? m.normal_texture.scale : 1;
        l.tex[3] = texture(m.emissive_texture);
        const double power = m.has_emissive_strength ? std::clamp(double(m.emissive_strength.emissive_strength), 0.0, 100.0) : 1;
        for (int k = 0; k < 3; ++k) l.emissive[k] = float(m.emissive_factor[k] * power);
        if (m.has_clearcoat) l.base.coat = m.clearcoat.clearcoat_factor;
        if (m.has_transmission) l.base.glass = m.transmission.transmission_factor * 0.97;
        if (m.alpha_mode == cgltf_alpha_mode_mask) l.cut = std::max(0.004f, m.alpha_cutoff);
        if (m.alpha_mode == cgltf_alpha_mode_blend) { if (alpha < 0.98) l.base.glass = std::max(l.base.glass, 1 - alpha); else if (l.tex[0] >= 0) l.cut = 0.5f; }
        if (m.unlit) { // shows its own colour, whatever the light
            const QColor c = l.base.colour;
            auto lin = [](double v) { return float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4)); };
            l.emissive[0] = lin(c.redF()); l.emissive[1] = lin(c.greenF()); l.emissive[2] = lin(c.blueF());
            l.tex[3] = l.tex[0]; l.dark = true;
        }
        out.looks.push_back(l);
    }

    // Meshes.
    std::vector<std::pair<const cgltf_skin *, int>> skins; // first bone of each
    auto bonesOf = [&](const cgltf_skin *s) {
        for (auto &k : skins) if (k.first == s) return k.second;
        const int first = int(rig.bones.size());
        const auto inv = numbers(s->inverse_bind_matrices);
        for (cgltf_size j = 0; j < s->joints_count; ++j) {
            Rig::Bone b;
            b.node = number[size_t(s->joints[j] - d->nodes)];
            if ((j + 1) * 16 <= inv.size()) b.inverse = QMatrix4x4(&inv[j * 16]).transposed(); // the constructor reads rows
            rig.bones.push_back(b);
        }
        skins.push_back({s, first});
        return first;
    };
    bool coloured = false;
    int parts = 0;
    for (cgltf_size ni = 0; ni < d->nodes_count; ++ni) {
        const cgltf_node &node = d->nodes[ni];
        if (!node.mesh || !shown[ni]) continue;
        const bool skinned = node.skin && node.skin->joints_count;
        const int firstBone = skinned ? bonesOf(node.skin) : int(rig.bones.size());
        const int jointCount = skinned ? int(node.skin->joints_count) : 1;
        if (!skinned) rig.bones.push_back({number[ni], {}});
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive &pr = node.mesh->primitives[pi];
            if (pr.type != cgltf_primitive_type_triangles && pr.type != cgltf_primitive_type_triangle_strip && pr.type != cgltf_primitive_type_triangle_fan) continue;
            const cgltf_accessor *pos = nullptr, *nor = nullptr, *col = nullptr, *jo = nullptr, *we = nullptr;
            const cgltf_texture_view *view = nullptr;
            if (pr.material) {
                const auto &m = *pr.material;
                view = m.has_pbr_metallic_roughness && m.pbr_metallic_roughness.base_color_texture.texture ? &m.pbr_metallic_roughness.base_color_texture
                    : m.has_pbr_specular_glossiness && m.pbr_specular_glossiness.diffuse_texture.texture ? &m.pbr_specular_glossiness.diffuse_texture
                    : m.normal_texture.texture ? &m.normal_texture : m.emissive_texture.texture ? &m.emissive_texture : nullptr;
            }
            const int set = view ? (view->has_transform && view->transform.has_texcoord ? view->transform.texcoord : view->texcoord) : 0;
            for (cgltf_size a = 0; a < pr.attributes_count; ++a) {
                const auto &at = pr.attributes[a];
                if (at.type == cgltf_attribute_type_position) pos = at.data;
                else if (at.type == cgltf_attribute_type_normal) nor = at.data;
                else if (at.type == cgltf_attribute_type_color && at.index == 0) col = at.data;
                else if (at.type == cgltf_attribute_type_joints && at.index == 0) jo = at.data;
                else if (at.type == cgltf_attribute_type_weights && at.index == 0) we = at.data;
            }
            const cgltf_accessor *uv = cgltf_find_accessor(&pr, cgltf_attribute_type_texcoord, set);
            const auto vp = numbers(pos), vn = numbers(nor), vt = numbers(uv), vc = numbers(col), vw = skinned ? numbers(we) : std::vector<float>();
            const size_t n = vp.size() / 3, base = rig.v.size();
            if (n < 3) continue;
            const size_t cw = col ? cgltf_num_components(col->type) : 0;
            for (size_t i = 0; i < n; ++i) {
                rig.v.push_back({vp[i * 3], vp[i * 3 + 1], vp[i * 3 + 2]});
                rig.n.push_back(vn.size() >= (i + 1) * 3 ? QVector3D(vn[i * 3], vn[i * 3 + 1], vn[i * 3 + 2]) : QVector3D());
                std::array<float, 2> t{0, 0};
                if (vt.size() >= (i + 1) * 2) t = {vt[i * 2], vt[i * 2 + 1]};
                if (view && view->has_transform) {
                    const auto &x = view->transform;
                    const float c = std::cos(x.rotation), s = std::sin(x.rotation), a = t[0] * x.scale[0], b = t[1] * x.scale[1];
                    t = {c * a + s * b + x.offset[0], c * b - s * a + x.offset[1]};
                }
                rig.uv.push_back(t);
                const bool has = cw >= 3 && vc.size() >= (i + 1) * cw;
                rig.colour.push_back(has ? packed(vc[i * cw], vc[i * cw + 1], vc[i * cw + 2]) : 0xffffffffu);
                coloured |= has;
                std::array<uint16_t, 4> j{uint16_t(firstBone), 0, 0, 0}; std::array<float, 4> w{1, 0, 0, 0};
                if (skinned && jo && vw.size() >= (i + 1) * 4 && i < jo->count) {
                    cgltf_uint q[4] = {};
                    cgltf_accessor_read_uint(jo, i, q, 4);
                    float sum = 0;
                    for (size_t k = 0; k < 4; ++k) { w[k] = std::max(0.f, vw[i * 4 + k]); sum += w[k]; j[k] = uint16_t(firstBone + std::clamp(int(q[k]), 0, jointCount - 1)); }
                    if (sum > 0) for (auto &x : w) x /= sum; else w = {1, 0, 0, 0};
                }
                rig.joints.push_back(j); rig.weights.push_back(w);
            }
            if (pr.targets_count) {
                Rig::Shapes s;
                s.node = number[ni]; s.first = int(base); s.count = int(n);
                for (cgltf_size t = 0; t < pr.targets_count; ++t) {
                    std::vector<QVector3D> mv(n), mn;
                    for (cgltf_size a = 0; a < pr.targets[t].attributes_count; ++a) {
                        const auto &at = pr.targets[t].attributes[a];
                        const auto x = at.type == cgltf_attribute_type_position || at.type == cgltf_attribute_type_normal ? numbers(at.data) : std::vector<float>();
                        if (x.size() < n * 3) continue;
                        auto &to = at.type == cgltf_attribute_type_position ? mv : mn;
                        to.resize(n);
                        for (size_t i = 0; i < n; ++i) to[i] = {x[i * 3], x[i * 3 + 1], x[i * 3 + 2]};
                    }
                    s.move.push_back(std::move(mv)); s.normal.push_back(std::move(mn));
                    s.weights.push_back(t < node.weights_count ? node.weights[t] : t < node.mesh->weights_count ? node.mesh->weights[t] : 0);
                }
                rig.shapes.push_back(std::move(s));
            }
            const int face = int(out.faces.size()), mat = pr.material ? int(pr.material - d->materials) : -1;
            out.faces.push_back({parts, mat >= 0 ? out.looks[size_t(mat)].base.colour : QColor(), QString::fromUtf8(node.name ? node.name : node.mesh->name ? node.mesh->name : "")});
            out.lookOf.push_back(mat);
            const size_t count = pr.indices ? pr.indices->count : n;
            auto at = [&](size_t i) { return uint32_t(pr.indices ? cgltf_accessor_read_index(pr.indices, i) : i); };
            auto tri = [&](uint32_t a, uint32_t b, uint32_t c) {
                if (a >= n || b >= n || c >= n) return;
                for (uint32_t x : {a, b, c}) rig.tri.push_back(uint32_t(base) + x);
                rig.face.push_back(face);
            };
            if (pr.type == cgltf_primitive_type_triangles) for (size_t i = 0; i + 2 < count; i += 3) tri(at(i), at(i + 1), at(i + 2));
            else if (pr.type == cgltf_primitive_type_triangle_fan) for (size_t i = 2; i < count; ++i) tri(at(0), at(i - 1), at(i));
            else for (size_t i = 2; i < count; ++i) { if (i % 2) tri(at(i - 1), at(i - 2), at(i)); else tri(at(i - 2), at(i - 1), at(i)); }
        }
        ++parts;
    }
    if (!coloured) rig.colour.clear();

    for (cgltf_size i = 0; i < d->animations_count; ++i) {
        const auto &a = d->animations[i];
        Rig::Action x;
        x.name = a.name && *a.name ? QString::fromUtf8(a.name) : QString::number(i + 1);
        for (cgltf_size c = 0; c < a.channels_count; ++c) {
            const auto &ch = a.channels[c];
            if (!ch.target_node || !ch.sampler) continue;
            Rig::Channel k;
            k.node = number[size_t(ch.target_node - d->nodes)];
            switch (ch.target_path) {
            case cgltf_animation_path_type_translation: k.what = Rig::Channel::Move; break;
            case cgltf_animation_path_type_rotation: k.what = Rig::Channel::Turn; k.width = 4; break;
            case cgltf_animation_path_type_scale: k.what = Rig::Channel::Scale; break;
            case cgltf_animation_path_type_weights: k.what = Rig::Channel::Shape; break;
            default: continue;
            }
            k.mode = ch.sampler->interpolation == cgltf_interpolation_type_step ? 0 : ch.sampler->interpolation == cgltf_interpolation_type_cubic_spline ? 2 : 1;
            k.times = numbers(ch.sampler->input); k.values = numbers(ch.sampler->output);
            const size_t per = k.mode == 2 ? 3 : 1;
            if (k.times.empty()) continue;
            if (k.what == Rig::Channel::Shape) k.width = int(k.values.size() / k.times.size() / per);
            if (k.width < 1 || k.values.size() < k.times.size() * size_t(k.width) * per) continue;
            x.length = std::max(x.length, double(k.times.back()));
            x.channels.push_back(std::move(k));
        }
        if (!x.channels.empty()) rig.actions.push_back(std::move(x));
    }

    out.textures.resize(list.size());
    const QDir dir = QFileInfo(path).dir();
    parallelFor(int(list.size()), [&](int i) {
        const cgltf_image *im = list[size_t(i)];
        QImage &to = out.textures[size_t(i)];
        if (im->buffer_view) {
            if (const auto *p = cgltf_buffer_view_data(im->buffer_view)) to = picture(QByteArray(reinterpret_cast<const char *>(p), qsizetype(im->buffer_view->size)));
        } else if (im->uri) {
            const QByteArray u(im->uri);
            if (u.startsWith("data:")) to = picture(QByteArray::fromBase64(u.mid(u.indexOf(',') + 1)));
            else to = pictureFile(findPicture(dir, {QUrl::fromPercentEncoding(u)}, path));
        }
    });
    return !rig.tri.empty() || !rig.actions.empty() || fail(damaged);
}

// ---------------------------------------------------------------- FBX

static QString text(const ufbx_string &s) { return QString::fromUtf8(s.data, qsizetype(s.length)); }
static QVector3D vec(const ufbx_vec3 &v) { return {float(v.x), float(v.y), float(v.z)}; }

static bool readFbx(const QString &path, const QByteArray &bytes, RigFile &out, QString *error)
{
    ufbx_load_opts opt = {};
    opt.target_axes = ufbx_axes_right_handed_y_up;
    opt.target_unit_meters = 1;
    opt.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_HELPER_NODES;
    opt.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES;
    opt.generate_missing_normals = true;
    opt.ignore_missing_external_files = true;
    ufbx_error err;
    std::unique_ptr<ufbx_scene, void (*)(ufbx_scene *)> scene(ufbx_load_memory(bytes.constData(), size_t(bytes.size()), &opt, &err), ufbx_free_scene);
    if (!scene) {
        if (error) *error = err.type == UFBX_ERROR_UNSUPPORTED_VERSION ? say(QT_TRANSLATE_NOOP("Mesh", "This FBX file is too old. Export it again in FBX 2013 or later.")) : say(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged."));
        return false;
    }
    Rig &rig = out.rig;
    std::vector<int> number(scene->nodes.count, -1);
    for (size_t pass = 0; pass < scene->nodes.count; ++pass) { // parents come first in the file already, this only makes sure
        bool more = false;
        for (size_t i = 0; i < scene->nodes.count; ++i) {
            const ufbx_node *n = scene->nodes.data[i];
            const uint32_t at = n->typed_id;
            if (number[at] >= 0) continue;
            if (n->parent && number[n->parent->typed_id] < 0) { more = true; continue; }
            number[at] = int(rig.nodes.size());
            const auto &t = n->local_transform;
            rig.nodes.push_back({n->parent ? number[n->parent->typed_id] : -1, text(n->name), vec(t.translation), vec(t.scale),
                QQuaternion(float(t.rotation.w), float(t.rotation.x), float(t.rotation.y), float(t.rotation.z)).normalized()});
        }
        if (!more) break;
    }

    // Materials. Rough and metal live in two pictures here: put together as in glTF.
    struct Pic { const ufbx_texture *a, *b; bool operator<(const Pic &o) const { return std::pair(a, b) < std::pair(o.a, o.b); } };
    std::map<Pic, int> known;
    std::vector<Pic> list;
    auto plain = [](const ufbx_material_map &m) -> const ufbx_texture * {
        const ufbx_texture *t = m.texture_enabled ? m.texture : nullptr;
        return t && t->type != UFBX_TEXTURE_FILE && t->file_textures.count ? t->file_textures.data[0] : t;
    };
    auto texture = [&](const ufbx_texture *a, const ufbx_texture *b = nullptr) {
        if (!a && !b) return -1;
        const auto [it, fresh] = known.try_emplace(Pic{a, b}, int(list.size()));
        if (fresh) list.push_back({a, b});
        return it->second;
    };
    std::vector<char> both;
    for (size_t i = 0; i < scene->materials.count; ++i) {
        const ufbx_material *m = scene->materials.data[i];
        const auto &p = m->pbr;
        FileMaterial l;
        auto val = [](const ufbx_material_map &x, double def) { return x.has_value ? std::clamp(double(x.value_real), 0.0, 1.0) : def; };
        const double k = val(p.base_factor, 1);
        const ufbx_texture *base = plain(p.base_color);
        l.base.colour = base ? QColor(Qt::white) : p.base_color.has_value ? srgb(p.base_color.value_vec3.x * k, p.base_color.value_vec3.y * k, p.base_color.value_vec3.z * k) : QColor(200, 200, 200);
        l.tex[0] = texture(base);
        l.tex[1] = texture(plain(p.normal_map)); if (l.tex[1] < 0) l.tex[1] = texture(plain(m->fbx.normal_map));
        const ufbx_texture *rough = plain(p.roughness), *metal = plain(p.metalness);
        l.base.rough = rough ? 1 : val(p.roughness, 0.6); l.base.metal = metal ? 1 : val(p.metalness, 0);
        if (rough || metal) { l.tex[2] = texture(rough, metal ? metal : rough); }
        l.tex[3] = texture(plain(p.emission_color));
        const double glow = p.emission_factor.has_value ? std::clamp(double(p.emission_factor.value_real), 0.0, 100.0) : 1;
        if (p.emission_color.has_value) { const auto &e = p.emission_color.value_vec3; l.emissive[0] = float(e.x * glow); l.emissive[1] = float(e.y * glow); l.emissive[2] = float(e.z * glow); }
        if (l.tex[3] >= 0 && l.emissive[0] + l.emissive[1] + l.emissive[2] <= 0) l.emissive[0] = l.emissive[1] = l.emissive[2] = 1;
        l.base.coat = val(p.coat_factor, 0);
        l.base.glass = val(p.transmission_factor, 0) * 0.97;
        if (p.opacity.has_value && !plain(p.opacity) && p.opacity.value_real > 0.001 && p.opacity.value_real < 0.98) l.base.glass = std::max(l.base.glass, 1 - double(p.opacity.value_real));
        if (l.tex[0] >= 0) l.cut = -0.5f; // only if the picture has holes: settled once it is read
        out.looks.push_back(l);
    }

    int parts = 0;
    bool coloured = false;
    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node *node = scene->nodes.data[ni];
        const ufbx_mesh *m = node->mesh;
        if (!m || !node->visible || !m->num_faces || !m->vertex_position.exists) continue;
        const int own = int(rig.bones.size());
        rig.bones.push_back({number[node->typed_id], {}});
        const ufbx_skin_deformer *skin = m->skin_deformers.count ? m->skin_deformers.data[0] : nullptr;
        std::vector<int> bone;
        if (skin) for (size_t c = 0; c < skin->clusters.count; ++c) {
            const ufbx_skin_cluster *k = skin->clusters.data[c];
            if (!k->bone_node) { bone.push_back(own); continue; }
            const auto &g = k->geometry_to_bone;
            bone.push_back(int(rig.bones.size()));
            rig.bones.push_back({number[k->bone_node->typed_id], QMatrix4x4(float(g.m00), float(g.m01), float(g.m02), float(g.m03), float(g.m10), float(g.m11), float(g.m12), float(g.m13),
                float(g.m20), float(g.m21), float(g.m22), float(g.m23), 0, 0, 0, 1)});
        }
        std::vector<int> faceOf(std::max<size_t>(1, m->materials.count), -1);
        std::vector<uint32_t> tris(m->max_face_triangles * 3);
        const size_t base = rig.v.size();
        std::vector<uint32_t> source;                       // control point of each vertex made here
        struct Key { uint32_t p, n, t, c; bool operator==(const Key &) const = default; };
        struct Hash { size_t operator()(const Key &k) const { return size_t(k.p * 73856093u ^ k.n * 19349663u ^ k.t * 83492791u ^ k.c * 2654435761u); } };
        std::unordered_map<Key, uint32_t, Hash> made;
        made.reserve(m->num_vertices * 2);
        auto corner = [&](uint32_t i) {
            const Key k{m->vertex_position.indices.data[i], m->vertex_normal.exists ? m->vertex_normal.indices.data[i] : 0, m->vertex_uv.exists ? m->vertex_uv.indices.data[i] : 0, m->vertex_color.exists ? m->vertex_color.indices.data[i] : 0};
            const auto [it, fresh] = made.try_emplace(k, uint32_t(rig.v.size()));
            if (!fresh) return it->second;
            rig.v.push_back(vec(ufbx_get_vertex_vec3(&m->vertex_position, i)));
            rig.n.push_back(m->vertex_normal.exists ? vec(ufbx_get_vertex_vec3(&m->vertex_normal, i)) : QVector3D());
            std::array<float, 2> t{0, 0};
            if (m->vertex_uv.exists) { const auto u = ufbx_get_vertex_vec2(&m->vertex_uv, i); t = {float(u.x), 1 - float(u.y)}; }
            rig.uv.push_back(t);
            uint32_t c = 0xffffffffu;
            if (m->vertex_color.exists) { const auto q = ufbx_get_vertex_vec4(&m->vertex_color, i); c = packed(float(q.x), float(q.y), float(q.z)); coloured = true; }
            rig.colour.push_back(c);
            std::array<uint16_t, 4> j{uint16_t(own), 0, 0, 0}; std::array<float, 4> w{1, 0, 0, 0};
            const uint32_t cp = m->vertex_indices.data[i];
            if (skin && cp < skin->vertices.count) {
                const auto &sv = skin->vertices.data[cp]; // heaviest first
                float sum = 0;
                std::array<float, 4> x{0, 0, 0, 0};
                for (uint32_t q = 0; q < std::min(4u, sv.num_weights); ++q) { const auto &sw = skin->weights.data[sv.weight_begin + q]; j[q] = uint16_t(bone[sw.cluster_index]); x[q] = float(sw.weight); sum += x[q]; }
                if (sum > 1e-6f) { for (auto &q : x) q /= sum; w = x; } else j = {uint16_t(own), 0, 0, 0};
            }
            rig.joints.push_back(j); rig.weights.push_back(w);
            source.push_back(cp);
            return it->second;
        };
        for (size_t f = 0; f < m->num_faces; ++f) {
            const ufbx_face face = m->faces.data[f];
            if (face.num_indices < 3) continue;
            const uint32_t mi = m->face_material.count ? std::min<uint32_t>(m->face_material.data[f], uint32_t(faceOf.size()) - 1) : 0;
            if (faceOf[mi] < 0) {
                faceOf[mi] = int(out.faces.size());
                const ufbx_material *mat = mi < node->materials.count ? node->materials.data[mi] : mi < m->materials.count ? m->materials.data[mi] : nullptr;
                const int look = mat ? int(mat->typed_id) : -1;
                out.faces.push_back({parts, look >= 0 ? out.looks[size_t(look)].base.colour : QColor(), text(node->name)});
                out.lookOf.push_back(look);
            }
            const uint32_t n = ufbx_triangulate_face(tris.data(), tris.size(), m, face);
            for (uint32_t t = 0; t < n; ++t) {
                for (uint32_t c = 0; c < 3; ++c) rig.tri.push_back(corner(tris[t * 3 + c]));
                rig.face.push_back(faceOf[mi]);
            }
        }
        for (size_t b = 0; b < m->blend_deformers.count; ++b) {
            Rig::Shapes s;
            s.node = -1 - int(m->blend_deformers.data[b]->typed_id); // its channels point at the deformer
            s.first = int(base); s.count = int(rig.v.size() - base);
            for (size_t c = 0; c < m->blend_deformers.data[b]->channels.count; ++c) {
                const ufbx_blend_channel *ch = m->blend_deformers.data[b]->channels.data[c];
                std::vector<QVector3D> mv(source.size()), mn;
                if (ch->target_shape) {
                    std::vector<QVector3D> at(m->num_vertices);
                    for (size_t k = 0; k < ch->target_shape->num_offsets; ++k) if (const uint32_t q = ch->target_shape->offset_vertices.data[k]; q < at.size()) at[q] = vec(ch->target_shape->position_offsets.data[k]);
                    for (size_t k = 0; k < source.size(); ++k) if (source[k] < at.size()) mv[k] = at[source[k]];
                }
                s.move.push_back(std::move(mv)); s.normal.push_back({});
                s.weights.push_back(float(ch->weight));
            }
            if (!s.move.empty()) rig.shapes.push_back(std::move(s));
        }
        ++parts;
    }
    if (!coloured) rig.colour.clear();

    for (size_t i = 0; i < scene->anim_stacks.count; ++i) {
        const ufbx_anim_stack *st = scene->anim_stacks.data[i];
        ufbx_bake_opts bo = {};
        bo.trim_start_time = true; bo.resample_rate = 30;
        std::unique_ptr<ufbx_baked_anim, void (*)(ufbx_baked_anim *)> bake(ufbx_bake_anim(scene.get(), st->anim, &bo, nullptr), ufbx_free_baked_anim);
        if (!bake) continue;
        Rig::Action a;
        a.name = text(st->name).section('|', -1);
        if (a.name.isEmpty()) a.name = QString::number(i + 1);
        a.length = bake->playback_duration > 0 ? bake->playback_duration : bake->key_time_max; // some files forget to say how long they last
        for (size_t n = 0; n < bake->nodes.count; ++n) {
            const auto &b = bake->nodes.data[n];
            const int node = number[b.typed_id];
            if (!b.constant_translation || b.translation_keys.count) {
                Rig::Channel c; c.node = node; c.what = Rig::Channel::Move;
                for (size_t k = 0; k < b.translation_keys.count; ++k) { const auto &x = b.translation_keys.data[k]; c.times.push_back(float(x.time)); for (double v : {x.value.x, x.value.y, x.value.z}) c.values.push_back(float(v)); }
                if (!c.times.empty()) a.channels.push_back(std::move(c));
            }
            if (b.rotation_keys.count) {
                Rig::Channel c; c.node = node; c.what = Rig::Channel::Turn; c.width = 4;
                for (size_t k = 0; k < b.rotation_keys.count; ++k) { const auto &x = b.rotation_keys.data[k]; c.times.push_back(float(x.time)); for (double v : {x.value.x, x.value.y, x.value.z, x.value.w}) c.values.push_back(float(v)); }
                a.channels.push_back(std::move(c));
            }
            if (b.scale_keys.count) {
                Rig::Channel c; c.node = node; c.what = Rig::Channel::Scale;
                for (size_t k = 0; k < b.scale_keys.count; ++k) { const auto &x = b.scale_keys.data[k]; c.times.push_back(float(x.time)); for (double v : {x.value.x, x.value.y, x.value.z}) c.values.push_back(float(v)); }
                a.channels.push_back(std::move(c));
            }
        }
        // Shapes: sampled, all the channels of a deformer together.
        for (size_t b = 0; b < scene->blend_deformers.count; ++b) {
            const ufbx_blend_deformer *bd = scene->blend_deformers.data[b];
            Rig::Channel c; c.node = -1 - int(b); c.what = Rig::Channel::Shape; c.width = int(bd->channels.count);
            if (!c.width) continue;
            const int steps = std::clamp(int(std::ceil(a.length * 30)), 1, 36000);
            bool moves = false;
            for (int s = 0; s <= steps; ++s) {
                const double t = a.length * s / steps;
                c.times.push_back(float(t));
                for (size_t k = 0; k < bd->channels.count; ++k) {
                    c.values.push_back(float(ufbx_evaluate_blend_weight(st->anim, bd->channels.data[k], st->time_begin + t)));
                    moves |= std::abs(c.values.back() - bd->channels.data[k]->weight) > 1e-4;
                }
            }
            if (moves) a.channels.push_back(std::move(c));
        }
        if (a.length > 0.001 && !a.channels.empty()) rig.actions.push_back(std::move(a));
    }

    // Pictures: inside the file, or somewhere near it.
    const QDir dir = QFileInfo(path).dir();
    auto read = [&](const ufbx_texture *t) -> QImage {
        if (!t) return {};
        if (t->content.size) if (const QImage i = picture(QByteArray(static_cast<const char *>(t->content.data), qsizetype(t->content.size))); !i.isNull()) return i;
        const QString f = findPicture(dir, {text(t->filename), text(t->relative_filename), text(t->absolute_filename)}, path);
        return f.isEmpty() ? QImage() : pictureFile(f);
    };
    out.textures.resize(list.size());
    parallelFor(int(list.size()), [&](int i) {
        const Pic &p = list[size_t(i)];
        QImage a = read(p.a);
        if (p.b) { // green: rough, blue: metal
            const QImage src = a.isNull() ? read(p.b) : a;
            if (src.isNull()) return;
            QImage o(src.size(), QImage::Format_RGBA8888);
            const QImage r = a.isNull() ? QImage() : a.convertToFormat(QImage::Format_Grayscale8);
            const QImage m = p.b == p.a ? QImage() : read(p.b).scaled(src.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
            for (int y = 0; y < o.height(); ++y) {
                uchar *d = o.scanLine(y);
                const uchar *rr = r.isNull() ? nullptr : r.constScanLine(y), *mm = m.isNull() ? nullptr : m.constScanLine(y);
                for (int x = 0; x < o.width(); ++x, d += 4) { d[0] = 255; d[1] = rr ? rr[x] : 140; d[2] = mm ? mm[x] : 0; d[3] = 255; }
            }
            a = o;
        }
        out.textures[size_t(i)] = a;
    });
    for (auto &l : out.looks) if (l.cut < 0) {
        l.cut = 0;
        const QImage &t = out.textures[size_t(l.tex[0])];
        if (t.isNull()) { l.tex[0] = -1; continue; }
        if (!t.hasAlphaChannel()) continue;
        const QImage s = t.scaled(64, 64).convertToFormat(QImage::Format_RGBA8888);
        int holes = 0;
        for (int y = 0; y < s.height(); ++y) for (int x = 0; x < s.width(); ++x) holes += s.constScanLine(y)[x * 4 + 3] < 128;
        if (holes && holes < 64 * 64 - 8) l.cut = 0.5f; // entirely transparent: a file that forgot its opacity
    }
    if (rig.tri.empty() && rig.actions.empty()) { if (error) *error = say(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged.")); return false; }
    return true;
}

bool readRig(const QString &path, RigFile &out, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { if (error) *error = f.errorString(); return false; }
    const QByteArray d = f.readAll();
    const bool ok = QFileInfo(path).suffix().toLower() == "fbx" ? readFbx(path, d, out, error) : readGltf(path, d, out, error);
    if (ok && out.rig.bones.size() > 65535) { if (error) *error = say(QT_TRANSLATE_NOOP("Mesh", "This 3D scene has too many objects.")); return false; }
    return ok;
}

} // namespace omc
