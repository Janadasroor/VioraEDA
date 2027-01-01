#include <QPainter>
#include <QSvgRenderer>
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_zoom_area_tool.h"
#include "schematic_view.h"
#include <QGraphicsScene>
#include <QPixmap>

namespace {
QPixmap tintPixmapColor(const QPixmap& src, const QColor& color) {
    QImage img = src.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int r = color.red();
    const int g = color.green();
    const int b = color.blue();
    for (int y = 0; y < img.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int a = qAlpha(line[x]);
            if (a == 0) continue;
            line[x] = qRgba((r * a) / 255, (g * a) / 255, (b * a) / 255, a);
        }
    }
    QPixmap out = QPixmap::fromImage(img);
    out.setDevicePixelRatio(src.devicePixelRatio());
    return out;
}

QCursor makeToolCursor(const QString& iconPath, const QCursor& fallback) {
    constexpr int kLogicalSize = 32;
    constexpr int kDpr = 2;
    QSvgRenderer renderer(iconPath);
    if (renderer.isValid()) {
        QPixmap base(kLogicalSize * kDpr, kLogicalSize * kDpr);
        base.fill(Qt::transparent);
        base.setDevicePixelRatio(static_cast<qreal>(kDpr));
        {
            QPainter p(&base);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setRenderHint(QPainter::SmoothPixmapTransform, true);
            renderer.render(&p, QRectF(2, 2, kLogicalSize - 4, kLogicalSize - 4));
        }

        // High-contrast light glyph with dark outline halo so it reads clearly on Dark and Light canvases
        QPixmap halo = tintPixmapColor(base, QColor(15, 23, 42));
        QPixmap fg   = tintPixmapColor(base, QColor(248, 250, 252));
        QPixmap combined(kLogicalSize * kDpr, kLogicalSize * kDpr);
        combined.fill(Qt::transparent);
        combined.setDevicePixelRatio(static_cast<qreal>(kDpr));
        {
            QPainter p(&combined);
            p.setRenderHint(QPainter::Antialiasing, true);
            static const QPointF offsets[] = {
                {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-0.75, -0.75}, {0.75, -0.75}, {-0.75, 0.75}, {0.75, 0.75}
            };
            for (const QPointF& off : offsets) p.drawPixmap(off, halo);
            p.drawPixmap(QPointF(0, 0), fg);
        }
        return QCursor(combined, kLogicalSize / 2, kLogicalSize / 2);
    }
    return fallback;
}
}

SchematicZoomAreaTool::SchematicZoomAreaTool(QObject* parent)
    : SchematicTool("Zoom Area", parent)
    , m_rubberBand(nullptr) {
    m_zoomInCursor = makeToolCursor(":/icons/view_zoom_in.svg", QCursor(Qt::CrossCursor));
    m_zoomOutCursor = makeToolCursor(":/icons/view_zoom_out.svg", QCursor(Qt::CrossCursor));
}

SchematicZoomAreaTool::~SchematicZoomAreaTool() {
    delete m_rubberBand;
}

void SchematicZoomAreaTool::activate(SchematicView* view) {
    SchematicTool::activate(view);
    if (view) view->setCursor(cursor());
}

void SchematicZoomAreaTool::deactivate() {
    if (m_rubberBand) {
        m_rubberBand->hide();
    }
    if (view()) view()->unsetCursor();
    SchematicTool::deactivate();
}

void SchematicZoomAreaTool::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) return;
    if (!view()) return;

    m_origin = event->pos();
    if (event->button() == Qt::LeftButton && m_defaultMode == ZoomMode::ZoomOut) {
        const QPointF scenePos = view()->mapToScene(event->pos());
        const double scaleFactor = 1.2;
        view()->scale(1.0 / scaleFactor, 1.0 / scaleFactor);
        view()->centerOn(scenePos);
        view()->setCursor(m_zoomOutCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (!m_rubberBand || m_rubberBand->parentWidget() != view()) {
            delete m_rubberBand;
            m_rubberBand = new QRubberBand(QRubberBand::Rectangle, view());
        }
        m_rubberBand->setGeometry(QRect(m_origin, QSize()));
        m_rubberBand->show();
        view()->setCursor(m_zoomInCursor);
    } else if (event->button() == Qt::RightButton) {
        view()->setCursor(m_zoomOutCursor);
    }
    event->accept();
}

void SchematicZoomAreaTool::mouseMoveEvent(QMouseEvent* event) {
    if (m_rubberBand) {
        m_rubberBand->setGeometry(QRect(m_origin, event->pos()).normalized());
        event->accept();
    }
}

void SchematicZoomAreaTool::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) return;

    if (event->button() == Qt::LeftButton && m_defaultMode == ZoomMode::ZoomOut) {
        if (view()) view()->setCursor(m_zoomOutCursor);
        event->accept();
        return;
    }

    const QPoint releasePos = event->pos();
    const int dx = std::abs(releasePos.x() - m_origin.x());
    const int dy = std::abs(releasePos.y() - m_origin.y());

    if (event->button() == Qt::RightButton) {
        // Right click = zoom out at cursor
        const QPointF scenePos = view()->mapToScene(event->pos());
        const double scaleFactor = 1.2;
        view()->scale(1.0 / scaleFactor, 1.0 / scaleFactor);
        view()->centerOn(scenePos);
        if (view()) view()->setCursor(m_zoomInCursor);
        event->accept();
        return;
    }

    if (m_rubberBand) {
        QRect rect = m_rubberBand->geometry();
        m_rubberBand->hide();

        if (rect.width() > 5 && rect.height() > 5) {
            QRectF sceneRect = view()->mapToScene(rect).boundingRect();
            view()->fitInView(sceneRect, Qt::KeepAspectRatio);
        } else {
            const QPointF scenePos = view()->mapToScene(event->pos());
            const double scaleFactor = 1.2;
            view()->scale(scaleFactor, scaleFactor);
            view()->centerOn(scenePos);
        }
        if (view()) view()->setCursor(m_zoomInCursor);
        event->accept();
    }
}

QCursor SchematicZoomAreaTool::cursor() const {
    return (m_defaultMode == ZoomMode::ZoomOut) ? m_zoomOutCursor : m_zoomInCursor;
}
