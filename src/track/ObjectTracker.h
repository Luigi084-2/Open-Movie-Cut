// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QImage>
#include <QPointF>
#include <functional>
#include <vector>

namespace omc {

// Follows an area through a video. Many small points are followed with
// pyramidal Lucas-Kanade optical flow, checked backwards, and combined into one
// motion (shift, scale, rotation) that ignores outliers; the original pattern is
// then matched again to cancel drift.
class ObjectTracker {
public:
    struct Box { double x = 0, y = 0, w = 0, h = 0, rotation = 0; }; // centre, size, in pixels
    struct Gray { int w = 0, h = 0; std::vector<float> v; float at(double x, double y) const; };
    using Pyramid = std::vector<Gray>;
    static Pyramid pyramid(const QImage &);

    // outline: the area inside the box, in half sizes from its centre; empty for the whole box.
    bool start(const Pyramid &, Box, const std::vector<QPointF> &outline = {});
    bool step(const Pyramid &); // false when the object is lost, or out of the picture
    bool out() const { return m_out; } // it went out through a side
    Box box() const { return m_box; }
private:
    struct Point { double x, y; };
    std::vector<Point> pick(const Gray &, const Box &) const;
    static bool flow(const Pyramid &a, const Pyramid &b, Point p, Point &q);
    double match(const Gray &, const Box &) const; // correlation with the first pattern, -1..1
    Pyramid m_prev;
    Box m_box, m_first;
    std::vector<float> m_pattern;
    std::vector<QPointF> m_outline;
    std::vector<uint8_t> m_inside; // cells of the pattern that belong to the object
    bool inside(double u, double v) const;
    double visible(const Gray &, const Box &) const; // part of the box in the picture, 0..1
    bool coast(const Pyramid &);   // half out, too little left to see: keeps its speed
    Box m_speed;                   // per frame, smoothed; w = scale
    bool m_moving = false, m_out = false;
};

// Tracks from `frame` (timeline) to both ends of the clip. region is in fractions
// of the source picture. Stops cleanly where the object is lost.
struct TrackResult { std::shared_ptr<const Motion> motion; bool lostBefore = false, lostAfter = false; QString error; }; // lost: before going out of the picture
TrackResult trackObject(const Project &, const Clip &, int64_t frame, QRectF region, const std::function<bool(double)> &progress,
                        MaskShape = MaskShape::Rectangle, const std::vector<QPointF> &points = {}, bool curved = true);

} // namespace omc
