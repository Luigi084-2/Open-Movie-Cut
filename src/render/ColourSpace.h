// SPDX-License-Identifier: GPL-3.0-or-later
// From the colours of a camera to the colours of the project.
//
// A project works either in SDR (Rec.709, gamma 2.4) or in HDR (Rec.2020, HLG).
// Both are plain 0..1 signals, so every effect works the same way in both. Each
// source is converted once, through a table computed here in double precision.
#pragma once
#include "Compositor.h"
#include <QString>

namespace omc {

struct SourceColour { const char *id, *name; };
const std::vector<SourceColour> &sourceColours();   // choices shown to the user
constexpr int kInputGrid = 65;                       // size of the tables below

// One colour, 0..1 per channel, from a source to the signal of the project.
void convertColour(const QString &source, bool hdr, const double in[3], double out[3]);
// Scene light of a camera signal (0.18 = middle grey). Exposed for the tests.
double cameraToLinear(const QString &source, double v);

// Null when nothing has to change. Cached, thread-safe.
std::shared_ptr<const Lut> inputLut(const QString &source, bool hdr);
enum class View { Sdr, Pq };
std::shared_ptr<const Lut> viewLut(View);            // from the HDR signal of the project

// Light without limits (EXR) packed in 16 bits: ACEScct curve on Rec.709 colours, id "linear".
float packLinear(float light);
// The other way round: project signal -> light. An EXR written with it looks the same when read back.
void signalToLight(bool hdr, const double signal[3], double light[3]);
// Same depth as the picture. opaque: premultiplied colours are taken as they are, over black.
QImage applyLut(const QImage &, const Lut &, bool opaque = false);

} // namespace omc
