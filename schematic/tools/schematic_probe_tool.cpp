/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_probe_tool.h"
#include "schematic_view.h"
#include "../editor/schematic_editor.h"
#include "net_manager.h"
#include "../items/schematic_sheet_item.h"
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsSimpleTextItem>
#include <QToolTip>
#include <QPainter>

SchematicProbeTool::SchematicProbeTool(const QString& toolName, ProbeKind kind)
    : SchematicTool(toolName), m_kind(kind) {
}

namespace {
SchematicItem* owningSchematicItem(QGraphicsItem* item) {
    SchematicItem* lastSchematic = nullptr;
    QGraphicsItem* current = item;
    while (current) {
        if (auto* schematic = dynamic_cast<SchematicItem*>(current)) {
            lastSchematic = schematic;
            if (!schematic->isSubItem()) {
                return schematic;
            }
        }
        current = current->parentItem();
    }
    return lastSchematic;
}

bool isProbeableSchematicComponent(SchematicItem* candidate) {
    if (!candidate || candidate->isSubItem()) return false;
    const auto type = candidate->itemType();
    return type != SchematicItem::WireType &&
           type != SchematicItem::LabelType &&
           type != SchematicItem::NetLabelType &&
           type != SchematicItem::JunctionType &&
           type != SchematicItem::BusType &&
           type != SchematicItem::NoConnectType &&
           type != SchematicItem::SpiceDirectiveType &&
           type != SchematicItem::SheetType;
}

SchematicItem* findProbeableComponentAt(SchematicView* view, const QPoint& viewPos, const QPointF& scenePos) {
    if (!view || !view->scene()) return nullptr;

    auto findFromItems = [](const QList<QGraphicsItem*>& items) -> SchematicItem* {
        for (QGraphicsItem* it : items) {
            SchematicItem* candidate = owningSchematicItem(it);
            if (isProbeableSchematicComponent(candidate)) {
                return candidate;
            }
        }
        return nullptr;
    };

    const QRect exactRect(viewPos.x() - 2, viewPos.y() - 2, 5, 5);
    if (SchematicItem* candidate = findFromItems(view->items(exactRect))) {
        return candidate;
    }

    constexpr qreal kBodyHitRadius = 8.0;
    const QRectF sceneRect(scenePos.x() - kBodyHitRadius,
                           scenePos.y() - kBodyHitRadius,
                           kBodyHitRadius * 2.0,
                           kBodyHitRadius * 2.0);
    return findFromItems(view->scene()->items(sceneRect,
                                              Qt::IntersectsItemBoundingRect,
                                              Qt::DescendingOrder,
                                              view->transform()));
}

QString markerKeyFor(const QString& netName, const QString& kindTag) {
    return (kindTag + ":" + netName).toUpper();
}

QString signalNameFor(const QString& netName, const QString& kindTag) {
    if (kindTag == "I") return "I(" + netName + ")";
    if (kindTag == "P") return "P(" + netName + ")";
    if (netName == "0" || netName.toUpper() == "GND") return "0 (GND)";
    return "V(" + netName + ")";
}

QGraphicsItem* findProbeDot(QGraphicsScene* scene, const QString& markerKey) {
    if (!scene) return nullptr;
    for (QGraphicsItem* item : scene->items()) {
        if (item->data(0).toString() == "probe_dot" && item->data(1).toString() == markerKey) {
            return item;
        }
    }
    return nullptr;
}

void removeProbeDot(QGraphicsScene* scene, const QString& markerKey) {
    if (!scene) return;
    if (auto* dot = findProbeDot(scene, markerKey)) {
        scene->removeItem(dot);
        delete dot;
    }
}

void removeAllProbeDots(QGraphicsScene* scene) {
    if (!scene) return;
    QList<QGraphicsItem*> toDelete;
    for (QGraphicsItem* item : scene->items()) {
        if (item->data(0).toString() == "probe_dot") {
            toDelete.append(item);
        }
    }
    for (QGraphicsItem* item : toDelete) {
        scene->removeItem(item);
        delete item;
    }
}

void placeProbeMarker(QGraphicsScene* scene, const QPointF& pos, const QString& netName, const QString& kindTag) {
    if (!scene || netName.isEmpty()) return;
    const QString markerKey = markerKeyFor(netName, kindTag);

    // Toggle: if dot exists, remove it
    if (findProbeDot(scene, markerKey)) {
        removeProbeDot(scene, markerKey);
        return;
    }

    // Precision CAD test-point pin + compact semantic flag badge (V / I / P)
    QColor accent(16, 185, 129); // Emerald for Voltage
    if (kindTag == "I") accent = QColor(245, 158, 11);      // Amber for Current
    else if (kindTag == "P") accent = QColor(168, 85, 247); // Violet for Power

    // Outer translucent target halo anchored on the wire
    auto* halo = new QGraphicsEllipseItem(-7.5, -7.5, 15, 15);
    QColor haloFill = accent;
    haloFill.setAlpha(48);
    halo->setBrush(haloFill);
    halo->setPen(QPen(accent, 1.2));
    halo->setZValue(1199);
    halo->setPos(pos);
    halo->setData(0, "probe_dot");
    halo->setData(1, markerKey);
    halo->setAcceptedMouseButtons(Qt::NoButton);

    // Crisp center contact core
    auto* core = new QGraphicsEllipseItem(-2.6, -2.6, 5.2, 5.2, halo);
    core->setBrush(Qt::white);
    core->setPen(QPen(accent.darker(120), 1.0));

    // Short angled pin stem to flag pill
    auto* stem = new QGraphicsLineItem(3.5, -3.5, 10.5, -10.5, halo);
    stem->setPen(QPen(accent, 1.5, Qt::SolidLine, Qt::RoundCap));

    // Compact rounded badge pill (V / I / P)
    QPainterPath pillPath;
    pillPath.addRoundedRect(QRectF(9.5, -22.5, 17.0, 13.5), 4.0, 4.0);
    auto* pill = new QGraphicsPathItem(pillPath, halo);
    pill->setBrush(QColor(15, 23, 42, 230));
    pill->setPen(QPen(accent, 1.2));

    auto* badgeTxt = new QGraphicsSimpleTextItem(kindTag, pill);
    QFont bf("Inter", 7, QFont::Bold);
    badgeTxt->setFont(bf);
    badgeTxt->setBrush(Qt::white);
    const QRectF tb = badgeTxt->boundingRect();
    badgeTxt->setPos(9.5 + (17.0 - tb.width()) * 0.5, -22.5 + (13.5 - tb.height()) * 0.5 - 0.5);

    scene->addItem(halo);
}

} // namespace

QString SchematicProbeTool::tooltip() const {
    switch (m_kind) {
    case ProbeKind::DifferentialVoltage:
        return "Interactive Differential Voltage Probe (Click two nets)";
    case ProbeKind::Current:
        return "Interactive Current Probe (Click net/pin)";
    case ProbeKind::Power:
        return "Interactive Power Probe (Click net/pin)";
    case ProbeKind::Voltage:
    default:
        return "Interactive Voltage Probe (Click net/pin)";
    }
}

#include <QSvgRenderer>
#include <cmath>

SchematicProbeTool::ProbeCursorArt SchematicProbeTool::createProbeCursorArt(ProbeKind kind) {
    constexpr int kDrawSize = 54;   // Ergonomic bench-grade logical cursor size (2x HiDPI)
    constexpr int kPadding = 2;
    constexpr int kLogicalSize = kDrawSize + (kPadding * 2);
    constexpr int kDpr = 2;         // 2x HiDPI crisp rasterization

    QString iconPath = ":/icons/p-v-probe.svg";
    QPointF normHotspot(5.0 / 48.0, 43.0 / 48.0); // Exact needle tip
    if (kind == ProbeKind::DifferentialVoltage) {
        iconPath = ":/icons/n-v-probe.svg";
    } else if (kind == ProbeKind::Current) {
        iconPath = ":/icons/cursor_current_probe.svg";
        normHotspot = QPointF(10.0 / 48.0, 38.0 / 48.0); // Hall-effect clamp jaw aperture
    } else if (kind == ProbeKind::Power) {
        iconPath = ":/icons/cursor_power_probe.svg";
    }

    const QPoint hotspot(
        static_cast<int>(std::lround(kPadding + normHotspot.x() * kDrawSize)),
        static_cast<int>(std::lround(kPadding + normHotspot.y() * kDrawSize)));

    QPixmap pixmap(kLogicalSize * kDpr, kLogicalSize * kDpr);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(static_cast<qreal>(kDpr));

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QSvgRenderer renderer(iconPath);
    if (renderer.isValid()) {
        renderer.render(&painter, QRectF(kPadding, kPadding, kDrawSize, kDrawSize));
    }
    return {pixmap, hotspot};
}

QCursor SchematicProbeTool::createProbeCursor(ProbeKind kind) {
    const ProbeCursorArt art = createProbeCursorArt(kind);
    return QCursor(art.pixmap, art.hotspot.x(), art.hotspot.y());
}

QCursor SchematicProbeTool::cursor() const {
    return QCursor(Qt::BlankCursor);
}


void SchematicProbeTool::mousePressEvent(QMouseEvent* event) {
    if (!view()) return;

    QPointF scenePos = view()->mapToScene(event->pos());
    
    // Get the editor to access net manager
    SchematicEditor* editor = qobject_cast<SchematicEditor*>(view()->window());
    if (!editor) return;

    NetManager* netMgr = editor->netManager();
    if (!netMgr) return;

    QString netName = netMgr->findNetAtPoint(scenePos);

    // Hierarchical sheet pin probing: if the netManager returned a local name
    // (e.g. "Net1"), check whether that net connects to a sheet pin and remap it
    // to the flattened SPICE name (e.g. "NEWSHEET_OUT").
    if (!netName.isEmpty()) {
        const auto allItems = view()->scene()->items();
        for (QGraphicsItem* it : allItems) {
            auto* sheet = dynamic_cast<SchematicSheetItem*>(it);
            if (!sheet) continue;
            const QList<QPointF> cps = sheet->connectionPoints();
            const QList<SheetPinItem*> pins = sheet->getPins();
            for (int pi = 0; pi < pins.size() && pi < cps.size(); ++pi) {
                QPointF pinScene = sheet->mapToScene(cps.at(pi));
                QString pinNet = netMgr->findNetAtPoint(pinScene).trimmed();
                if (pinNet.compare(netName, Qt::CaseInsensitive) == 0) {
                    netName = sheet->sheetName().toUpper() + "_" + pins.at(pi)->name().toUpper();
                    break;
                }
            }
            if (netName.contains('_')) break;
        }
    }

    if (event->button() == Qt::LeftButton) {
        const bool powerModHeld = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
        const bool wantComponentPower = (m_kind == ProbeKind::Power) || powerModHeld;
        const bool wantComponentCurrent = (m_kind == ProbeKind::Current) && !powerModHeld;

        if (wantComponentPower || wantComponentCurrent) {
            if (SchematicItem* compItem = findProbeableComponentAt(view(), event->pos(), scenePos)) {
                const QString ref = compItem->reference().trimmed();
                if (!ref.isEmpty()) {
                    const QString kindTag = wantComponentPower ? "P" : "I";
                    Q_EMIT signalProbed(signalNameFor(ref, kindTag));
                    event->accept();
                    return;
                }
            }
        }

        if (!netName.isEmpty()) {
            if (m_kind == ProbeKind::Voltage) {
                // Potential start of differential probe
                m_isDragging = true;
                m_startNetName = netName;
                // We don't place a marker yet, wait for release to decide if single or diff
            } else {
                // Current/Power probe fallback on net
                QString kindTag = (m_kind == ProbeKind::Current) ? "I" : "P";
                const QString signalName = signalNameFor(netName, kindTag);

                Q_EMIT signalProbed(signalName);
                placeProbeMarker(view()->scene(), scenePos, netName, kindTag);
            }
            event->accept();
        }
    }
}

void SchematicProbeTool::mouseMoveEvent(QMouseEvent* event) {
    if (m_isDragging && m_kind == ProbeKind::Voltage && view()) {
        QPointF scenePos = view()->mapToScene(event->pos());
        SchematicEditor* editor = qobject_cast<SchematicEditor*>(view()->window());
        if (editor && editor->netManager()) {
            QString netName = editor->netManager()->findNetAtPoint(scenePos);
            
            // If over a different net, show the differential-voltage probe cursor.
            if (!netName.isEmpty() && netName != m_startNetName) {
                view()->setProbeCursorOverlay(ProbeKind::DifferentialVoltage, scenePos);
            } else {
                view()->setProbeCursorOverlay(ProbeKind::Voltage, scenePos);
            }
        }
        event->accept();
        return;
    }

    if (view()) {
        QPointF scenePos = view()->mapToScene(event->pos());
        view()->setProbeCursorOverlay(m_kind, scenePos);
        event->accept();
        return;
    }
}

void SchematicProbeTool::mouseReleaseEvent(QMouseEvent* event) {
    if (m_isDragging && m_kind == ProbeKind::Voltage && view()) {
        m_isDragging = false;
        QPointF scenePos = view()->mapToScene(event->pos());
        SchematicEditor* editor = qobject_cast<SchematicEditor*>(view()->window());
        
        if (editor && editor->netManager()) {
            QString endNetName = editor->netManager()->findNetAtPoint(scenePos);
            
            if (!endNetName.isEmpty() && endNetName != m_startNetName) {
                // Differential Probe
                Q_EMIT signalDifferentialProbed(m_startNetName, endNetName);
                QToolTip::showText(event->globalPosition().toPoint(), 
                                 QString("Differential Probe: V(%1, %2)").arg(m_startNetName, endNetName), view());
            } else {
                // Single point Voltage Probe (treat as if it was a single click)
                const QString signalName = signalNameFor(m_startNetName, "V");

                Q_EMIT signalProbed(signalName);
                placeProbeMarker(view()->scene(), scenePos, m_startNetName, "V");
            }
        }
        
        // Keep probe cursor visible after release
        if (view()) {
            view()->setProbeCursorOverlay(m_kind, scenePos);
        }
        event->accept();
    }
}
