// SPDX-License-Identifier: GPL-3.0-or-later
#include "LiveModel.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <cmath>
#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#endif

namespace omc {

static const char *kKinds[] = {"screen", "window", "camera", "image", "movie", "text", "colour", "project"};

const std::vector<Service> &services()
{
    static const std::vector<Service> v = {
        {"Twitch", "rtmp://live.twitch.tv/app", 6000},
        {"YouTube", "rtmps://a.rtmps.youtube.com/live2", 51000},
        {"Kick", "", 8000}, // the address is given with the key
        {"Facebook", "rtmps://live-api-s.facebook.com:443/rtmp", 9000},
        {"", "", 51000}};
    return v;
}

LiveSetup LiveSetup::createDefault()
{
    LiveSetup s;
    s.scenes = {{newId(), {}, {}}};
    s.audio = {{newId(), {}, {}, true}, {newId(), {}, {}, false}};
    s.folder = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    for (auto &x : services()) s.destinations.push_back({x.name, x.url, false});
    return s;
}

const Scene *LiveSetup::scene(const QString &id) const
{
    for (auto &s : scenes) if (s.id == id) return &s;
    return nullptr;
}
LiveSource *LiveSetup::source(const QString &sc, const QString &id)
{
    if (Scene *s = scene(sc)) for (auto &x : s->sources) if (x.id == id) return &x;
    return nullptr;
}

QJsonObject LiveSetup::toJson() const
{
    QJsonArray sc, au, de;
    for (auto &s : scenes) {
        QJsonArray so;
        for (auto &x : s.sources) {
            QJsonObject o{{"id", x.id}, {"name", x.name}, {"kind", kKinds[int(x.kind)]}, {"target", x.target}, {"x", x.x}, {"y", x.y}, {"scale", x.scale}, {"rotation", x.rotation},
                {"opacity", x.opacity}, {"crop", QJsonArray{x.cropLeft, x.cropTop, x.cropRight, x.cropBottom}}, {"visible", x.visible}, {"locked", x.locked}, {"mirror", x.mirror},
                {"cursor", x.cursor}, {"mode", x.mode}, {"colour", x.colour.name()}, {"textSize", x.textSize}, {"gain", x.gain}, {"muted", x.muted}};
            if (x.key != Key()) o["key"] = omc::toJson(x.key);
            if (!x.grade.neutral()) o["grade"] = omc::toJson(x.grade);
            so.append(o);
        }
        sc.append(QJsonObject{{"id", s.id}, {"name", s.name}, {"sources", so}});
    }
    for (auto &a : audio) au.append(QJsonObject{{"id", a.id}, {"name", a.name}, {"device", a.device}, {"desktop", a.desktop}, {"gain", a.gain}, {"muted", a.muted}, {"delay", a.delay}, {"sound", omc::toJson(a.sound)}});
    for (auto &d : destinations) de.append(QJsonObject{{"service", d.service}, {"url", d.url}, {"on", d.on}});
    return {{"width", width}, {"height", height}, {"fps", fps}, {"scenes", sc}, {"audio", au}, {"destinations", de}, {"transition", transition}, {"transitionMs", transitionMs},
        {"encoder", encoder}, {"videoKbps", videoKbps}, {"audioKbps", audioKbps}, {"folder", folder}, {"container", container}, {"losslessSound", losslessSound}};
}

LiveSetup LiveSetup::fromJson(const QJsonObject &j)
{
    LiveSetup s = createDefault();
    if (j.isEmpty()) return s;
    auto num = [](const QJsonValue &v, double lo, double hi, double def) { const double x = v.toDouble(def); return std::isfinite(x) ? std::clamp(x, lo, hi) : def; };
    s.width = int(num(j["width"], 64, 7680, 1920)) & ~1; s.height = int(num(j["height"], 64, 4320, 1080)) & ~1; s.fps = int(num(j["fps"], 1, 120, 60));
    s.transition = j["transition"].toString("dissolve"); s.transitionMs = int(num(j["transitionMs"], 0, 5000, 400));
    s.encoder = j["encoder"].toString("libx264"); s.videoKbps = int(num(j["videoKbps"], 200, 100000, 6000)); s.audioKbps = int(num(j["audioKbps"], 64, 320, 160));
    if (j.contains("folder")) s.folder = j["folder"].toString();
    s.container = j["container"].toString() == "mp4" ? "mp4" : "mkv"; s.losslessSound = j["losslessSound"].toBool();
    s.scenes.clear();
    for (auto v : j["scenes"].toArray()) {
        const auto o = v.toObject();
        Scene sc{o["id"].toString(newId()), o["name"].toString(), {}};
        for (auto w : o["sources"].toArray()) {
            const auto k = w.toObject();
            LiveSource x;
            const QString kind = k["kind"].toString();
            for (int i = 0; i < int(std::size(kKinds)); ++i) if (kind == kKinds[i]) x.kind = SourceKind(i);
            x.id = k["id"].toString(newId()); x.name = k["name"].toString(); x.target = k["target"].toString();
            x.x = num(k["x"], -10, 10, 0); x.y = num(k["y"], -10, 10, 0); x.scale = num(k["scale"], 0.01, 50, 1); x.rotation = num(k["rotation"], -3600, 3600, 0); x.opacity = num(k["opacity"], 0, 1, 1);
            const auto c = k["crop"].toArray();
            x.cropLeft = num(c[0], 0, 0.95, 0); x.cropTop = num(c[1], 0, 0.95, 0); x.cropRight = num(c[2], 0, 0.95, 0); x.cropBottom = num(c[3], 0, 0.95, 0);
            x.visible = k["visible"].toBool(true); x.locked = k["locked"].toBool(); x.mirror = k["mirror"].toBool(); x.cursor = k["cursor"].toBool(true); x.mode = k["mode"].toString();
            if (const QColor q(k["colour"].toString()); q.isValid()) x.colour = q;
            x.textSize = num(k["textSize"], 0.01, 1, 0.1); x.gain = num(k["gain"], -60, 24, 0); x.muted = k["muted"].toBool();
            if (k.contains("key")) x.key = keyFromJson(k["key"].toObject());
            if (k.contains("grade")) x.grade = gradeFromJson(k["grade"].toObject());
            sc.sources.push_back(x);
        }
        s.scenes.push_back(sc);
    }
    if (s.scenes.empty()) s.scenes = {{newId(), {}, {}}};
    if (j.contains("audio")) {
        s.audio.clear();
        for (auto v : j["audio"].toArray()) {
            const auto o = v.toObject();
            s.audio.push_back({o["id"].toString(newId()), o["name"].toString(), o["device"].toString(), o["desktop"].toBool(), num(o["gain"], -60, 24, 0), o["muted"].toBool(),
                int(num(o["delay"], 0, 2000, 0)), soundFromJson(o["sound"].toObject())});
        }
    }
    for (auto v : j["destinations"].toArray()) {
        const auto o = v.toObject();
        for (auto &d : s.destinations) if (d.service == o["service"].toString()) { d.on = o["on"].toBool(); if (const QString u = o["url"].toString(); !u.isEmpty()) d.url = u; }
    }
    return s;
}

QString LiveSetup::file() { return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/studio.json"; }
LiveSetup LiveSetup::load()
{
    QFile f(file());
    return fromJson(f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject());
}
bool LiveSetup::save() const
{
    QDir().mkpath(QFileInfo(file()).absolutePath());
    QSaveFile f(file());
    return f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(toJson()).toJson()) > 0 && f.commit();
}

// ---- keys

static QString keyFile() { return QFileInfo(LiveSetup::file()).absolutePath() + "/stream-keys"; }
static QByteArray shield(const QByteArray &d, bool protect)
{
#ifdef Q_OS_WIN
    DATA_BLOB in{DWORD(d.size()), reinterpret_cast<BYTE *>(const_cast<char *>(d.constData()))}, out{};
    const BOOL ok = protect ? CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) : CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok) return {};
    const QByteArray r(reinterpret_cast<char *>(out.pbData), qsizetype(out.cbData));
    LocalFree(out.pbData);
    return r;
#else
    Q_UNUSED(protect);
    return d; // the file itself is private, see below
#endif
}
static QJsonObject readKeys() { QFile f(keyFile()); return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject(); }

QString KeyStore::load(const QString &s) { return QString::fromUtf8(shield(QByteArray::fromBase64(readKeys()[s + "/"].toString().toLatin1()), false)); }
bool KeyStore::save(const QString &s, const QString &key)
{
    auto o = readKeys();
    if (key.isEmpty()) o.remove(s + "/"); else o[s + "/"] = QString::fromLatin1(shield(key.toUtf8(), true).toBase64());
    QDir().mkpath(QFileInfo(keyFile()).absolutePath());
    QSaveFile f(keyFile());
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(o).toJson());
    return f.commit();
}

// ---- geometry

QRectF liveCrop(const LiveSource &s, QSizeF z)
{
    const double l = std::floor(s.cropLeft * z.width()), t = std::floor(s.cropTop * z.height());
    const double r = std::max(l + 1, std::ceil(z.width() * (1 - s.cropRight))), b = std::max(t + 1, std::ceil(z.height() * (1 - s.cropBottom)));
    return QRectF(QPointF(l, t), QPointF(r, b)).intersected(QRectF(QPointF(0, 0), z));
}

QTransform livePlacement(const LiveSource &s, QSizeF z, QSize out)
{
    if (z.isEmpty()) return {};
    const double fit = s.kind == SourceKind::Text ? 1 : std::min(out.width() / z.width(), out.height() / z.height());
    QTransform t;
    t.translate(out.width() * (0.5 + s.x), out.height() * (0.5 + s.y));
    t.rotate(s.rotation);
    t.scale(fit * s.scale * (s.mirror ? -1 : 1), fit * s.scale);
    t.translate(-z.width() / 2, -z.height() / 2);
    return t;
}

} // namespace omc
