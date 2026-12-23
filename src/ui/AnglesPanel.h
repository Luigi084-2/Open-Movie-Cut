// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include <QImage>
#include <QWidget>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace omc {
class VideoDecoder;

// Every camera of the multicam under the playhead, side by side and live. A click cuts to it.
class AnglesPanel : public QWidget {
    Q_OBJECT
public:
    explicit AnglesPanel(Document *, QWidget *parent = nullptr);
    ~AnglesPanel() override;
    QRect tile(int n) const;
    int pictures() const; // tiles that have their picture, for the tests
public slots:
    void setFrame(qint64 frame);
    void refresh();
signals:
    void chosen(int angle, bool wholeClip);
    void soundChosen(int angle);
    void nudged(int angle, double seconds);
    void lookSpread();
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void showEvent(QShowEvent *) override { refresh(); }
private:
    struct Tile { QString mediaId, path, colour, name; double t = -1; bool filming = false, current = false, heard = false; };
    struct Request { std::vector<Tile> tiles; QSize size; };
    void work();
    Document *m_doc;
    int64_t m_frame = 0;
    std::vector<Tile> m_tiles;
    std::map<QString, QImage> m_images; // by media
    std::map<QString, std::unique_ptr<VideoDecoder>> m_decoders; // of the worker
    std::thread m_thread;
    std::mutex m_mutex; std::condition_variable m_cv;
    std::unique_ptr<Request> m_request; bool m_quit = false;
};
} // namespace omc
