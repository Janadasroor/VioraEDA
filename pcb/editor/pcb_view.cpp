/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_view.h"
#include "pcb_tool_registry.h"
#include <QPainter>
#include <QGraphicsEllipseItem>
#include <QLineF>
#include <QWheelEvent>
#include <QMenu>
#include <QAction>
#include <QApplication>
#include <QDebug>
#include <QKeyEvent>
#include <QSet>
#include "theme_manager.h"
#include "pcb_layer.h"
#include "pcb_item.h"
#include "pcb_commands.h"
#include "../items/component_item.h"
#include "../items/trace_item.h"
#include "../items/copper_pour_item.h"
#include "../dialogs/fanout_wizard_dialog.h"
#include "../analysis/fanout_engine.h"
#include "../analysis/length_match_manager.h"
#include <QLineF>
#include <QTimer>

namespace {
PCBItem* resolveOwningPCBItem(QGraphicsItem* item) {
    PCBItem* pcbItem = nullptr;
    QGraphicsItem* current = item;
    while (current) {
        if (PCBItem* candidate = dynamic_cast<PCBItem*>(current)) {
            pcbItem = candidate;
        }
        current = current->parentItem();
    }
    return pcbItem;
}
}

PCBView::PCBView(QWidget *parent)
    : QGraphicsView(parent),
    m_isPanning(false),
    m_zoomFactor(1.0),
    m_gridSize(2.54), // 0.1 inch
    m_currentTool(nullptr),
    m_undoStack(nullptr),
    m_snapToGrid(true) {
    setRenderHint(QPainter::Antialiasing);

    m_autoScrollTimer = new QTimer(this);
    connect(m_autoScrollTimer, &QTimer::timeout, this, &PCBView::handleAutoScroll);
    m_autoScrollDelta = QPoint(0, 0);

    setDragMode(QGraphicsView::NoDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorUnderMouse);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setOptimizationFlags(QGraphicsView::DontSavePainterState | QGraphicsView::DontAdjustForAntialiasing);
    setCacheMode(QGraphicsView::CacheBackground);
    PCBTheme* initTheme = ThemeManager::theme();
    setBackgroundBrush(QBrush(initTheme ? initTheme->canvasBackground() : QColor(10, 10, 12)));
    setMouseTracking(true);
    
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setFocusPolicy(Qt::StrongFocus);

    // Set default tool to Select
    setCurrentTool("Select");

    // Improve initial zoom level for mm units (1 scene unit = 1mm)
    // 10.0 scale means 1mm = 10px, which is a comfortable default.
    scale(10.0, 10.0);
    m_zoomFactor = 10.0;
}

PCBView::~PCBView() {
    if (m_currentTool) {
        m_currentTool->deactivate();
        m_currentTool = nullptr;
    }
}

void PCBView::setCurrentTool(const QString& toolName) {
    auto& registry = PCBToolRegistry::instance();
    PCBTool* tool = registry.createTool(toolName);

    if (tool) {
        setCurrentTool(tool);
        emit toolChanged(toolName);
        qDebug() << "Switched to tool:" << toolName;
    } else {
        qWarning() << "Failed to create tool:" << toolName;
    }
}

void PCBView::setCurrentTool(PCBTool* tool) {
    if (m_currentTool) {
        m_currentTool->deactivate();
    }

    m_currentTool = tool;

    if (m_currentTool) {
        m_currentTool->activate(this);
        setCursor(m_currentTool->cursor());
    } else {
        setCursor(Qt::ArrowCursor);
    }
}

QStringList PCBView::availableTools() const {
    return PCBToolRegistry::instance().registeredTools();
}

bool PCBView::isSnappedToPad(QPointF scenePos) {
    if (!scene()) return false;
    QList<QGraphicsItem*> items = scene()->items(scenePos);
    for (auto* item : items) {
        QGraphicsItem* current = item;
        while (current) {
            int t = current->type();
            if (t == QGraphicsItem::UserType + 1 || t == QGraphicsItem::UserType + 2) {
                if (current->scenePos() == scenePos) return true;
            }
            current = current->parentItem();
        }
    }
    return false;
}

QPointF PCBView::snapToGrid(QPointF pos) {
    if (!scene()) return pos;
    // 1. Magnetic Snapping to Pad/Via centers (Smart Routing)
    // This "pulls" the cursor towards pad/via centers for precise routing.
    double magneticRadius = 2.0; // mm
    
    QList<QGraphicsItem*> items = scene()->items(QRectF(pos.x() - magneticRadius, pos.y() - magneticRadius, 
                                                       magneticRadius * 2, magneticRadius * 2));
    
    QGraphicsItem* closestSnapPoint = nullptr;
    double minDistance = magneticRadius + 0.1;

    for (auto* item : items) {
        // Look for Pads or Vias (ItemType::PadType or ItemType::ViaType)
        QGraphicsItem* current = item;
        while (current) {
            int t = current->type();
            if (t == QGraphicsItem::UserType + 1 || t == QGraphicsItem::UserType + 2) { 
                double dist = QLineF(pos, current->scenePos()).length();
                if (dist < minDistance) {
                    minDistance = dist;
                    closestSnapPoint = current;
                }
                break;
            }
            current = current->parentItem();
        }
    }

    if (closestSnapPoint) {
        // Magnetic pull! Return the exact center of the pad/via
        return closestSnapPoint->scenePos();
    }

    // 2. Standard Grid Snapping fallback
    if (!m_snapToGrid) return pos;

    double x = std::round(pos.x() / m_gridSize) * m_gridSize;
    double y = std::round(pos.y() / m_gridSize) * m_gridSize;
    return QPointF(x, y);
}

void PCBView::wheelEvent(QWheelEvent *event) {
    const double scaleFactor = 1.15;
    if (event->angleDelta().y() > 0) {
        scale(scaleFactor, scaleFactor);
        m_zoomFactor *= scaleFactor;
    } else {
        scale(1.0 / scaleFactor, 1.0 / scaleFactor);
        m_zoomFactor /= scaleFactor;
    }
}

void PCBView::mousePressEvent(QMouseEvent *event) {
    setFocus(); // Ensure we have focus for key events

    if (event->button() == Qt::LeftButton && m_showMinimap && minimapRect().contains(event->pos())) {
        m_isMinimapDragging = true;
        panToMinimapPos(event->pos());
        event->accept();
        return;
    }

    if (event->button() == Qt::MiddleButton) {
        m_isPanning = true;
        m_lastPanPoint = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    // Forward to current tool FIRST
    if (m_currentTool) {
        m_currentTool->mousePressEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    // Consistent quick-exit behavior: right-click returns to Select tool,
    // but only if the active tool did not consume the event itself.
    if (event->button() == Qt::RightButton && !event->isAccepted()) {
        if (m_currentTool && m_currentTool->name() != "Select") {
            setCurrentTool("Select");
            emit toolChanged("Select");
        }
        event->accept();
        return;
    }

    // Default behavior
    QGraphicsView::mousePressEvent(event);
}

void PCBView::mouseMoveEvent(QMouseEvent *event) {
    m_hasCursorPos = true;
    m_cursorViewportPos = event->pos();
    if (m_isMinimapDragging) {
        panToMinimapPos(event->pos());
        event->accept();
        return;
    }
    QPointF scenePos = mapToScene(event->pos());
    QPointF gridPos = snapToGrid(scenePos);
    emit coordinatesChanged(gridPos);
    if (m_showRulers || m_showCrosshair) {
        viewport()->update();
    }

    if (m_isPanning) {
        QPoint delta = event->pos() - m_lastPanPoint;
        m_lastPanPoint = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
        return;
    }

    // Auto-scroll during drag
    if (event->buttons() & Qt::LeftButton) {
        updateAutoScroll(event->pos());
    } else {
        stopAutoScroll();
    }

    // Forward to current tool
    if (m_currentTool) {
        m_currentTool->mouseMoveEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    // Default behavior
    QGraphicsView::mouseMoveEvent(event);
}

void PCBView::leaveEvent(QEvent *event) {
    m_hasCursorPos = false;
    if (m_showRulers || m_showCrosshair) viewport()->update();
    QGraphicsView::leaveEvent(event);
}

void PCBView::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && m_isMinimapDragging) {
        m_isMinimapDragging = false;
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        stopAutoScroll();
    }

    if (event->button() == Qt::MiddleButton) {
        m_isPanning = false;
        if (m_currentTool) {
            setCursor(m_currentTool->cursor());
        } else {
            setCursor(Qt::ArrowCursor);
        }
        event->accept();
        return;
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

void PCBView::mouseDoubleClickEvent(QMouseEvent *event) {
    if (m_currentTool) {
        m_currentTool->mouseDoubleClickEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    QGraphicsView::mouseDoubleClickEvent(event);
}

void PCBView::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        if (m_currentTool && m_currentTool->name() != "Select") {
            setCurrentTool("Select");
            emit toolChanged("Select");
            event->accept();
            return;
        } else if (scene()) {
            scene()->clearSelection();
            event->accept();
            return;
        }
    }

    // Forward to current tool FIRST (after global Escape check)
    if (m_currentTool) {
        m_currentTool->keyPressEvent(event);
        if (event->isAccepted()) {
            return;
        }
    }

    auto trySwitchTool = [&](const QString& name) {
        if (PCBToolRegistry::instance().isToolRegistered(name)) {
            setCurrentTool(name);
            emit toolChanged(name);
            event->accept();
            return true;
        }
        return false;
    };

    auto deleteSelection = [&]() -> bool {
        if (!scene()) return false;
        QList<QGraphicsItem*> selected = scene()->selectedItems();
        if (selected.isEmpty()) return false;

        QSet<PCBItem*> itemsToDelete;
        for (QGraphicsItem* it : selected) {
            PCBItem* pcbItem = resolveOwningPCBItem(it);

            if (pcbItem && !pcbItem->isLocked()) {
                itemsToDelete.insert(pcbItem);
            } else if (!pcbItem) {
                if (it->flags() & QGraphicsItem::ItemIsSelectable) {
                    scene()->removeItem(it);
                    delete it;
                }
            }
        }

        QList<PCBItem*> finalItems;
        for (PCBItem* item : itemsToDelete) {
            bool parentInSet = false;
            QGraphicsItem* p = item->parentItem();
            while (p) {
                if (PCBItem* pi = dynamic_cast<PCBItem*>(p)) {
                    if (itemsToDelete.contains(pi)) {
                        parentInSet = true;
                        break;
                    }
                }
                p = p->parentItem();
            }
            if (!parentInSet) finalItems.append(item);
        }

        if (finalItems.isEmpty()) return false;

        scene()->clearSelection();

        if (m_undoStack) {
            m_undoStack->push(new PCBRemoveItemCommand(scene(), finalItems));
        } else {
            for (PCBItem* p : finalItems) {
                scene()->removeItem(p);
                delete p;
            }
        }
        
        emit selectionChanged();
        viewport()->update();
        event->accept();
        return true;
    };

    // 1. Handle Global Multi-key Shortcuts (Undo/Redo/Clipboard)
    if (event->modifiers() & Qt::ControlModifier) {
        switch (event->key()) {
        case Qt::Key_Z:
            if (m_undoStack) {
                if (event->modifiers() & Qt::ShiftModifier) m_undoStack->redo();
                else m_undoStack->undo();
                event->accept();
                return;
            }
            break;
        case Qt::Key_Y:
            if (m_undoStack) {
                m_undoStack->redo();
                event->accept();
                return;
            }
            break;
        case Qt::Key_A:
            // Forward to base class for standard "Select All" or handle manually if needed
            break;
        default:
            break;
        }
    }

    // 2. Single-key hotkeys (schematic-style workflow).
    // MUST check that NO modifier is pressed to avoid clashing with Ctrl+Z etc.
    if (event->modifiers() == Qt::NoModifier) {
        switch (event->key()) {
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
            if (deleteSelection()) return;
            break;
        case Qt::Key_W: if (trySwitchTool("Trace")) return; break;
        case Qt::Key_E: if (trySwitchTool("Erase")) return; break;
        case Qt::Key_D: if (trySwitchTool("Diff Pair")) return; break;
        case Qt::Key_V: if (trySwitchTool("Via")) return; break;
        case Qt::Key_Z: if (trySwitchTool("Zoom Area")) return; break;
        case Qt::Key_M: if (trySwitchTool("Measure")) return; break;
        case Qt::Key_P: if (trySwitchTool("Pad")) return; break;
        case Qt::Key_R: if (trySwitchTool("Rectangle")) return; break;
        case Qt::Key_O: if (trySwitchTool("Polygon Pour")) return; break;
        case Qt::Key_L: if (trySwitchTool("Line")) return; break;
        case Qt::Key_A: if (trySwitchTool("Arc")) return; break;
        case Qt::Key_T: if (trySwitchTool("Length Tuning")) return; break;
        case Qt::Key_C: if (trySwitchTool("Component")) return; break;
        default: break;
        }
    }

    QGraphicsView::keyPressEvent(event);
}

void PCBView::contextMenuEvent(QContextMenuEvent *event) {
    QGraphicsItem* item = itemAt(event->pos());
    PCBItem* pcbItem = item ? resolveOwningPCBItem(item) : nullptr;

    QMenu menu(this);
    if (ThemeManager::theme()) {
        menu.setStyleSheet(ThemeManager::theme()->widgetStylesheet());
    }

    if (!pcbItem) {
        // ─── KiCad 8 Canvas Context Menu (Right click on empty canvas) ──────
        QAction* routeAct = menu.addAction("Route Track");
        routeAct->setShortcut(QKeySequence("X"));
        QAction* viaAct = menu.addAction("Place Via");
        viaAct->setShortcut(QKeySequence("V"));
        menu.addSeparator();
        QAction* addCompAct = menu.addAction("Add Component...");
        addCompAct->setShortcut(QKeySequence("Shift+A"));
        QAction* addPourAct = menu.addAction("Add Copper Pour");
        addPourAct->setShortcut(QKeySequence("Ctrl+Shift+Z"));
        menu.addSeparator();
        QAction* fillZonesAct = menu.addAction("Fill All Zones");
        fillZonesAct->setShortcut(QKeySequence("B"));
        QAction* unfillZonesAct = menu.addAction("Unfill All Zones");
        unfillZonesAct->setShortcut(QKeySequence("Ctrl+B"));
        menu.addSeparator();
        QAction* zoomFitAct = menu.addAction("Zoom Fit");
        zoomFitAct->setShortcut(QKeySequence("Home"));
        QAction* selectAllAct = menu.addAction("Select All");
        selectAllAct->setShortcut(QKeySequence("Ctrl+A"));
        
        QAction* selectedAct = menu.exec(event->globalPos());
        if (selectedAct == routeAct) setCurrentTool("Trace");
        else if (selectedAct == viaAct) setCurrentTool("Via");
        else if (selectedAct == addCompAct) setCurrentTool("Component");
        else if (selectedAct == addPourAct) setCurrentTool("Filled Zone");
        else if (selectedAct == fillZonesAct) {
            for (auto* it : scene()->items()) {
                if (auto* pour = dynamic_cast<CopperPourItem*>(it)) pour->rebuild();
            }
            scene()->update();
        } else if (selectedAct == unfillZonesAct) {
            for (auto* it : scene()->items()) {
                if (auto* pour = dynamic_cast<CopperPourItem*>(it)) pour->setFilled(false);
            }
            scene()->update();
        } else if (selectedAct == zoomFitAct) {
            if (!scene()->items().isEmpty()) {
                fitInView(scene()->itemsBoundingRect(), Qt::KeepAspectRatio);
            }
        } else if (selectedAct == selectAllAct) {
            for (auto* it : scene()->items()) it->setSelected(true);
        }
        return;
    }

    // Ensure item is selected
    if (!pcbItem->isSelected()) {
        scene()->clearSelection();
        pcbItem->setSelected(true);
    }

    QList<QGraphicsItem*> selected = scene()->selectedItems();
    QList<PCBItem*> selectedPCBItems;
    for (auto* it : selected) {
        if (auto* p = dynamic_cast<PCBItem*>(it)) selectedPCBItems.append(p);
    }

    if (selectedPCBItems.isEmpty()) {
        return;
    }

    QAction* rotateAct = menu.addAction("Rotate (90°)");
    rotateAct->setShortcut(QKeySequence("R"));
    
    QAction* deleteAct = menu.addAction("Delete");
    deleteAct->setShortcut(QKeySequence::Delete);

    menu.addSeparator();
    QAction* flipAct = menu.addAction("Flip (Switch Layer)");
    flipAct->setShortcut(QKeySequence("F"));

    QAction* lockAct = menu.addAction("Locked");
    lockAct->setCheckable(true);
    // Check if all selected items are locked
    bool allLocked = true;
    for (auto* it : selectedPCBItems) {
        if (!it->isLocked()) {
            allLocked = false;
            break;
        }
    }
    lockAct->setChecked(allLocked);

    menu.addSeparator();
    QAction* zoomSelAct = menu.addAction("Zoom to Selection");
    
    menu.addSeparator();
    QAction* propsAct = menu.addAction("Properties...");

    // ─── Phase 2: Intelligent Layout Actions ────────────────────────────────
    QAction* fanoutAct = nullptr;
    ComponentItem* targetComp = nullptr;
    if (selectedPCBItems.size() == 1) {
        targetComp = dynamic_cast<ComponentItem*>(selectedPCBItems.first());
        if (targetComp) {
            menu.addSeparator();
            fanoutAct = menu.addAction("Fan-out Wizard...");
        }
    }

    QAction* phaseTuneAct = nullptr;
    QString pNet, nNet;
    if (selectedPCBItems.size() == 1) {
        if (TraceItem* t = dynamic_cast<TraceItem*>(selectedPCBItems.first())) {
            QString net = t->netName();
            if (net.endsWith("_P") || net.endsWith("_N")) {
                menu.addSeparator();
                phaseTuneAct = menu.addAction(QIcon(":/icons/tool_meander.svg"), "Differential Pair Phase Tune");
                pNet = net.endsWith("_P") ? net : net.left(net.size()-2) + "_P";
                nNet = net.endsWith("_N") ? net : net.left(net.size()-2) + "_N";
            }
        }
    }

    QAction* selectedAct = menu.exec(event->globalPos());

    if (selectedAct == fanoutAct && targetComp) {
        FanoutWizardDialog dlg(targetComp, this);
        if (dlg.exec() == QDialog::Accepted) {
            FanoutEngine::generateFanout(scene(), targetComp, dlg.options(), m_undoStack);
        }
    } else if (selectedAct == phaseTuneAct && !pNet.isEmpty()) {
        int tuned = LengthMatchManager::instance().autoTuneDiffPair(pNet, nNet, scene());
        if (tuned > 0) emit statusMessage("Phase tuning applied: meanders added to match lengths.");
        else emit statusMessage("Phase tuning: lengths already matched within tolerance.");
    } else if (selectedAct == rotateAct) {
        QList<PCBItem*> unlocked;
        for (auto* it : selectedPCBItems) {
            if (it && !it->isLocked()) unlocked.append(it);
        }
        if (!unlocked.isEmpty()) {
            if (m_undoStack) {
                m_undoStack->push(new PCBRotateItemCommand(scene(), unlocked, 90));
            } else {
                for (auto* it : unlocked) it->setRotation(it->rotation() + 90);
            }
        }
    } else if (selectedAct == deleteAct) {
        QSet<PCBItem*> itemsToDelete;
        for (auto* it : selected) {
            PCBItem* pcbItem = resolveOwningPCBItem(it);
            if (pcbItem && !pcbItem->isLocked()) {
                itemsToDelete.insert(pcbItem);
            }
        }

        QList<PCBItem*> finalItems;
        for (PCBItem* item : itemsToDelete) {
            bool parentInSet = false;
            QGraphicsItem* p = item->parentItem();
            while (p) {
                if (PCBItem* pi = dynamic_cast<PCBItem*>(p)) {
                    if (itemsToDelete.contains(pi)) {
                        parentInSet = true;
                        break;
                    }
                }
                p = p->parentItem();
            }
            if (!parentInSet) finalItems.append(item);
        }

        if (!finalItems.isEmpty()) {
            scene()->clearSelection();
            if (m_undoStack) {
                m_undoStack->push(new PCBRemoveItemCommand(scene(), finalItems));
            } else {
                for (auto* it : finalItems) {
                    scene()->removeItem(it);
                    delete it;
                }
            }
            emit selectionChanged();
            viewport()->update();
        }
    } else if (selectedAct == flipAct) {
        QList<PCBItem*> unlocked;
        for (auto* it : selectedPCBItems) {
            if (it && !it->isLocked()) unlocked.append(it);
        }
        if (!unlocked.isEmpty()) {
            if (m_undoStack) {
                m_undoStack->push(new PCBFlipItemCommand(scene(), unlocked));
            } else {
                for (auto* it : unlocked) it->setLayer(it->layer() == 0 ? 1 : 0);
            }
        }
    } else if (selectedAct == lockAct) {
        if (m_undoStack) {
            m_undoStack->push(new PCBLockItemCommand(scene(), selectedPCBItems, !allLocked));
        } else {
            bool newLockedState = !allLocked;
            for (auto* item : selectedPCBItems) {
                item->setLocked(newLockedState);
            }
        }
    } else if (selectedAct == zoomSelAct) {
        QRectF selBounds;
        for (QGraphicsItem* it : scene()->selectedItems()) {
            selBounds = selBounds.united(it->sceneBoundingRect());
        }
        if (!selBounds.isEmpty()) {
            fitInView(selBounds, Qt::KeepAspectRatio);
            // Zoom out slightly for padding
            scale(0.8, 0.8);
        }
    }
}

void PCBView::drawBackground(QPainter *painter, const QRectF &rect) {
    PCBTheme* theme = ThemeManager::theme();
    const QColor bgColor = theme ? theme->canvasBackground() : QColor(10, 10, 12);
    const QColor majorGridColor = theme ? theme->gridPrimary() : QColor(80, 80, 90);
    const QColor minorGridColor = theme ? theme->gridSecondary() : QColor(50, 50, 55);

    painter->fillRect(rect, bgColor);

    const double viewScale = qMax(1e-4, static_cast<double>(transform().m11()));

    // Draw subtle board origin (0,0) crosshair when visible
    if (rect.left() <= 0.0 && rect.right() >= 0.0 && rect.top() <= 0.0 && rect.bottom() >= 0.0) {
        QColor axisCol = majorGridColor;
        axisCol.setAlpha(150);
        QPen axisPen(axisCol, 1.0, Qt::DashLine);
        axisPen.setCosmetic(true);
        painter->setPen(axisPen);
        const qreal arm = 8.0 / viewScale;
        painter->drawLine(QPointF(-arm, 0.0), QPointF(arm, 0.0));
        painter->drawLine(QPointF(0.0, -arm), QPointF(0.0, arm));
    }

    // Step down gracefully when zoomed out: hide minor dots first, keep major dots visible
    const double minorStepPx = m_gridSize * viewScale;
    const double majorStepPx = 5.0 * minorStepPx;
    if (majorStepPx < 5.0) {
        return;
    }

    const qreal minorDotR = qMax(0.7, qMin(1.5, minorStepPx * 0.04)) / viewScale;
    const qreal majorDotR = qMax(1.25, qMin(2.4, qMax(minorStepPx, 6.0) * 0.07)) / viewScale;

    const long long xIdxStart = static_cast<long long>(std::floor(rect.left() / m_gridSize));
    const long long xIdxEnd   = static_cast<long long>(std::ceil(rect.right() / m_gridSize));
    const long long yIdxStart = static_cast<long long>(std::floor(rect.top() / m_gridSize));
    const long long yIdxEnd   = static_cast<long long>(std::ceil(rect.bottom() / m_gridSize));

    painter->setPen(Qt::NoPen);
    if (minorStepPx >= 5.0) {
        painter->setBrush(minorGridColor);
        for (long long xi = xIdxStart; xi <= xIdxEnd; ++xi) {
            const qreal x = xi * m_gridSize;
            const bool xMaj = (xi % 5 == 0);
            for (long long yi = yIdxStart; yi <= yIdxEnd; ++yi) {
                if (xMaj && (yi % 5 == 0)) continue;
                painter->drawEllipse(QPointF(x, yi * m_gridSize), minorDotR, minorDotR);
            }
        }
    }

    painter->setBrush(majorGridColor);
    const long long xMajStart = xIdxStart - ((xIdxStart % 5 + 5) % 5);
    const long long yMajStart = yIdxStart - ((yIdxStart % 5 + 5) % 5);
    for (long long xi = xMajStart; xi <= xIdxEnd; xi += 5) {
        const qreal x = xi * m_gridSize;
        for (long long yi = yMajStart; yi <= yIdxEnd; yi += 5) {
            painter->drawEllipse(QPointF(x, yi * m_gridSize), majorDotR, majorDotR);
        }
    }
}

QRectF PCBView::minimapRect() const {
    if (!viewport()) return QRectF();
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    const int mw = 168;
    const int mh = 108;
    if (vw < 420 || vh < 260) return QRectF();
    return QRectF(vw - mw - 14, vh - mh - 14, mw, mh);
}

void PCBView::ensureMinimapCache() {
    if (!scene()) return;
    const QList<QGraphicsItem*> items = scene()->items();
    const int count = items.size();
    if (!m_minimapDirty && count == m_minimapItemCount && !m_minimapCache.isNull()) {
        return;
    }
    m_minimapItemCount = count;
    m_minimapDirty = false;

    QRectF bounds;
    for (QGraphicsItem* it : items) {
        if (!it->isVisible() || it->parentItem() != nullptr) continue;
        if (dynamic_cast<PCBItem*>(it)) {
            const QRectF r = it->sceneBoundingRect();
            if (r.isValid() && r.width() < 5000.0 && r.height() < 5000.0) {
                bounds = bounds.isNull() ? r : bounds.united(r);
            }
        }
    }
    if (bounds.isNull() || bounds.width() < 1.0 || bounds.height() < 1.0) {
        m_minimapSceneBounds = QRectF();
        m_minimapCache = QPixmap();
        return;
    }
    const qreal pad = qMax(bounds.width(), bounds.height()) * 0.08;
    m_minimapSceneBounds = bounds.adjusted(-pad, -pad, pad, pad);

    const QSize cacheSz(168 * 2, 108 * 2);
    m_minimapCache = QPixmap(cacheSz);
    m_minimapCache.setDevicePixelRatio(2.0);
    m_minimapCache.fill(Qt::transparent);

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    QPainter mp(&m_minimapCache);
    mp.setRenderHint(QPainter::Antialiasing, true);

    const QRectF inner(6, 6, 156, 96);
    const qreal sx = inner.width() / qMax(1.0, m_minimapSceneBounds.width());
    const qreal sy = inner.height() / qMax(1.0, m_minimapSceneBounds.height());
    const qreal s = qMin(sx, sy);
    const qreal ox = inner.left() + (inner.width() - m_minimapSceneBounds.width() * s) * 0.5;
    const qreal oy = inner.top() + (inner.height() - m_minimapSceneBounds.height() * s) * 0.5;

    auto toMini = [&](const QRectF& sr) {
        return QRectF(
            ox + (sr.left() - m_minimapSceneBounds.left()) * s,
            oy + (sr.top() - m_minimapSceneBounds.top()) * s,
            qMax(1.2, sr.width() * s),
            qMax(1.2, sr.height() * s));
    };

    // Subtle board bounds silhouette
    const QRectF boardRect = toMini(bounds);
    mp.setPen(QPen(isLight ? QColor(100, 116, 139, 140) : QColor(148, 163, 184, 130), 1.0));
    mp.setBrush(isLight ? QColor(226, 232, 240, 130) : QColor(30, 41, 59, 145));
    mp.drawRoundedRect(boardRect, 2.0, 2.0);

    // Sample up to 900 visible PCB items for fast crisp silhouette
    const int step = qMax(1, count / 900);
    for (int i = 0; i < count; i += step) {
        QGraphicsItem* it = items[i];
        if (!it->isVisible() || it->parentItem() != nullptr) continue;
        auto* pcb = dynamic_cast<PCBItem*>(it);
        if (!pcb) continue;
        const QRectF r = it->sceneBoundingRect();
        if (!r.isValid() || r.width() > 5000.0 || r.height() > 5000.0) continue;
        QColor col;
        if (pcb->itemType() == PCBItem::ComponentType) {
            col = isLight ? QColor(37, 99, 235, 115) : QColor(96, 165, 250, 120);
        } else if (pcb->itemType() == PCBItem::TraceType) {
            col = (pcb->layer() == 0) ? QColor(239, 68, 68, 140) : QColor(59, 130, 246, 140);
        } else if (pcb->itemType() == PCBItem::CopperPourType) {
            col = isLight ? QColor(16, 185, 129, 70) : QColor(52, 211, 153, 65);
        } else {
            continue;
        }
        mp.setPen(Qt::NoPen);
        mp.setBrush(col);
        mp.drawRect(toMini(r));
    }
    mp.end();
}

bool PCBView::panToMinimapPos(const QPoint& vpPos) {
    const QRectF mr = minimapRect();
    if (mr.isEmpty() || m_minimapSceneBounds.isNull()) return false;
    const QRectF inner = mr.adjusted(6, 6, -6, -6);
    const qreal sx = inner.width() / qMax(1.0, m_minimapSceneBounds.width());
    const qreal sy = inner.height() / qMax(1.0, m_minimapSceneBounds.height());
    const qreal s = qMin(sx, sy);
    const qreal ox = inner.left() + (inner.width() - m_minimapSceneBounds.width() * s) * 0.5;
    const qreal oy = inner.top() + (inner.height() - m_minimapSceneBounds.height() * s) * 0.5;
    const qreal sceneX = m_minimapSceneBounds.left() + (vpPos.x() - ox) / s;
    const qreal sceneY = m_minimapSceneBounds.top() + (vpPos.y() - oy) / s;
    centerOn(sceneX, sceneY);
    viewport()->update();
    return true;
}

void PCBView::drawForeground(QPainter *painter, const QRectF &rect) {
    Q_UNUSED(rect);
    const double viewScale = qMax(1e-4, static_cast<double>(transform().m11()));
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    if (vw < 180 || vh < 100) return;

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor pillBg = isLight ? QColor(255, 255, 255, 232) : QColor(15, 23, 42, 212);
    const QColor pillBorder = theme ? theme->panelBorder() : QColor(63, 63, 70);
    const QColor ink = theme ? theme->textSecondary() : QColor(161, 161, 170);
    const QColor barInk = theme ? theme->textColor() : QColor(216, 216, 220);
    const QColor accent = theme ? theme->accentColor() : QColor(59, 130, 246);

    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool drawRulers = m_showRulers && vw >= 400 && vh >= 280;
    const int rulerSz = drawRulers ? 18 : 0;

    // 1. Optional Full-Viewport Precision Crosshair
    if (m_showCrosshair && m_hasCursorPos) {
        QColor chCol = accent;
        chCol.setAlpha(isLight ? 110 : 125);
        painter->setPen(QPen(chCol, 1.0, Qt::DashLine));
        painter->drawLine(QPointF(rulerSz, m_cursorViewportPos.y()), QPointF(vw, m_cursorViewportPos.y()));
        painter->drawLine(QPointF(m_cursorViewportPos.x(), rulerSz), QPointF(m_cursorViewportPos.x(), vh));
    }

    // 2. Live Millimeter / Mil Edge Rulers (Top & Left)
    if (drawRulers) {
        const QColor rulerBg = isLight ? QColor(244, 247, 251, 240) : QColor(18, 24, 34, 235);
        QFont rf = painter->font();
        rf.setPixelSize(9);
        rf.setWeight(QFont::Medium);
        painter->setFont(rf);

        painter->setPen(Qt::NoPen);
        painter->setBrush(rulerBg);
        painter->drawRect(0, 0, vw, rulerSz);
        painter->drawRect(0, rulerSz, rulerSz, vh - rulerSz);

        painter->setPen(QPen(pillBorder, 1.0));
        painter->drawLine(0, rulerSz, vw, rulerSz);
        painter->drawLine(rulerSz, 0, rulerSz, vh);

        const double unitFactor = m_displayMil ? (1000.0 / 25.4) : 1.0; // scene mm -> display unit
        const double pxPerUnit = viewScale / unitFactor;
        static const double kRulerSteps[] = {0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0};
        double majorUnit = 10.0;
        for (double st : kRulerSteps) {
            majorUnit = st;
            if (st * pxPerUnit >= 54.0) break;
        }
        const double majorMm = majorUnit / unitFactor;
        const double minorMm = majorMm / 5.0;

        const QPointF topLeftScene = mapToScene(QPoint(rulerSz, rulerSz));
        const QPointF botRightScene = mapToScene(QPoint(vw, vh));

        // Top horizontal ruler ticks
        const double startX = std::floor(topLeftScene.x() / minorMm) * minorMm;
        for (double sx = startX; sx <= botRightScene.x() + minorMm; sx += minorMm) {
            const double px = mapFromScene(QPointF(sx, 0.0)).x();
            if (px < rulerSz || px > vw) continue;
            const double uVal = sx * unitFactor;
            const bool isMajor = std::abs(std::fmod(std::abs(uVal) + majorUnit * 0.001, majorUnit)) < majorUnit * 0.05;
            painter->setPen(QPen(isMajor ? barInk : ink, 1.0));
            painter->drawLine(QPointF(px, isMajor ? 5.0 : 12.0), QPointF(px, rulerSz));
            if (isMajor) {
                painter->setPen(ink);
                painter->drawText(QPointF(px + 3.0, 11.0), QString::number(qRound(uVal)));
            }
        }

        // Left vertical ruler ticks
        const double startY = std::floor(topLeftScene.y() / minorMm) * minorMm;
        for (double sy = startY; sy <= botRightScene.y() + minorMm; sy += minorMm) {
            const double py = mapFromScene(QPointF(0.0, sy)).y();
            if (py < rulerSz || py > vh) continue;
            const double uVal = sy * unitFactor;
            const bool isMajor = std::abs(std::fmod(std::abs(uVal) + majorUnit * 0.001, majorUnit)) < majorUnit * 0.05;
            painter->setPen(QPen(isMajor ? barInk : ink, 1.0));
            painter->drawLine(QPointF(isMajor ? 5.0 : 12.0, py), QPointF(rulerSz, py));
            if (isMajor) {
                painter->save();
                painter->translate(11.0, py + 3.0);
                painter->rotate(-90.0);
                painter->setPen(ink);
                painter->drawText(QPointF(0, 0), QString::number(qRound(uVal)));
                painter->restore();
            }
        }

        // Live cursor tracker tick on both rulers
        if (m_hasCursorPos) {
            painter->setPen(QPen(accent, 2.0));
            if (m_cursorViewportPos.x() >= rulerSz) {
                painter->drawLine(QPointF(m_cursorViewportPos.x(), 0), QPointF(m_cursorViewportPos.x(), rulerSz));
            }
            if (m_cursorViewportPos.y() >= rulerSz) {
                painter->drawLine(QPointF(0, m_cursorViewportPos.y()), QPointF(rulerSz, m_cursorViewportPos.y()));
            }
        }

        // Top-left corner unit badge
        painter->setPen(Qt::NoPen);
        painter->setBrush(rulerBg);
        painter->drawRect(0, 0, rulerSz, rulerSz);
        painter->setPen(QPen(pillBorder, 1.0));
        painter->drawLine(0, rulerSz, rulerSz, rulerSz);
        painter->drawLine(rulerSz, 0, rulerSz, rulerSz);
        painter->setPen(accent);
        painter->drawText(QRectF(0, 0, rulerSz, rulerSz), Qt::AlignCenter, m_displayMil ? "mil" : "mm");
    }

    // 3. Bottom-Left Dynamic Viewport Scale Bar
    const double unitFactor = m_displayMil ? (1000.0 / 25.4) : 1.0;
    const double pxPerUnit = viewScale / unitFactor;
    static const double kStepsMm[] = {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0};
    static const double kStepsMil[] = {5.0, 10.0, 25.0, 50.0, 100.0, 250.0, 500.0, 1000.0, 2000.0, 5000.0};
    double chosenVal = 10.0;
    if (m_displayMil) {
        for (double step : kStepsMil) {
            const double px = step * pxPerUnit;
            chosenVal = step;
            if (px >= 56.0 && px <= 145.0) break;
            if (px > 145.0) break;
        }
    } else {
        for (double step : kStepsMm) {
            const double px = step * viewScale;
            chosenVal = step;
            if (px >= 56.0 && px <= 145.0) break;
            if (px > 145.0) break;
        }
    }
    const double barPx = qBound(42.0, chosenVal * pxPerUnit, 160.0);

    QString scaleLabel;
    if (m_displayMil) {
        scaleLabel = (chosenVal >= 1000.0)
            ? QString("%1 in").arg(chosenVal / 1000.0, 0, 'f', chosenVal == 1000.0 ? 0 : 1)
            : QString("%1 mil").arg(qRound(chosenVal));
    } else if (chosenVal < 1.0) {
        scaleLabel = QString("%1 um").arg(qRound(chosenVal * 1000.0));
    } else if (chosenVal == std::floor(chosenVal)) {
        scaleLabel = QString("%1 mm").arg(static_cast<int>(chosenVal));
    } else {
        scaleLabel = QString("%1 mm").arg(chosenVal, 0, 'f', 1);
    }

    const int padX = 10;
    const int pillW = static_cast<int>(barPx) + padX * 2;
    const int pillH = 26;
    const QRectF pillRect(rulerSz + 12, vh - pillH - 12, pillW, pillH);

    painter->setPen(QPen(pillBorder, 1.0));
    painter->setBrush(pillBg);
    painter->drawRoundedRect(pillRect, 5.0, 5.0);

    const qreal x0 = pillRect.left() + padX;
    const qreal x1 = x0 + barPx;
    const qreal yBar = pillRect.bottom() - 6.0;
    painter->setPen(QPen(barInk, 1.4));
    painter->drawLine(QPointF(x0, yBar), QPointF(x1, yBar));
    painter->drawLine(QPointF(x0, yBar - 4.0), QPointF(x0, yBar + 1.0));
    painter->drawLine(QPointF(x1, yBar - 4.0), QPointF(x1, yBar + 1.0));

    QFont f = painter->font();
    f.setPointSizeF(8.0);
    f.setWeight(QFont::DemiBold);
    painter->setFont(f);
    painter->setPen(ink);
    painter->drawText(QRectF(pillRect.left(), pillRect.top() + 1.0, pillRect.width(), 14.0),
                      Qt::AlignCenter, scaleLabel);

    // 4. Top-Right Live Telemetry HUD Pill
    {
        const int activeLayerId = PCBLayerManager::instance().activeLayerId();
        PCBLayer* activeLyr = PCBLayerManager::instance().layer(activeLayerId);
        const QString layerName = activeLyr ? activeLyr->name() : QStringLiteral("F.Cu");
        const QColor layerCol = activeLyr ? activeLyr->color() : accent;
        const QString toolName = m_currentTool ? m_currentTool->name() : QStringLiteral("Select");
        const int zoomPct = qMax(1, qRound(viewScale * 10.0));
        const QString hudText = QStringLiteral("%1  ·  %2  ·  %3%  ·  %4")
            .arg(layerName, toolName)
            .arg(zoomPct)
            .arg(m_snapToGrid ? QStringLiteral("Snap") : QStringLiteral("Free"));

        QFont hf = painter->font();
        hf.setPixelSize(11);
        hf.setWeight(QFont::Medium);
        painter->setFont(hf);
        const QRectF textBr = painter->fontMetrics().boundingRect(hudText);
        const qreal hudW = textBr.width() + 34.0;
        const qreal hudH = 24.0;
        const QRectF hudRect(vw - hudW - 12.0, rulerSz + 10.0, hudW, hudH);

        painter->setPen(QPen(pillBorder, 1.0));
        painter->setBrush(pillBg);
        painter->drawRoundedRect(hudRect, 6.0, 6.0);

        // Active layer color dot
        painter->setPen(Qt::NoPen);
        painter->setBrush(layerCol);
        painter->drawEllipse(QPointF(hudRect.left() + 12.0, hudRect.center().y()), 4.2, 4.2);

        painter->setPen(barInk);
        painter->drawText(QRectF(hudRect.left() + 22.0, hudRect.top(), hudW - 28.0, hudH),
                          Qt::AlignVCenter | Qt::AlignLeft, hudText);
    }

    // 5. Bottom-Right Interactive Board Navigator Minimap
    if (m_showMinimap) {
        ensureMinimapCache();
        const QRectF mr = minimapRect();
        if (!mr.isEmpty() && !m_minimapCache.isNull() && !m_minimapSceneBounds.isNull()) {
            painter->setPen(QPen(pillBorder, 1.0));
            painter->setBrush(pillBg);
            painter->drawRoundedRect(mr, 6.0, 6.0);
            painter->drawPixmap(mr.topLeft(), m_minimapCache);

            // Draw live viewport rectangle inside minimap
            const QRectF inner = mr.adjusted(6, 6, -6, -6);
            const qreal sx = inner.width() / qMax(1.0, m_minimapSceneBounds.width());
            const qreal sy = inner.height() / qMax(1.0, m_minimapSceneBounds.height());
            const qreal s = qMin(sx, sy);
            const qreal ox = inner.left() + (inner.width() - m_minimapSceneBounds.width() * s) * 0.5;
            const qreal oy = inner.top() + (inner.height() - m_minimapSceneBounds.height() * s) * 0.5;

            const QRectF visScene = mapToScene(viewport()->rect()).boundingRect();
            QRectF vpMini(
                ox + (visScene.left() - m_minimapSceneBounds.left()) * s,
                oy + (visScene.top() - m_minimapSceneBounds.top()) * s,
                visScene.width() * s,
                visScene.height() * s);
            vpMini = vpMini.intersected(inner);
            if (!vpMini.isEmpty()) {
                QColor vpFill = accent;
                vpFill.setAlpha(36);
                painter->setPen(QPen(accent, 1.5));
                painter->setBrush(vpFill);
                painter->drawRect(vpMini);
            }
        }
    }

    painter->restore();
}

void PCBView::handleAutoScroll() {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + m_autoScrollDelta.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() + m_autoScrollDelta.y());

    // Update tool to handle new mouse position after scroll
    QPoint pos = mapFromGlobal(QCursor::pos());
    QMouseEvent mouseEvent(QEvent::MouseMove, pos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    mouseMoveEvent(&mouseEvent);
}

void PCBView::updateAutoScroll(const QPoint& pos) {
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

void PCBView::stopAutoScroll() {
    if (m_autoScrollTimer->isActive()) m_autoScrollTimer->stop();
    m_autoScrollDelta = QPoint(0, 0);
}
