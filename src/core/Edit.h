// SPDX-License-Identifier: GPL-3.0-or-later
// Editing operations. Pure functions on a Project, so they are easy to test and
// can be applied to a scratch copy for live previews while dragging.
#pragma once
#include "Model.h"
#include <QStringList>
#include <functional>

namespace omc::edit {

enum class Edge { Left, Right };

// Adds every clip that shares a link with one of the ids.
QStringList withLinked(const Project &, const QStringList &ids);
// What a click selects: the linked clips, or one piece alone in a multicam.
QStringList picked(const Project &, const QString &id);
// Empties [from, to) on a track: clips are cut, shortened or removed.
void clearRange(Track &, int64_t from, int64_t to);
// Places a clip, overwriting whatever is underneath.
void place(Project &, int track, Clip);
// Index of the track, creating tracks of that type as needed. nth is counted
// from the centre line: 0 = V1 or A1.
int ensureTrack(Project &, bool video, int nth);
int nthOfTrack(const Project &, int track);
int addTrack(Project &, bool video);
bool removeTrack(Project &, int track);

// Puts a media item on the timeline (video + linked audio). Returns new clip ids.
QStringList addMedia(Project &, const QString &mediaId, int64_t at, int nthTrack = 0);
// Speed of clips and of what is linked to them. ripple: what follows is moved so that nothing is
// covered and no hole appears; otherwise a slowed clip stops where the next one starts.
void setSpeed(Project &, const QStringList &ids, double speed, bool ripple = true);
// Speeds inside the clips (see Retime.h; empty: constant again), at their current base speed.
void setRamp(Project &, const QStringList &ids, const Curve &ramp, bool ripple = true);
// Backwards, or forwards again: the same pictures and sounds in the other direction, at the same place.
void reverse(Project &, const QStringList &ids);
// Stops on the picture of this frame: the clip is cut there and what follows waits. Returns the still clip.
QString freeze(Project &, const QString &id, int64_t frame, int64_t length);
bool canRetime(const Project &, const Clip &); // a video, a sound or a nested edit, not an angle of a multicam

// ---- edits used as clips
// Every set of tracks: the current one, the film when it waits, and the nested ones.
void eachTracks(const Project &, const std::function<void(const std::vector<Track> &)> &);
void editTracks(Project &, const std::function<void(std::vector<Track> &)> &);
// Puts the clips in an edit of their own, shown as one clip in their place. Returns that clip.
QString nestClips(Project &, const QStringList &ids, const QString &name);
// The contrary, for a clip played normally. Returns the clips that came out.
QStringList unnest(Project &, const QString &clip);
bool openNest(Project &, const QString &mediaId); // its tracks become those of the project
void closeNest(Project &);                        // back to the one it was opened from
Project mainOf(const Project &);                  // the film itself, whatever is opened
bool contains(const Project &, const QString &nest, const QString &mediaId); // directly or not
bool fits(const Project &, const QString &mediaId); // may be used here without containing itself
void refreshNests(Project &);                     // their size, duration and sound
int usesOf(const Project &, const QStringList &media); // number of clips, everywhere

// 3D object attached to a tracker of a clip, for as long as the clip lasts. Returns the new clip.
// One more object in the scene of a 3D clip, standing beside the others. Its number, or -1.
int addActor(Project &, const QString &clip, const QString &mediaId);
void removeActor(Project &, const QString &clip, int actor); // never the last one
QString addObjectOn(Project &, const QString &clip, const QString &tracker, const QString &mediaId);
// Effect layer, or particles (id of a preset), above what is there. Returns the new clip.
QString addAdjust(Project &, int64_t at, int64_t length, int nthTrack = 1);
QString addParticles(Project &, const QString &preset, int64_t at, int64_t length, int nthTrack = 1);
QString addShape(Project &, const QString &preset, int64_t at, int64_t length, int nthTrack = 1); // preset empty: a plain one
QString addTitle(Project &, const QString &text, int64_t at, int64_t length, int nthTrack = 1);

void move(Project &, const QStringList &ids, int64_t deltaFrames, int deltaVideo, int deltaAudio);
void trim(Project &, const QString &id, Edge, int64_t newFrame);
// Cuts the given clips (all unlocked tracks if empty). Returns true if something was cut.
bool split(Project &, const QStringList &ids, int64_t frame);
void remove(Project &, const QStringList &ids, bool ripple);
void unlink(Project &, const QStringList &ids);
void setFade(Project &, const QString &id, Edge, int64_t frames);
// Puts a transition on a cut, or at an end of a lone clip. An empty type removes it.
void setTransition(Project &, const QString &clipId, Edge, const QString &type, int64_t frames);
struct Span { int64_t start = 0, length = 0; bool cut = false; bool valid() const { return length > 0; } };
Span transitionSpan(const Track &, size_t clip, Edge); // where it really plays, once limited by the clips
struct ActiveTransition { const Clip *from = nullptr, *to = nullptr; QString type; double progress = 0; Span span; };
bool transitionAt(const Track &, int64_t frame, ActiveTransition &);
void setFormat(Project &, int width, int height, Rational fps); // keeps timings

// ---- multicam
// Adds it to the project and returns its id. Put it on the timeline with addMedia(id).
QString addMulticam(Project &, const QString &name, std::vector<Angle>);
// Frames of the source of an angle that correspond to a timeline frame of this clip.
int64_t angleIn(const Project &, const Clip &, const Angle &, int64_t frame);
bool angleAvailable(const Project &, const Clip &, const Angle &, int64_t frame);
// Shows an angle from `from` to the end of the clip (or from its start), where that camera was filming.
bool setAngle(Project &, const QString &clipId, const QString &mediaId, int64_t from);
void setMulticamSound(Project &, const QString &clipId, const QString &mediaId); // which recording is heard
// Gives the colours, position and masks of a clip to every clip of the same angle.
int spreadLook(Project &, const QString &clipId);
void shiftAngle(Project &, const QString &camId, const QString &mediaId, double seconds); // corrects the sync; later when positive
// The multicam picture on screen at a frame: the topmost one.
const Clip *multicamAt(const Project &, int64_t frame);
void removeMedia(Project &, const QStringList &ids); // files and multicams, with their clips

// Nearest interesting frame (cut, 0, extra) within tolerance, or frame itself.
int64_t snap(const Project &, int64_t frame, int64_t tolerance, const QStringList &ignore, int64_t extra, bool *hit = nullptr);

} // namespace omc::edit
