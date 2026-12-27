// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QColor>
#include <QIcon>
class QApplication;
namespace omc::theme {
// Palette taken from the application icon.
inline const QColor bg{0x15, 0x12, 0x21}, panel{0x1e, 0x1a, 0x2e}, raised{0x2a, 0x25, 0x40}, line{0x38, 0x31, 0x55},
    text{0xec, 0xe9, 0xf5}, dim{0x9b, 0x94, 0xb5}, accent{0xff, 0x8a, 0x00}, cyan{0x00, 0xd4, 0xf5}, pink{0xe5, 0x2e, 0x71},
    video{0x4a, 0x3f, 0xb5}, audio{0x0f, 0x8f, 0x86}, title{0xc2, 0x3b, 0x78}, image{0x9a, 0x5b, 0x14};
void apply(QApplication &);
inline QString keys(QString s) // the names of the keys, as written on this keyboard
{
#ifdef Q_OS_MACOS
    s.replace("Ctrl+", QChar(0x2318)).replace("Ctrl", QChar(0x2318));
#endif
    return s;
}
QIcon icon(const char *name); // small line icons drawn from built-in SVG
} // namespace omc::theme
