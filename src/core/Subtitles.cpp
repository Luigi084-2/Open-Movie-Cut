// SPDX-License-Identifier: GPL-3.0-or-later
#include "Subtitles.h"
#include <QRegularExpression>
#include <QStringDecoder>
#include <algorithm>
#include <cmath>

namespace omc {

bool isSubtitleFile(const QString &p) { return p.endsWith(".srt", Qt::CaseInsensitive) || p.endsWith(".vtt", Qt::CaseInsensitive); }

std::vector<Cue> parseSubtitles(const QByteArray &raw)
{
    // Old files are often in the Windows encoding rather than UTF-8.
    const auto bom = QStringConverter::encodingForData(raw);
    QStringDecoder dec(bom.value_or(QStringConverter::Utf8));
    QString s = dec(raw);
    if (!bom && dec.hasError()) s = QString::fromLatin1(raw);
    s.replace("\r\n", "\n").replace('\r', '\n');
    static const QRegularExpression time(R"((?:(\d+):)?(\d{1,2}):(\d{1,2})[,.](\d{1,3})\s*-->\s*(?:(\d+):)?(\d{1,2}):(\d{1,2})[,.](\d{1,3}))");
    static const QRegularExpression tags(R"(<[^>\n]*>|\{\\[^}\n]*\})"), number(R"(^\d+$)");
    std::vector<Cue> out;
    const auto lines = s.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const auto m = time.match(lines[i]);
        if (!m.hasMatch()) continue;
        auto at = [&](int k) { return m.captured(k).toDouble() * 3600 + m.captured(k + 1).toDouble() * 60 + m.captured(k + 2).toDouble() + m.captured(k + 3).leftJustified(3, '0').toDouble() / 1000; };
        Cue c{at(1), at(5), {}};
        QStringList text;
        while (i + 1 < lines.size() && !lines[i + 1].trimmed().isEmpty() && !time.match(lines[i + 1]).hasMatch()) text << lines[++i].trimmed();
        // Files without empty lines: the number of the next one is not text.
        if (i + 1 < lines.size() && time.match(lines[i + 1]).hasMatch() && !text.isEmpty() && number.match(text.last()).hasMatch()) text.removeLast();
        c.text = text.join('\n').remove(tags).replace("&amp;", "&").replace("&lt;", "<").replace("&gt;", ">").trimmed();
        if (c.to > c.from && !c.text.isEmpty()) out.push_back(c);
    }
    std::stable_sort(out.begin(), out.end(), [](auto &a, auto &b) { return a.from < b.from; });
    return out;
}

QByteArray toSrt(const std::vector<Cue> &cues)
{
    auto stamp = [](double t) {
        const int64_t ms = std::llround(std::max(0.0, t) * 1000);
        return QString("%1:%2:%3,%4").arg(ms / 3600000, 2, 10, QChar('0')).arg(ms / 60000 % 60, 2, 10, QChar('0')).arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
    };
    QString s;
    int n = 0;
    static const QRegularExpression blank("\n\\s*\n+"); // an empty line would end the subtitle
    for (auto &c : cues) s += QString("%1\n%2 --> %3\n").arg(++n).arg(stamp(c.from), stamp(c.to)) + QString(c.text).trimmed().replace(blank, "\n") + "\n\n";
    return s.toUtf8();
}

QStringList addSubtitles(Project &p, const std::vector<Cue> &cues, const QString &name)
{
    Track t{newId(), name, true, false, false, true, {}};
    QStringList ids;
    int64_t last = 0;
    for (auto &q : cues) {
        Clip c;
        c.id = newId(); c.kind = ClipKind::Title; c.text = q.text;
        c.start = std::max(last, int64_t(std::llround(q.from * p.fps.value()))); // never two at once
        c.length = std::max<int64_t>(1, std::llround(q.to * p.fps.value()) - c.start);
        c.textSize = p.height > p.width ? 0.03 : 0.05; c.y = 0.4;
        last = c.end();
        ids << c.id;
        t.clips.push_back(std::move(c));
    }
    if (!t.clips.empty()) p.tracks.insert(p.tracks.begin(), std::move(t));
    return ids;
}

std::vector<Cue> subtitlesOf(const Project &p)
{
    std::vector<Cue> v;
    for (auto &t : p.tracks)
        if (t.subtitles && !t.muted)
            for (auto &c : t.clips) if (c.kind == ClipKind::Title && !c.text.trimmed().isEmpty()) v.push_back({p.toSeconds(c.start), p.toSeconds(c.end()), c.text});
    std::stable_sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.from < b.from; });
    return v;
}

} // namespace omc
