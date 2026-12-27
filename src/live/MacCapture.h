// SPDX-License-Identifier: GPL-3.0-or-later
// Screens, windows, cameras and the sound of the computer on macOS.
#pragma once
#include <QList>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>

namespace omc {

class MacCapture {
public:
    enum class Kind { Screen, Window, Camera, Sound };
    struct Wanted {
        Kind kind = Kind::Screen;
        uint32_t display = 0;                 // Screen
        QString target;                       // Window: application||title. Camera: its identifier
        int width = 0, height = 0;            // Screen, Window: largest picture useful. Camera: 0 = the best up to 1080p
        double fps = 30;                      // Camera: 0 = the fastest up to 60
        bool cursor = true;
    };
    struct Item { QString target, label; };
    static QList<Item> windows();
    static QList<Item> cameras();

    // Called by threads of the system, never after the destructor.
    using Picture = std::function<void(const uint8_t *bgra, int width, int height, int stride)>;
    using Sound = std::function<void(const float *stereo48k, int frames)>;
    MacCapture(const Wanted &, Picture, Sound = {}); // waits for the start, and for the user's agreement the first time
    ~MacCapture();
    bool running() const;
    QString error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace omc
