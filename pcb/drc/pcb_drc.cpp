/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_drc.h"
#include "pcb_item.h"
#include "trace_item.h"
#include "via_item.h"
#include "pad_item.h"
#include <iostream>
#include "component_item.h"
#include "../../footprints/footprint_library.h"
#include "copper_pour_item.h"
#include "ratsnest_item.h"
#include "pcb_layer.h"
#include "net_class.h"
#include <QGraphicsItem>
#include <QtMath>
#include <QDebug>
#include <QSet>
#include <QPainterPathStroker>
#include <QGraphicsSimpleTextItem>
#include <algorithm>

namespace {
int copperLayerOrderIndex(int layerId) {
    if (layerId == PCBLayerManager::TopCopper) return 0;
    if (layerId >= 101 && layerId <= 130) return layerId - 100;
    if (layerId == PCBLayerManager::BottomCopper) return 1000;
    return -1;
}

template <typename T>
class SpatialHashGrid {
public:
    SpatialHashGrid(double cellSize = 5.0) : m_cellSize(cellSize) {}

    QPair<int, int> cellKey(QPointF p) const {
        return { static_cast<int>(std::floor(p.x() / m_cellSize)),
                 static_cast<int>(std::floor(p.y() / m_cellSize)) };
    }

    void insert(QPointF p, const T& item) {
        m_grid[cellKey(p)].append(item);
    }

    void insertBox(QRectF rect, const T& item) {
        int minX = static_cast<int>(std::floor(rect.left() / m_cellSize));
        int maxX = static_cast<int>(std::floor(rect.right() / m_cellSize));
        int minY = static_cast<int>(std::floor(rect.top() / m_cellSize));
        int maxY = static_cast<int>(std::floor(rect.bottom() / m_cellSize));

        for (int x = minX; x <= maxX; ++x) {
            for (int y = minY; y <= maxY; ++y) {
                m_grid[{x, y}].append(item);
            }
        }
    }

    QList<T> queryBox(QRectF rect) const {
        QList<T> results;
        int minX = static_cast<int>(std::floor(rect.left() / m_cellSize));
        int maxX = static_cast<int>(std::floor(rect.right() / m_cellSize));
        int minY = static_cast<int>(std::floor(rect.top() / m_cellSize));
        int maxY = static_cast<int>(std::floor(rect.bottom() / m_cellSize));

        QSet<T> seen;
        for (int x = minX; x <= maxX; ++x) {
            for (int y = minY; y <= maxY; ++y) {
                auto it = m_grid.find({x, y});
                if (it != m_grid.end()) {
                    for (const auto& item : it.value()) {
                        if (!seen.contains(item)) {
                            seen.insert(item);
                            results.append(item);
                        }
                    }
                }
            }
        }
        return results;
    }

private:
    double m_cellSize;
    QHash<QPair<int, int>, QList<T>> m_grid;
};
}

// ============================================================================
// PCBDRC Implementation
// ============================================================================

PCBDRC::PCBDRC(QObject* parent)
    : QObject(parent)
{
}

void PCBDRC::runFullCheck(QGraphicsScene* scene) {
    if (!scene) return;

    emit checkStarted();
    m_violations.clear();

    emit checkProgress(0, "Starting DRC...");

    emit checkProgress(10, "Checking clearances & short circuits...");
    checkClearances(scene);

    emit checkProgress(40, "Checking trace widths...");
    checkTraceWidths(scene);

    emit checkProgress(60, "Checking connectivity...");
    checkUnconnectedNets(scene);

    emit checkProgress(70, "Checking drill sizes & clearances...");
    checkDrillSizes(scene);
    checkDrillClearance(scene);

    emit checkProgress(80, "Checking manufacturing rules...");
    checkManufacturingRules(scene);

    emit checkProgress(85, "Checking for floating copper...");
    checkFloatingCopper(scene);

    emit checkProgress(88, "Checking board edge clearance...");
    checkBoardEdge(scene);

    emit checkProgress(91, "Checking acute trace angles...");
    checkAcuteAngles(scene);

    emit checkProgress(94, "Checking for stub traces...");
    checkStubs(scene);

    emit checkProgress(97, "Checking for via-in-pad...");
    checkViaInPad(scene);

    emit checkProgress(99, "Checking redundant overlaps...");
    checkOverlaps(scene);

    emit checkProgress(100, "DRC complete");
    emit checkCompleted(errorCount(), warningCount());

    qDebug() << "DRC complete:" << m_violations.size() << "violations found"
             << "(" << errorCount() << "errors," << warningCount() << "warnings)";
}

void PCBDRC::runQuickCheck(QGraphicsScene* scene) {
    if (!scene) return;

    emit checkStarted();
    m_violations.clear();

    checkClearances(scene);
    checkTraceWidths(scene);

    emit checkCompleted(errorCount(), warningCount());
}

int PCBDRC::errorCount() const {
    int count = 0;
    for (const DRCViolation& v : m_violations) {
        if (v.severity() == DRCViolation::Error) count++;
    }
    return count;
}

int PCBDRC::warningCount() const {
    int count = 0;
    for (const DRCViolation& v : m_violations) {
        if (v.severity() == DRCViolation::Warning) count++;
    }
    return count;
}

void PCBDRC::addViolation(const DRCViolation& violation) {
    m_violations.append(violation);
    emit violationFound(violation);
}

bool PCBDRC::checkItemClearance(PCBItem* item1, PCBItem* item2, double minClearance, QPointF& violationPos) {
    if (item1 == item2) return false;

    auto itemsOverlapLayers = [](PCBItem* a, PCBItem* b) {
        // If they share a primary layer, they definitely overlap if it's copper
        if (a->layer() == b->layer()) {
            const PCBLayer* lay = PCBLayerManager::instance().layer(a->layer());
            return lay && lay->isCopperLayer();
        }

        // Check through-hole pads (all copper layers) and via spans (respecting blind/buried vias)
        const PadItem* padA = dynamic_cast<const PadItem*>(a);
        const PadItem* padB = dynamic_cast<const PadItem*>(b);
        const ViaItem* viaA = dynamic_cast<const ViaItem*>(a);
        const ViaItem* viaB = dynamic_cast<const ViaItem*>(b);

        const bool aIsTHPad = (padA && padA->drillSize() > 0.001);
        const bool bIsTHPad = (padB && padB->drillSize() > 0.001);

        if (aIsTHPad && bIsTHPad) return true;
        if (aIsTHPad) {
            if (viaB) return true;
            const PCBLayer* layerB = PCBLayerManager::instance().layer(b->layer());
            return layerB && layerB->isCopperLayer();
        }
        if (bIsTHPad) {
            if (viaA) return true;
            const PCBLayer* layerA = PCBLayerManager::instance().layer(a->layer());
            return layerA && layerA->isCopperLayer();
        }
        if (viaA && viaB) {
            return viaA->spansLayer(viaB->startLayer()) ||
                   viaA->spansLayer(viaB->endLayer()) ||
                   viaB->spansLayer(viaA->startLayer()) ||
                   viaB->spansLayer(viaA->endLayer());
        }
        if (viaA) {
            const PCBLayer* layerB = PCBLayerManager::instance().layer(b->layer());
            return layerB && layerB->isCopperLayer() && viaA->spansLayer(b->layer());
        }
        if (viaB) {
            const PCBLayer* layerA = PCBLayerManager::instance().layer(a->layer());
            return layerA && layerA->isCopperLayer() && viaB->spansLayer(a->layer());
        }

        return false;
    };

    if (!itemsOverlapLayers(item1, item2)) return false;
    
    // Skip items on the same net (they can touch/overlap)
    if (!item1->netName().isEmpty() && item1->netName() == item2->netName()) return false;

    // Skip compound/multi-primitive pads belonging to the same footprint pin number
    if (auto* pA = dynamic_cast<PadItem*>(item1)) {
        if (auto* pB = dynamic_cast<PadItem*>(item2)) {
            if (pA->parentItem() && pA->parentItem() == pB->parentItem() &&
                pA->model() && pB->model() &&
                !pA->model()->number().isEmpty() &&
                pA->model()->number() == pB->model()->number()) {
                return false;
            }
        }
    }

    QPainterPath path1 = item1->sceneTransform().map(item1->shape());
    QPainterPath path2 = item2->sceneTransform().map(item2->shape());

    // 1. Direct short circuit check
    if (path1.intersects(path2)) {
        QPainterPath inter = path1.intersected(path2);
        violationPos = inter.isEmpty() ? item1->scenePos() : inter.pointAtPercent(0.5);
        return true;
    }

    // 2. Accurate spacing check using expansion
    QPainterPathStroker stroker;
    stroker.setWidth(minClearance * 2.0);
    stroker.setCapStyle(Qt::RoundCap);
    stroker.setJoinStyle(Qt::RoundJoin);

    QPainterPath expanded = stroker.createStroke(path1);
    if (expanded.intersects(path2)) {
        violationPos = (item1->scenePos() + item2->scenePos()) / 2.0;
        return true;
    }

    return false;
}

QList<QPointF> PCBDRC::findLiveViolations(PCBItem* item, double clearance) {
    QList<QPointF> results;
    if (!item || !item->scene()) return results;

    // Use a bounding rect expanded by clearance to find potential candidates
    QRectF searchRect = item->sceneBoundingRect().adjusted(-clearance, -clearance, clearance, clearance);
    QList<QGraphicsItem*> candidates = item->scene()->items(searchRect);

    for (QGraphicsItem* otherItem : candidates) {
        PCBItem* otherPcbItem = dynamic_cast<PCBItem*>(otherItem);
        if (!otherPcbItem || otherPcbItem == item) continue;

        QPointF violationPos;
        if (checkItemClearance(item, otherPcbItem, clearance, violationPos)) {
            results.append(violationPos);
        }
    }

    return results;
}

void PCBDRC::checkClearances(QGraphicsScene* scene) {
    QList<QGraphicsItem*> allItems = scene->items();
    QList<PCBItem*> copperItems;

    for (auto* item : allItems) {
        PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
        if (!pcbItem) continue;

        // Only check physical primitives that carry copper
        PCBItem::ItemType type = pcbItem->itemType();
        if (type == PCBItem::PadType || type == PCBItem::ViaType || 
            type == PCBItem::TraceType || type == PCBItem::CopperPourType) {
            copperItems.append(pcbItem);
        }
    }

    double globalMinClearance = m_rules.minClearance();
    double maxClearance = globalMinClearance;

    // Include custom net/class-pair clearance rules in the spatial search radius
    for (const auto& rule : NetClassManager::instance().clearanceRules()) {
        maxClearance = std::max(maxClearance, rule.clearance);
    }

    // Build Spatial Hash Grid once in O(N) and track max net-class clearance for symmetric queries
    SpatialHashGrid<PCBItem*> spatialGrid(5.0);
    for (PCBItem* item : copperItems) {
        spatialGrid.insertBox(item->sceneBoundingRect(), item);
        if (!item->netName().isEmpty()) {
            maxClearance = std::max(maxClearance,
                NetClassManager::instance().getClassForNet(item->netName()).clearance);
        }
    }

    for (int i = 0; i < copperItems.size(); ++i) {
        PCBItem* item1 = copperItems[i];
        
        // Determine specific clearance for this item's net
        double itemClearance = globalMinClearance;
        if (!item1->netName().isEmpty()) {
            itemClearance = NetClassManager::instance().getClassForNet(item1->netName()).clearance;
        }
        
        // Spatial search expanded by maxClearance so asymmetric higher-clearance neighbors are not missed
        QRectF searchRect = item1->sceneBoundingRect().adjusted(-maxClearance, -maxClearance, maxClearance, maxClearance);
        QList<PCBItem*> neighbors = spatialGrid.queryBox(searchRect);

        for (PCBItem* item2 : neighbors) {
            if (item1 >= item2) continue; // Symmetric check only once with 0 string overhead
            
            // Only primitives
            PCBItem::ItemType type2 = item2->itemType();
            if (type2 != PCBItem::PadType && type2 != PCBItem::ViaType && 
                type2 != PCBItem::TraceType && type2 != PCBItem::CopperPourType) continue;

            // Use the larger clearance requirement of the two nets
            double clearance2 = globalMinClearance;
            if (!item2->netName().isEmpty()) {
                clearance2 = NetClassManager::instance().getClassForNet(item2->netName()).clearance;
            }
            double requiredClearance = std::max(itemClearance, clearance2);

            // Custom rule override (net/class pair) can enforce a specific clearance.
            bool customMatched = false;
            const double custom = NetClassManager::instance().getCustomClearanceForNets(
                item1->netName(), item2->netName(), &customMatched);
            if (customMatched) {
                requiredClearance = custom;
            }

            QPointF violationPos;
            if (checkItemClearance(item1, item2, requiredClearance, violationPos)) {
                QPainterPath p1 = item1->sceneTransform().map(item1->shape());
                QPainterPath p2 = item2->sceneTransform().map(item2->shape());
                bool isShort = p1.intersects(p2);
                
                if (isShort) {
                    std::cerr << "!!! SHORT CIRCUIT DETECTED: net1=" << item1->netName().toStdString() 
                              << " (" << item1->itemTypeName().toStdString() << " layer=" << item1->layer() << ")"
                              << " net2=" << item2->netName().toStdString()
                              << " (" << item2->itemTypeName().toStdString() << " layer=" << item2->layer() << ")"
                              << " at position=" << violationPos.x() << "," << violationPos.y() << std::endl;
                    if (auto* trace1 = dynamic_cast<TraceItem*>(item1)) {
                        std::cerr << "  Trace1 start=(" << trace1->startPoint().x() << "," << trace1->startPoint().y() 
                                  << ") end=(" << trace1->endPoint().x() << "," << trace1->endPoint().y() << ")" << std::endl;
                    }
                    if (auto* trace2 = dynamic_cast<TraceItem*>(item2)) {
                        std::cerr << "  Trace2 start=(" << trace2->startPoint().x() << "," << trace2->startPoint().y() 
                                  << ") end=(" << trace2->endPoint().x() << "," << trace2->endPoint().y() << ")" << std::endl;
                    }
                    if (auto* pad1 = dynamic_cast<PadItem*>(item1)) {
                        auto* comp1 = dynamic_cast<ComponentItem*>(pad1->parentItem());
                        std::cerr << "  Pad1 component=" << (comp1 ? comp1->name().toStdString() : "")
                                  << " num=" << (pad1->model() ? pad1->model()->number().toStdString() : "") << " sceneBoundingRect=(" << pad1->sceneBoundingRect().x()
                                  << "," << pad1->sceneBoundingRect().y() << "," << pad1->sceneBoundingRect().width()
                                  << "," << pad1->sceneBoundingRect().height() << ")" << std::endl;
                    }
                    if (auto* pad2 = dynamic_cast<PadItem*>(item2)) {
                        auto* comp2 = dynamic_cast<ComponentItem*>(pad2->parentItem());
                        std::cerr << "  Pad2 component=" << (comp2 ? comp2->name().toStdString() : "")
                                  << " num=" << (pad2->model() ? pad2->model()->number().toStdString() : "") << " sceneBoundingRect=(" << pad2->sceneBoundingRect().x()
                                  << "," << pad2->sceneBoundingRect().y() << "," << pad2->sceneBoundingRect().width()
                                  << "," << pad2->sceneBoundingRect().height() << ")" << std::endl;
                    }
                    addViolation(DRCViolation(
                        DRCViolation::ShortCircuit,
                        DRCViolation::Error,
                        QString("Short circuit: '%1' and '%2' (%3 and %4)")
                            .arg(item1->netName().isEmpty() ? "No Net" : item1->netName())
                            .arg(item2->netName().isEmpty() ? "No Net" : item2->netName())
                            .arg(item1->itemTypeName())
                            .arg(item2->itemTypeName()),
                        violationPos,
                        item1->idString(),
                        item2->idString()
                    ));
                } else {
                    addViolation(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Warning,
                        QString("Clearance violation: %1 vs %2 (req %3mm%4)")
                            .arg(item1->itemTypeName())
                            .arg(item2->itemTypeName())
                            .arg(requiredClearance)
                            .arg(customMatched ? ", custom rule" : ""),
                        violationPos,
                        item1->idString(),
                        item2->idString()
                    ));
                }
            }
        }

        if (i % 50 == 0) {
            emit checkProgress(10 + (int)(30.0 * i / copperItems.size()), "Checking clearances...");
        }
    }
}

void PCBDRC::checkTraceWidths(QGraphicsScene* scene) {
    int count = 0;
    QList<QGraphicsItem*> items = scene->items();
    for (QGraphicsItem* item : items) {
        TraceItem* trace = dynamic_cast<TraceItem*>(item);
        if (!trace) continue;

        double width = trace->width();
        double minWidth = m_rules.minTraceWidth();
        
        // Use net class specific rule if available
        if (!trace->netName().isEmpty()) {
            minWidth = NetClassManager::instance().getClassForNet(trace->netName()).traceWidth;
        }

        if (width < minWidth - 0.001) { // Fuzzy compare
            addViolation(DRCViolation(
                DRCViolation::MinTraceWidth,
                DRCViolation::Error,
                QString("Trace width %1mm below required %2mm for net '%3'")
                    .arg(width, 0, 'f', 3)
                    .arg(minWidth, 0, 'f', 3)
                    .arg(trace->netName()),
                trace->scenePos(),
                trace->idString()
            ));
        }

        const double maxWidth = m_rules.maxTraceWidth();
        if (maxWidth > 0.0 && width > maxWidth + 0.001) {
            addViolation(DRCViolation(
                DRCViolation::MinTraceWidth,
                DRCViolation::Warning,
                QString("Trace width %1mm exceeds maximum %2mm for net '%3'")
                    .arg(width, 0, 'f', 3)
                    .arg(maxWidth, 0, 'f', 3)
                    .arg(trace->netName()),
                trace->scenePos(),
                trace->idString()
            ));
        }
        
        count++;
        if (count % 20 == 0) {
            emit checkProgress(40 + (int)(20.0 * count / items.size()), "Checking trace widths...");
        }
    }
}

void PCBDRC::checkUnconnectedNets(QGraphicsScene* scene) {
    if (!scene) return;

    // 1. Collect any explicit airwires (RatsnestItems) already present in the scene.
    QMap<QString, int> airwireCount;

    for (QGraphicsItem* item : scene->items()) {
        if (RatsnestItem* rats = dynamic_cast<RatsnestItem*>(item)) {
            QString foundNet = rats->netName();
            if (foundNet.isEmpty() || foundNet == "No Net") {
                const QPointF probePoints[3] = {
                    rats->mapToScene(rats->p1()),
                    rats->mapToScene(rats->p2()),
                    rats->sceneBoundingRect().center()
                };
                for (const QPointF& pt : probePoints) {
                    const QRectF probe(pt.x() - 0.5, pt.y() - 0.5, 1.0, 1.0);
                    for (auto* cand : scene->items(probe)) {
                        if (cand == rats) continue;
                        if (PCBItem* pcb = dynamic_cast<PCBItem*>(cand)) {
                            if (!pcb->netName().isEmpty() && pcb->netName() != "No Net") {
                                foundNet = pcb->netName();
                                break;
                            }
                        }
                    }
                    if (!foundNet.isEmpty() && foundNet != "No Net") break;
                }
            }
            if (!foundNet.isEmpty() && foundNet != "No Net") {
                airwireCount[foundNet]++;
            }
        }
    }

    // 2. Independently verify copper connectivity per net so DRC catches
    //    unconnected nets even when ratsnest items have not been rebuilt.
    struct NetCopperGroup {
        QList<PadItem*> pads;
        QList<TraceItem*> traces;
        QList<ViaItem*> vias;
        QList<CopperPourItem*> pours;
    };
    QMap<QString, NetCopperGroup> netGroups;

    for (QGraphicsItem* item : scene->items()) {
        if (!item) continue;
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            const QString net = pad->netName();
            if (!net.isEmpty() && net != "No Net") netGroups[net].pads.append(pad);
        } else if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            const QString net = trace->netName();
            if (!net.isEmpty() && net != "No Net") netGroups[net].traces.append(trace);
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            const QString net = via->netName();
            if (!net.isEmpty() && net != "No Net") netGroups[net].vias.append(via);
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            const QString net = pour->netName();
            if (pour->filled() && !net.isEmpty() && net != "No Net") netGroups[net].pours.append(pour);
        }
    }

    auto pointToSegDist = [](const QPointF& p, const QPointF& a, const QPointF& b) -> double {
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double lenSq = dx * dx + dy * dy;
        if (lenSq < 1e-12) return QLineF(p, a).length();
        const double t = qBound(0.0, ((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / lenSq, 1.0);
        return QLineF(p, QPointF(a.x() + t * dx, a.y() + t * dy)).length();
    };

    auto segToSegDist = [&pointToSegDist](const QPointF& a1, const QPointF& a2,
                                          const QPointF& b1, const QPointF& b2) -> double {
        QPointF inter;
        if (QLineF(a1, a2).intersects(QLineF(b1, b2), &inter) == QLineF::BoundedIntersection) {
            return 0.0;
        }
        return std::min({
            pointToSegDist(a1, b1, b2),
            pointToSegDist(a2, b1, b2),
            pointToSegDist(b1, a1, a2),
            pointToSegDist(b2, a1, a2)
        });
    };

    auto viasOverlapLayers = [](const ViaItem* v1, const ViaItem* v2) -> bool {
        const int a1 = copperLayerOrderIndex(v1->startLayer());
        const int a2 = copperLayerOrderIndex(v1->endLayer());
        const int b1 = copperLayerOrderIndex(v2->startLayer());
        const int b2 = copperLayerOrderIndex(v2->endLayer());
        if (a1 < 0 || a2 < 0 || b1 < 0 || b2 < 0) return true;
        return std::max(std::min(a1, a2), std::min(b1, b2)) <=
               std::min(std::max(a1, a2), std::max(b1, b2));
    };

    for (auto it = netGroups.begin(); it != netGroups.end(); ++it) {
        const NetCopperGroup& g = it.value();
        if (g.pads.size() < 2) continue;

        const int nPads = g.pads.size();
        const int nTraces = g.traces.size();
        const int nVias = g.vias.size();
        const int nPours = g.pours.size();
        const int totalNodes = nPads + nTraces + nVias + nPours;
        const int offTrace = nPads;
        const int offVia = offTrace + nTraces;
        const int offPour = offVia + nVias;

        QVector<int> parent(totalNodes);
        for (int i = 0; i < totalNodes; ++i) parent[i] = i;

        std::function<int(int)> findRoot = [&](int x) -> int {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];
                x = parent[x];
            }
            return x;
        };
        auto unite = [&](int a, int b) {
            int ra = findRoot(a), rb = findRoot(b);
            if (ra != rb) parent[ra] = rb;
        };

        const double tol = 0.05;

        // Precompute scene geometry for pads and traces
        QVector<QPointF> padPos(nPads);
        QVector<double> padRad(nPads);
        for (int i = 0; i < nPads; ++i) {
            padPos[i] = g.pads[i]->scenePos();
            const QSizeF sz = g.pads[i]->size();
            padRad[i] = std::max(sz.width(), sz.height()) * 0.5;
        }
        QVector<QPointF> trA(nTraces), trB(nTraces);
        for (int i = 0; i < nTraces; ++i) {
            trA[i] = g.traces[i]->mapToScene(g.traces[i]->startPoint());
            trB[i] = g.traces[i]->mapToScene(g.traces[i]->endPoint());
        }

        // Pad - Pad
        for (int i = 0; i < nPads; ++i) {
            for (int j = i + 1; j < nPads; ++j) {
                const bool layerMatch = (g.pads[i]->layer() == g.pads[j]->layer()) ||
                                        (g.pads[i]->drillSize() > 0.001) ||
                                        (g.pads[j]->drillSize() > 0.001);
                if (layerMatch && QLineF(padPos[i], padPos[j]).length() <= padRad[i] + padRad[j] + tol) {
                    unite(i, j);
                }
            }
        }
        // Pad - Trace
        for (int i = 0; i < nPads; ++i) {
            for (int j = 0; j < nTraces; ++j) {
                const bool layerMatch = (g.pads[i]->layer() == g.traces[j]->layer()) ||
                                        (g.pads[i]->drillSize() > 0.001);
                if (layerMatch && pointToSegDist(padPos[i], trA[j], trB[j]) <= padRad[i] + g.traces[j]->width() * 0.5 + tol) {
                    unite(i, offTrace + j);
                }
            }
        }
        // Pad - Via
        for (int i = 0; i < nPads; ++i) {
            for (int j = 0; j < nVias; ++j) {
                const bool layerMatch = (g.pads[i]->drillSize() > 0.001) ||
                                        g.vias[j]->spansLayer(g.pads[i]->layer());
                if (layerMatch && QLineF(padPos[i], g.vias[j]->scenePos()).length() <= padRad[i] + g.vias[j]->diameter() * 0.5 + tol) {
                    unite(i, offVia + j);
                }
            }
        }
        // Trace - Trace
        for (int i = 0; i < nTraces; ++i) {
            for (int j = i + 1; j < nTraces; ++j) {
                if (g.traces[i]->layer() == g.traces[j]->layer() &&
                    segToSegDist(trA[i], trB[i], trA[j], trB[j]) <= (g.traces[i]->width() + g.traces[j]->width()) * 0.5 + tol) {
                    unite(offTrace + i, offTrace + j);
                }
            }
        }
        // Trace - Via
        for (int i = 0; i < nTraces; ++i) {
            for (int j = 0; j < nVias; ++j) {
                if (g.vias[j]->spansLayer(g.traces[i]->layer()) &&
                    pointToSegDist(g.vias[j]->scenePos(), trA[i], trB[i]) <= g.traces[i]->width() * 0.5 + g.vias[j]->diameter() * 0.5 + tol) {
                    unite(offTrace + i, offVia + j);
                }
            }
        }
        // Via - Via
        for (int i = 0; i < nVias; ++i) {
            for (int j = i + 1; j < nVias; ++j) {
                if (viasOverlapLayers(g.vias[i], g.vias[j]) &&
                    QLineF(g.vias[i]->scenePos(), g.vias[j]->scenePos()).length() <= (g.vias[i]->diameter() + g.vias[j]->diameter()) * 0.5 + tol) {
                    unite(offVia + i, offVia + j);
                }
            }
        }
        // Pour - (Pad / Trace / Via)
        for (int p = 0; p < nPours; ++p) {
            CopperPourItem* pour = g.pours[p];
            const QPainterPath pourShape = pour->shape();
            for (int i = 0; i < nPads; ++i) {
                const bool layerMatch = (g.pads[i]->layer() == pour->layer()) || (g.pads[i]->drillSize() > 0.001);
                if (layerMatch) {
                    const QPointF lp = pour->mapFromScene(padPos[i]);
                    const double hitRad = std::max(0.25, padRad[i] + pour->clearance() + 0.1);
                    const QRectF hitBox(lp.x() - hitRad, lp.y() - hitRad, hitRad * 2.0, hitRad * 2.0);
                    if (pourShape.contains(lp) || pourShape.intersects(hitBox)) {
                        unite(i, offPour + p);
                    }
                }
            }
            for (int i = 0; i < nTraces; ++i) {
                if (g.traces[i]->layer() == pour->layer()) {
                    const QPointF mid = (trA[i] + trB[i]) * 0.5;
                    if (pourShape.contains(pour->mapFromScene(trA[i])) ||
                        pourShape.contains(pour->mapFromScene(trB[i])) ||
                        pourShape.contains(pour->mapFromScene(mid))) {
                        unite(offTrace + i, offPour + p);
                    }
                }
            }
            for (int i = 0; i < nVias; ++i) {
                if (g.vias[i]->spansLayer(pour->layer()) &&
                    pourShape.contains(pour->mapFromScene(g.vias[i]->scenePos()))) {
                    unite(offVia + i, offPour + p);
                }
            }
        }

        QSet<int> padRoots;
        for (int i = 0; i < nPads; ++i) {
            padRoots.insert(findRoot(i));
        }
        if (padRoots.size() > 1) {
            const int missing = padRoots.size() - 1;
            airwireCount[it.key()] = std::max(airwireCount.value(it.key(), 0), missing);
        }
    }

    for (auto it = airwireCount.begin(); it != airwireCount.end(); ++it) {
        addViolation(DRCViolation(
            DRCViolation::UnconnectedNet,
            DRCViolation::Warning,
            QString("Net '%1' is not fully routed (%2 airwires remaining)").arg(it.key()).arg(it.value()),
            QPointF() // No specific location for a whole net violation
        ));
    }
}

void PCBDRC::checkDrillSizes(QGraphicsScene* scene) {
    for (QGraphicsItem* item : scene->items()) {
        if (ViaItem* via = dynamic_cast<ViaItem*>(item)) {
            double drill = via->drillSize();
            double minDrill = m_rules.minViaDrill();
            
            if (!via->netName().isEmpty()) {
                minDrill = NetClassManager::instance().getClassForNet(via->netName()).viaDrill;
            }

            if (drill < minDrill - 0.001) {
                addViolation(DRCViolation(
                    DRCViolation::MinDrillSize,
                    DRCViolation::Error,
                    QString("Via drill %1mm < required %2mm for net '%3'").arg(drill).arg(minDrill).arg(via->netName()),
                    via->scenePos(),
                    via->idString()
                ));
            }

            if (via->isMicrovia()) {
                constexpr double maxMicroviaDrill = 0.15;
                constexpr double maxMicroviaDiameter = 0.35;
                if (via->drillSize() > maxMicroviaDrill + 0.001) {
                    addViolation(DRCViolation(
                        DRCViolation::MinDrillSize,
                        DRCViolation::Error,
                        QString("Microvia drill %1mm exceeds max %2mm")
                            .arg(via->drillSize(), 0, 'f', 3)
                            .arg(maxMicroviaDrill, 0, 'f', 3),
                        via->scenePos(),
                        via->idString()
                    ));
                }
                if (via->diameter() > maxMicroviaDiameter + 0.001) {
                    addViolation(DRCViolation(
                        DRCViolation::OverlappingItems,
                        DRCViolation::Warning,
                        QString("Microvia diameter %1mm exceeds typical max %2mm")
                            .arg(via->diameter(), 0, 'f', 3)
                            .arg(maxMicroviaDiameter, 0, 'f', 3),
                        via->scenePos(),
                        via->idString()
                    ));
                }

                const int a = copperLayerOrderIndex(via->startLayer());
                const int b = copperLayerOrderIndex(via->endLayer());
                const int delta = std::abs(a - b);
                if (delta != 1) {
                    addViolation(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        "Microvia must connect adjacent copper layers only",
                        via->scenePos(),
                        via->idString()
                    ));
                }
            }
        } else if (PadItem* pad = dynamic_cast<PadItem*>(item)) {
            double drill = pad->drillSize();
            double minDrill = m_rules.minDrillSize();
            
            // Pad rules might also be influenced by net class in some specs, 
            // though usually they are footprint-defined. We'll use global min as fallback.
            if (drill > 0 && drill < minDrill - 0.001) {
                addViolation(DRCViolation(
                    DRCViolation::MinDrillSize,
                    DRCViolation::Error,
                    QString("Pad drill %1mm < minimum %2mm").arg(drill).arg(m_rules.minDrillSize()),
                    pad->scenePos(),
                    pad->idString()
                ));
            }
        }
    }
}

void PCBDRC::checkManufacturingRules(QGraphicsScene* scene) {
    if (!scene) return;

    const double minAnnularRingMm = m_rules.minAnnularRing();
    const double minSolderMaskBridgeMm = m_rules.minSolderMaskBridge();

    struct MaskOpening {
        QPainterPath path;
        QRectF bounds;
        int sideLayer;
        QString id;
    };
    QList<MaskOpening> maskOpenings;
    maskOpenings.reserve(scene->items().size());

    auto addMaskOpening = [&](PCBItem* item, int sideLayer) {
        if (!item) return;
        MaskOpening opening;
        opening.path = item->sceneTransform().map(item->shape());
        opening.bounds = opening.path.boundingRect();
        opening.sideLayer = sideLayer;
        opening.id = item->idString();
        if (!opening.path.isEmpty()) {
            maskOpenings.append(opening);
        }
    };

    auto runAnnularRingCheck = [&](PCBItem* item, double outerDiameter, double drillSize) {
        if (!item || drillSize <= 0.0 || outerDiameter <= 0.0) return;
        const double annular = (outerDiameter - drillSize) * 0.5;
        if (annular + 1e-6 < minAnnularRingMm) {
            addViolation(DRCViolation(
                DRCViolation::MinDrillSize,
                DRCViolation::Error,
                QString("Annular ring too small (%1mm < %2mm) on %3")
                    .arg(annular, 0, 'f', 3)
                    .arg(minAnnularRingMm, 0, 'f', 3)
                    .arg(item->itemTypeName()),
                item->scenePos(),
                item->idString()
            ));
        }
    };

    for (QGraphicsItem* raw : scene->items()) {
        if (ViaItem* via = dynamic_cast<ViaItem*>(raw)) {
            runAnnularRingCheck(via, via->diameter(), via->drillSize());
            if (via->spansLayer(PCBLayerManager::TopCopper)) {
                addMaskOpening(via, PCBLayerManager::TopSoldermask);
            }
            if (via->spansLayer(PCBLayerManager::BottomCopper)) {
                addMaskOpening(via, PCBLayerManager::BottomSoldermask);
            }
            continue;
        }

        if (PadItem* pad = dynamic_cast<PadItem*>(raw)) {
            const QSizeF s = pad->size();
            runAnnularRingCheck(pad, std::min(s.width(), s.height()), pad->drillSize());

            if (pad->drillSize() > 0.001) {
                addMaskOpening(pad, PCBLayerManager::TopSoldermask);
                addMaskOpening(pad, PCBLayerManager::BottomSoldermask);
            } else {
                PCBLayer* l = PCBLayerManager::instance().layer(pad->layer());
                if (!l) continue;
                if (l->side() == PCBLayer::Top) {
                    addMaskOpening(pad, PCBLayerManager::TopSoldermask);
                } else if (l->side() == PCBLayer::Bottom) {
                    addMaskOpening(pad, PCBLayerManager::BottomSoldermask);
                } else {
                    addMaskOpening(pad, PCBLayerManager::TopSoldermask);
                    addMaskOpening(pad, PCBLayerManager::BottomSoldermask);
                }
            }
            continue;
        }
    }

    // Solder-mask bridge check (mask dam between nearby openings).
    QSet<QString> checkedPairs;
    QPainterPathStroker bridgeStroker;
    bridgeStroker.setWidth(minSolderMaskBridgeMm * 2.0);
    bridgeStroker.setCapStyle(Qt::RoundCap);
    bridgeStroker.setJoinStyle(Qt::RoundJoin);

    for (int i = 0; i < maskOpenings.size(); ++i) {
        const MaskOpening& a = maskOpenings[i];
        const QRectF searchRect = a.bounds.adjusted(
            -minSolderMaskBridgeMm,
            -minSolderMaskBridgeMm,
            minSolderMaskBridgeMm,
            minSolderMaskBridgeMm
        );

        for (int j = i + 1; j < maskOpenings.size(); ++j) {
            const MaskOpening& b = maskOpenings[j];
            if (a.sideLayer != b.sideLayer) continue;
            if (!searchRect.intersects(b.bounds)) continue;

            const QString pairKey = (a.id < b.id) ? (a.id + "|" + b.id) : (b.id + "|" + a.id);
            if (checkedPairs.contains(pairKey)) continue;
            checkedPairs.insert(pairKey);

            const bool overlap = a.path.intersects(b.path);
            const bool tooClose = overlap || bridgeStroker.createStroke(a.path).intersects(b.path);
            if (!tooClose) continue;

            const QPointF where = (a.bounds.center() + b.bounds.center()) * 0.5;
            addViolation(DRCViolation(
                DRCViolation::ClearanceViolation,
                DRCViolation::Warning,
                QString("Solder mask bridge too small between openings (%1mm required)")
                    .arg(minSolderMaskBridgeMm, 0, 'f', 3),
                where,
                a.id,
                b.id
            ));
        }
    }

    // Silkscreen-to-mask clearance check.
    const double silkToMaskMm = m_rules.silkToPad();
    QPainterPathStroker silkStroker;
    silkStroker.setWidth(silkToMaskMm * 2.0);
    silkStroker.setCapStyle(Qt::RoundCap);
    silkStroker.setJoinStyle(Qt::RoundJoin);

    struct SilkPrimitive {
        QPainterPath path;
        QRectF bounds;
        int sideLayer;
        QString id;
    };
    QList<SilkPrimitive> silkPrims;

    for (QGraphicsItem* raw : scene->items()) {
        if (PCBItem* pcb = dynamic_cast<PCBItem*>(raw)) {
            if (pcb->layer() == PCBLayerManager::TopSilkscreen || pcb->layer() == PCBLayerManager::BottomSilkscreen) {
                SilkPrimitive p;
                p.path = pcb->sceneTransform().map(pcb->shape());
                p.bounds = p.path.boundingRect();
                p.sideLayer = (pcb->layer() == PCBLayerManager::TopSilkscreen)
                    ? PCBLayerManager::TopSoldermask
                    : PCBLayerManager::BottomSoldermask;
                p.id = pcb->idString();
                if (!p.path.isEmpty()) silkPrims.append(p);
            }

            if (ComponentItem* comp = dynamic_cast<ComponentItem*>(pcb)) {
                const int defaultSideLayer = (comp->layer() == PCBLayerManager::BottomCopper)
                    ? PCBLayerManager::BottomSoldermask
                    : PCBLayerManager::TopSoldermask;
                for (QGraphicsItem* child : comp->childItems()) {
                    if (!child || !child->isVisible()) continue;
                    if (dynamic_cast<PadItem*>(child)) continue;
                    if (dynamic_cast<QGraphicsSimpleTextItem*>(child)) continue;

                    // Filter footprint children by their tagged FootprintPrimitive::Layer so
                    // Courtyard, Fabrication, Paste, and Adhesive outlines are not treated as Silkscreen.
                    const QVariant fplyVar = child->data(0x46504C59);
                    int targetMaskLayer = defaultSideLayer;
                    if (fplyVar.isValid()) {
                        const int fply = fplyVar.toInt();
                        if (fply == static_cast<int>(Flux::Model::FootprintPrimitive::Top_Silkscreen)) {
                            targetMaskLayer = PCBLayerManager::TopSoldermask;
                        } else if (fply == static_cast<int>(Flux::Model::FootprintPrimitive::Bottom_Silkscreen)) {
                            targetMaskLayer = PCBLayerManager::BottomSoldermask;
                        } else {
                            continue; // Non-silkscreen footprint primitive
                        }
                    }

                    SilkPrimitive p;
                    p.path = child->sceneTransform().map(child->shape());
                    p.bounds = p.path.boundingRect();
                    p.sideLayer = targetMaskLayer;
                    p.id = comp->idString();
                    if (!p.path.isEmpty()) silkPrims.append(p);
                }
            }
        }
    }

    for (const SilkPrimitive& silk : silkPrims) {
        const QRectF searchRect = silk.bounds.adjusted(-silkToMaskMm, -silkToMaskMm, silkToMaskMm, silkToMaskMm);
        for (const MaskOpening& opening : maskOpenings) {
            if (opening.sideLayer != silk.sideLayer) continue;
            if (!searchRect.intersects(opening.bounds)) continue;

            const bool overlap = silk.path.intersects(opening.path);
            const bool tooClose = overlap || silkStroker.createStroke(silk.path).intersects(opening.path);
            if (!tooClose) continue;

            const QPointF where = (silk.bounds.center() + opening.bounds.center()) * 0.5;
            addViolation(DRCViolation(
                DRCViolation::SilkTextOnPad,
                DRCViolation::Warning,
                QString("Silkscreen too close to solder mask opening (%1mm required)")
                    .arg(silkToMaskMm, 0, 'f', 3),
                where,
                silk.id,
                opening.id
            ));
        }
    }

    // 1. Component Courtyard Collision Check
    QList<ComponentItem*> components;
    for (QGraphicsItem* raw : scene->items()) {
        if (ComponentItem* comp = dynamic_cast<ComponentItem*>(raw)) {
            components.append(comp);
        }
    }

    for (int i = 0; i < components.size(); ++i) {
        ComponentItem* c1 = components[i];
        QPainterPath court1;
        for (QGraphicsItem* child : c1->childItems()) {
            const QVariant layerVar = child->data(0x46504C59);
            if (!layerVar.isValid()) continue;
            const int layerVal = layerVar.toInt();
            if (layerVal == static_cast<int>(Flux::Model::FootprintPrimitive::Top_Courtyard) ||
                layerVal == static_cast<int>(Flux::Model::FootprintPrimitive::Bottom_Courtyard)) {
                court1.addPath(child->sceneTransform().map(child->shape()));
            }
        }
        if (court1.isEmpty()) {
            court1 = c1->sceneTransform().map(c1->shape());
        }

        for (int j = i + 1; j < components.size(); ++j) {
            ComponentItem* c2 = components[j];
            if (c1->layer() != c2->layer()) continue;

            QPainterPath court2;
            for (QGraphicsItem* child : c2->childItems()) {
                const QVariant layerVar = child->data(0x46504C59);
                if (!layerVar.isValid()) continue;
                const int layerVal = layerVar.toInt();
                if (layerVal == static_cast<int>(Flux::Model::FootprintPrimitive::Top_Courtyard) ||
                    layerVal == static_cast<int>(Flux::Model::FootprintPrimitive::Bottom_Courtyard)) {
                    court2.addPath(child->sceneTransform().map(child->shape()));
                }
            }
            if (court2.isEmpty()) {
                court2 = c2->sceneTransform().map(c2->shape());
            }

            if (court1.intersects(court2)) {
                QPointF collisionPos = (c1->scenePos() + c2->scenePos()) * 0.5;
                addViolation(DRCViolation(
                    DRCViolation::ClearanceViolation,
                    DRCViolation::Warning,
                    QString("Component courtyard collision between '%1' and '%2'")
                        .arg(c1->name())
                        .arg(c2->name()),
                    collisionPos,
                    c1->idString(),
                    c2->idString()
                ));
            }
        }
    }

    // 2. Silkscreen Overlap Check
    for (int i = 0; i < silkPrims.size(); ++i) {
        const SilkPrimitive& s1 = silkPrims[i];
        for (int j = i + 1; j < silkPrims.size(); ++j) {
            const SilkPrimitive& s2 = silkPrims[j];
            if (s1.sideLayer != s2.sideLayer || s1.id == s2.id) continue;

            if (s1.bounds.intersects(s2.bounds) && s1.path.intersects(s2.path)) {
                QPointF collisionPos = (s1.bounds.center() + s2.bounds.center()) * 0.5;
                addViolation(DRCViolation(
                    DRCViolation::SilkTextOnPad,
                    DRCViolation::Warning,
                    QString("Silkscreen overlap detected between component markings"),
                    collisionPos,
                    s1.id,
                    s2.id
                ));
            }
        }
    }
}

void PCBDRC::checkDrillClearance(QGraphicsScene* scene) {
    if (!scene) return;

    struct DrillHole {
        QPointF center;
        double radius;
        QString id;
        const ViaItem* via = nullptr;
    };
    QList<DrillHole> holes;
    double maxHoleRadius = 0.0;

    for (auto* item : scene->items()) {
        if (ViaItem* via = dynamic_cast<ViaItem*>(item)) {
            if (via->drillSize() > 0.001) {
                const double r = via->drillSize() / 2.0;
                holes.append({via->scenePos(), r, via->idString(), via});
                maxHoleRadius = std::max(maxHoleRadius, r);
            }
        } else if (PadItem* pad = dynamic_cast<PadItem*>(item)) {
            if (pad->drillSize() > 0.001) {
                const double r = pad->drillSize() / 2.0;
                holes.append({pad->scenePos(), r, pad->idString(), nullptr});
                maxHoleRadius = std::max(maxHoleRadius, r);
            }
        }
    }

    const double minHoleToHole = std::max(0.25, m_rules.minClearance());
    QSet<QString> checkedPairs;

    SpatialHashGrid<int> grid(std::max(5.0, maxHoleRadius * 2.0 + minHoleToHole));
    for (int i = 0; i < holes.size(); ++i) {
        grid.insert(holes[i].center, i);
    }

    for (int i = 0; i < holes.size(); ++i) {
        const auto& h1 = holes[i];
        const double rSearch = h1.radius + maxHoleRadius + minHoleToHole + 0.05;
        QRectF searchRect(h1.center.x() - rSearch, h1.center.y() - rSearch, rSearch * 2, rSearch * 2);
        QList<int> candidateIndices = grid.queryBox(searchRect);

        for (int j : candidateIndices) {
            if (j <= i) continue;
            const auto& h2 = holes[j];

            // Disjoint blind/buried vias do not share any copper/dielectric drill depth
            if (h1.via && h2.via) {
                const bool overlapZ = h1.via->spansLayer(h2.via->startLayer()) ||
                                      h1.via->spansLayer(h2.via->endLayer()) ||
                                      h2.via->spansLayer(h1.via->startLayer()) ||
                                      h2.via->spansLayer(h1.via->endLayer());
                if (!overlapZ) continue;
            }

            double dist = QLineF(h1.center, h2.center).length();
            double edgeDist = dist - (h1.radius + h2.radius);

            if (edgeDist < minHoleToHole - 1e-6) {
                const QString pairKey = (h1.id < h2.id) ? (h1.id + "|" + h2.id) : (h2.id + "|" + h1.id);
                if (checkedPairs.contains(pairKey)) continue;
                checkedPairs.insert(pairKey);

                addViolation(DRCViolation(
                    DRCViolation::MinDrillSize,
                    DRCViolation::Error,
                    QString("Drill holes too close (%1mm < %2mm)").arg(edgeDist, 0, 'f', 3).arg(minHoleToHole, 0, 'f', 3),
                    (h1.center + h2.center) / 2.0,
                    h1.id,
                    h2.id
                ));
            }
        }
    }
}

void PCBDRC::checkFloatingCopper(QGraphicsScene* scene) {
    if (!scene) return;

    for (auto* raw : scene->items()) {
        PCBItem* item = dynamic_cast<PCBItem*>(raw);
        if (!item) continue;

        // Only check copper items
        PCBItem::ItemType type = item->itemType();
        if (type != PCBItem::TraceType && type != PCBItem::ViaType && 
            type != PCBItem::PadType && type != PCBItem::CopperPourType) continue;

        // Skip non-copper layers
        const PCBLayer* layer = PCBLayerManager::instance().layer(item->layer());
        if (!layer || !layer->isCopperLayer()) continue;

        if (item->netName().isEmpty() || item->netName() == "No Net") {
            // Check if it's a Pad (often pads are part of a component, some might be mounting holes)
            if (type == PCBItem::PadType) {
                 PadItem* pad = dynamic_cast<PadItem*>(item);
                 if (pad && (pad->drillSize() > 0 || pad->idString().contains("mounting", Qt::CaseInsensitive))) continue;
            }

            addViolation(DRCViolation(
                DRCViolation::FloatingCopper,
                DRCViolation::Info,
                QString("Floating copper (%1) with no net assigned").arg(item->itemTypeName()),
                item->scenePos(),
                item->idString()
            ));
        }
    }
}

void PCBDRC::checkBoardEdge(QGraphicsScene* scene) {
    QPainterPath boardOutline;
    QPainterPath filledBoard;
    filledBoard.setFillRule(Qt::OddEvenFill);
    QList<QPair<QPointF, QPointF>> edgeSegments;
    bool foundEdge = false;
    bool hasClosedArea = false;

    // Collect Edge.Cuts outlines and line segments in scene coordinates
    for (auto* item : scene->items()) {
        PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
        if (!pcbItem || pcbItem->layer() != PCBLayerManager::EdgeCuts) continue;

        const QPainterPath mapped = pcbItem->sceneTransform().map(pcbItem->shape());
        boardOutline.addPath(mapped);
        foundEdge = true;

        if (auto* trace = dynamic_cast<TraceItem*>(pcbItem)) {
            const QPointF p1 = trace->mapToScene(trace->startPoint());
            const QPointF p2 = trace->mapToScene(trace->endPoint());
            if (QLineF(p1, p2).length() > 1e-5) {
                edgeSegments.append({p1, p2});
            }
        } else {
            // Closed polygon/ellipse/rect Edge.Cuts items directly contribute filled area
            for (const QPolygonF& poly : mapped.toSubpathPolygons()) {
                if (poly.size() >= 3 && QLineF(poly.first(), poly.last()).length() < 0.05) {
                    double area2 = 0.0;
                    for (int k = 0; k < poly.size(); ++k) {
                        const QPointF& a = poly[k];
                        const QPointF& b = poly[(k + 1) % poly.size()];
                        area2 += (a.x() * b.y() - b.x() * a.y());
                    }
                    if (std::abs(area2) > 1e-2) {
                        filledBoard.addPolygon(poly);
                        hasClosedArea = true;
                    }
                }
            }
        }
    }

    if (!foundEdge) return;

    // Chain open Edge.Cuts segments into closed board contour polygon(s)
    // (supports L-shapes, notched boards, chamfers, and internal cutouts via OddEvenFill)
    if (!edgeSegments.isEmpty()) {
        constexpr double kEndpointTol = 0.05; // 50 um endpoint snapping tolerance
        QVector<bool> used(edgeSegments.size(), false);
        for (int i = 0; i < edgeSegments.size(); ++i) {
            if (used[i]) continue;
            used[i] = true;
            QPolygonF loop;
            loop << edgeSegments[i].first << edgeSegments[i].second;

            bool extended = true;
            while (extended) {
                extended = false;
                const QPointF tail = loop.last();
                if (loop.size() >= 4 && QLineF(tail, loop.first()).length() <= kEndpointTol) {
                    break;
                }
                int bestIdx = -1;
                bool reverseSeg = false;
                double bestDist = kEndpointTol;
                for (int j = 0; j < edgeSegments.size(); ++j) {
                    if (used[j]) continue;
                    const double dStart = QLineF(tail, edgeSegments[j].first).length();
                    const double dEnd = QLineF(tail, edgeSegments[j].second).length();
                    if (dStart <= bestDist) {
                        bestDist = dStart;
                        bestIdx = j;
                        reverseSeg = false;
                    }
                    if (dEnd <= bestDist) {
                        bestDist = dEnd;
                        bestIdx = j;
                        reverseSeg = true;
                    }
                }
                if (bestIdx >= 0) {
                    used[bestIdx] = true;
                    loop << (reverseSeg ? edgeSegments[bestIdx].first : edgeSegments[bestIdx].second);
                    extended = true;
                }
            }

            if (loop.size() >= 4 && QLineF(loop.first(), loop.last()).length() <= kEndpointTol) {
                loop.last() = loop.first();
                filledBoard.addPolygon(loop);
                hasClosedArea = true;
            }
        }
    }

    // Fallback to bounding box only if Edge.Cuts could not form any closed contour
    if (!hasClosedArea) {
        filledBoard.addRect(boardOutline.boundingRect());
    }

    const double gap = m_rules.copperToEdge();

    for (auto* item : scene->items()) {
        PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
        if (!pcbItem || pcbItem->layer() == PCBLayerManager::EdgeCuts || pcbItem->itemType() == PCBItem::RatsnestType) continue;

        // Skip unknown or non-copper/non-courtyard layers for edge clearance
        PCBLayer* l = PCBLayerManager::instance().layer(pcbItem->layer());
        if (!l || (l->type() != PCBLayer::Copper && l->type() != PCBLayer::Courtyard)) continue;

        QPainterPath itemPath = pcbItem->sceneTransform().map(pcbItem->shape());
        
        // 1. Check if item is outside board
        if (!filledBoard.contains(itemPath)) {
            // Check if it's completely outside or partially
            if (filledBoard.intersected(itemPath).isEmpty()) {
                 addViolation(DRCViolation(
                    DRCViolation::BoardEdgeClearance,
                    DRCViolation::Error,
                    QString("Item on net '%1' is completely outside board area").arg(pcbItem->netName()),
                    pcbItem->scenePos(),
                    pcbItem->idString()
                ));
            } else {
                 addViolation(DRCViolation(
                    DRCViolation::BoardEdgeClearance,
                    DRCViolation::Error,
                    QString("Item on net '%1' crosses board edge").arg(pcbItem->netName()),
                    pcbItem->scenePos(),
                    pcbItem->idString()
                ));
            }
            continue;
        }

        // 2. Check gap to edge
        QPainterPathStroker stroker;
        stroker.setWidth(gap * 2.0);
        QPainterPath expanded = stroker.createStroke(itemPath);
        
        // If the expanded item path intersects the board outline path, it's too close
        if (expanded.intersects(boardOutline)) {
            addViolation(DRCViolation(
                DRCViolation::BoardEdgeClearance,
                DRCViolation::Warning,
                QString("Item on net '%1' is too close to board edge (%2mm required)").arg(pcbItem->netName()).arg(gap),
                pcbItem->scenePos(),
                pcbItem->idString()
            ));
        }
    }
}

void PCBDRC::checkAcuteAngles(QGraphicsScene* scene) {
    if (!scene) return;

    QList<TraceItem*> traces;
    for (auto* item : scene->items()) {
        if (TraceItem* trace = dynamic_cast<TraceItem*>(item)) {
            traces.append(trace);
        }
    }

    auto getAngle = [](const QPointF& p1, const QPointF& p2, const QPointF& common) {
        QLineF line1(common, p1);
        QLineF line2(common, p2);
        double angle = line1.angleTo(line2);
        if (angle > 180.0) angle = 360.0 - angle;
        return angle;
    };

    QSet<QString> checkedPairs;

    for (int i = 0; i < traces.size(); ++i) {
        TraceItem* t1 = traces[i];
        QPointF p1_s = t1->mapToScene(t1->startPoint());
        QPointF p1_e = t1->mapToScene(t1->endPoint());

        // Check both ends for other traces
        auto checkEnd = [&](const QPointF& common, const QPointF& other) {
            // Find all items at this point
            // Use a very small search rect
            QRectF searchRect(common.x() - 0.01, common.y() - 0.01, 0.02, 0.02);
            for (auto* item : scene->items(searchRect)) {
                TraceItem* t2 = dynamic_cast<TraceItem*>(item);
                if (!t2 || t1 == t2) continue;
                
                // Traces must be on the same layer or connected via a TH item
                if (t1->layer() != t2->layer()) continue;

                // Ensure unique pairs
                QString id1 = t1->idString();
                QString id2 = t2->idString();
                QString pairKey = (id1 < id2) ? (id1 + "|" + id2) : (id2 + "|" + id1);
                if (checkedPairs.contains(pairKey)) continue;

                // Find the other point of t2
                QPointF p2_s = t2->mapToScene(t2->startPoint());
                QPointF p2_e = t2->mapToScene(t2->endPoint());
                QPointF p2_other;
                
                // Fuzzy point comparison
                if (QLineF(common, p2_s).length() < 0.01) {
                    p2_other = p2_e;
                } else if (QLineF(common, p2_e).length() < 0.01) {
                    p2_other = p2_s;
                } else {
                    continue; // They don't actually share this point
                }

                double angle = getAngle(other, p2_other, common);
                if (angle < 89.0) { // Using 89 to avoid floating point issues with 90
                    checkedPairs.insert(pairKey);
                    auto l = PCBLayerManager::instance().layer(t1->layer());
                    addViolation(DRCViolation(
                        DRCViolation::AcuteAngle,
                        DRCViolation::Warning,
                        QString("Acute angle (%1°) between traces on layer %2")
                            .arg(angle, 0, 'f', 1)
                            .arg(l ? l->name() : QString::number(t1->layer())),
                        common,
                        t1->idString(),
                        t2->idString()
                    ));
                }
            }
        };

        checkEnd(p1_s, p1_e);
        checkEnd(p1_e, p1_s);

        if (i % 50 == 0) {
            emit checkProgress(91 + (int)(3.0 * i / traces.size()), "Checking acute angles...");
        }
    }
}

void PCBDRC::checkStubs(QGraphicsScene* scene) {
    if (!scene) return;

    QList<TraceItem*> traces;
    for (auto* item : scene->items()) {
        if (TraceItem* trace = dynamic_cast<TraceItem*>(item)) {
            traces.append(trace);
        }
    }

    for (int i = 0; i < traces.size(); ++i) {
        TraceItem* t1 = traces[i];
        QPointF ends[2] = {
            t1->mapToScene(t1->startPoint()),
            t1->mapToScene(t1->endPoint())
        };

        for (int e = 0; e < 2; ++e) {
            const QPointF& pt = ends[e];
            QRectF searchRect(pt.x() - 0.01, pt.y() - 0.01, 0.02, 0.02);
            bool connected = false;

            for (auto* item : scene->items(searchRect)) {
                PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
                if (!pcbItem || pcbItem == t1) continue;

                // Different-net items cannot legally terminate a stub trace
                if (!t1->netName().isEmpty() && !pcbItem->netName().isEmpty() &&
                    pcbItem->netName() != t1->netName()) {
                    continue;
                }

                // Traces must be on the same layer to be "connected" at an endpoint
                if (pcbItem->itemType() == PCBItem::TraceType) {
                    if (pcbItem->layer() == t1->layer()) {
                        connected = true;
                        break;
                    }
                }
                // Pads and Vias also connect
                else if (pcbItem->itemType() == PCBItem::PadType || pcbItem->itemType() == PCBItem::ViaType) {
                    // For pads/vias, they connect if they exist on the trace's layer
                    if (pcbItem->itemType() == PCBItem::ViaType) {
                        ViaItem* via = dynamic_cast<ViaItem*>(pcbItem);
                        if (via && via->spansLayer(t1->layer())) {
                            connected = true;
                            break;
                        }
                    } else { // Pad
                        PadItem* pad = dynamic_cast<PadItem*>(pcbItem);
                        if (pad) {
                            bool padOnLayer = (pad->layer() == t1->layer() || pad->drillSize() > 0.001);
                            if (padOnLayer) {
                                connected = true;
                                break;
                            }
                        }
                    }
                }
                // Filled same-net copper pours on the trace's layer also terminate a trace
                else if (pcbItem->itemType() == PCBItem::CopperPourType) {
                    CopperPourItem* pour = dynamic_cast<CopperPourItem*>(pcbItem);
                    if (pour && pour->filled() && pour->layer() == t1->layer() &&
                        pour->shape().contains(pour->mapFromScene(pt))) {
                        connected = true;
                        break;
                    }
                }
            }

            if (!connected) {
                addViolation(DRCViolation(
                    DRCViolation::StubTrace,
                    DRCViolation::Warning,
                    QString("Stub trace (unconnected end) on net '%1'").arg(t1->netName()),
                    pt,
                    t1->idString()
                ));
            }
        }

        if (i % 50 == 0) {
            emit checkProgress(94 + (int)(3.0 * i / traces.size()), "Checking stub traces...");
        }
    }
}

void PCBDRC::checkViaInPad(QGraphicsScene* scene) {
    if (!scene) return;

    QList<ViaItem*> vias;
    QList<PadItem*> pads;

    for (auto* item : scene->items()) {
        if (ViaItem* via = dynamic_cast<ViaItem*>(item)) vias.append(via);
        else if (PadItem* pad = dynamic_cast<PadItem*>(item)) pads.append(pad);
    }

    for (int i = 0; i < vias.size(); ++i) {
        ViaItem* via = vias[i];
        QRectF searchRect = via->sceneBoundingRect();
        
        for (auto* item : scene->items(searchRect)) {
            PadItem* pad = dynamic_cast<PadItem*>(item);
            if (!pad) continue;

            // Only check if they are on the same net (otherwise it's a short circuit, handled elsewhere)
            if (via->netName() != pad->netName()) continue;

            // Check if via center is inside pad
            QPainterPath padPath = pad->sceneTransform().map(pad->shape());
            if (padPath.contains(via->scenePos())) {
                addViolation(DRCViolation(
                    DRCViolation::ViaInPad,
                    DRCViolation::Info,
                    QString("Via in pad detected on net '%1'").arg(via->netName()),
                    via->scenePos(),
                    via->idString(),
                    pad->idString()
                ));
            }
        }

        if (i % 50 == 0) {
            emit checkProgress(97 + (int)(2.0 * i / vias.size()), "Checking via-in-pad...");
        }
    }
}

void PCBDRC::checkOverlaps(QGraphicsScene* scene) {
    // Covered by checkClearances for different nets.
    // Same-net overlaps are generally acceptable for copper pour/traces.
}
