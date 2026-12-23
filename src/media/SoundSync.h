// SPDX-License-Identifier: GPL-3.0-or-later
// Finds how several recordings of the same moment line up, by listening to them.
#pragma once
#include <QString>
#include <functional>
#include <vector>

namespace omc {

struct SyncResult {
    bool found = false;
    double offset = 0;      // seconds: the second file starts this much after the first one
    double confidence = 0;  // how much the best position stands out from the others (> 1.25 is reliable)
};

// What remains of a recording once only its attacks are kept: 200 values per second and per band.
struct SoundPrint { std::vector<float> bands[3]; double duration = 0; bool empty() const { return bands[0].empty(); } };
constexpr int kPrintRate = 200;

SoundPrint soundPrint(const QString &path, const std::function<bool()> &cancelled = {});
SyncResult align(const SoundPrint &a, const SoundPrint &b);                       // to about 5 ms
SyncResult refine(const QString &a, const QString &b, SyncResult coarse);         // to a fraction of a millisecond

// Places every file in one common time. Files that match nothing stay at the start of the longest one.
struct Placed { double offset = 0; bool found = false; };
std::vector<Placed> alignAll(const std::vector<QString> &paths, const std::function<bool()> &cancelled = {}, const std::function<void(int done)> &progress = {});

} // namespace omc
