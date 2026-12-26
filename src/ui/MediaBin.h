// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include <QListWidget>

namespace omc {
class AssetCache;
class Proxies;

// The library: drop files in, drag items out to the timeline.
class MediaBin : public QListWidget {
    Q_OBJECT
public:
    MediaBin(Document *, AssetCache *, Proxies *, QWidget *parent = nullptr);
    QStringList selectedMedia() const;
signals:
    void filesDropped(const QStringList &);
    void addRequested(const QString &mediaId);
    void importRequested();
    void removeRequested();
    void openRequested(const QString &nest);
    void renameRequested(const QString &nest);
    void duplicateRequested(const QString &nest);
    void multicamRequested();
protected:
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QList<QListWidgetItem *> &) const override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dragMoveEvent(QDragMoveEvent *) override;
    void dropEvent(QDropEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
private:
    void rebuild();
    void refreshIcons();
    Document *m_doc;
    AssetCache *m_assets;
    Proxies *m_proxies;
    QStringList m_ids, m_names;
};
} // namespace omc
