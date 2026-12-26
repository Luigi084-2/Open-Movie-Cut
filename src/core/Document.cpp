// SPDX-License-Identifier: GPL-3.0-or-later
#include "Document.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUndoCommand>

namespace omc {

class SnapshotCommand : public QUndoCommand {
public:
    SnapshotCommand(Document *d, QString name, Snapshot a, Snapshot b, QString key)
        : QUndoCommand(name), m_doc(d), m_before(std::move(a)), m_after(std::move(b)), m_key(std::move(key)) {}
    void undo() override { m_doc->set(m_before); }
    void redo() override { m_doc->set(m_after); }
    int id() const override { return m_key.isEmpty() ? -1 : 1; }
    bool mergeWith(const QUndoCommand *o) override
    {
        auto *n = static_cast<const SnapshotCommand *>(o);
        if (n->m_key != m_key) return false;
        m_after = n->m_after;
        return true;
    }
private:
    Document *m_doc;
    Snapshot m_before, m_after;
    QString m_key;
};

Document::Document(QObject *parent) : QObject(parent), m_current(std::make_shared<Project>(Project::createDefault()))
{
    connect(&m_undo, &QUndoStack::cleanChanged, this, &Document::stateChanged);
}

Snapshot Document::snapshot() const { std::lock_guard l(m_mutex); return m_current; }

void Document::set(Snapshot s)
{
    { std::lock_guard l(m_mutex); m_current = std::move(s); }
    emit changed();
}

void Document::apply(const QString &name, const std::function<void(Project &)> &fn, const QString &key)
{
    cancelPreview();
    Project p = *m_current;
    fn(p);
    if (p == *m_current) return;
    m_undo.push(new SnapshotCommand(this, name, m_current, std::make_shared<Project>(std::move(p)), key));
}

void Document::view(const std::function<void(Project &)> &fn)
{
    cancelPreview();
    Project p = *m_current;
    fn(p);
    set(std::make_shared<Project>(std::move(p)));
}

void Document::preview(Project p)
{
    if (!m_base) m_base = m_current;
    set(std::make_shared<Project>(std::move(p)));
}

void Document::commit(const QString &name, Project p)
{
    Snapshot base = m_base ? m_base : m_current;
    m_base.reset();
    if (p == *base) { set(base); return; }
    m_undo.push(new SnapshotCommand(this, name, base, std::make_shared<Project>(std::move(p)), {}));
}

void Document::cancelPreview()
{
    if (!m_base) return;
    auto b = std::move(m_base);
    m_base.reset();
    set(b);
}

void Document::reset(Project p, const QString &path)
{
    m_base.reset();
    m_undo.clear();
    m_path = path;
    set(std::make_shared<Project>(std::move(p)));
    emit stateChanged();
}

bool Document::writeTo(const QString &path, QString *error) const
{
    QSaveFile f(path); // atomic: a crash never leaves a half-written project
    const Snapshot s = m_base ? m_base : m_current;
    const auto data = QJsonDocument(s->toJson(QFileInfo(path).absolutePath())).toJson();
    if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit()) return true;
    if (error) *error = f.errorString();
    return false;
}

bool Document::save(const QString &path, QString *error)
{
    if (!writeTo(path, error)) return false;
    m_path = path;
    m_undo.setClean();
    emit stateChanged();
    return true;
}

bool Document::read(const QString &path, Project &out, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { if (error) *error = f.errorString(); return false; }
    QJsonParseError pe;
    const auto d = QJsonDocument::fromJson(f.readAll(), &pe);
    if (!d.isObject()) { if (error) *error = pe.errorString(); return false; }
    return Project::fromJson(d.object(), out, error, QFileInfo(path).absolutePath());
}

} // namespace omc
