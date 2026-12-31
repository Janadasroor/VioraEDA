/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DRC_ENGINE_H
#define DRC_ENGINE_H

#include <QList>
#include <QString>
#include <QPointF>
#include <QLineF>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include "../models/board_model.h"
#include "../drc/pcb_drc.h" // Reuse DRCViolation and DRCRules for compatibility

namespace Flux {
namespace Analysis {

/**
 * @brief Headless Design Rule Check (DRC) Engine.
 * Operates exclusively on BoardModel (POCO) to allow background processing
 * and automated testing without a GUI.
 */
class DRCEngine {
public:
    struct CheckResult {
        QList<DRCViolation> violations;
        int errorCount = 0;
        int warningCount = 0;
    };

    /**
     * @brief Run a full DRC check on a board model.
     */
    static CheckResult runFullCheck(const Model::BoardModel* board, const DRCRules& rules) {
        CheckResult result;
        if (!board) return result;
        
        // 1. Check Trace Widths
        checkTraceWidths(board, rules, result);
        
        // 2. Check Clearances (Trace/Via/Pad with true segment geometry and layer overlap)
        checkClearances(board, rules, result);
        
        // 3. Check Via/Drill sizes
        checkDrillSizes(board, rules, result);

        return result;
    }

private:
    static void checkTraceWidths(const Model::BoardModel* board, const DRCRules& rules, CheckResult& result) {
        for (auto* trace : board->traces()) {
            if (trace->width() < rules.minTraceWidth() - 0.0001) {
                DRCViolation v(
                    DRCViolation::MinTraceWidth,
                    DRCViolation::Error,
                    QString("Trace %1 width %2mm is below minimum %3mm")
                        .arg(trace->id().toString())
                        .arg(trace->width())
                        .arg(rules.minTraceWidth()),
                    trace->start(),
                    trace->id().toString()
                );
                result.violations.append(v);
                result.errorCount++;
            }
        }
    }

    static void checkDrillSizes(const Model::BoardModel* board, const DRCRules& rules, CheckResult& result) {
        for (auto* via : board->vias()) {
            if (via->drillSize() < rules.minDrillSize() - 0.0001) {
                DRCViolation v(
                    DRCViolation::MinDrillSize,
                    DRCViolation::Error,
                    QString("Via %1 drill %2mm is below minimum %3mm")
                        .arg(via->id().toString())
                        .arg(via->drillSize())
                        .arg(rules.minDrillSize()),
                    via->pos(),
                    via->id().toString()
                );
                result.violations.append(v);
                result.errorCount++;
            }
        }
    }

    static int copperLayerOrderIndex(int layerId) {
        if (layerId == 0) return 0; // TopCopper
        if (layerId >= 101 && layerId <= 130) return layerId - 100; // Inner copper
        if (layerId == 1) return 1000; // BottomCopper
        return -1;
    }

    static bool viaSpansLayer(const Model::ViaModel* via, int layerId) {
        if (!via) return false;
        const int target = copperLayerOrderIndex(layerId);
        const int s = copperLayerOrderIndex(via->startLayer());
        const int e = copperLayerOrderIndex(via->endLayer());
        if (target < 0 || s < 0 || e < 0) {
            return layerId == via->startLayer() || layerId == via->endLayer();
        }
        return target >= std::min(s, e) && target <= std::max(s, e);
    }

    static bool viasOverlapLayers(const Model::ViaModel* a, const Model::ViaModel* b) {
        if (!a || !b) return false;
        const int a1 = copperLayerOrderIndex(a->startLayer());
        const int a2 = copperLayerOrderIndex(a->endLayer());
        const int b1 = copperLayerOrderIndex(b->startLayer());
        const int b2 = copperLayerOrderIndex(b->endLayer());
        if (a1 < 0 || a2 < 0 || b1 < 0 || b2 < 0) return true;
        return std::max(std::min(a1, a2), std::min(b1, b2)) <=
               std::min(std::max(a1, a2), std::max(b1, b2));
    }

    static double pointToSegmentDistance(const QPointF& p, const QPointF& a, const QPointF& b) {
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double lenSq = dx * dx + dy * dy;
        if (lenSq < 1e-12) return QLineF(p, a).length();
        const double t = qBound(0.0, ((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / lenSq, 1.0);
        return QLineF(p, QPointF(a.x() + t * dx, a.y() + t * dy)).length();
    }

    static double segmentToSegmentDistance(const QPointF& a1, const QPointF& a2,
                                           const QPointF& b1, const QPointF& b2) {
        QPointF inter;
        if (QLineF(a1, a2).intersects(QLineF(b1, b2), &inter) == QLineF::BoundedIntersection) {
            return 0.0;
        }
        return std::min({
            pointToSegmentDistance(a1, b1, b2),
            pointToSegmentDistance(a2, b1, b2),
            pointToSegmentDistance(b1, a1, a2),
            pointToSegmentDistance(b2, a1, a2)
        });
    }

    static bool isSameNet(const QString& n1, const QString& n2) {
        return !n1.isEmpty() && n1 == n2;
    }

    static void checkClearances(const Model::BoardModel* board, const DRCRules& rules, CheckResult& result) {
        const double minClr = rules.minClearance();
        const double eps = 1e-4;

        // Gather all pads (standalone + component child pads in board coordinates)
        struct PadSnapshot {
            QString id;
            QPointF pos;
            double radius;
            double drillSize;
            int layer;
            QString netName;
        };
        QList<PadSnapshot> allPads;
        auto pushPad = [&allPads](const Model::PadModel* pad, const QPointF& worldPos, int fallbackLayer) {
            if (!pad) return;
            const QSizeF sz = pad->size();
            const double rad = std::max(sz.width(), sz.height()) * 0.5;
            allPads.append({
                pad->id().toString(),
                worldPos,
                rad,
                pad->drillSize(),
                pad->layer() >= 0 ? pad->layer() : fallbackLayer,
                pad->netName()
            });
        };
        for (const auto* pad : board->pads()) {
            pushPad(pad, pad ? pad->pos() : QPointF(), 0);
        }
        for (const auto* comp : board->components()) {
            if (!comp) continue;
            QTransform tf;
            tf.translate(comp->pos().x(), comp->pos().y());
            tf.rotate(comp->rotation());
            for (const auto* pad : comp->pads()) {
                pushPad(pad, tf.map(pad->pos()), comp->layer());
            }
        }

        const auto& traces = board->traces();
        const auto& vias = board->vias();

        // 1. Trace-to-Via (true segment distance + layer overlap)
        for (const auto* trace : traces) {
            if (!trace) continue;
            for (const auto* via : vias) {
                if (!via) continue;
                if (isSameNet(trace->netName(), via->netName())) continue;
                if (!viaSpansLayer(via, trace->layer())) continue;

                const double dist = pointToSegmentDistance(via->pos(), trace->start(), trace->end());
                const double minDistance = (trace->width() + via->diameter()) * 0.5 + minClr;
                if (dist < minDistance - eps) {
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Trace %1 and Via %2")
                            .arg(trace->id().toString())
                            .arg(via->id().toString()),
                        via->pos(),
                        trace->id().toString(),
                        via->id().toString()
                    ));
                    result.errorCount++;
                }
            }
        }

        // 2. Trace-to-Trace (same layer, true segment-to-segment distance)
        for (int i = 0; i < traces.size(); ++i) {
            const auto* t1 = traces[i];
            if (!t1) continue;
            for (int j = i + 1; j < traces.size(); ++j) {
                const auto* t2 = traces[j];
                if (!t2 || t1->layer() != t2->layer()) continue;
                if (isSameNet(t1->netName(), t2->netName())) continue;

                const double dist = segmentToSegmentDistance(t1->start(), t1->end(), t2->start(), t2->end());
                const double minDistance = (t1->width() + t2->width()) * 0.5 + minClr;
                if (dist < minDistance - eps) {
                    const QPointF loc = (t1->start() + t1->end() + t2->start() + t2->end()) * 0.25;
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Trace %1 and Trace %2")
                            .arg(t1->id().toString())
                            .arg(t2->id().toString()),
                        loc,
                        t1->id().toString(),
                        t2->id().toString()
                    ));
                    result.errorCount++;
                }
            }
        }

        // 3. Via-to-Via (overlapping layer spans)
        for (int i = 0; i < vias.size(); ++i) {
            const auto* v1 = vias[i];
            if (!v1) continue;
            for (int j = i + 1; j < vias.size(); ++j) {
                const auto* v2 = vias[j];
                if (!v2 || !viasOverlapLayers(v1, v2)) continue;
                if (isSameNet(v1->netName(), v2->netName())) continue;

                const double dist = QLineF(v1->pos(), v2->pos()).length();
                const double minDistance = (v1->diameter() + v2->diameter()) * 0.5 + minClr;
                if (dist < minDistance - eps) {
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Via %1 and Via %2")
                            .arg(v1->id().toString())
                            .arg(v2->id().toString()),
                        (v1->pos() + v2->pos()) * 0.5,
                        v1->id().toString(),
                        v2->id().toString()
                    ));
                    result.errorCount++;
                }
            }
        }

        // 4. Pad-to-Trace, Pad-to-Via, Pad-to-Pad
        for (int i = 0; i < allPads.size(); ++i) {
            const auto& pad = allPads[i];
            const bool isTH = pad.drillSize > 0.001;

            for (const auto* trace : traces) {
                if (!trace) continue;
                if (isSameNet(pad.netName, trace->netName())) continue;
                if (!isTH && pad.layer != trace->layer()) continue;

                const double dist = pointToSegmentDistance(pad.pos, trace->start(), trace->end());
                const double minDistance = pad.radius + trace->width() * 0.5 + minClr;
                if (dist < minDistance - eps) {
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Pad %1 and Trace %2")
                            .arg(pad.id)
                            .arg(trace->id().toString()),
                        pad.pos,
                        pad.id,
                        trace->id().toString()
                    ));
                    result.errorCount++;
                }
            }

            for (const auto* via : vias) {
                if (!via) continue;
                if (isSameNet(pad.netName, via->netName())) continue;
                if (!isTH && !viaSpansLayer(via, pad.layer)) continue;

                const double dist = QLineF(pad.pos, via->pos()).length();
                const double minDistance = pad.radius + via->diameter() * 0.5 + minClr;
                if (dist < minDistance - eps) {
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Pad %1 and Via %2")
                            .arg(pad.id)
                            .arg(via->id().toString()),
                        pad.pos,
                        pad.id,
                        via->id().toString()
                    ));
                    result.errorCount++;
                }
            }

            for (int j = i + 1; j < allPads.size(); ++j) {
                const auto& pad2 = allPads[j];
                if (isSameNet(pad.netName, pad2.netName)) continue;
                const bool layerOverlap = isTH || (pad2.drillSize > 0.001) || (pad.layer == pad2.layer);
                if (!layerOverlap) continue;

                const double dist = QLineF(pad.pos, pad2.pos).length();
                const double minDistance = pad.radius + pad2.radius + minClr;
                if (dist < minDistance - eps) {
                    result.violations.append(DRCViolation(
                        DRCViolation::ClearanceViolation,
                        DRCViolation::Error,
                        QString("Clearance violation between Pad %1 and Pad %2")
                            .arg(pad.id)
                            .arg(pad2.id),
                        (pad.pos + pad2.pos) * 0.5,
                        pad.id,
                        pad2.id
                    ));
                    result.errorCount++;
                }
            }
        }
    }
};

} // namespace Analysis
} // namespace Flux

#endif // DRC_ENGINE_H
