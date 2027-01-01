/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_view.h"
#include "config_manager.h"
#include "schematic_tool_registry.h"
#include "schematic_editor.h"
#include "../tools/schematic_component_tool.h"
#include "theme_manager.h"
#include "schematic_item.h"
#include "../items/generic_component_item.h"
#include "../items/avr_microcontroller_item.h"
#include "../items/schematic_sheet_item.h"
#include "schematic_commands.h"
#include "../../symbols/items/symbol_primitive_item.h"
#include "../dialogs/voltage_source_waveform_dialog.h"
#include "../dialogs/spice_directive_dialog.h"
#include "../dialogs/current_source_waveform_dialog.h"
#include "../dialogs/batch_edit_dialog.h"
#include "../dialogs/cccs_properties_dialog.h"
#include "../dialogs/ccvs_properties_dialog.h"
#include "../dialogs/transmission_line_properties_dialog.h"
#include "../dialogs/bjt_properties_dialog.h"
#include "../dialogs/jfet_properties_dialog.h"
#include "../dialogs/mos_properties_dialog.h"
#include "../dialogs/mesfet_properties_dialog.h"
#include "../items/voltage_source_item.h"
#include "../items/current_source_item.h"
#include "../items/schematic_spice_directive_item.h"
#include "../tools/schematic_probe_tool.h"
#include "../items/wire_item.h"
#include "../analysis/net_manager.h"
#include "../ui/smart_probe_overlay.h"
#include "../ui/smart_probe_engine.h"
#include "../../simulator/core/sim_results.h"
#include <QPainter>
#include <QWheelEvent>
#include <QDebug>
#include <QGraphicsItem>
#include "schematic_page_item.h"
#include "../items/schematic_item_selection_utils.h"
#include <QMenu>
#include <QAction>
#include <QWidgetAction>
#include <QLineEdit>
#include <QLabel>
#include <QHBoxLayout>
#include <QApplication>
#include <QLineF>
#include <QMessageBox>
#include <QDesktopServices>
#include <QUrl>
#include <QKeySequence>
#include "net_manager.h"
#include <QTimer>
#include <QApplication>
#include <QGraphicsPixmapItem>
#include <QGraphicsEllipseItem>
#include <QJsonObject>

#include "../analysis/schematic_erc.h"
#include <QGraphicsEllipseItem>
#include <QToolTip>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include "../items/schematic_hint_item.h"

namespace {
SchematicItem* owningSchematicItem(QGraphicsItem* item) {
    QGraphicsItem* current = item;
    SchematicItem* lastSchematic = nullptr;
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
    if (candidate->isInteractive()) return false;

    const QString typeName = candidate->itemTypeName();
    if (typeName == "TuningSlider" || typeName.endsWith("Instrument")) {
        return false;
    }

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

    // Symbol interiors are often hollow, so shape hits can miss even when the cursor is visibly over the body.
    // We use a generous radius to ensure interactive components like switches are caught before 
    // the probe tool's net-detection logic (which uses its own radius) can intercept the click.
    constexpr qreal kBodyHitRadius = 15.0;
    const QRectF sceneRect(scenePos.x() - kBodyHitRadius,
                           scenePos.y() - kBodyHitRadius,
                           kBodyHitRadius * 2.0,
                           kBodyHitRadius * 2.0);
    return findFromItems(view->scene()->items(sceneRect,
                                              Qt::IntersectsItemBoundingRect,
                                              Qt::DescendingOrder,
                                              view->transform()));
}

// Interactive controls (switches, …) use the same generous hit logic as
// probing, but match isInteractive() instead. This MUST stay separate from
// findProbeableComponentAt: that one excludes interactive components (so
// hover/body probing skips them), which makes it unusable for click routing
// — using it there silently drops every switch click into the probe flow.
SchematicItem* findInteractiveComponentAt(SchematicView* view, const QPoint& viewPos, const QPointF& scenePos) {
    if (!view || !view->scene()) return nullptr;

    auto findFromItems = [](const QList<QGraphicsItem*>& items) -> SchematicItem* {
        for (QGraphicsItem* it : items) {
            SchematicItem* candidate = owningSchematicItem(it);
            if (candidate && !candidate->isSubItem() && candidate->isInteractive()) {
                return candidate;
            }
        }
        return nullptr;
    };

    const QRect exactRect(viewPos.x() - 2, viewPos.y() - 2, 5, 5);
    if (SchematicItem* candidate = findFromItems(view->items(exactRect))) {
        return candidate;
    }

    // Symbol interiors are often hollow, so shape hits can miss even when the
    // cursor is visibly over the body.
    constexpr qreal kBodyHitRadius = 15.0;
    const QRectF sceneRect(scenePos.x() - kBodyHitRadius,
                           scenePos.y() - kBodyHitRadius,
                           kBodyHitRadius * 2.0,
                           kBodyHitRadius * 2.0);
    return findFromItems(view->scene()->items(sceneRect,
                                              Qt::IntersectsItemBoundingRect,
                                              Qt::DescendingOrder,
                                              view->transform()));
}

QString findNearbyProbeNet(SchematicView* view, NetManager* netManager, const QPoint& viewPos, const QPointF& scenePos) {
    if (!view || !netManager) return {};

    auto resolveFromItems = [&](const QList<QGraphicsItem*>& items) -> QString {
        for (QGraphicsItem* it : items) {
            SchematicItem* candidate = owningSchematicItem(it);
            if (!candidate) continue;

            const auto type = candidate->itemType();
            if (type == SchematicItem::WireType) {
                if (auto* wire = dynamic_cast<WireItem*>(candidate)) {
                    QString net = wire->pinNet(0).trimmed();
                    if (!net.isEmpty()) return net;
                    net = wire->pinNet(1).trimmed();
                    if (!net.isEmpty()) return net;
                }
            }

            if (type == SchematicItem::SheetType) {
                if (auto* sheet = dynamic_cast<SchematicSheetItem*>(candidate)) {
                    const QList<QPointF> cps = sheet->connectionPoints();
                    const QList<SheetPinItem*> pins = sheet->getPins();
                    for (int pi = 0; pi < pins.size() && pi < cps.size(); ++pi) {
                        QPointF pinScene = sheet->mapToScene(cps.at(pi));
                        if (QLineF(scenePos, pinScene).length() < 16.0) {
                            return sheet->sheetName().toUpper() + "_" + pins.at(pi)->name().toUpper();
                        }
                    }
                }
                continue;
            }

            if (type != SchematicItem::WireType &&
                type != SchematicItem::LabelType &&
                type != SchematicItem::NetLabelType) {
                continue;
            }

            const QList<QPointF> pins = candidate->connectionPoints();
            for (int i = 0; i < pins.size(); ++i) {
                const QPointF pinScene = candidate->mapToScene(pins.at(i));
                QString net = netManager->findNetAtPoint(pinScene).trimmed();
                if (net.isEmpty()) {
                    net = candidate->pinNet(i).trimmed();
                }
                if (!net.isEmpty()) return net;
            }
        }
        return {};
    };

    QString net = netManager->findNetAtPoint(scenePos).trimmed();

    // Hierarchical sheet pin detection: after finding the local net name
    // (e.g. "Net1") from the netManager, check if that net is connected to
    // a sheet pin.  If so, use the flattened SPICE name (e.g. "NEWSHEET_OUT")
    // so the probe matches the simulation vector.
    if (!net.isEmpty()) {
        const auto allItems = view->scene()->items();
        for (QGraphicsItem* it : allItems) {
            auto* sheet = dynamic_cast<SchematicSheetItem*>(it);
            if (!sheet) continue;
            const QList<QPointF> cps = sheet->connectionPoints();
            const QList<SheetPinItem*> pins = sheet->getPins();
            for (int pi = 0; pi < pins.size() && pi < cps.size(); ++pi) {
                QPointF pinScene = sheet->mapToScene(cps.at(pi));
                QString pinNet = netManager->findNetAtPoint(pinScene).trimmed();
                if (pinNet.compare(net, Qt::CaseInsensitive) == 0) {
                    return sheet->sheetName().toUpper() + "_" + pins.at(pi)->name().toUpper();
                }
            }
        }
    }
    if (!net.isEmpty()) return net;

    const QRect exactRect(viewPos.x() - 3, viewPos.y() - 3, 7, 7);
    net = resolveFromItems(view->items(exactRect));
    if (!net.isEmpty()) return net;

    constexpr qreal kWireHitRadius = 10.0;
    const QRectF sceneRect(scenePos.x() - kWireHitRadius,
                           scenePos.y() - kWireHitRadius,
                           kWireHitRadius * 2.0,
                           kWireHitRadius * 2.0);
    net = resolveFromItems(view->scene()->items(sceneRect,
                                                Qt::IntersectsItemBoundingRect,
                                                Qt::DescendingOrder,
                                                view->transform()));
    return net;
}

QString findNearbyComponentPinNet(SchematicItem* component, NetManager* netManager, const QPointF& scenePos) {
    if (!component || !netManager) return {};

    constexpr qreal kPinCaptureRadius = 16.0;
    const QList<QPointF> pins = component->connectionPoints();
    qreal bestDistance = kPinCaptureRadius;
    QString bestNet;

    for (int i = 0; i < pins.size(); ++i) {
        const QPointF pinScene = component->mapToScene(pins.at(i));
        const qreal distance = QLineF(scenePos, pinScene).length();
        if (distance > bestDistance) continue;

        QString net = netManager->findNetAtPoint(pinScene).trimmed();
        if (net.isEmpty()) {
            net = component->pinNet(i).trimmed();
        }
        if (net.isEmpty()) continue;

        bestDistance = distance;
        bestNet = net;
    }

    return bestNet;
}
}

SchematicView::SchematicView(QWidget *parent)
    : QGraphicsView(parent),
    m_isPanning(false),
    m_zoomFactor(1.0),
    m_gridSize(10.0),
    m_gridStyle(Lines),
    m_snapToGrid(true),
    m_snapToPin(true),
    m_showCrosshair(true),
    m_cursorScenePos(0, 0) {
    setLastSimResults(nullptr);
    clearSimulationResults();
    m_simNodeVoltages.clear();
    setRenderHint(QPainter::Antialiasing);
    
    m_autoScrollTimer = new QTimer(this);
    connect(m_autoScrollTimer, &QTimer::timeout, this, &SchematicView::handleAutoScroll);
    m_autoScrollDelta = QPoint(0, 0);
    m_probeLongPressTimer = new QTimer(this);
    m_probeLongPressTimer->setSingleShot(true);
    connect(m_probeLongPressTimer, &QTimer::timeout, this, &SchematicView::handleProbeLongPress);

    setDragMode(QGraphicsView::NoDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorUnderMouse);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setOptimizationFlags(QGraphicsView::DontSavePainterState);
    
    // Enable NoIndex optimization for very large scenes
    if (scene()) scene()->setItemIndexMethod(QGraphicsScene::NoIndex);

    // Enable scroll bars for navigating large schematics
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    // Apply professional dark scrollbar styling
    setStyleSheet(
        "QScrollBar:vertical {"
        "    background: #1e1e1e;"
        "    width: 12px;"
        "    margin: 0px;"
        "}"
        "QScrollBar::handle:vertical {"
        "    background: #3c3c3c;"
        "    min-height: 20px;"
        "    border-radius: 6px;"
        "    margin: 2px;"
        "}"
        "QScrollBar::handle:vertical:hover {"
        "    background: #4c4c4c;"
        "}"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {"
        "    height: 0px;"
        "}"
        "QScrollBar:horizontal {"
        "    background: #1e1e1e;"
        "    height: 12px;"
        "    margin: 0px;"
        "}"
        "QScrollBar::handle:horizontal {"
        "    background: #3c3c3c;"
        "    min-width: 20px;"
        "    border-radius: 6px;"
        "    margin: 2px;"
        "}"
        "QScrollBar::handle:horizontal:hover {"
        "    background: #4c4c4c;"
        "}"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {"
        "    width: 0px;"
        "}"
    );

    // Set default tool to Select
    setCurrentTool("Select");

    // Initialize Smart Probe UI
    m_smartProbeOverlay = new SmartProbeOverlay(viewport());
}

SchematicView::~SchematicView() {
    if (m_currentTool) {
        m_currentTool->deactivate();
    }
    delete m_smartProbeOverlay;
}

void SchematicView::setCurrentTool(const QString& toolName) {
    auto& registry = SchematicToolRegistry::instance();
    SchematicTool* tool = registry.createTool(toolName);

    if (tool) {
        setCurrentTool(tool);
        Q_EMIT toolChanged(toolName);
    } else {
        // Check if toolName matches an MCU name — activate AVR tool with MCU pre-selected
        const auto& mcuDb = AvrMicrocontrollerItem::mcuDatabase();
        if (mcuDb.contains(toolName)) {
            m_pendingAvrMcu = toolName;
            auto* tool = registry.createTool("AvrMicrocontroller");
            if (tool) {
                setCurrentTool(tool);
                Q_EMIT toolChanged("AvrMicrocontroller");
            }
        } else {
            qWarning() << "Failed to create schematic tool:" << toolName;
        }
    }
}

void SchematicView::setCurrentTool(SchematicTool* tool) {
    if (m_currentTool) {
        m_currentTool->deactivate();
        clearHoverHighlights(); // Safety: don't hold pointers to potentially deleted preview items
    }

    m_currentTool = tool;

    if (m_probeCursorVisible) {
        clearProbeCursorOverlay();
    }
    if (m_probeStartMarker) {
        clearProbeStartMarker();
        m_probeStartNet.clear();
    }
    if (m_probeLongPressTimer) m_probeLongPressTimer->stop();
    m_probePendingNet.clear();
    m_probeReleaseCompletesDifferential = false;

    // Clear any cursor override left by previous tool (view + viewport can differ).
    unsetCursor();
    viewport()->unsetCursor();

    if (m_currentTool) {
        m_currentTool->activate(this);
        setCursor(m_currentTool->cursor());
        viewport()->setCursor(m_currentTool->cursor());
    } else {
        setCursor(Qt::ArrowCursor);
        viewport()->setCursor(Qt::ArrowCursor);
    }

    // Auto-toggle crosshair for wire mode
    if (m_crosshairAutoWire) {
        setShowCrosshair(m_currentTool && m_currentTool->name() == "Wire");
    }

}

QStringList SchematicView::availableTools() const {
    return SchematicToolRegistry::instance().registeredTools();
}

void SchematicView::setGridSize(double size) {
    if (size <= 0.0) return;
    if (qFuzzyCompare(m_gridSize, size)) return;
    m_gridSize = size;
    resetCachedContent();
    viewport()->update();
}

void SchematicView::setGridStyle(GridStyle style) {
    if (m_gridStyle == style) return;
    m_gridStyle = style;
    resetCachedContent();
    viewport()->update();
}

void SchematicView::setShowCrosshair(bool enabled) {
    if (m_showCrosshair == enabled) return;
    m_showCrosshair = enabled;
    if (enabled) {
        // crosshair drawn in drawForeground — cursor left as-is
    } else if (m_currentTool) {
        viewport()->setCursor(m_currentTool->cursor());
    } else {
        viewport()->setCursor(Qt::ArrowCursor);
    }
    viewport()->update();
    Q_EMIT crosshairChanged(enabled);
}

void SchematicView::setCrosshairAutoWire(bool on) {
    m_crosshairAutoWire = on;
    // When re-enabling auto mode, immediately apply current tool rule
    if (on && m_currentTool) {
        setShowCrosshair(m_currentTool->name() == "Wire");
    }
}

QPointF SchematicView::snapToGrid(QPointF pos) {
    if (!m_snapToGrid) return pos;
    double x = std::round(pos.x() / m_gridSize) * m_gridSize;
    double y = std::round(pos.y() / m_gridSize) * m_gridSize;
    return QPointF(x, y);
}

SchematicView::SnapResult SchematicView::snapToPin(QPointF scenePos, qreal radius, QGraphicsItem* excludeItem) const {
    SnapResult result;
    result.point = scenePos;
    result.type = GridSnap;

    if (!m_snapToPin || !scene()) return result;

    const qreal radiusSq = radius * radius;
    qreal closestDistSq = radiusSq;

    QRectF searchRect(scenePos.x() - radius, scenePos.y() - radius, radius * 2.0, radius * 2.0);
    const QList<QGraphicsItem*> items = scene()->items(searchRect, Qt::IntersectsItemBoundingRect);

    for (QGraphicsItem* gItem : items) {
        if (!gItem || !gItem->isVisible() || gItem == excludeItem) continue;

        SchematicItem* sItem = dynamic_cast<SchematicItem*>(gItem);
        if (!sItem || sItem->itemType() == SchematicItem::WireType) continue;

        const QList<QPointF> pins = sItem->connectionPoints();
        if (pins.isEmpty()) continue;

        const QTransform tx = sItem->sceneTransform();
        const bool translateOnly = tx.type() <= QTransform::TxTranslate;
        const QPointF offset(tx.dx(), tx.dy());

        for (int i = 0; i < pins.size(); ++i) {
            const QPointF pinScene = translateOnly ? (pins[i] + offset) : tx.map(pins[i]);
            const qreal dx = scenePos.x() - pinScene.x();
            const qreal dy = scenePos.y() - pinScene.y();
            const qreal distSq = dx * dx + dy * dy;

            if (distSq < closestDistSq) {
                closestDistSq = distSq;
                result.point = pinScene;
                result.type = PinSnap;
                result.item = sItem;
                result.pinIndex = i;
            }
        }
    }

    return result;
}

SchematicView::SnapResult SchematicView::snapToGridOrPin(QPointF scenePos, qreal pinRadius, QGraphicsItem* excludeItem) {
    // Try pin snap first — it has highest priority
    SnapResult pinResult = snapToPin(scenePos, pinRadius, excludeItem);
    if (pinResult.type == PinSnap) {
        return pinResult;
    }

    // Fall back to grid snap
    SnapResult gridResult;
    gridResult.point = snapToGrid(scenePos);
    gridResult.type = GridSnap;
    return gridResult;
}

void SchematicView::wheelEvent(QWheelEvent *event) {
    if (event->modifiers() & Qt::ControlModifier) {
        // Zooming logic (Ctrl + Wheel)
        const double scaleFactor = 1.15;
        if (event->angleDelta().y() > 0) {
            scale(scaleFactor, scaleFactor);
            m_zoomFactor *= scaleFactor;
        } else {
            scale(1.0 / scaleFactor, 1.0 / scaleFactor);
            m_zoomFactor /= scaleFactor;
        }
        event->accept();
    } else if (event->modifiers() & Qt::ShiftModifier) {
        // Horizontal Scrolling (Shift + Wheel)
        int delta = event->angleDelta().y();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
        event->accept();
    } else {
        // Vertical Scrolling (Normal Wheel)
        int delta = event->angleDelta().y();
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta);
        event->accept();
    }
    Q_EMIT transformationChanged();
}

void SchematicView::mousePressEvent(QMouseEvent *event) {
    setFocus();
    if (m_currentTool) m_currentTool->ensureView(this);

    if (m_spacePressed && event->button() == Qt::LeftButton) {
        QGraphicsView::mousePressEvent(event);
        event->accept();
        return;
    }

    // Manual panning for Middle/Right button still uses m_isPanning
    if (event->button() == Qt::MiddleButton) {
        m_isPanning = true;
        m_lastPanPoint = event->globalPosition().toPoint();
        m_panStartPos = event->pos(); // Track start to differentiate from menu click
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    if (event->button() == Qt::RightButton) {
        // 1. Let active non-select tool consume right-click first (e.g., finish wire).
        if (m_currentTool && m_currentTool->name() != "Select") {
            m_currentTool->mousePressEvent(event);
            if (event->isAccepted()) {
                return;
            }
            setCurrentTool("Select");
            event->accept();
            return;
        }

        // 2. Identify the selectable SchematicItem under the mouse.
        QGraphicsItem* item = itemAt(event->pos());
        SchematicItem* sItem = nullptr;
        QGraphicsItem* curr = item;
        while (curr) {
            if (auto* candidate = dynamic_cast<SchematicItem*>(curr)) {
                if (candidate->flags() & QGraphicsItem::ItemIsSelectable) {
                    sItem = candidate;
                }
            }
            curr = curr->parentItem();
        }

        // Apply selection filter
        if (sItem) {
            if (m_selectionFilter == SelectComponents && sItem->itemType() == SchematicItem::WireType) sItem = nullptr;
            else if (m_selectionFilter == SelectWires && sItem->itemType() != SchematicItem::WireType) sItem = nullptr;
        }

        // 3. Interaction logic
        if (sItem) {
            // Right-click on item: Select it and prepare for context menu.
            // We do NOT start panning here to avoid "stuck" movement during menu interaction.
            if (!sItem->isSelected()) {
                if (!(event->modifiers() & Qt::ControlModifier))
                    scene()->clearSelection();
                sItem->setSelected(true);
            }
            m_panStartPos = event->pos();
            // We don't set m_isPanning = true yet; let the user drag a bit before panning if started on item?
            // Actually, best EDA practice: Right-drag UNCONDITIONALLY pans if started on background,
            // but if started on item, it usually waits for a threshold or just lets menu handle it.
            // For now, let's allow panning if the tool doesn't consume it.
        }

        // Start panning state
        m_isPanning = true;
        m_lastPanPoint = event->globalPosition().toPoint();
        m_panStartPos = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    m_probeClickActive = false;

    if (event->button() == Qt::LeftButton && (!m_currentTool || m_currentTool->name() == "Select")) {
        QPointF scenePos = mapToScene(event->pos());
        
        // Do not intercept clicks for interactive components! Let them handle their own interaction.
        // NOTE: must use findInteractiveComponentAt here — findProbeableComponentAt
        // excludes interactive components, so it can never return the switch.
        SchematicItem* interactiveComp = findInteractiveComponentAt(this, event->pos(), scenePos);
        if (interactiveComp) {
            interactiveComp->onInteractivePress(scenePos);
            interactiveComp->onInteractiveClick(scenePos);
            event->accept();
            return;
        }

        // --- Interactive Probing ---
        bool toolIsInstrument = m_currentTool && (m_currentTool->name().contains("meter", Qt::CaseInsensitive) || m_currentTool->name().contains("probe", Qt::CaseInsensitive));
        if (!toolIsInstrument && (m_simulationRunning || m_probingEnabled)) {
            m_probeClickActive = true;

            // Alt+Click (Legacy SPICE Standard) or Shift+Click on a component body probes instantaneous power P(ref)
            // directly, taking priority over nearby wire/pin net detection.
            const bool powerHeldEarly = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
            if (powerHeldEarly) {
                SchematicItem* powerComp = findProbeableComponentAt(this, event->pos(), scenePos);
                if (powerComp) {
                    const QString ref = powerComp->reference().trimmed();
                    if (!ref.isEmpty()) {
                        Q_EMIT netProbed(QString("P(%1)").arg(ref));
                        setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Power, scenePos);
                        event->accept();
                        return;
                    }
                }
            }

            // Detect wire/label under cursor
            bool isWireOrLabel = false;
            QString probedNet;
            
            QRect searchRect(event->pos().x() - 2, event->pos().y() - 2, 5, 5);
            QList<QGraphicsItem*> foundItems = items(searchRect);
            for (QGraphicsItem* it : foundItems) {
                SchematicItem* candidate = nullptr;
                QGraphicsItem* curr = it;
                while (curr) {
                    if (auto* s = dynamic_cast<SchematicItem*>(curr)) { candidate = s; break; }
                    curr = curr->parentItem();
                }
                if (candidate && (candidate->itemType() == SchematicItem::WireType || 
                                  candidate->itemType() == SchematicItem::LabelType ||
                                  candidate->itemType() == SchematicItem::NetLabelType)) {
                    isWireOrLabel = true;
                    break;
                }
            }
            if (m_netManager) {
                probedNet = findNearbyProbeNet(this, m_netManager, event->pos(), scenePos);
                if (!probedNet.isEmpty()) isWireOrLabel = true;
                if (probedNet.isEmpty() && isWireOrLabel) {
                    m_netManager->updateNets(scene());
                    probedNet = findNearbyProbeNet(this, m_netManager, event->pos(), scenePos);
                }
            }
            
            if (isWireOrLabel && !probedNet.isEmpty()) {
                bool ctrlHeld = event->modifiers() & Qt::ControlModifier;
                
                if (!m_probeStartNet.isEmpty()) {
                    // --- Second click: complete differential probe ---
                    if (probedNet != m_probeStartNet) {
                        // Different net: differential V(net1, net2)
                        Q_EMIT netProbed(QString("V(%1,%2)").arg(m_probeStartNet, probedNet));
                    } else {
                        // Same net: single probe
                        Q_EMIT netProbed(QString("V(%1)").arg(probedNet));
                    }
                    m_probeStartNet.clear();
                    clearProbeStartMarker();
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                } else if (ctrlHeld) {
                    // --- First click with Ctrl: arm differential probe ---
                    m_probeStartNet = probedNet;
                    m_probeStartPos = scenePos;
                    m_probeReleaseCompletesDifferential = false;
                    showProbeStartMarker(scenePos);
                    // Switch to the differential-voltage probe to signal "waiting for second net"
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::DifferentialVoltage, scenePos);
                } else {
                    // --- Potential single probe; long-press upgrades to differential probe ---
                    m_probePendingNet = probedNet;
                    m_probePendingPos = scenePos;
                    if (m_probeLongPressTimer) m_probeLongPressTimer->start(300);
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                }
                event->accept();
                return;
            } else {
                // Not over a wire/label, check for component body.
                // Interactive controls first: findProbeableComponentAt excludes
                // them, so it can never return the switch — check separately
                // before falling through to body probing.
                SchematicItem* compItem = findInteractiveComponentAt(this, event->pos(), scenePos);
                if (compItem) {
                    compItem->onInteractivePress(scenePos);
                    compItem->onInteractiveClick(scenePos);
                    event->accept();
                    return;
                }
                compItem = findProbeableComponentAt(this, event->pos(), scenePos);

                const bool powerHeld = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
                const bool ctrlHeld = event->modifiers() & Qt::ControlModifier;

                // Try voltage probe first (but not when Shift held = power probe intent)
                QString bodyNet;
                if (!powerHeld && m_netManager) {
                    bodyNet = findNearbyProbeNet(this, m_netManager, event->pos(), scenePos);
                    if (bodyNet.isEmpty() && compItem) {
                        bodyNet = findNearbyComponentPinNet(compItem, m_netManager, scenePos);
                    }
                    // If nets are stale, refresh once on-demand and retry the same nearby-net lookup.
                    if (bodyNet.isEmpty() && compItem) {
                        m_netManager->updateNets(scene());
                        bodyNet = findNearbyProbeNet(this, m_netManager, event->pos(), scenePos);
                        if (bodyNet.isEmpty()) {
                            bodyNet = findNearbyComponentPinNet(compItem, m_netManager, scenePos);
                        }
                    }
                }

                if (!bodyNet.isEmpty()) {
                    // Voltage probe on net at/under component body
                    if (!m_probeStartNet.isEmpty()) {
                        if (bodyNet != m_probeStartNet) {
                            Q_EMIT netProbed(QString("V(%1,%2)").arg(m_probeStartNet, bodyNet));
                        } else {
                            Q_EMIT netProbed(QString("V(%1)").arg(bodyNet));
                        }
                        m_probeStartNet.clear();
                        clearProbeStartMarker();
                    } else if (ctrlHeld) {
                        m_probeStartNet = bodyNet;
                        m_probeStartPos = scenePos;
                        m_probeReleaseCompletesDifferential = false;
                        showProbeStartMarker(scenePos);
                        setProbeCursorOverlay(SchematicProbeTool::ProbeKind::DifferentialVoltage, scenePos);
                        event->accept();
                        return;
                    } else {
                        m_probePendingNet = bodyNet;
                        m_probePendingPos = scenePos;
                        if (m_probeLongPressTimer) m_probeLongPressTimer->start(300);
                    }
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                    event->accept();
                    return;
                }

                // Fallback: current/power probe on the component itself
                if (compItem) {
                    QString ref = compItem->reference();
                    if (!ref.isEmpty()) {
                        Q_EMIT netProbed(QString("%1(%2)").arg(powerHeld ? "P" : "I", ref));
                        setProbeCursorOverlay(powerHeld ? SchematicProbeTool::ProbeKind::Power
                                                        : SchematicProbeTool::ProbeKind::Current,
                                              scenePos);
                        event->accept();
                        return;
                    }
                }

                if (!m_probeStartNet.isEmpty()) {
                    // Clicked empty space while armed: cancel
                    m_probeStartNet.clear();
                    clearProbeStartMarker();
                    m_probeReleaseCompletesDifferential = false;
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                }
            }
        }

        QGraphicsItem* item = scene()->itemAt(scenePos, transform());
        if (item) {
            SchematicItem* sItem = dynamic_cast<SchematicItem*>(item);
            if (sItem && sItem->isInteractive()) {
                sItem->onInteractivePress(scenePos);
                sItem->onInteractiveClick(scenePos);
                event->accept();
                return;
            }
        }
    }

    // Forward to current tool
    if (m_currentTool) {
        m_currentTool->mousePressEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    // Default behavior
    QGraphicsView::mousePressEvent(event);
}

void SchematicView::mouseMoveEvent(QMouseEvent *event) {
    if (m_currentTool) m_currentTool->ensureView(this);
    QPointF scenePos = mapToScene(event->pos());
    
    // Use tool-specific snapping if available, otherwise default grid snapping
    QPointF gridPos;
    if (m_currentTool) {
        gridPos = m_currentTool->snapPoint(scenePos);
    } else {
        gridPos = snapToGrid(scenePos);
    }
    
    Q_EMIT coordinatesChanged(gridPos);

    // Track cursor scene position for crosshair
    if (m_cursorScenePos != gridPos) {
        m_cursorScenePos = gridPos;
        if (m_showCrosshair)
            viewport()->repaint();
    }

    if (m_spacePressed) {
        QGraphicsView::mouseMoveEvent(event);
        event->accept();
        return;
    }

    if (m_isPanning) {
        // Safety: ensure panning buttons are still held
        if (!(event->buttons() & (Qt::RightButton | Qt::MiddleButton))) {
            m_isPanning = false;
            if (m_currentTool) viewport()->setCursor(m_currentTool->cursor());
            else viewport()->setCursor(Qt::ArrowCursor);
        } else {
            QPoint delta = event->globalPosition().toPoint() - m_lastPanPoint;
            if (delta.manhattanLength() > 1) { // Filter out tiny jitters
                m_lastPanPoint = event->globalPosition().toPoint();
                horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
                verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
            }
            event->accept();
            return;
        }
    }

    // Auto-scroll during drag
    if (event->buttons() & Qt::LeftButton) {
        updateAutoScroll(event->pos());
    } else {
        stopAutoScroll();
    }

    // --- Probe cursor BEFORE tool forwarding ---
    // This must run before the tool forwarding because the Select tool
    // always accepts the mouseMoveEvent, which would prevent this code
    // from executing if placed after.
    bool isSelectTool = (!m_currentTool || m_currentTool->name() == "Select");
    bool probeCursorActive = false;
    // Allow probe cursor if hovering normally OR if we are currently clicking a wire
    if (!m_isPanning && (m_probeClickActive || !(event->buttons() & Qt::LeftButton)) && isSelectTool) {
        // Hover highlight
        QGraphicsItem* item = itemAt(event->pos());
        SchematicItem* sItem = owningSchematicItem(item);
        updateHoverHighlight(sItem);

        // Probe cursor when simulation/probing is active
        if (m_simulationRunning || m_probingEnabled) {
            const bool powerHeld = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
            if (powerHeld) {
                SchematicItem* powerComp = findProbeableComponentAt(this, event->pos(), scenePos);
                if (!powerComp && isProbeableSchematicComponent(sItem)) {
                    powerComp = sItem;
                }
                if (powerComp && !powerComp->reference().trimmed().isEmpty()) {
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Power, mapToScene(event->pos()));
                    probeCursorActive = true;
                }
            }

            bool isWireOrLabel = false;
            
            QRect searchRect(event->pos().x() - 2, event->pos().y() - 2, 5, 5);
            QList<QGraphicsItem*> foundItems = items(searchRect);
            
            for (QGraphicsItem* it : foundItems) {
                SchematicItem* candidate = nullptr;
                QGraphicsItem* curr = it;
                while (curr) {
                    if (auto* s = dynamic_cast<SchematicItem*>(curr)) {
                        candidate = s;
                        break;
                    }
                    curr = curr->parentItem();
                }
                
                if (candidate) {
                    if (candidate->itemType() == SchematicItem::WireType || 
                        candidate->itemType() == SchematicItem::LabelType ||
                        candidate->itemType() == SchematicItem::NetLabelType) {
                        isWireOrLabel = true;
                        break;
                    }
                }
            }

            // Fallback: try net lookup directly (more robust for thin wires)
            if (!isWireOrLabel && m_netManager) {
                const QPointF scenePos = mapToScene(event->pos());
                const QString netName = m_netManager->findNetAtPoint(scenePos);
                if (!netName.isEmpty()) isWireOrLabel = true;
            }

            SchematicItem* hoveredComponent = nullptr;
            if (!isWireOrLabel) {
                hoveredComponent = findProbeableComponentAt(this, event->pos(), scenePos);
                if (!hoveredComponent && isProbeableSchematicComponent(sItem)) {
                    hoveredComponent = sItem;
                }
            }

            if (probeCursorActive) {
                // Already showing Power probe cursor over component while Alt/Shift is held
            } else if (isWireOrLabel) {
                // If differential mode is armed (Ctrl+Click waiting for second net),
                // show the differential-voltage probe to indicate second-net capture mode.
                if (!m_probeStartNet.isEmpty()) {
                    QString currentNet;
                    if (m_netManager) currentNet = m_netManager->findNetAtPoint(mapToScene(event->pos()));
                    if (!currentNet.isEmpty() && currentNet != m_probeStartNet) {
                        setProbeCursorOverlay(SchematicProbeTool::ProbeKind::DifferentialVoltage, mapToScene(event->pos()));
                    } else {
                        setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, mapToScene(event->pos()));
                    }
                } else {
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, mapToScene(event->pos()));
                }
                probeCursorActive = true;
            } else {
                // Not over a wire, check for component body (Current Probe)
                if (hoveredComponent && !hoveredComponent->reference().trimmed().isEmpty()) {
                    const bool powerHeld = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
                    setProbeCursorOverlay(powerHeld ? SchematicProbeTool::ProbeKind::Power
                                                    : SchematicProbeTool::ProbeKind::Current,
                                          mapToScene(event->pos()));
                    probeCursorActive = true;
                } else if (!m_probeStartNet.isEmpty()) {
                    // Still show the differential-voltage probe in armed mode so the user
                    // knows they need to click the second wire/net.
                    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::DifferentialVoltage, mapToScene(event->pos()));
                    probeCursorActive = true;
                } else {
                    clearProbeCursorOverlay();
                }
            }
        }
    } else if (!m_isPanning && isSelectTool && !(event->buttons() & Qt::LeftButton)) {
        clearHoverHighlights();
    }

    // --- Viora Smart Probe (the new AI logic) ---
    if (m_hasLastSimResults && m_smartProbeEngine && isSelectTool && !(event->buttons() & Qt::LeftButton)) {
        QString hoveredNet;
        if (m_netManager) {
            hoveredNet = m_netManager->findNetAtPoint(scenePos);
        }
        
        if (!hoveredNet.isEmpty()) {
            // Find connected components for context
            QString context;
            if (m_netManager) {
                QList<SchematicItem*> conns = m_netManager->getItemsForNet(hoveredNet);
                QStringList componentRefs;
                for (auto* item : conns) {
                    if (!item->reference().isEmpty()) {
                        componentRefs.append(item->reference());
                    }
                }
                if (!componentRefs.isEmpty()) {
                    context = componentRefs.join(", ");
                }
            }
            
            // Trigger Smart Probe logic (Follow mouse or handle hide grace period)
            m_smartProbeEngine->probe(hoveredNet, context, mapToGlobal(event->pos() + QPoint(26, 20)));
            Q_EMIT netHovered(hoveredNet);
        } else {
            // Check if hovering over a component body
            SchematicItem* hoveredComp = findProbeableComponentAt(this, event->pos(), scenePos);
            if (hoveredComp && !hoveredComp->reference().trimmed().isEmpty()) {
                const bool powerHeld = event->modifiers() & Qt::ShiftModifier;
                const QString kindTag = powerHeld ? "P" : "I";
                const QString sigName = (kindTag == "I") ? "I(" + hoveredComp->reference() + ")" : "P(" + hoveredComp->reference() + ")";
                
                m_smartProbeEngine->probe(sigName, hoveredComp->reference() + " Current/Power", mapToGlobal(event->pos() + QPoint(26, 20)));
                Q_EMIT netHovered(sigName);
            } else {
                m_smartProbeEngine->probe("", "", mapToGlobal(event->pos()));
                Q_EMIT netHovered("");
            }
        }
    } else if (m_smartProbeEngine) {
        m_smartProbeEngine->probe("", "", mapToGlobal(event->pos()));
        Q_EMIT netHovered("");
    }

    // Heatmap / On-Canvas Results Tooltip
    if (m_heatmapEnabled && (!m_simNodeVoltages.isEmpty() || !m_simBranchCurrents.isEmpty()) && !m_isPanning && isSelectTool) {
        QString tooltipText;
        if (m_netManager) {
            QString netName = m_netManager->findNetAtPoint(scenePos);
            if (!netName.isEmpty() && m_simNodeVoltages.contains(netName)) {
                tooltipText = QString("Net: %1\nVoltage: %2 V").arg(netName).arg(m_simNodeVoltages[netName], 0, 'f', 3);
            }
        }
        if (tooltipText.isEmpty()) {
            QGraphicsItem* item = itemAt(event->pos());
            SchematicItem* sItem = owningSchematicItem(item);
            if (sItem && isProbeableSchematicComponent(sItem)) {
                QString ref = sItem->reference();
                if (!ref.isEmpty() && m_simBranchCurrents.contains(ref)) {
                    tooltipText = QString("Component: %1\nCurrent: %2 A").arg(ref).arg(m_simBranchCurrents[ref], 0, 'f', 3);
                }
            }
        }

        if (!tooltipText.isEmpty()) {
            QToolTip::showText(event->globalPosition().toPoint(), tooltipText, this);
        } else {
            QToolTip::hideText();
        }
    } else if (isSelectTool) {
        QToolTip::hideText();
    }

    if (!probeCursorActive && m_probeCursorVisible) {
        clearProbeCursorOverlay();
    }

    // Forward to current tool — but skip when probe cursor is shown
    // to prevent the Select tool's hover cue from resetting the cursor
    if (m_currentTool && !probeCursorActive) {
        m_currentTool->mouseMoveEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    // Default behavior
    QGraphicsView::mouseMoveEvent(event);
}

void SchematicView::mouseReleaseEvent(QMouseEvent *event) {
    if (m_currentTool) m_currentTool->ensureView(this);
    m_probeClickActive = false;

    if (event->button() == Qt::LeftButton) {
        if (m_currentTool && m_currentTool->name() == "Select" && (m_simulationRunning || m_probingEnabled)) {
            QPointF scenePos = mapToScene(event->pos());

            if (m_probeLongPressTimer && m_probeLongPressTimer->isActive() && !m_probePendingNet.isEmpty()) {
                m_probeLongPressTimer->stop();
                Q_EMIT netProbed(QString("V(%1)").arg(m_probePendingNet));
                setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                m_probePendingNet.clear();
                m_probeReleaseCompletesDifferential = false;
                event->accept();
                return;
            }

            if (m_probeReleaseCompletesDifferential && !m_probeStartNet.isEmpty()) {
                QString endNet;
                if (m_netManager) {
                    endNet = findNearbyProbeNet(this, m_netManager, event->pos(), scenePos);
                    if (endNet.isEmpty()) {
                        if (SchematicItem* compItem = findProbeableComponentAt(this, event->pos(), scenePos)) {
                            endNet = findNearbyComponentPinNet(compItem, m_netManager, scenePos);
                        }
                    }
                }

                if (!endNet.isEmpty() && endNet != m_probeStartNet) {
                    Q_EMIT netProbed(QString("V(%1,%2)").arg(m_probeStartNet, endNet));
                } else {
                    Q_EMIT netProbed(QString("V(%1)").arg(m_probeStartNet));
                }

                m_probeStartNet.clear();
                clearProbeStartMarker();
                m_probeReleaseCompletesDifferential = false;
                setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, scenePos);
                event->accept();
                return;
            }
        }

        stopAutoScroll();
        if (m_currentTool && m_currentTool->name() == "Select") {
            QPointF scenePos = mapToScene(event->pos());
            QGraphicsItem* item = scene()->itemAt(scenePos, transform());
            if (item) {
                SchematicItem* sItem = dynamic_cast<SchematicItem*>(item);
                if (sItem && sItem->isInteractive()) {
                    sItem->onInteractiveRelease(scenePos);
                }
            }
        }
    }

    if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
        bool wasPanning = m_isPanning;
        m_isPanning = false;
        
        // Restore tool cursor
        if (m_spacePressed) {
            viewport()->setCursor(Qt::OpenHandCursor);
        } else if (m_currentTool) {
            viewport()->setCursor(m_currentTool->cursor());
        } else {
            viewport()->setCursor(Qt::ArrowCursor);
        }

        // If right click moved more than 5 pixels, it's a pan, don't show menu
        if (event->button() == Qt::RightButton) {
            if ((event->pos() - m_panStartPos).manhattanLength() > 10) {
                event->accept();
                return;
            }
        } else {
            event->accept();
            return;
        }
    }

    // Forward to current tool
    if (m_currentTool) {
        m_currentTool->mouseReleaseEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    // Default behavior
    QGraphicsView::mouseReleaseEvent(event);
}

void SchematicView::mouseDoubleClickEvent(QMouseEvent *event) {
    if (m_currentTool) m_currentTool->ensureView(this);
    if (m_currentTool) {
        // Only treat tool handling as authoritative when the tool explicitly accepts the event.
        event->setAccepted(false);
        m_currentTool->mouseDoubleClickEvent(event);
        if (event->isAccepted()) return;
    }

    if (event->button() == Qt::LeftButton) {
        QGraphicsItem* item = itemAt(event->pos());
        if (item) {
            if (auto* pageItem = dynamic_cast<SchematicPageItem*>(item)) {
                Q_EMIT pageTitleBlockDoubleClicked();
                event->accept();
                return;
            }

            // Handle double-clicks on embedded symbol text that resolves to a component label.
            using namespace Flux::Item;
            if (auto* symbolText = dynamic_cast<SymbolTextItem*>(item)) {
                if (auto* parentComp = dynamic_cast<GenericComponentItem*>(symbolText->parentItem())) {
                    if (symbolText->referencesReferenceField()) {
                        Q_EMIT componentTextLabelDoubleClicked(parentComp, true);
                        event->accept();
                        return;
                    }
                    if (symbolText->referencesValueField()) {
                        Q_EMIT componentTextLabelDoubleClicked(parentComp, false);
                        event->accept();
                        return;
                    }
                }
            }

            // Find the appropriate SchematicItem to handle the click
            SchematicItem* target = nullptr;
            QGraphicsItem* curr = item;
            
            while (curr) {
                if (auto* sItem = dynamic_cast<SchematicItem*>(curr)) {
                    // If we hit a label (sub-item), that's our target (Phase 3.4)
                    if (sItem->itemType() == SchematicItem::LabelType) {
                        target = sItem;
                        break;
                    }
                    
                    // If we hit a non-sub-item (like a component body), that's our target
                    if (!sItem->isSubItem()) {
                        target = sItem;
                        break;
                    }
                    
                    // Otherwise, keep track of this sItem but keep bubbling up
                    // to find the main component body if this sub-item isn't a label.
                    if (!target) target = sItem;
                }
                curr = curr->parentItem();
            }

            if (target) {
                // Bulk Edit Check (Phase 5.4 - Feature Flag)
                bool bulkEnabled = ConfigManager::instance().isFeatureEnabled("ux.smart_properties_v2", true);
                
                QList<SchematicItem*> selection;
                for (auto* it : scene()->selectedItems()) {
                    if (auto* s = dynamic_cast<SchematicItem*>(it)) selection.append(s);
                }

                if (bulkEnabled && selection.size() > 1 && selection.contains(target)) {
                    Q_EMIT itemSelectionDoubleClicked(selection);
                } else {
                    Q_EMIT itemDoubleClicked(target);
                }
                event->accept();
                return;
            }
        }
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void SchematicView::keyPressEvent(QKeyEvent *event) {
    // Reserve placement transform keys for component placement tools.
    // Always consume H/Shift+V/Ctrl+R here so they never fall through to global shortcuts.
    if (m_currentTool && dynamic_cast<SchematicComponentTool*>(m_currentTool)) {
        const bool isBareH = (event->key() == Qt::Key_H &&
                              !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)));
        const bool isShiftV = (event->key() == Qt::Key_V &&
                               (event->modifiers() & Qt::ShiftModifier) &&
                               !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)));
        const bool isCtrlR = (event->key() == Qt::Key_R && (event->modifiers() & Qt::ControlModifier));
        if (isBareH || isShiftV || isCtrlR) {
            m_currentTool->keyPressEvent(event);
            event->accept();
            return;
        }
    }

    if (event->key() == Qt::Key_H && !event->isAutoRepeat()) {
        // Do not let the global Hand toggle steal `H` while placing parts.
        if (SchematicEditor* editor = qobject_cast<SchematicEditor*>(window())) {
            if (editor->isPlacementModeActive()) {
                event->accept();
                return;
            }
        }
        // Hold-H-to-pan: activate hand tool, restore previous tool on release
        if (!m_hKeyHeld) {
            m_hKeyHeld = true;
            m_handToolPreviousTool = m_currentTool ? m_currentTool->name() : "Select";
            setHandToolActive(true);
            event->accept();
        }
        if (event->isAccepted()) return;
    }

    if ((event->key() == Qt::Key_Alt || event->key() == Qt::Key_Shift) && !event->isAutoRepeat()
        && (m_simulationRunning || m_probingEnabled)
        && (!m_currentTool || m_currentTool->name() == "Select")) {
        const QPoint vpPos = viewport()->mapFromGlobal(QCursor::pos());
        if (viewport()->rect().contains(vpPos)) {
            const QPointF sp = mapToScene(vpPos);
            SchematicItem* powerComp = findProbeableComponentAt(this, vpPos, sp);
            if (powerComp && !powerComp->reference().trimmed().isEmpty()) {
                setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Power, sp);
            }
        }
    }

    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spacePressed = true;
        setDragMode(QGraphicsView::ScrollHandDrag);
        viewport()->setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }

    if (m_currentTool) m_currentTool->ensureView(this);

    // Delete key handling: Selected items take priority over hover
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        // 1. Check if there are explicitly selected items
        QList<QGraphicsItem*> selected = scene()->selectedItems();
        QList<SchematicItem*> toRemove;
        for (QGraphicsItem* item : selected) {
            if (SchematicItem* si = owningSchematicItem(item)) {
                if (!toRemove.contains(si)) {
                    toRemove.append(si);
                }
            }
        }
        
        if (!toRemove.isEmpty() && m_undoStack) {
            scene()->clearSelection();
            m_lastHoveredItem = nullptr;
            clearHoverHighlights();
            m_undoStack->push(new RemoveItemCommand(scene(), toRemove));
            event->accept();
            return;
        }

        // 2. Fallback: If nothing is selected, delete the hovered item
        if (m_lastHoveredItem && m_undoStack) {
            m_undoStack->push(new RemoveItemCommand(scene(), {m_lastHoveredItem}));
            m_lastHoveredItem = nullptr;
            clearHoverHighlights();
            event->accept();
            return;
        }
    }

    if (event->key() == Qt::Key_Escape) {
        // Cancel placement mode (after paste/duplicate)
        if (SchematicEditor* editor = qobject_cast<SchematicEditor*>(window())) {
            if (editor->isPlacementModeActive()) {
                editor->cancelPlacementMode();
                event->accept();
                return;
            }
        }
    }

    if (event->key() == Qt::Key_Escape) {
        // Cancel armed differential probe mode
        if (!m_probeStartNet.isEmpty()) {
            m_probeStartNet.clear();
            clearProbeStartMarker();
            setProbeCursorOverlay(SchematicProbeTool::ProbeKind::Voltage, mapToScene(mapFromGlobal(QCursor::pos())));
            event->accept();
            return;
        }
    }

    if (event->key() == Qt::Key_Escape && m_currentTool) {
        // Special case: Esc finishes polygon if we have points
        QPointF localPos = mapFromGlobal(QCursor::pos());
        QPointF globalPos = QCursor::pos();
        QMouseEvent fakeEvent(QEvent::MouseButtonPress, localPos, globalPos, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        m_currentTool->mousePressEvent(&fakeEvent);
        if (fakeEvent.isAccepted()) {
            event->accept();
            return;
        }
    }

    if (m_currentTool) {
        m_currentTool->keyPressEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }
    
    // Global hotkey handling (if not consumed by tool)
    if (event->modifiers() == Qt::NoModifier) {
        QWidget* fw = QApplication::focusWidget();
        if (!qobject_cast<QLineEdit*>(fw) && !qobject_cast<QTextEdit*>(fw)) {
            if (event->key() == Qt::Key_L) {
                setCurrentTool("Inductor");
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_S) {
                setCurrentTool("Switch");
                event->accept();
                return;
            }
        }
    }

    if (event->key() == Qt::Key_Space) {
        // Rotate selection if tool didn't consume it
        if (!scene()->selectedItems().isEmpty()) {
            QList<SchematicItem*> itemsToRotate = topLevelSelectedSchematicItems(scene());
            
            if (!itemsToRotate.isEmpty()) {
                if (m_undoStack) {
                    if (QUndoCommand* command = createItemTransformCommand(
                            scene(), itemsToRotate, SchematicItem::TransformAction::RotateCW)) {
                        m_undoStack->push(command);
                    }
                } else {
                    for (auto item : itemsToRotate) {
                        item->setRotation(item->rotation() + 90);
                    }
                }
            }
            event->accept();
            return;
        }
    }

    // Default behavior (Propagate to parent for shortcuts)
    if (event->key() == Qt::Key_Escape && m_currentTool && m_currentTool->name() != "Select") {
        setCurrentTool("Select");
        event->accept();
        return;
    }

    QGraphicsView::keyPressEvent(event);
}

void SchematicView::keyReleaseEvent(QKeyEvent *event) {
    if ((event->key() == Qt::Key_Alt || event->key() == Qt::Key_Shift) && !event->isAutoRepeat()
        && (m_simulationRunning || m_probingEnabled)
        && (!m_currentTool || m_currentTool->name() == "Select")) {
        const QPoint vpPos = viewport()->mapFromGlobal(QCursor::pos());
        if (viewport()->rect().contains(vpPos)) {
            const QPointF sp = mapToScene(vpPos);
            const bool stillPower = (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) != 0;
            SchematicItem* comp = findProbeableComponentAt(this, vpPos, sp);
            if (comp && !comp->reference().trimmed().isEmpty()) {
                setProbeCursorOverlay(stillPower ? SchematicProbeTool::ProbeKind::Power
                                                 : SchematicProbeTool::ProbeKind::Current,
                                      sp);
            }
        }
    }
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spacePressed = false;
        m_isPanning = false;
        setDragMode(QGraphicsView::NoDrag);
        if (m_currentTool) viewport()->setCursor(m_currentTool->cursor());
        else viewport()->unsetCursor();
        event->accept();
        return;
    }
    // Hold-H-to-pan: restore previous tool when H is released
    if (event->key() == Qt::Key_H && !event->isAutoRepeat() && m_hKeyHeld) {
        m_hKeyHeld = false;
        setHandToolActive(false);
        // Restore previous tool
        if (!m_handToolPreviousTool.isEmpty() && m_handToolPreviousTool != "Hand") {
            setCurrentTool(m_handToolPreviousTool);
        }
        m_handToolPreviousTool.clear();
        event->accept();
        return;
    }
    QGraphicsView::keyReleaseEvent(event);
}

QString SchematicView::getNextReference(const QString& prefix) {
    if (!scene()) return prefix + "1";
    
    QSet<int> usedIndices;
    const QList<QGraphicsItem*> items = scene()->items();
    for (QGraphicsItem* item : items) {
        SchematicItem* schItem = dynamic_cast<SchematicItem*>(item);
        if (schItem && schItem->reference().startsWith(prefix)) {
            QString ref = schItem->reference().trimmed();
            const int unitSep = ref.indexOf(':');
            if (unitSep >= 0) ref = ref.left(unitSep).trimmed();
            if (ref.length() > prefix.length()) {
                QString numStr = ref.mid(prefix.length());
                bool ok;
                int num = numStr.toInt(&ok);
                if (ok) {
                    usedIndices.insert(num);
                }
            }
        }
    }
    
    int index = 1;
    while (usedIndices.contains(index)) {
        index++;
    }
    
    return prefix + QString::number(index);
}

#include "schematic_menu_registry.h"
#include "config_manager.h"
#include "../dialogs/led_properties_dialog.h"
#include "../dialogs/switch_properties_dialog.h"
#include "../dialogs/voltage_controlled_switch_dialog.h"
#include "../dialogs/behavioral_current_source_dialog.h"
#include "../dialogs/diode_model_picker_dialog.h"
#include "../dialogs/diode_properties_dialog.h"
#include "flux/symbols/symbol_library.h"
#include "../items/voltage_controlled_switch_item.h"
#include "../items/behavioral_current_source_item.h"
#include "../items/switch_item.h"
#include "../items/generic_component_item.h"
#include <QGuiApplication>

void SchematicView::setLastSimResults(const SimResults* results) {
    if (results) {
        m_lastSimResults = *results;
        m_hasLastSimResults = true;
        if (m_smartProbeEngine) {
            m_smartProbeEngine->updateResults(*results);
        }
    } else {
        m_hasLastSimResults = false;
        if (m_smartProbeEngine) {
            m_smartProbeEngine->clearCache();
        }
    }
}

void SchematicView::setGeminiPanel(GeminiPanel* panel) {
    if (!m_smartProbeEngine && panel && m_smartProbeOverlay) {
        m_smartProbeEngine = new SmartProbeEngine(panel, m_smartProbeOverlay, this);
    }
}

void SchematicView::contextMenuEvent(QContextMenuEvent *event) {
    if (m_currentTool) m_currentTool->ensureView(this);
    // Only forward to specific tools that need it (not Select tool)
    if (m_currentTool && m_currentTool->name() != "Select") {
        QMouseEvent fakeEvent(QEvent::MouseButtonPress, event->pos(), event->globalPos(), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        m_currentTool->mousePressEvent(&fakeEvent);
        if (fakeEvent.isAccepted()) {
            return;
        }
    }

    QGraphicsItem* item = itemAt(event->pos());
    SchematicItem* targetSItem = nullptr;
    
    // Find the highest selectable SchematicItem parent (top-down)
    QGraphicsItem* curr = item;
    while (curr) {
        if (auto* candidate = dynamic_cast<SchematicItem*>(curr)) {
            if (candidate->flags() & QGraphicsItem::ItemIsSelectable) {
                targetSItem = candidate;
            }
        }
        curr = curr->parentItem();
    }

    // Ensure item is selected if we clicked on one
    if (targetSItem && !targetSItem->isSelected()) {
        if (!(QGuiApplication::keyboardModifiers() & Qt::ControlModifier))
            scene()->clearSelection();
        targetSItem->setSelected(true);
    }

    // (selection logic above ensures targetSItem is selected)

    QList<SchematicItem*> selectedItems;
    for (auto* it : scene()->selectedItems()) {
        if (auto* s = dynamic_cast<SchematicItem*>(it)) selectedItems.append(s);
    }

    // Use registry to build menu
    QMenu menu(this);
    if (ThemeManager::theme()) {
        menu.setStyleSheet(ThemeManager::theme()->widgetStylesheet());
    }

    auto actions = SchematicMenuRegistry::instance().getActions(selectedItems);
    
    bool hasWireInfoAction = false;
    if (actions.empty()) {
        // Standard fallback if no actions registered (unlikely with global actions)
        menu.addAction("No Actions Available")->setEnabled(false);
    } else {
        for (const auto& actionData : actions) {
            if (actionData.isSeparator) {
                menu.addSeparator();
                continue;
            }
            if (actionData.label == "Info...") hasWireInfoAction = true;
            
            QAction* act = menu.addAction(actionData.icon, actionData.label);
            if (!actionData.shortcut.isEmpty()) {
                act->setShortcut(actionData.shortcut);
                act->setToolTip(actionData.label + " (" + actionData.shortcut.toString() + ")");
            }
            act->setEnabled(actionData.isEnabled(selectedItems));
            
            connect(act, &QAction::triggered, this, [this, actionData, selectedItems]() {
                actionData.handler(this, selectedItems);
            });
        }
    }

    auto showWireInfo = [this](WireItem* wire) {
        if (!wire || !scene()) return;
        const QList<QPointF> pts = wire->points();
        if (pts.isEmpty()) return;

        NetManager* nm = netManager();
        QString netName = "N/A";
        QString netEndName;
        QPointF startScene = wire->mapToScene(pts.first());
        QPointF endScene = wire->mapToScene(pts.last());
        if (nm) {
            nm->updateNets(scene());
            netName = nm->findNetAtPoint(startScene);
            netEndName = nm->findNetAtPoint(endScene);
            if (netName.isEmpty()) netName = "N/A";
            if (!netEndName.isEmpty() && netEndName != netName) {
                netName = QString("%1 -> %2").arg(netName, netEndName);
            }
        }

        double totalLength = 0.0;
        for (int i = 0; i < pts.size() - 1; ++i) {
            const QPointF a = wire->mapToScene(pts[i]);
            const QPointF b = wire->mapToScene(pts[i + 1]);
            totalLength += QLineF(a, b).length();
        }

        QString wireType = (wire->wireType() == WireItem::PowerWire) ? "Power" : "Signal";
        QString styleStr = "Solid";
        if (wire->pen().style() == Qt::DashLine) styleStr = "Dash";
        else if (wire->pen().style() == Qt::DotLine) styleStr = "Dot";

        QString info = QString(
            "Net: %1\n"
            "Type: %2\n"
            "Points: %3\n"
            "Segments: %4\n"
            "Length (scene units): %5\n"
            "Start: (%6, %7)\n"
            "End: (%8, %9)\n"
            "Junctions: %10\n"
            "Jump-overs: %11\n"
            "Line width: %12\n"
            "Line style: %13")
            .arg(netName)
            .arg(wireType)
            .arg(pts.size())
            .arg(qMax(0, pts.size() - 1))
            .arg(QString::number(totalLength, 'f', 2))
            .arg(QString::number(startScene.x(), 'f', 2))
            .arg(QString::number(startScene.y(), 'f', 2))
            .arg(QString::number(endScene.x(), 'f', 2))
            .arg(QString::number(endScene.y(), 'f', 2))
            .arg(wire->junctions().size())
            .arg(wire->jumpOvers().size())
            .arg(QString::number(wire->pen().widthF(), 'f', 2))
            .arg(styleStr);

        QMessageBox::information(this, "Wire Info", info);
    };

    const bool singleWireSelected =
        (selectedItems.size() == 1 && selectedItems.first()->itemType() == SchematicItem::WireType);
    if (singleWireSelected && !hasWireInfoAction) {
        auto* wire = dynamic_cast<WireItem*>(selectedItems.first());
        if (wire) {
            menu.addSeparator();
            menu.addAction("Info...", [showWireInfo, wire]() { showWireInfo(wire); });
        }
    }

    // Add standard properties action at the bottom if items are selected
    if (!selectedItems.isEmpty()) {
        menu.addSeparator();
        
        // --- Smart Context Menu: Inline Property Editor ---
        if (selectedItems.size() == 1) {
            auto* si = selectedItems.first();
            bool supportsQuickEdit = (si->itemType() == SchematicItem::ResistorType ||
                                    si->itemType() == SchematicItem::CapacitorType ||
                                    si->itemType() == SchematicItem::InductorType ||
                                    si->itemType() == SchematicItem::VoltageSourceType);
            
            if (supportsQuickEdit) {
                QWidgetAction* wa = new QWidgetAction(&menu);
                QWidget* container = new QWidget();
                QHBoxLayout* layout = new QHBoxLayout(container);
                layout->setContentsMargins(10, 5, 10, 5);
                layout->setSpacing(10);
                
                QString labelText = "Value:";
                if (si->itemType() == SchematicItem::VoltageSourceType) labelText = "Value (DC/Expr):";
                
                QLabel* label = new QLabel(labelText);
                label->setStyleSheet("color: #888; font-weight: bold; font-size: 10px;");
                layout->addWidget(label);
                
                QLineEdit* edit = new QLineEdit(si->value());
                edit->setFixedWidth(120);
                edit->setStyleSheet("background: #1e1e1e; color: #fff; border: 1px solid #444; padding: 3px; border-radius: 2px;");
                layout->addWidget(edit);
                
                connect(edit, &QLineEdit::returnPressed, [this, &menu, si, edit]() {
                    QString newVal = edit->text();
                    if (newVal != si->value()) {
                        if (m_undoStack) {
                            m_undoStack->push(new ChangePropertyCommand(scene(), si, "value", si->value(), newVal));
                        } else {
                            si->setValue(newVal);
                            si->update();
                        }
                    }
                    menu.close();
                });
                
                wa->setDefaultWidget(container);
                menu.addAction(wa);
                menu.addSeparator();
                
                // Focus the line edit after the menu is shown
                QTimer::singleShot(10, [edit]() { edit->setFocus(); edit->selectAll(); });
            }
        }

        menu.addAction("Edit All Properties...", [this, selectedItems]() {
            // Open BatchEditDialog for multiple selected components
            if (selectedItems.size() > 1) {
                // Filter to only items with editable values
                QList<SchematicItem*> editableItems;
                for (auto* item : selectedItems) {
                    if (item && !item->value().isEmpty()) {
                        editableItems.append(item);
                    }
                }
                
                if (!editableItems.isEmpty()) {
                    BatchEditDialog dialog(editableItems, this);
                    dialog.exec();
                }
            } else if (!selectedItems.isEmpty()) {
                // Single item - use existing double-click behavior
                Q_EMIT itemDoubleClicked(selectedItems.first());
            }
        });
    }

    menu.exec(event->globalPos());
}

void SchematicView::drawBackground(QPainter *painter, const QRectF &rect) {
    PCBTheme* theme = ThemeManager::theme();
    QColor bgColor = theme ? theme->canvasBackground() : QColor(30, 30, 30);
    painter->fillRect(rect, bgColor);

    if (m_gridSize <= 0) return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);

    const qreal left = rect.left();
    const qreal top = rect.top();
    const qreal right = rect.right();
    const qreal bottom = rect.bottom();

    qreal startX = std::floor(left / m_gridSize) * m_gridSize;
    qreal startY = std::floor(top / m_gridSize) * m_gridSize;

    // Use light, crisp colors for the dark theme visibility
    QColor subColor = theme ? theme->gridSecondary() : QColor(120, 120, 130);
    subColor.setAlpha(110); // Increased visibility for dark theme
    
    QColor mainColor = theme ? theme->gridPrimary() : QColor(180, 180, 190);
    mainColor.setAlpha(200); // Much more visible major grid

    const qreal viewScale = std::abs(transform().m11());
    const qreal gridPixelSpacing = m_gridSize * viewScale;
    const bool drawMinorGrid = gridPixelSpacing >= 6.0;

    if (m_gridStyle == Points) {
        // Point Grid Rendering
        painter->setPen(QPen(subColor, 0));
        for (qreal x = startX; x <= right; x += m_gridSize) {
            for (qreal y = startY; y <= bottom; y += m_gridSize) {
                // Determine if it's a major or minor point
                bool isMajor = (std::fmod(std::abs(x), m_gridSize * 10.0) < 0.1) && 
                               (std::fmod(std::abs(y), m_gridSize * 10.0) < 0.1);
                
                if (isMajor) {
                    painter->setPen(QPen(mainColor, 0));
                    painter->drawPoint(QPointF(x, y));
                    painter->setPen(QPen(subColor, 0));
                } else if (drawMinorGrid) {
                    painter->drawPoint(QPointF(x, y));
                }
            }
        }
    } else {
        // Line Grid Rendering
        qreal majorSize = m_gridSize * 10.0;
        
        // 1. Draw Sub-grid
        painter->setPen(QPen(subColor, 0));
        if (drawMinorGrid) {
            for (qreal x = startX; x <= right; x += m_gridSize) {
                if (std::fmod(std::abs(x), majorSize) > 0.1)
                    painter->drawLine(QPointF(x, top), QPointF(x, bottom));
            }
            for (qreal y = startY; y <= bottom; y += m_gridSize) {
                if (std::fmod(std::abs(y), majorSize) > 0.1)
                    painter->drawLine(QPointF(left, y), QPointF(right, y));
            }
        }

        // 2. Draw Primary Grid
        painter->setPen(QPen(mainColor, 0));
        qreal startMajorX = std::floor(left / majorSize) * majorSize;
        qreal startMajorY = std::floor(top / majorSize) * majorSize;

        for (qreal x = startMajorX; x <= right; x += majorSize) {
            painter->drawLine(QPointF(x, top), QPointF(x, bottom));
        }
        for (qreal y = startMajorY; y <= bottom; y += majorSize) {
            painter->drawLine(QPointF(left, y), QPointF(right, y));
        }
    }

    painter->restore();
}

void SchematicView::scrollContentsBy(int dx, int dy) {
    QGraphicsView::scrollContentsBy(dx, dy);
    Q_EMIT transformationChanged();
}

void SchematicView::handleProbeLongPress() {
    if (!(QApplication::mouseButtons() & Qt::LeftButton)) return;
    if (m_probePendingNet.isEmpty()) return;
    if (!m_probeStartNet.isEmpty()) return;

    m_probeClickActive = true;
    m_probeStartNet = m_probePendingNet;
    m_probeStartPos = m_probePendingPos;
    m_probePendingNet.clear();
    m_probeReleaseCompletesDifferential = true;
    showProbeStartMarker(m_probeStartPos);
    setProbeCursorOverlay(SchematicProbeTool::ProbeKind::DifferentialVoltage, m_probeStartPos);
}

void SchematicView::drawForeground(QPainter *painter, const QRectF &rect) {
    if (m_heatmapEnabled) {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        QList<QGraphicsItem*> allItems = scene()->items(rect);
        for (QGraphicsItem* item : allItems) {
            SchematicItem* sItem = dynamic_cast<SchematicItem*>(item);
            if (sItem && !sItem->isSubItem() && sItem->powerDissipation() > 1e-9) {
                double p = sItem->powerDissipation();
                // Scale radius: 1mW -> ~20px, 1W -> ~60px
                double radius = 20.0 + std::log10(p * 1e6 + 1.0) * 5.0; 
                // Color: Green (low) -> Yellow -> Red (high, >100mW)
                double heatFactor = std::min(1.0, p / 0.1); 
                QColor heatColor = QColor::fromHsvF((1.0 - heatFactor) * 0.33, 1.0, 1.0, 0.4);
                
                QPointF center = sItem->sceneBoundingRect().center();
                QRadialGradient grad(center, radius);
                grad.setColorAt(0, heatColor);
                grad.setColorAt(1, Qt::transparent);
                
                painter->setBrush(grad);
                painter->setPen(Qt::NoPen);
                painter->drawEllipse(center, radius, radius);
                
                // Optional: draw power value text
                painter->setPen(QColor(255, 255, 255, 180));
                painter->setFont(QFont("Inter", 8));
                painter->drawText(center + QPointF(radius*0.7, -radius*0.7), 
                                 QString("%1W").arg(p, 0, 'g', 3));
            }
        }
        painter->restore();
    }

    if (m_showCrosshair) {
        painter->save();
        PCBTheme* theme = ThemeManager::theme();
        QColor crossColor = theme ? theme->accentColor() : QColor(99, 102, 241);
        crossColor.setAlpha(120);
        QPen pen(crossColor, 0);
        painter->setPen(pen);
        painter->drawLine(QPointF(rect.left(), m_cursorScenePos.y()),
                          QPointF(rect.right(), m_cursorScenePos.y()));
        painter->drawLine(QPointF(m_cursorScenePos.x(), rect.top()),
                          QPointF(m_cursorScenePos.x(), rect.bottom()));
        painter->setPen(Qt::NoPen);
        painter->setBrush(crossColor);
        QPolygonF diamond;
        diamond << QPointF(m_cursorScenePos.x(), m_cursorScenePos.y() - 4.5)
                << QPointF(m_cursorScenePos.x() + 4.5, m_cursorScenePos.y())
                << QPointF(m_cursorScenePos.x(), m_cursorScenePos.y() + 4.5)
                << QPointF(m_cursorScenePos.x() - 4.5, m_cursorScenePos.y());
        painter->drawPolygon(diamond);
        painter->restore();
    }

    // CAD Edge Rulers (20px top X ruler + 28px left Y ruler)
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    constexpr int kRulerTop = 20;
    constexpr int kRulerLeft = 28;
    if (vw > kRulerLeft + 40 && vh > kRulerTop + 40) {
        PCBTheme* theme = ThemeManager::theme();
        const bool isLight = theme && theme->type() == PCBTheme::Light;
        const bool isEng = theme && theme->type() == PCBTheme::Engineering;
        const QColor rulerBg     = isLight ? QColor("#f1f5f9") : (isEng ? QColor("#0b1220") : QColor("#16181d"));
        const QColor cornerBg    = isLight ? QColor("#e2e8f0") : (isEng ? QColor("#0f1a2e") : QColor("#1c1f26"));
        const QColor rulerBorder = isLight ? QColor("#cbd5e1") : (isEng ? QColor("#1e3a5f") : QColor("#2e3340"));
        const QColor tickColor   = isLight ? QColor("#94a3b8") : (isEng ? QColor("#334155") : QColor("#4b5563"));
        const QColor majorTick   = isLight ? QColor("#475569") : QColor("#94a3b8");
        const QColor labelColor  = isLight ? QColor("#475569") : QColor("#94a3b8");
        const QColor accentColor = isEng ? QColor("#06b6d4") : (isLight ? QColor("#2563eb") : QColor("#3b82f6"));

        const QPointF topLeftScene = mapToScene(QPoint(kRulerLeft, kRulerTop));
        const QPointF botRightScene = mapToScene(QPoint(vw, vh));
        const double pxPerUnit = std::abs(transform().m11());
        const QPointF cursorVp = mapFromScene(m_cursorScenePos);

        static constexpr double kSteps[] = {10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0};
        double majorStep = 1000.0;
        for (double s : kSteps) {
            if (s * pxPerUnit >= 54.0) { majorStep = s; break; }
        }
        double minorStep = majorStep / 5.0;
        if (minorStep * pxPerUnit < 6.0) minorStep = majorStep / 2.0;

        painter->save();
        painter->resetTransform();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        QFont rulerFont("Monospace", 7);
        rulerFont.setStyleHint(QFont::TypeWriter);
        painter->setFont(rulerFont);

        painter->fillRect(QRect(kRulerLeft, 0, vw - kRulerLeft, kRulerTop), rulerBg);
        painter->fillRect(QRect(0, kRulerTop, kRulerLeft, vh - kRulerTop), rulerBg);

        const double xStart = std::floor(topLeftScene.x() / minorStep) * minorStep;
        const double xEnd = botRightScene.x() + minorStep;
        painter->save();
        painter->setClipRect(QRect(kRulerLeft, 0, vw - kRulerLeft, kRulerTop));
        for (double x = xStart; x <= xEnd; x += minorStep) {
            const double vx = mapFromScene(QPointF(x, 0.0)).x();
            if (vx < kRulerLeft - 2 || vx > vw + 2) continue;
            const double rem = std::abs(std::fmod(x, majorStep));
            const bool isMajor = (rem < minorStep * 0.25) || (std::abs(rem - majorStep) < minorStep * 0.25);
            const int ix = qRound(vx);
            painter->setPen(isMajor ? majorTick : tickColor);
            painter->drawLine(ix, isMajor ? 10 : 14, ix, kRulerTop - 1);
            if (isMajor) {
                const double cleanX = (std::abs(x) < 1e-6) ? 0.0 : x;
                painter->setPen(labelColor);
                painter->drawText(ix + 3, 11, QString::number(qRound(cleanX)));
            }
        }
        if (cursorVp.x() >= kRulerLeft && cursorVp.x() <= vw) {
            const int cx = qRound(cursorVp.x());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(cx, 0, cx, kRulerTop - 1);
        }
        painter->restore();

        const double yStart = std::floor(topLeftScene.y() / minorStep) * minorStep;
        const double yEnd = botRightScene.y() + minorStep;
        painter->save();
        painter->setClipRect(QRect(0, kRulerTop, kRulerLeft, vh - kRulerTop));
        for (double y = yStart; y <= yEnd; y += minorStep) {
            const double vy = mapFromScene(QPointF(0.0, y)).y();
            if (vy < kRulerTop - 2 || vy > vh + 2) continue;
            const double rem = std::abs(std::fmod(y, majorStep));
            const bool isMajor = (rem < minorStep * 0.25) || (std::abs(rem - majorStep) < minorStep * 0.25);
            const int iy = qRound(vy);
            painter->setPen(isMajor ? majorTick : tickColor);
            painter->drawLine(isMajor ? 18 : 22, iy, kRulerLeft - 1, iy);
            if (isMajor) {
                const double cleanY = (std::abs(y) < 1e-6) ? 0.0 : y;
                painter->save();
                painter->translate(12, iy - 3);
                painter->rotate(-90);
                painter->setPen(labelColor);
                painter->drawText(0, 0, QString::number(qRound(cleanY)));
                painter->restore();
            }
        }
        if (cursorVp.y() >= kRulerTop && cursorVp.y() <= vh) {
            const int cy = qRound(cursorVp.y());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(0, cy, kRulerLeft - 1, cy);
        }
        painter->restore();

        painter->fillRect(QRect(0, 0, kRulerLeft, kRulerTop), cornerBg);
        painter->setPen(labelColor);
        painter->drawText(QRect(0, 0, kRulerLeft, kRulerTop), Qt::AlignCenter, QStringLiteral("mil"));
        painter->setPen(rulerBorder);
        painter->drawLine(0, kRulerTop - 1, vw, kRulerTop - 1);
        painter->drawLine(kRulerLeft - 1, 0, kRulerLeft - 1, vh);
        painter->restore();
    }
}

void SchematicView::updateHoverHighlight(SchematicItem* item) {
    if (item == m_lastHoveredItem) return;
    
    clearHoverHighlights();
    m_lastHoveredItem = item;
    
    if (item && m_netManager) {
        // We only highlight if not already selected (as selection highlight is persistent)
        if (!item->isSelected()) {
            m_hoverHighlightedPins = m_netManager->traceNetWithPins(item);
            
            for (auto it = m_hoverHighlightedPins.begin(); it != m_hoverHighlightedPins.end(); ++it) {
                SchematicItem* ni = it.key();
                const QSet<int>& pins = it.value();
                
                // Don't overwrite selection highlights
                if (ni->isHighlighted()) continue;

                if (ni->itemType() == SchematicItem::WireType || 
                    ni->itemType() == SchematicItem::BusType ||
                    ni->itemType() == SchematicItem::JunctionType ||
                    ni->itemType() == SchematicItem::LabelType ||
                    ni->itemType() == SchematicItem::NetLabelType ||
                    ni->itemType() == SchematicItem::HierarchicalPortType) {
                    ni->setHighlighted(true);
                } else {
                    for (int pinIdx : pins) {
                        ni->setHighlightedPin(pinIdx, true);
                    }
                }
            }
        }
    }
}

void SchematicView::clearHoverHighlights() {
    for (auto it = m_hoverHighlightedPins.begin(); it != m_hoverHighlightedPins.end(); ++it) {
        SchematicItem* ni = it.key();
        // Check if it's currently selected to avoid clearing persistent highlights
        // Safety: verify item is still valid and in scene
        if (ni && ni->scene() && !ni->isSelected()) {
            ni->setHighlighted(false);
            ni->clearHighlightedPins();
        }
    }
    m_hoverHighlightedPins.clear();
    m_lastHoveredItem = nullptr;
}

void SchematicView::showLiveERCMarkers(const QList<ERCViolation>& violations) {
    clearLiveERCMarkers();
    if (!scene()) return;

    for (const auto& v : violations) {
        QColor color = (v.severity == ERCViolation::Error || v.severity == ERCViolation::Critical) 
                       ? QColor(255, 0, 0, 150) 
                       : QColor(255, 165, 0, 150);
        
        auto* halo = new QGraphicsEllipseItem(-10, -10, 20, 20);
        halo->setPos(v.position);
        halo->setPen(QPen(color.lighter(), 1));
        
        QRadialGradient grad(0, 0, 10);
        grad.setColorAt(0, color);
        grad.setColorAt(1, Qt::transparent);
        halo->setBrush(grad);
        
        halo->setZValue(2500); // Above items
        halo->setToolTip(v.message);
        
        scene()->addItem(halo);
        m_liveErcMarkers.append(halo);
    }
}

void SchematicView::clearLiveERCMarkers() {
    for (auto* m : m_liveErcMarkers) {
        if (m->scene()) scene()->removeItem(m);
        delete m;
    }
    m_liveErcMarkers.clear();
}

void SchematicView::setSimulationResults(const QMap<QString, double>& nodeVoltages, const QMap<QString, double>& branchCurrents) {
    m_simNodeVoltages = nodeVoltages;
    m_simBranchCurrents = branchCurrents;
}

void SchematicView::clearSimulationResults() {
    m_simNodeVoltages.clear();
    m_simBranchCurrents.clear();
}

void SchematicView::handleAutoScroll() {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + m_autoScrollDelta.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() + m_autoScrollDelta.y());

    // Update tool to handle new mouse position after scroll
    QPoint pos = mapFromGlobal(QCursor::pos());
    QPoint globalPos = QCursor::pos();
    QMouseEvent mouseEvent(QEvent::MouseMove, pos, globalPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    mouseMoveEvent(&mouseEvent);
}

void SchematicView::updateAutoScroll(const QPoint& pos) {
    const int margin = 20;
    const int scrollSpeed = 15;
    m_autoScrollDelta = QPoint(0, 0);

    if (pos.x() < margin) m_autoScrollDelta.setX(-scrollSpeed);
    else if (pos.x() > viewport()->width() - margin) m_autoScrollDelta.setX(scrollSpeed);

    if (pos.y() < margin) m_autoScrollDelta.setY(-scrollSpeed);
    else if (pos.y() > viewport()->height() - margin) m_autoScrollDelta.setY(scrollSpeed);

    if (m_autoScrollDelta != QPoint(0, 0)) {
        if (!m_autoScrollTimer->isActive()) m_autoScrollTimer->start(30);
    } else {
        stopAutoScroll();
    }
}

void SchematicView::stopAutoScroll() {
    if (m_autoScrollTimer->isActive()) m_autoScrollTimer->stop();
    m_autoScrollDelta = QPoint(0, 0);
}

void SchematicView::ensureProbeCursorItem() {
    if (m_probeCursorItem || !scene()) return;
    m_probeCursorItem = new QGraphicsPixmapItem();
    m_probeCursorItem->setZValue(2000000.0);
    m_probeCursorItem->setAcceptedMouseButtons(Qt::NoButton);
    m_probeCursorItem->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
    m_probeCursorItem->setVisible(false);
    scene()->addItem(m_probeCursorItem);
}

void SchematicView::applyProbeCursorPixmap(SchematicProbeTool::ProbeKind kind) {
    if (!m_probeCursorItem) return;
    const auto art = SchematicProbeTool::createProbeCursorArt(kind);
    m_probeCursorItem->setPixmap(art.pixmap);
    m_probeCursorItem->setOffset(-art.hotspot);
}

void SchematicView::setProbeCursorOverlay(SchematicProbeTool::ProbeKind kind, const QPointF& scenePos) {
    if (!scene()) return;
    ensureProbeCursorItem();
    if (!m_probeCursorItem) return;

    if (!m_probeCursorVisible || kind != m_probeCursorKind) {
        m_probeCursorKind = kind;
        applyProbeCursorPixmap(kind);
    }

    m_probeCursorItem->setPos(scenePos);
    m_probeCursorItem->setVisible(true);
    m_probeCursorVisible = true;

    setCursor(Qt::BlankCursor);
    viewport()->setCursor(Qt::BlankCursor);
}

void SchematicView::clearProbeCursorOverlay() {
    if (m_probeCursorItem) m_probeCursorItem->setVisible(false);
    m_probeCursorVisible = false;

    if (m_currentTool) {
        setCursor(m_currentTool->cursor());
        viewport()->setCursor(m_currentTool->cursor());
    } else {
        setCursor(Qt::ArrowCursor);
        viewport()->setCursor(Qt::ArrowCursor);
    }
}

void SchematicView::showProbeStartMarker(const QPointF& scenePos) {
    if (!scene()) return;
    if (!m_probeStartMarker) {
        m_probeStartMarker = new QGraphicsEllipseItem(-7.5, -7.5, 15, 15);
        m_probeStartMarker->setPen(QPen(QColor("#ef4444"), 1.5));
        m_probeStartMarker->setBrush(QColor(239, 68, 68, 52));
        m_probeStartMarker->setZValue(1500);
        m_probeStartMarker->setAcceptedMouseButtons(Qt::NoButton);
        auto* core = new QGraphicsEllipseItem(-2.8, -2.8, 5.6, 5.6, m_probeStartMarker);
        core->setBrush(Qt::white);
        core->setPen(QPen(QColor("#dc2626"), 1.1));
        scene()->addItem(m_probeStartMarker);
    }
    m_probeStartMarker->setPos(scenePos);
    m_probeStartMarker->setVisible(true);
}

void SchematicView::clearProbeStartMarker() {
    if (!m_probeStartMarker) return;
    scene()->removeItem(m_probeStartMarker);
    delete m_probeStartMarker;
    m_probeStartMarker = nullptr;
}

void SchematicView::setHandToolActive(bool active) {
    if (m_handToolActive == active) return;
    m_handToolActive = active;
    
    if (m_handToolActive) {
        setDragMode(QGraphicsView::ScrollHandDrag);
        viewport()->setCursor(Qt::OpenHandCursor);
    } else {
        setDragMode(QGraphicsView::NoDrag);
        if (m_currentTool) viewport()->setCursor(m_currentTool->cursor());
        else viewport()->unsetCursor();
    }
    
    Q_EMIT toolChanged(m_handToolActive ? "Hand" : (m_currentTool ? m_currentTool->name() : "Select"));
}
void SchematicView::addHint(const QString& text, const QPointF& pos, const QString& ref) {
    if (!scene()) return;

    QPointF hintPos = pos;
    // If a reference is provided, try to find the component and anchor to it
    if (!ref.isEmpty()) {
        for (QGraphicsItem* item : scene()->items()) {
            if (auto* sItem = dynamic_cast<SchematicItem*>(item)) {
                if (sItem->reference() == ref && !sItem->isSubItem()) {
                    // Anchor to the top-right of the component's bounding rect
                    QRectF br = sItem->boundingRect();
                    hintPos = sItem->scenePos() + QPointF(br.right(), br.top());
                    break;
                }
            }
        }
    }

    SchematicHintItem* hint = new SchematicHintItem(text);
    hint->setPos(hintPos);
    hint->setZValue(2000); // Always on top
    scene()->addItem(hint);
}

void SchematicView::clearHints() {
    if (!scene()) return;
    for (QGraphicsItem* item : scene()->items()) {
        if (dynamic_cast<SchematicHintItem*>(item)) {
            scene()->removeItem(item);
            delete item;
        }
    }
}

void SchematicView::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasFormat("application/x-viospice-snippet") ||
        event->mimeData()->hasFormat("application/x-viospice-netlist") ||
        event->mimeData()->hasFormat("application/x-viospice-component")) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        QGraphicsView::dragEnterEvent(event);
    }
}

void SchematicView::dropEvent(QDropEvent* event) {
    const QMimeData* mime = event->mimeData();
    QPointF scenePos = mapToScene(event->position().toPoint());
    
    if (mime->hasFormat("application/x-viospice-snippet")) {
        QString json = QString::fromUtf8(mime->data("application/x-viospice-snippet"));
        Q_EMIT snippetDropped(json, scenePos);
        event->acceptProposedAction();
    } else if (mime->hasFormat("application/x-viospice-netlist")) {
        QString netlistText = QString::fromUtf8(mime->data("application/x-viospice-netlist"));
        Q_EMIT netlistDropped(netlistText, scenePos);
        event->acceptProposedAction();
    } else if (mime->hasFormat("application/x-viospice-component")) {
        QString componentName = QString::fromUtf8(mime->data("application/x-viospice-component"));
        Q_EMIT componentDropped(componentName, scenePos);
        event->acceptProposedAction();
    } else {
        QGraphicsView::dropEvent(event);
    }
}
