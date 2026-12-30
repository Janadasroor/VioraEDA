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
    QPointF scenePos = mapToScene(event->pos());
    QPointF gridPos = snapToGrid(scenePos);
    emit coordinatesChanged(gridPos);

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

void PCBView::mouseReleaseEvent(QMouseEvent *event) {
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

void PCBView::drawForeground(QPainter *painter, const QRectF &rect) {
    Q_UNUSED(rect);
    const double viewScale = qMax(1e-4, static_cast<double>(transform().m11()));
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    if (vw < 180 || vh < 100) return;

    // Choose a clean physical length whose on-screen width sits in [56, 145] px
    static const double kStepsMm[] = {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0};
    double chosenMm = 10.0;
    for (double step : kStepsMm) {
        const double px = step * viewScale;
        chosenMm = step;
        if (px >= 56.0 && px <= 145.0) break;
        if (px > 145.0) break;
    }
    const double barPx = qBound(42.0, chosenMm * viewScale, 160.0);

    QString label;
    if (chosenMm < 1.0) {
        label = QString("%1 um").arg(qRound(chosenMm * 1000.0));
    } else if (chosenMm == std::floor(chosenMm)) {
        label = QString("%1 mm").arg(static_cast<int>(chosenMm));
    } else {
        label = QString("%1 mm").arg(chosenMm, 0, 'f', 1);
    }

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor pillBg = isLight ? QColor(255, 255, 255, 228) : QColor(15, 23, 42, 205);
    const QColor pillBorder = theme ? theme->panelBorder() : QColor(63, 63, 70);
    const QColor ink = theme ? theme->textSecondary() : QColor(161, 161, 170);
    const QColor barInk = theme ? theme->textColor() : QColor(216, 216, 220);

    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const int padX = 10;
    const int pillW = static_cast<int>(barPx) + padX * 2;
    const int pillH = 26;
    const QRectF pillRect(12, vh - pillH - 12, pillW, pillH);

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
                      Qt::AlignCenter, label);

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
