// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Compositor.h"
#include "core/Model.h"

namespace omc {

// Second of the source shown at a timeline frame.
inline double sourceSeconds(const Project &p, const Clip &c, int64_t frame) { return p.sourceSeconds(c, frame); }
// Where a picture of the given size lands in the output: fit, scale, position,
// rotation, then the motion of a tracked object (attached or kept still).
QTransform placement(const Project &, const Clip &, QSizeF image, QSize out, int64_t frame);
// The object this clip is attached to went out of the picture.
bool followedOut(const Project &, const Clip &, int64_t frame);
// Clip carrying a tracker, preferably the one visible at this frame.
const Clip *clipOfTracker(const Project &, const QString &trackerId, int64_t frame, const Tracker **tracker = nullptr);
QSizeF sourceSize(const Project &, const Clip &); // displayed size of the media, empty for titles
// Size a title is drawn at, as a fraction of the height: its largest one when it is animated.
double titleSize(const Clip &);
double largestScale(const Clip &);
// Parameters read by effects.glsl; empty when the clip is untouched. height: pixels of the image
// for the height of the screen (0: the image fills it).
std::vector<float> effectParams(const Project &, const Clip &, QSizeF image, int64_t frame, int lutSize, bool convert, double height = 0);
// Wide blur and glow of a layer whose picture and parameters are ready.
void addSoft(Layer &, double height = 0);
std::vector<float> effectParams(const Clip &, QSizeF image, int64_t frame, int lutSize); // outside a project
// The mask of a clip at a timeline frame, moved by the object it follows since the start of the clip.
Mask maskAt(const Project &, const Clip &, int64_t frame);
Mask maskFromFrame(const Project &, const Clip &, int64_t frame, Mask); // the other way round, for the mouse
// .cube file, cached. Null when missing or invalid.
std::shared_ptr<const Lut> loadLut(const QString &path, QString *error = nullptr);
inline int lutSize(const Lut *l) { int n = 0; if (l) while (size_t(n) * n * n * 3 < l->size()) ++n; return n; }

} // namespace omc
