// SPDX-License-Identifier: GPL-3.0-or-later
// Texts and shapes, drawn on the CPU at the size they are shown.
#pragma once
#include "core/Model.h"
#include <QImage>
#include <QPainterPath>

namespace omc {

// since, left: seconds from the start and to the end of the clip, for the movements;
// negative: the text at rest. time: clock of the movements that never stop.
QImage renderTitle(const Clip &, QSize frame, double since = -1, double left = -1, double time = 0);
// Nothing moves at that moment: the picture can be kept.
bool titleAtRest(const Clip &, double since, double left);

// Outline of a shape around (0, 0), for a picture of that height.
QPainterPath shapePath(const Shape &, double height);
// Pixels drawn per pixel of the shape: its scale, unless the picture would be enormous.
double shapeScale(const Clip &, QSize frame);
QImage renderShape(const Clip &, QSize frame);

} // namespace omc
