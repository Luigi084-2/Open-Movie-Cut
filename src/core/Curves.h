// SPDX-License-Identifier: GPL-3.0-or-later
// Settings that change over time. Every numeric setting of a clip has an entry in
// params(); a clip holds one curve per animated setting. Times are in frames of the
// source (Clip::in + time in the clip), so that cutting a clip keeps its animation.
#pragma once
#include "Model.h"
#include <functional>

namespace omc {

struct Param {
    const char *id, *name, *group;             // translated with paramText()
    double lo, hi;                             // limits of the stored value
    double shown;                              // displayed value = stored value * shown
    const char *unit;
    bool audio;
    double (*get)(const Clip &);
    void (*set)(Clip &, double);
};
const std::vector<Param> &params();
const Param *findParam(const QString &id);
QString paramText(const char *source);
// Meaningful for this clip: no text size on a video, no particles on a title…
bool paramApplies(const Project &, const Clip &, const Param &);

double curveAt(const Curve &, double frame);
// The clip as it is at a timeline frame, its curves applied and removed.
Clip clipAt(const Clip &, double frame);

// Runs an edit on the clip as it is at this frame. Animated settings that the edit
// changed get a key there; the others are simply changed.
void editAt(Clip &, int64_t frame, const std::function<void(Clip &)> &);

int64_t localFrame(const Clip &, int64_t frame); // timeline -> time of the keys
bool hasKey(const Clip &, const QString &param, int64_t frame);
void toggleKey(Clip &, const QString &param, int64_t frame); // adds or removes the key at this frame
void clearCurve(Clip &, const QString &param, int64_t frame); // keeps the value it has at this frame
void shiftCurves(Clip &, int64_t frames);
void stretchCurves(Clip &, double factor);
// Next or previous key of any setting, as a timeline frame; -1 when there is none.
int64_t neighbourKey(const Clip &, int64_t frame, bool forward);

} // namespace omc
