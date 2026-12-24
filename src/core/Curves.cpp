// SPDX-License-Identifier: GPL-3.0-or-later
#include "Curves.h"
#include <QCoreApplication>
#include <algorithm>
#include <cmath>

namespace omc {

const std::vector<Param> &params()
{
    static const std::vector<Param> t = {
        {"opacity", QT_TRANSLATE_NOOP("Param", "Opacity"), QT_TRANSLATE_NOOP("Param", "Picture"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.opacity; }, [](Clip &c, double v) { c.opacity = v; }},
        {"scale", QT_TRANSLATE_NOOP("Param", "Scale"), QT_TRANSLATE_NOOP("Param", "Picture"), 0.01, 20, 100, " %", false, [](const Clip &c) -> double { return c.scale; }, [](Clip &c, double v) { c.scale = v; }},
        {"x", QT_TRANSLATE_NOOP("Param", "Position X"), QT_TRANSLATE_NOOP("Param", "Picture"), -20, 20, 100, " %", false, [](const Clip &c) -> double { return c.x; }, [](Clip &c, double v) { c.x = v; }},
        {"y", QT_TRANSLATE_NOOP("Param", "Position Y"), QT_TRANSLATE_NOOP("Param", "Picture"), -20, 20, 100, " %", false, [](const Clip &c) -> double { return c.y; }, [](Clip &c, double v) { c.y = v; }},
        {"rotation", QT_TRANSLATE_NOOP("Param", "Rotation"), QT_TRANSLATE_NOOP("Param", "Picture"), -3600, 3600, 1, " °", false, [](const Clip &c) -> double { return c.rotation; }, [](Clip &c, double v) { c.rotation = v; }},
        {"textSize", QT_TRANSLATE_NOOP("Param", "Text size"), QT_TRANSLATE_NOOP("Param", "Picture"), 0.01, 1, 100, " %", false, [](const Clip &c) -> double { return c.textSize; }, [](Clip &c, double v) { c.textSize = v; }},
        {"exposure", QT_TRANSLATE_NOOP("Param", "Exposure"), QT_TRANSLATE_NOOP("Param", "Colours"), -4, 4, 1, "", false, [](const Clip &c) -> double { return c.grade.exposure; }, [](Clip &c, double v) { c.grade.exposure = v; }},
        {"contrast", QT_TRANSLATE_NOOP("Param", "Contrast"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.contrast; }, [](Clip &c, double v) { c.grade.contrast = v; }},
        {"highlights", QT_TRANSLATE_NOOP("Param", "Highlights"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.highlights; }, [](Clip &c, double v) { c.grade.highlights = v; }},
        {"shadows", QT_TRANSLATE_NOOP("Param", "Shadows"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.shadows; }, [](Clip &c, double v) { c.grade.shadows = v; }},
        {"whites", QT_TRANSLATE_NOOP("Param", "Whites"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.whites; }, [](Clip &c, double v) { c.grade.whites = v; }},
        {"blacks", QT_TRANSLATE_NOOP("Param", "Blacks"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.blacks; }, [](Clip &c, double v) { c.grade.blacks = v; }},
        {"temperature", QT_TRANSLATE_NOOP("Param", "Temperature"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.temperature; }, [](Clip &c, double v) { c.grade.temperature = v; }},
        {"tint", QT_TRANSLATE_NOOP("Param", "Tint"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.tint; }, [](Clip &c, double v) { c.grade.tint = v; }},
        {"saturation", QT_TRANSLATE_NOOP("Param", "Saturation"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 2, 100, " %", false, [](const Clip &c) -> double { return c.grade.saturation; }, [](Clip &c, double v) { c.grade.saturation = v; }},
        {"vibrance", QT_TRANSLATE_NOOP("Param", "Vibrance"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.vibrance; }, [](Clip &c, double v) { c.grade.vibrance = v; }},
        {"hue", QT_TRANSLATE_NOOP("Param", "Hue"), QT_TRANSLATE_NOOP("Param", "Colours"), -180, 180, 1, " °", false, [](const Clip &c) -> double { return c.grade.hue; }, [](Clip &c, double v) { c.grade.hue = v; }},
        {"denoise", QT_TRANSLATE_NOOP("Param", "Noise reduction"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.denoise; }, [](Clip &c, double v) { c.grade.denoise = v; }},
        {"sharpen", QT_TRANSLATE_NOOP("Param", "Sharpness"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.sharpen; }, [](Clip &c, double v) { c.grade.sharpen = v; }},
        {"vignette", QT_TRANSLATE_NOOP("Param", "Vignette"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.vignette; }, [](Clip &c, double v) { c.grade.vignette = v; }},
        {"grain", QT_TRANSLATE_NOOP("Param", "Film grain"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.grain; }, [](Clip &c, double v) { c.grade.grain = v; }},
        {"lutMix", QT_TRANSLATE_NOOP("Param", "LUT strength"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.grade.lutMix; }, [](Clip &c, double v) { c.grade.lutMix = v; }},
        {"liftR", QT_TRANSLATE_NOOP("Param", "Shadows, red"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.lift[0]; }, [](Clip &c, double v) { c.grade.lift[0] = v; }},
        {"liftG", QT_TRANSLATE_NOOP("Param", "Shadows, green"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.lift[1]; }, [](Clip &c, double v) { c.grade.lift[1] = v; }},
        {"liftB", QT_TRANSLATE_NOOP("Param", "Shadows, blue"), QT_TRANSLATE_NOOP("Param", "Colours"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.grade.lift[2]; }, [](Clip &c, double v) { c.grade.lift[2] = v; }},
        {"gammaR", QT_TRANSLATE_NOOP("Param", "Midtones, red"), QT_TRANSLATE_NOOP("Param", "Colours"), 0.05, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gamma[0]; }, [](Clip &c, double v) { c.grade.gamma[0] = v; }},
        {"gammaG", QT_TRANSLATE_NOOP("Param", "Midtones, green"), QT_TRANSLATE_NOOP("Param", "Colours"), 0.05, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gamma[1]; }, [](Clip &c, double v) { c.grade.gamma[1] = v; }},
        {"gammaB", QT_TRANSLATE_NOOP("Param", "Midtones, blue"), QT_TRANSLATE_NOOP("Param", "Colours"), 0.05, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gamma[2]; }, [](Clip &c, double v) { c.grade.gamma[2] = v; }},
        {"gainR", QT_TRANSLATE_NOOP("Param", "Highlights, red"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gain[0]; }, [](Clip &c, double v) { c.grade.gain[0] = v; }},
        {"gainG", QT_TRANSLATE_NOOP("Param", "Highlights, green"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gain[1]; }, [](Clip &c, double v) { c.grade.gain[1] = v; }},
        {"gainB", QT_TRANSLATE_NOOP("Param", "Highlights, blue"), QT_TRANSLATE_NOOP("Param", "Colours"), 0, 8, 100, " %", false, [](const Clip &c) -> double { return c.grade.gain[2]; }, [](Clip &c, double v) { c.grade.gain[2] = v; }},
        {"blur", QT_TRANSLATE_NOOP("Param", "Blur"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.blur; }, [](Clip &c, double v) { c.fx.blur = v; }},
        {"glow", QT_TRANSLATE_NOOP("Param", "Glow"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.glow; }, [](Clip &c, double v) { c.fx.glow = v; }},
        {"aberration", QT_TRANSLATE_NOOP("Param", "Colour fringes"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.aberration; }, [](Clip &c, double v) { c.fx.aberration = v; }},
        {"pixels", QT_TRANSLATE_NOOP("Param", "Pixels"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.pixels; }, [](Clip &c, double v) { c.fx.pixels = v; }},
        {"glitch", QT_TRANSLATE_NOOP("Param", "Glitch"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.glitch; }, [](Clip &c, double v) { c.fx.glitch = v; }},
        {"wave", QT_TRANSLATE_NOOP("Param", "Waves"), QT_TRANSLATE_NOOP("Param", "Effects"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.fx.wave; }, [](Clip &c, double v) { c.fx.wave = v; }},
        {"tracking", QT_TRANSLATE_NOOP("Param", "Letter spacing"), QT_TRANSLATE_NOOP("Param", "Text"), -1, 10, 100, " %", false, [](const Clip &c) -> double { return c.style.tracking; }, [](Clip &c, double v) { c.style.tracking = v; }},
        {"leading", QT_TRANSLATE_NOOP("Param", "Line spacing"), QT_TRANSLATE_NOOP("Param", "Text"), 0.2, 10, 100, " %", false, [](const Clip &c) -> double { return c.style.leading; }, [](Clip &c, double v) { c.style.leading = v; }},
        {"outline", QT_TRANSLATE_NOOP("Param", "Outline"), QT_TRANSLATE_NOOP("Param", "Text"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.style.outline; }, [](Clip &c, double v) { c.style.outline = v; }},
        {"sW", QT_TRANSLATE_NOOP("Param", "Width"), QT_TRANSLATE_NOOP("Param", "Shape"), 0.001, 20, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->w : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.w = v; }); }},
        {"sH", QT_TRANSLATE_NOOP("Param", "Height"), QT_TRANSLATE_NOOP("Param", "Shape"), 0.001, 20, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->h : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.h = v; }); }},
        {"sRound", QT_TRANSLATE_NOOP("Param", "Rounded corners"), QT_TRANSLATE_NOOP("Param", "Shape"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->round : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.round = v; }); }},
        {"sInner", QT_TRANSLATE_NOOP("Param", "Points of the star"), QT_TRANSLATE_NOOP("Param", "Shape"), 0.02, 1, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->inner : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.inner = v; }); }},
        {"sAngle", QT_TRANSLATE_NOOP("Param", "Angle of the gradient"), QT_TRANSLATE_NOOP("Param", "Shape"), -3600, 3600, 1, " °", false, [](const Clip &c) -> double { return c.shape ? c.shape->angle : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.angle = v; }); }},
        {"sStroke", QT_TRANSLATE_NOOP("Param", "Outline"), QT_TRANSLATE_NOOP("Param", "Shape"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->stroke : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.stroke = v; }); }},
        {"sFrom", QT_TRANSLATE_NOOP("Param", "Drawn from"), QT_TRANSLATE_NOOP("Param", "Shape"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->from : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.from = v; }); }},
        {"sTo", QT_TRANSLATE_NOOP("Param", "Drawn up to"), QT_TRANSLATE_NOOP("Param", "Shape"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->to : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.to = v; }); }},
        {"sShift", QT_TRANSLATE_NOOP("Param", "Shift along the outline"), QT_TRANSLATE_NOOP("Param", "Shape"), -100, 100, 100, " %", false, [](const Clip &c) -> double { return c.shape ? c.shape->shift : 0; }, [](Clip &c, double v) { if (c.shape) c.shape.edit([&](Shape &s) { s.shift = v; }); }},
        {"keyChoke", QT_TRANSLATE_NOOP("Param", "Tighter outline"), QT_TRANSLATE_NOOP("Param", "Green screen"), -1, 1, 100, "", false, [](const Clip &c) -> double { return c.key.choke; }, [](Clip &c, double v) { c.key.choke = v; }},
        {"keyEdge", QT_TRANSLATE_NOOP("Param", "Softer outline"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.key.edge; }, [](Clip &c, double v) { c.key.edge = v; }},
        {"keyBlack", QT_TRANSLATE_NOOP("Param", "Clean the background"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0, 0.95, 100, " %", false, [](const Clip &c) -> double { return c.key.black; }, [](Clip &c, double v) { c.key.black = v; }},
        {"keyWhite", QT_TRANSLATE_NOOP("Param", "Fill the subject"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0.02, 1, 100, " %", false, [](const Clip &c) -> double { return c.key.white; }, [](Clip &c, double v) { c.key.white = v; }},
        {"maskX", QT_TRANSLATE_NOOP("Param", "Mask X"), QT_TRANSLATE_NOOP("Param", "Mask"), -10, 10, 100, " %", false, [](const Clip &c) -> double { return c.mask.x; }, [](Clip &c, double v) { c.mask.x = v; }},
        {"maskY", QT_TRANSLATE_NOOP("Param", "Mask Y"), QT_TRANSLATE_NOOP("Param", "Mask"), -10, 10, 100, " %", false, [](const Clip &c) -> double { return c.mask.y; }, [](Clip &c, double v) { c.mask.y = v; }},
        {"maskW", QT_TRANSLATE_NOOP("Param", "Mask width"), QT_TRANSLATE_NOOP("Param", "Mask"), 0.004, 10, 100, " %", false, [](const Clip &c) -> double { return c.mask.w; }, [](Clip &c, double v) { c.mask.w = v; }},
        {"maskH", QT_TRANSLATE_NOOP("Param", "Mask height"), QT_TRANSLATE_NOOP("Param", "Mask"), 0.004, 10, 100, " %", false, [](const Clip &c) -> double { return c.mask.h; }, [](Clip &c, double v) { c.mask.h = v; }},
        {"maskRotation", QT_TRANSLATE_NOOP("Param", "Mask rotation"), QT_TRANSLATE_NOOP("Param", "Mask"), -3600, 3600, 1, " °", false, [](const Clip &c) -> double { return c.mask.rotation; }, [](Clip &c, double v) { c.mask.rotation = v; }},
        {"maskFeather", QT_TRANSLATE_NOOP("Param", "Mask soft edge"), QT_TRANSLATE_NOOP("Param", "Mask"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.mask.feather; }, [](Clip &c, double v) { c.mask.feather = v; }},
        {"keyTolerance", QT_TRANSLATE_NOOP("Param", "Strength"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.key.tolerance; }, [](Clip &c, double v) { c.key.tolerance = v; }},
        {"keySoftness", QT_TRANSLATE_NOOP("Param", "Soft edge"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.key.softness; }, [](Clip &c, double v) { c.key.softness = v; }},
        {"keySpill", QT_TRANSLATE_NOOP("Param", "Colour cast"), QT_TRANSLATE_NOOP("Param", "Green screen"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.key.spill; }, [](Clip &c, double v) { c.key.spill = v; }},
        {"pRate", QT_TRANSLATE_NOOP("Param", "Quantity"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 5000, 1, "", false, [](const Clip &c) -> double { return c.particles ? c.particles->rate : Particles().rate; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.rate = v; }); }},
        {"pLife", QT_TRANSLATE_NOOP("Param", "Lifetime"), QT_TRANSLATE_NOOP("Param", "Particles"), 0.05, 60, 1, " s", false, [](const Clip &c) -> double { return c.particles ? c.particles->life : Particles().life; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.life = v; }); }},
        {"pSize", QT_TRANSLATE_NOOP("Param", "Size"), QT_TRANSLATE_NOOP("Param", "Particles"), 0.0005, 2, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->size : Particles().size; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.size = v; }); }},
        {"pSpeed", QT_TRANSLATE_NOOP("Param", "Speed"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 10, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->speed : Particles().speed; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.speed = v; }); }},
        {"pAngle", QT_TRANSLATE_NOOP("Param", "Direction"), QT_TRANSLATE_NOOP("Param", "Particles"), -3600, 3600, 1, " °", false, [](const Clip &c) -> double { return c.particles ? c.particles->angle : Particles().angle; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.angle = v; }); }},
        {"pSpread", QT_TRANSLATE_NOOP("Param", "Spread"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 360, 1, " °", false, [](const Clip &c) -> double { return c.particles ? c.particles->spread : Particles().spread; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.spread = v; }); }},
        {"pGravity", QT_TRANSLATE_NOOP("Param", "Gravity"), QT_TRANSLATE_NOOP("Param", "Particles"), -10, 10, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->gravity : Particles().gravity; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.gravity = v; }); }},
        {"pWind", QT_TRANSLATE_NOOP("Param", "Wind"), QT_TRANSLATE_NOOP("Param", "Particles"), -10, 10, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->wind : Particles().wind; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.wind = v; }); }},
        {"pTurbulence", QT_TRANSLATE_NOOP("Param", "Turbulence"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 2, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->turbulence : Particles().turbulence; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.turbulence = v; }); }},
        {"pSpin", QT_TRANSLATE_NOOP("Param", "Spin"), QT_TRANSLATE_NOOP("Param", "Particles"), -3600, 3600, 1, " °/s", false, [](const Clip &c) -> double { return c.particles ? c.particles->spin : Particles().spin; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.spin = v; }); }},
        {"pW", QT_TRANSLATE_NOOP("Param", "Emitter width"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 4, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->w : Particles().w; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.w = v; }); }},
        {"pH", QT_TRANSLATE_NOOP("Param", "Emitter height"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 4, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->h : Particles().h; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.h = v; }); }},
        {"pOpacity", QT_TRANSLATE_NOOP("Param", "Particle opacity"), QT_TRANSLATE_NOOP("Param", "Particles"), 0, 1, 100, " %", false, [](const Clip &c) -> double { return c.particles ? c.particles->opacity : Particles().opacity; }, [](Clip &c, double v) { if (c.particles) c.particles.edit([&](Particles &p) { p.opacity = v; }); }},
        {"volume", QT_TRANSLATE_NOOP("Param", "Volume"), QT_TRANSLATE_NOOP("Param", "Sound"), 0, 4, 100, " %", true, [](const Clip &c) -> double { return c.volume; }, [](Clip &c, double v) { c.volume = v; }},
        {"pan", QT_TRANSLATE_NOOP("Param", "Balance"), QT_TRANSLATE_NOOP("Param", "Sound"), -1, 1, 100, "", true, [](const Clip &c) -> double { return c.sound.pan; }, [](Clip &c, double v) { c.sound.pan = v; }},
        {"gain", QT_TRANSLATE_NOOP("Param", "Gain"), QT_TRANSLATE_NOOP("Param", "Sound"), -40, 40, 1, " dB", true, [](const Clip &c) -> double { return c.sound.gain; }, [](Clip &c, double v) { c.sound.gain = v; }},
        {"eq0", QT_TRANSLATE_NOOP("Param", "Bass 80 Hz"), QT_TRANSLATE_NOOP("Param", "Sound"), -18, 18, 1, " dB", true, [](const Clip &c) -> double { return c.sound.eq[0]; }, [](Clip &c, double v) { c.sound.eq[0] = v; }},
        {"eq1", QT_TRANSLATE_NOOP("Param", "250 Hz"), QT_TRANSLATE_NOOP("Param", "Sound"), -18, 18, 1, " dB", true, [](const Clip &c) -> double { return c.sound.eq[1]; }, [](Clip &c, double v) { c.sound.eq[1] = v; }},
        {"eq2", QT_TRANSLATE_NOOP("Param", "1 kHz"), QT_TRANSLATE_NOOP("Param", "Sound"), -18, 18, 1, " dB", true, [](const Clip &c) -> double { return c.sound.eq[2]; }, [](Clip &c, double v) { c.sound.eq[2] = v; }},
        {"eq3", QT_TRANSLATE_NOOP("Param", "4 kHz"), QT_TRANSLATE_NOOP("Param", "Sound"), -18, 18, 1, " dB", true, [](const Clip &c) -> double { return c.sound.eq[3]; }, [](Clip &c, double v) { c.sound.eq[3] = v; }},
        {"eq4", QT_TRANSLATE_NOOP("Param", "Treble 12 kHz"), QT_TRANSLATE_NOOP("Param", "Sound"), -18, 18, 1, " dB", true, [](const Clip &c) -> double { return c.sound.eq[4]; }, [](Clip &c, double v) { c.sound.eq[4] = v; }},
        {"lowCut", QT_TRANSLATE_NOOP("Param", "Low cut"), QT_TRANSLATE_NOOP("Param", "Sound"), 0, 1000, 1, " Hz", true, [](const Clip &c) -> double { return c.sound.lowCut; }, [](Clip &c, double v) { c.sound.lowCut = v; }},
        {"highCut", QT_TRANSLATE_NOOP("Param", "High cut"), QT_TRANSLATE_NOOP("Param", "Sound"), 0, 20000, 1, " Hz", true, [](const Clip &c) -> double { return c.sound.highCut; }, [](Clip &c, double v) { c.sound.highCut = v; }},
        {"gate", QT_TRANSLATE_NOOP("Param", "Noise gate"), QT_TRANSLATE_NOOP("Param", "Sound"), -90, -10, 1, " dB", true, [](const Clip &c) -> double { return c.sound.gate; }, [](Clip &c, double v) { c.sound.gate = v; }},
        {"threshold", QT_TRANSLATE_NOOP("Param", "Compressor"), QT_TRANSLATE_NOOP("Param", "Sound"), -60, 0, 1, " dB", true, [](const Clip &c) -> double { return c.sound.threshold; }, [](Clip &c, double v) { c.sound.threshold = v; }},
        {"ratio", QT_TRANSLATE_NOOP("Param", "Ratio"), QT_TRANSLATE_NOOP("Param", "Sound"), 1, 20, 1, " : 1", true, [](const Clip &c) -> double { return c.sound.ratio; }, [](Clip &c, double v) { c.sound.ratio = v; }},
        {"makeup", QT_TRANSLATE_NOOP("Param", "Make-up gain"), QT_TRANSLATE_NOOP("Param", "Sound"), 0, 24, 1, " dB", true, [](const Clip &c) -> double { return c.sound.makeup; }, [](Clip &c, double v) { c.sound.makeup = v; }},
        {"reverb", QT_TRANSLATE_NOOP("Param", "Reverb"), QT_TRANSLATE_NOOP("Param", "Sound"), 0, 1, 100, " %", true, [](const Clip &c) -> double { return c.sound.reverb; }, [](Clip &c, double v) { c.sound.reverb = v; }},
    };
    return t;
}

const Param *findParam(const QString &id)
{
    for (auto &p : params()) if (id == QLatin1String(p.id)) return &p;
    return nullptr;
}
QString paramText(const char *s) { return QCoreApplication::translate("Param", s); }

bool paramApplies(const Project &p, const Clip &c, const Param &k)
{
    const auto *m = c.kind == ClipKind::Media ? p.findMedia(c.mediaId) : nullptr;
    int track = -1;
    const bool sound = p.findClip(c.id, &track) && !p.tracks[size_t(track)].video;
    if (k.audio != sound) return false;
    const QLatin1String g(k.group), id(k.id);
    if (g == QLatin1String("Particles")) return bool(c.particles);
    if (g == QLatin1String("Shape")) return bool(c.shape);
    if (id == QLatin1String("textSize") || g == QLatin1String("Text")) return c.kind == ClipKind::Title;
    if (g == QLatin1String("Green screen")) return m && c.key.on;
    if (g == QLatin1String("Mask")) return c.mask.shape != MaskShape::None;
    if (c.object && g == QLatin1String("Picture")) return id == QLatin1String("opacity"); // placed by its own keys
    return true;
}

double curveAt(const Curve &k, double f)
{
    if (k.empty()) return 0;
    if (f <= double(k.front().frame)) return k.front().value;
    if (f >= double(k.back().frame)) return k.back().value;
    const auto b = std::upper_bound(k.begin(), k.end(), f, [](double x, const CurveKey &c) { return x < double(c.frame); }), a = b - 1;
    const double t = (f - double(a->frame)) / double(b->frame - a->frame);
    return a->value + (b->value - a->value) * eased(t, a->ease);
}

static double local(const Clip &c, double f) { return double(c.in) + f - double(c.start); }
int64_t localFrame(const Clip &c, int64_t f) { return c.in + f - c.start; }

Clip clipAt(const Clip &c, double frame)
{
    Clip v = c;
    if (c.curves.empty()) return v;
    const double t = local(c, frame);
    for (auto &[id, k] : c.curves) if (const Param *p = findParam(id); p && !k.empty()) p->set(v, std::clamp(curveAt(k, t), p->lo, p->hi));
    v.curves.clear();
    return v;
}

static void setKey(Curve &k, int64_t at, double value)
{
    auto i = std::lower_bound(k.begin(), k.end(), at, [](const CurveKey &c, int64_t f) { return c.frame < f; });
    if (i != k.end() && i->frame == at) { i->value = value; return; }
    CurveKey n{at, value};
    if (i != k.begin()) n.ease = (i - 1)->ease; // same feeling on both halves
    k.insert(i, n);
}

void editAt(Clip &c, int64_t frame, const std::function<void(Clip &)> &fn)
{
    if (c.curves.empty()) { fn(c); return; }
    const Clip now = clipAt(c, double(frame));
    Clip v = now;
    v.curves = c.curves;
    fn(v);
    const int64_t at = localFrame(c, frame);
    for (auto &[id, k] : v.curves) {
        const Param *p = findParam(id);
        if (!p) continue;
        if (const double x = p->get(v); std::abs(x - p->get(now)) > 1e-9) setKey(k, at, std::clamp(x, p->lo, p->hi));
        p->set(v, p->get(c));
    }
    c = std::move(v);
}

bool hasKey(const Clip &c, const QString &id, int64_t frame)
{
    const auto i = c.curves.find(id);
    if (i == c.curves.end()) return false;
    const int64_t at = localFrame(c, frame);
    return std::any_of(i->second.begin(), i->second.end(), [&](auto &k) { return k.frame == at; });
}

void toggleKey(Clip &c, const QString &id, int64_t frame)
{
    const Param *p = findParam(id);
    if (!p) return;
    const double value = p->get(clipAt(c, double(frame)));
    const int64_t at = localFrame(c, frame);
    Curve &k = c.curves[id];
    if (std::erase_if(k, [&](auto &x) { return x.frame == at; })) { if (k.empty()) { c.curves.erase(id); p->set(c, value); } }
    else setKey(k, at, value);
}

void clearCurve(Clip &c, const QString &id, int64_t frame)
{
    const Param *p = findParam(id);
    if (!p || !c.curves.count(id)) return;
    const double value = p->get(clipAt(c, double(frame)));
    c.curves.erase(id);
    p->set(c, value);
}

void shiftCurves(Clip &c, int64_t n) { for (auto &[id, k] : c.curves) for (auto &x : k) x.frame += n; }

void stretchCurves(Clip &c, double f)
{
    for (auto &[id, k] : c.curves) {
        for (auto &x : k) x.frame = std::llround(double(x.frame) * f);
        // Two keys on the same frame: the last one stays.
        for (size_t i = 1; i < k.size();) if (k[i - 1].frame == k[i].frame) k.erase(k.begin() + long(i) - 1); else ++i;
    }
}

int64_t neighbourKey(const Clip &c, int64_t frame, bool forward)
{
    const int64_t at = localFrame(c, frame);
    int64_t best = -1;
    for (auto &[id, k] : c.curves) for (auto &x : k) {
        const int64_t f = c.start + x.frame - c.in;
        if (f < c.start || f >= c.end() || (forward ? x.frame <= at : x.frame >= at)) continue;
        if (best < 0 || (forward ? f < best : f > best)) best = f;
    }
    return best;
}

} // namespace omc
