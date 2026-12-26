// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Model.h"
#include <QObject>
#include <QUndoStack>
#include <functional>
#include <mutex>

namespace omc {

// The open project. Edits happen on the GUI thread; any thread may call snapshot().
class Document : public QObject {
    Q_OBJECT
public:
    explicit Document(QObject *parent = nullptr);
    Snapshot snapshot() const;
    const Project &project() const { return *m_current; } // GUI thread only
    QUndoStack *undoStack() { return &m_undo; }

    // Runs fn on a copy and records it as one undo step. Steps with the same
    // non-empty mergeKey issued in a row collapse into one (spin boxes, sliders).
    void apply(const QString &name, const std::function<void(Project &)> &fn, const QString &mergeKey = {});
    // Changes what is looked at, not the film: nothing to undo, nothing to save.
    void view(const std::function<void(Project &)> &fn);
    // Shows a temporary state without touching the history (live drags).
    void preview(Project p);
    // Ends a drag: goes from the state before the first preview() to p.
    void commit(const QString &name, Project p);
    void cancelPreview();

    void reset(Project p, const QString &path = {});
    bool save(const QString &path, QString *error);
    bool writeTo(const QString &path, QString *error) const; // no state change (autosave)
    static bool read(const QString &path, Project &out, QString *error);
    QString path() const { return m_path; }
    void setPath(const QString &p) { m_path = p; emit stateChanged(); }
    bool modified() const { return !m_undo.isClean(); }

signals:
    void changed();
    void stateChanged(); // path or modified flag

private:
    friend class SnapshotCommand;
    void set(Snapshot s);
    mutable std::mutex m_mutex;
    Snapshot m_current, m_base; // m_base: state before a live preview
    QUndoStack m_undo;
    QString m_path;
};

} // namespace omc
