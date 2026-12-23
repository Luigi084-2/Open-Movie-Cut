// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Model.h"

namespace omc {
struct Cue { double from = 0, to = 0; QString text; bool operator==(const Cue &) const = default; };

// SubRip (.srt) and WebVTT (.vtt). Empty when nothing could be read.
std::vector<Cue> parseSubtitles(const QByteArray &);
QByteArray toSrt(const std::vector<Cue> &);
bool isSubtitleFile(const QString &path);

// Adds a track of titles at the bottom of the picture; returns the ids of the clips.
QStringList addSubtitles(Project &, const std::vector<Cue> &, const QString &trackName);
std::vector<Cue> subtitlesOf(const Project &);
} // namespace omc
