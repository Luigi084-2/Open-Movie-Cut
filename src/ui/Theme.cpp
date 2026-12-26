// SPDX-License-Identifier: GPL-3.0-or-later
#include "Theme.h"
#include <QApplication>
#include <QHash>
#include <QPainter>
#include <QPalette>
#include <QStyleFactory>
#include <QSvgRenderer>

namespace omc::theme {

void apply(QApplication &app)
{
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, panel); p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, bg); p.setColor(QPalette::AlternateBase, panel);
    p.setColor(QPalette::Text, text); p.setColor(QPalette::Button, raised); p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::ToolTipBase, raised); p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Highlight, accent); p.setColor(QPalette::HighlightedText, bg);
    p.setColor(QPalette::PlaceholderText, dim); p.setColor(QPalette::Link, cyan);
    p.setColor(QPalette::Mid, line); p.setColor(QPalette::Dark, bg); p.setColor(QPalette::Light, line);
    for (auto r : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText}) p.setColor(QPalette::Disabled, r, QColor(0x65, 0x5e, 0x80));
    app.setPalette(p);
    app.setStyleSheet(QStringLiteral(R"(
        QMainWindow, QDialog { background: %1; }
        QMainWindow::separator { background: %1; width: 5px; height: 5px; }
        QMainWindow::separator:hover { background: %5; }
        QMenuBar { background: %1; padding: 2px; }
        QMenuBar::item { padding: 5px 10px; border-radius: 5px; }
        QMenuBar::item:selected { background: %3; }
        QMenu { background: %3; border: 1px solid %4; padding: 5px; }
        QMenu::item { padding: 6px 26px 6px 22px; border-radius: 4px; }
        QMenu::item:selected { background: %5; color: %1; }
        QMenu::separator { height: 1px; background: %4; margin: 5px 8px; }
        QToolBar { background: %1; border: 0; spacing: 3px; padding: 3px 6px; }
        QToolBar::separator { background: %4; width: 1px; margin: 6px 6px; }
        QToolButton { border: 0; border-radius: 6px; padding: 5px 7px; }
        QToolButton:hover { background: %3; }
        QToolButton:checked { background: %3; border-bottom: 2px solid %5; }
        QDockWidget { titlebar-close-icon: none; font-weight: 600; }
        QDockWidget::title { background: %2; padding: 7px 10px; border-top-left-radius: 7px; border-top-right-radius: 7px; }
        QDockWidget > QWidget { background: %2; }
        QPushButton { background: %3; border: 1px solid %4; border-radius: 6px; padding: 6px 14px; }
        QPushButton:hover { border-color: %5; }
        QPushButton:pressed { background: %4; }
        QPushButton:default { background: %5; color: %1; border-color: %5; font-weight: 600; }
        QPushButton:disabled { color: #655e80; background: %2; border-color: %3; }
        QLineEdit, QPlainTextEdit { background: %1; border: 1px solid %4; border-radius: 5px; padding: 4px 6px; selection-background-color: %5; }
        QLineEdit:focus, QPlainTextEdit:focus { border-color: %5; }
        QComboBox QAbstractItemView { background: %3; border: 1px solid %4; }
        QListWidget { background: %1; border: 0; outline: 0; }
        QListWidget::item { border-radius: 7px; padding: 5px; }
        QListWidget::item:hover { background: %2; }
        QListWidget::item:selected { background: %3; color: %6; border: 1px solid %5; }
        QScrollBar:horizontal { background: %1; height: 12px; } QScrollBar:vertical { background: %1; width: 12px; }
        QScrollBar::handle { background: %4; border-radius: 4px; margin: 2px; min-width: 30px; min-height: 30px; }
        QScrollBar::handle:hover { background: #5a5080; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; } QScrollBar::add-page, QScrollBar::sub-page { background: none; }
        QSlider::groove:horizontal { height: 4px; background: %4; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: %5; border-radius: 2px; }
        QSlider::handle:horizontal { background: %6; width: 14px; margin: -5px 0; border-radius: 7px; }
        QProgressBar { background: %1; border: 1px solid %4; border-radius: 6px; text-align: center; min-height: 18px; }
        QProgressBar::chunk { background: %5; border-radius: 5px; }
        QToolTip { background: %3; color: %6; border: 1px solid %4; padding: 5px; }
        QCheckBox { spacing: 8px; }
        QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid %7; border-radius: 4px; background: %3; }
        QCheckBox::indicator:hover { border-color: %5; }
        QCheckBox::indicator:checked { background: %5; border-color: %5; image: url(:/check.svg); }
        QStatusBar { background: %1; color: %7; } QStatusBar::item { border: 0; }
        QScrollArea { border: 0; }
        QTabWidget::pane { border: 0; }
        QTabBar { background: %1; }
        QTabBar::tab { background: %1; color: %7; padding: 7px 11px; border: 0; border-bottom: 2px solid transparent; }
        QTabBar::tab:selected { background: %2; color: %6; border-bottom: 2px solid %5; }
        QTabBar::tab:hover { color: %6; }
    )").arg(bg.name(), panel.name(), raised.name(), line.name(), accent.name(), text.name(), dim.name()));
}

QIcon icon(const char *name)
{
    static const QHash<QString, const char *> paths = {
        {"import", "<path d='M4 7V5a1 1 0 0 1 1-1h5l2 3h7a1 1 0 0 1 1 1v10a1 1 0 0 1-1 1H5a1 1 0 0 1-1-1z'/><path d='M12 10v6M9 13l3 3 3-3'/>"},
        {"title", "<path d='M5 7V5h14v2M12 5v14M9 19h6'/>"},
        {"nest", "<path d='M3 8h13v12H3z'/><path d='M7 8V4h14v12h-5'/><path d='M6 12h7M6 16h4'/>"},
        {"backwards", "<path d='M11 6l-8 6 8 6zM21 6l-8 6 8 6z'/>"},
        {"freeze", "<path d='M12 3v18M4.200 7.500l15.600 9M19.800 7.500l-15.600 9'/>"},
        {"up", "<path d='M9 5L4 10l5 5M4 10h10a6 6 0 0 1 0 12h-2'/>"},
        {"shapes", "<path d='M3 13h8v8H3z'/><circle cx='16.5' cy='16.5' r='4.5'/><path d='M12 2.500l4.500 7.500h-9z'/>"},
        {"pen", "<path d='M4 20l1.500-6L16 3.500l4.500 4.500L10 18.500zM13.500 6l4.500 4.500'/>"},
        {"undo", "<path d='M8 5L4 9l4 4M4 9h10a5 5 0 0 1 0 10h-4'/>"},
        {"redo", "<path d='M16 5l4 4-4 4M20 9H10a5 5 0 0 0 0 10h4'/>"},
        {"select", "<path d='M6 3l12 9-5.5 1L10 19z'/>"},
        {"razor", "<circle cx='6.5' cy='6.5' r='2.5'/><circle cx='6.5' cy='17.5' r='2.5'/><path d='M8.7 7.8L20 17M8.7 16.2L20 7'/>"},
        {"split", "<path d='M12 3v18M4 8h5v8H4zM15 8h5v8h-5z'/>"},
        {"delete", "<path d='M5 7h14M10 7V4h4v3M7 7l1 13h8l1-13'/>"},
        {"ripple", "<path d='M3 8h5v8H3zM21 12H12M15 8l-4 4 4 4'/>"},
        {"snap", "<path d='M6 4v8a6 6 0 0 0 12 0V4h-4v8a2 2 0 0 1-4 0V4zM6 8h4M14 8h4'/>"},
        {"zoomin", "<circle cx='10' cy='10' r='6'/><path d='M15 15l5 5M7 10h6M10 7v6'/>"},
        {"zoomout", "<circle cx='10' cy='10' r='6'/><path d='M15 15l5 5M7 10h6'/>"},
        {"fit", "<path d='M3 12h18M6 9l-3 3 3 3M18 9l3 3-3 3M3 5v14M21 5v14'/>"},
        {"export", "<path d='M12 15V4M8 8l4-4 4 4M4 14v5h16v-5'/>"},
        {"rect", "<path d='M4 6h16v12H4z'/>"},
        {"ellipse", "<ellipse cx='12' cy='12' rx='8.5' ry='6.5'/>"},
        {"lasso", "<path d='M6 17C1 11 6 4 13 5s9 7 5 10-8-1-11 1-1 5 2 4'/>"},
        {"cube", "<path d='M12 3l8 4.5v9L12 21l-8-4.5v-9zM4 7.5l8 4.5 8-4.5M12 12v9'/>"},
        {"layer", "<path d='M12 4l9 5-9 5-9-5zM3 14l9 5 9-5'/>"},
        {"particles", "<path d='M12 3v4M12 17v4M3 12h4M17 12h4M6 6l2 2M16 16l2 2M18 6l-2 2M8 16l-2 2'/>"},
        {"curves", "<path d='M3 19c6 0 5-13 10-13s4 9 8 9M11 4h4v4h-4z'/>"},
        {"angles", "<path d='M3 4h8v7H3zM13 4h8v7h-8zM3 13h8v7H3zM13 13h8v7h-8z'/>"},
        {"play", "<path d='M7 4l13 8-13 8z' fill='%1'/>"},
        {"pause", "<path d='M7 5h3v14H7zM14 5h3v14h-3z' fill='%1'/>"},
        {"start", "<path d='M6 5v14M19 5l-10 7 10 7z'/>"},
        {"end", "<path d='M18 5v14M5 5l10 7-10 7z'/>"},
        {"prev", "<path d='M15 5l-7 7 7 7'/>"}, {"next", "<path d='M9 5l7 7-7 7'/>"},
        {"eye", "<path d='M2 12s4-6 10-6 10 6 10 6-4 6-10 6S2 12 2 12z'/><circle cx='12' cy='12' r='2.5'/>"},
        {"eyeoff", "<path d='M2 12s4-6 10-6 10 6 10 6-4 6-10 6S2 12 2 12zM4 20L20 4'/>"},
        {"sound", "<path d='M4 9v6h4l5 4V5L8 9zM16 9a4 4 0 0 1 0 6'/>"},
        {"mute", "<path d='M4 9v6h4l5 4V5L8 9zM16 9l5 6M21 9l-5 6'/>"},
        {"plus", "<path d='M12 5v14M5 12h14'/>"},
        {"copy", "<path d='M9 9h10v11H9zM15 9V4H5v11h4'/>"},
        {"up", "<path d='M6 14l6-6 6 6'/>"},
        {"down", "<path d='M6 10l6 6 6-6'/>"},
        {"screen", "<path d='M3 5h18v11H3zM8 20h8M12 16v4'/>"},
        {"window", "<path d='M3 5h18v14H3zM3 9h18M6 7h.01M8.5 7h.01'/>"},
        {"camera", "<path d='M3 7h12v10H3zM15 11l6-3v8l-6-3'/>"},
        {"picture", "<path d='M3 5h18v14H3zM3 16l5-5 4 4 3-3 6 5'/><circle cx='16' cy='9' r='1.5'/>"},
        {"movie", "<path d='M3 5h18v14H3zM7 5v14M17 5v14M3 9.5h4M3 14.5h4M17 9.5h4M17 14.5h4'/>"},
        {"gear", "<circle cx='12' cy='12' r='3'/><path d='M12 3v3M12 18v3M3 12h3M18 12h3M5.6 5.6l2.1 2.1M16.3 16.3l2.1 2.1M5.6 18.4l2.1-2.1M16.3 7.7l2.1-2.1'/>"},
        {"live", "<circle cx='12' cy='12' r='2.5' fill='%1'/><path d='M7.8 7.8a6 6 0 0 0 0 8.4M16.2 7.8a6 6 0 0 1 0 8.4M5 5a10 10 0 0 0 0 14M19 5a10 10 0 0 1 0 14'/>"},
        {"key", "<path d='M12 4l7 8-7 8-7-8z'/>"},
        {"move3d", "<path d='M12 3v18M3 12h18M12 3l-3 3M12 3l3 3M12 21l-3-3M12 21l3-3M3 12l3-3M3 12l3 3M21 12l-3-3M21 12l-3 3'/>"},
        {"rotate3d", "<path d='M20 12a8 8 0 1 1-3-6.2M17 2v4h-4'/><ellipse cx='12' cy='12' rx='3.5' ry='8'/>"},
        {"path3d", "<path d='M5 18c6 0 1-9 7-9s3 5 7-4'/><circle cx='5' cy='18' r='2'/><circle cx='19' cy='5' r='2'/>"},
        {"camera3d", "<path d='M3 8h11v9H3zM14 11l6-3v9l-6-3M6 8a2.5 2.5 0 1 1 4 0M20.5 4.5a5 5 0 0 0-6-1l.4-2M14.500 3.500l2 .8'/>"},
        {"paint3d", "<path d='M4 5h13v5H4zM17 7h3v6h-8v3M10.5 16h3v5h-3z'/>"},
        {"lock", "<path d='M6 11h12v9H6zM8 11V8a4 4 0 0 1 8 0v3'/>"},
        {"unlock", "<path d='M6 11h12v9H6zM8 11V8a4 4 0 0 1 7.5-2'/>"},
    };
    static QHash<QString, QIcon> cache;
    if (auto it = cache.constFind(name); it != cache.constEnd()) return *it;
    auto draw = [&](const QColor &c) {
        QString body = paths.value(name, "");
        body.replace("%1", c.name());
        const QString svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='" + c.name()
            + "' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round'>" + body + "</svg>";
        QSvgRenderer r(svg.toUtf8());
        QPixmap px(72, 72);
        px.fill(Qt::transparent);
        QPainter p(&px);
        r.render(&p);
        return px;
    };
    QIcon i;
    i.addPixmap(draw(text));
    i.addPixmap(draw(QColor(0x5a, 0x53, 0x75)), QIcon::Disabled);
    return cache[name] = i;
}

} // namespace omc::theme
