/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_engine.h"
#include <QMap>
#include <QSet>
#include <QLineF>
#include <QPolygonF>
#include <QPainterPath>
#include <QTransform>
#include <QVector2D>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Flux {
namespace Analysis {

namespace {

constexpr double kDefaultMinClearanceMm = 0.15;
constexpr double kMinAnnularRingMm = 0.125;
constexpr double kEpsilon = 1e-6;

enum class PadCopperSide {
    None,
    Top,
    Bottom,
    ThroughHole,
    OtherCopper
};

struct PadInfo {
    int index = -1;
    QString number;
    QPointF pos;
    double width = 0.0;
    double height = 0.0;
    double rotation = 0.0;
    QString shape;
    QString padType;
    QString layer;
    bool plated = true;
    bool isNpth = false;
    bool isThroughHole = false;
    bool isCustom = false;
    double drillSize = 0.0;
    double drillSizeY = 0.0;
    double clearance = kDefaultMinClearanceMm;
    PadCopperSide copperSide = PadCopperSide::Top;
    QPainterPath worldPath;
    QPolygonF worldObb;
    QRectF worldAabb;
};

bool isThroughHolePadType(const QString& padType) {
    const QString pt = padType.trimmed().toLower();
    return pt == "through-hole" || pt == "through_hole" || pt == "tht" || pt == "thru_hole";
}

bool isNpthPad(const QJsonObject& data) {
    const QString pt = data.value("pad_type").toString().trimmed().toLower();
    if (pt == "npth" || pt == "np_thru_hole" || pt == "non-plated") return true;
    if (data.contains("plated") && !data.value("plated").toBool(true)) return true;
    return false;
}

PadCopperSide classifyPadSide(const QString& layer, bool isTht, bool isNpth) {
    if (isNpth && layer.isEmpty()) return PadCopperSide::ThroughHole;
    if (isTht) return PadCopperSide::ThroughHole;
    const QString l = layer.trimmed().toLower();
    if (l.contains("bottom") || l.startsWith("b.")) return PadCopperSide::Bottom;
    if (l.contains("top") || l.startsWith("f.")) return PadCopperSide::Top;
    if (l.contains("inner")) return PadCopperSide::OtherCopper;
    return PadCopperSide::Top;
}

bool layersConflict(const PadInfo& a, const PadInfo& b) {
    if (a.copperSide == PadCopperSide::ThroughHole || b.copperSide == PadCopperSide::ThroughHole) {
        return true;
    }
    if (a.copperSide == PadCopperSide::OtherCopper && b.copperSide == PadCopperSide::OtherCopper) {
        return a.layer.compare(b.layer, Qt::CaseInsensitive) == 0;
    }
    return a.copperSide == b.copperSide;
}

bool silkLayerMatchesPadSide(const QString& silkLayer, const PadInfo& pad) {
    const QString s = silkLayer.trimmed().toLower();
    const bool isTopSilk = (s == "top_silkscreen" || s == "f.silks" || s == "top silkscreen");
    const bool isBotSilk = (s == "bottom_silkscreen" || s == "b.silks" || s == "bottom silkscreen");
    if (!isTopSilk && !isBotSilk) return false;
    if (pad.copperSide == PadCopperSide::ThroughHole) return true;
    if (isTopSilk && pad.copperSide == PadCopperSide::Top) return true;
    if (isBotSilk && pad.copperSide == PadCopperSide::Bottom) return true;
    return false;
}

QPolygonF makePadObb(const QPointF& pos, double w, double h, double rotDeg) {
    const double hw = std::max(0.0, w) * 0.5;
    const double hh = std::max(0.0, h) * 0.5;
    QTransform tf;
    tf.translate(pos.x(), pos.y());
    tf.rotate(rotDeg);
    QPolygonF poly;
    poly << tf.map(QPointF(-hw, -hh))
         << tf.map(QPointF(hw, -hh))
         << tf.map(QPointF(hw, hh))
         << tf.map(QPointF(-hw, hh));
    return poly;
}

QPainterPath makePadWorldPath(const PadInfo& pad) {
    QPainterPath local;
    const double w = pad.width;
    const double h = pad.height;
    const QString sh = pad.shape.trimmed().toLower();

    if (w <= 0.0 || h <= 0.0) {
        return local;
    }

    if (sh == "circle" || sh == "round") {
        local.addEllipse(-w * 0.5, -h * 0.5, w, h);
    } else if (sh == "oval" || sh == "oblong") {
        const double r = std::min(w, h) * 0.5;
        local.addRoundedRect(-w * 0.5, -h * 0.5, w, h, r, r);
    } else if (sh == "roundedrect" || sh == "rounded rect" || sh == "roundrect") {
        const double r = std::min(std::min(w, h) * 0.25, std::min(w, h) * 0.5);
        local.addRoundedRect(-w * 0.5, -h * 0.5, w, h, r, r);
    } else {
        local.addRect(-w * 0.5, -h * 0.5, w, h);
    }

    QTransform tf;
    tf.translate(pad.pos.x(), pad.pos.y());
    tf.rotate(pad.rotation);
    return tf.map(local);
}

// Minimum distance between point p and line segment ab
double pointToSegmentDistance(const QPointF& p, const QPointF& a, const QPointF& b) {
    const QPointF ab = b - a;
    const double lenSq = ab.x() * ab.x() + ab.y() * ab.y();
    if (lenSq <= kEpsilon * kEpsilon) {
        return QLineF(p, a).length();
    }
    const QPointF ap = p - a;
    const double t = std::clamp((ap.x() * ab.x() + ap.y() * ab.y()) / lenSq, 0.0, 1.0);
    const QPointF proj = a + ab * t;
    return QLineF(p, proj).length();
}

// Approximate minimum clearance between two closed polygons (assumes non-overlapping)
double polygonEdgeDistance(const QPolygonF& a, const QPolygonF& b) {
    if (a.isEmpty() || b.isEmpty()) return std::numeric_limits<double>::max();
    double minDist = std::numeric_limits<double>::max();
    for (int i = 0; i < a.size(); ++i) {
        const QPointF& p = a[i];
        for (int j = 0; j < b.size(); ++j) {
            const QPointF& b1 = b[j];
            const QPointF& b2 = b[(j + 1) % b.size()];
            minDist = std::min(minDist, pointToSegmentDistance(p, b1, b2));
        }
    }
    for (int i = 0; i < b.size(); ++i) {
        const QPointF& p = b[i];
        for (int j = 0; j < a.size(); ++j) {
            const QPointF& a1 = a[j];
            const QPointF& a2 = a[(j + 1) % a.size()];
            minDist = std::min(minDist, pointToSegmentDistance(p, a1, a2));
        }
    }
    return minDist;
}

bool isCircleOrRound(const PadInfo& pad) {
    const QString sh = pad.shape.trimmed().toLower();
    return sh == "circle" || sh == "round";
}

// Returns <overlaps, clearanceDistance>
std::pair<bool, double> computePadSeparation(const PadInfo& a, const PadInfo& b) {
    // Fast AABB rejection for clearance beyond max possible threshold
    const double maxClear = std::max(a.clearance, b.clearance);
    if (!a.worldAabb.adjusted(-maxClear, -maxClear, maxClear, maxClear).intersects(b.worldAabb)) {
        return {false, maxClear + 1.0};
    }

    // Exact circle-circle check when both pads are circular (equal w/h)
    if (isCircleOrRound(a) && isCircleOrRound(b) &&
        std::abs(a.width - a.height) < kEpsilon &&
        std::abs(b.width - b.height) < kEpsilon) {
        const double centerDist = QLineF(a.pos, b.pos).length();
        const double radiiSum = (a.width + b.width) * 0.5;
        const double gap = centerDist - radiiSum;
        return {gap < -kEpsilon, std::max(0.0, gap)};
    }

    // Exact rotated path intersection check
    if (a.worldPath.intersects(b.worldPath)) {
        return {true, 0.0};
    }

    // Compute approximate edge-to-edge gap using sampled polygon approximations
    const QPolygonF polyA = a.worldPath.toFillPolygon();
    const QPolygonF polyB = b.worldPath.toFillPolygon();
    const double gap = polygonEdgeDistance(polyA, polyB);
    return {false, gap};
}

bool isCourtyardLayer(Model::FootprintPrimitive::Layer layer) {
    return layer == Model::FootprintPrimitive::Top_Courtyard ||
           layer == Model::FootprintPrimitive::Bottom_Courtyard;
}

PadInfo buildPadInfo(const Model::FootprintPrimitive& prim, int index) {
    PadInfo info;
    info.index = index;
    info.number = prim.data.value("number").toString().trimmed();
    info.pos = QPointF(prim.data.value("x").toDouble(), prim.data.value("y").toDouble());
    info.width = prim.data.value("width").toDouble();
    info.height = prim.data.value("height").toDouble();
    info.rotation = prim.data.value("rotation").toDouble();
    info.shape = prim.data.value("shape").toString();
    info.padType = prim.data.value("pad_type").toString();
    info.layer = Model::FootprintPrimitive::layerToString(prim.layer);
    info.plated = prim.data.contains("plated") ? prim.data.value("plated").toBool(true) : true;
    info.isNpth = isNpthPad(prim.data);
    info.isCustom = (info.shape.trimmed().toLower() == "custom");
    info.drillSize = prim.data.value("drill_size").toDouble();
    info.drillSizeY = prim.data.value("drill_size_y").toDouble();
    info.isThroughHole = isThroughHolePadType(info.padType) || (info.drillSize > 0.0) || info.isNpth;
    if (prim.data.contains("net_clearance")) {
        const double nc = prim.data.value("net_clearance").toDouble();
        if (nc > 0.0) info.clearance = nc;
    } else if (prim.data.contains("clearance")) {
        const double c = prim.data.value("clearance").toDouble();
        if (c > 0.0) info.clearance = c;
    }
    info.copperSide = classifyPadSide(info.layer, info.isThroughHole, info.isNpth);
    info.worldObb = makePadObb(info.pos, info.width, info.height, info.rotation);
    info.worldPath = makePadWorldPath(info);
    info.worldAabb = info.worldPath.boundingRect();
    return info;
}

} // namespace

QList<FootprintViolation> FootprintEngine::checkFootprint(const Model::FootprintDefinition& footprint) {
    QList<FootprintViolation> violations;

    checkMetadata(footprint, violations);
    checkPads(footprint, violations);
    checkPhysicalRules(footprint, violations);
    checkSilkscreenOverPads(footprint, violations);
    checkAnnotations(footprint, violations);

    return violations;
}

void FootprintEngine::checkMetadata(const Model::FootprintDefinition& footprint, QList<FootprintViolation>& violations) {
    if (footprint.name().trimmed().isEmpty()) {
        violations.append({FootprintViolation::Error, "Footprint name is empty.", -1, QPointF()});
    }
    if (footprint.description().trimmed().isEmpty()) {
        violations.append({FootprintViolation::Info, "Footprint has no description.", -1, QPointF()});
    }
}

void FootprintEngine::checkPads(const Model::FootprintDefinition& footprint, QList<FootprintViolation>& violations) {
    const auto& prims = footprint.primitives();
    QMap<QString, int> padNumbers;
    QList<PadInfo> pads;
    int padCount = 0;

    for (int i = 0; i < prims.size(); ++i) {
        const auto& prim = prims[i];
        if (prim.type != Model::FootprintPrimitive::Pad) continue;

        ++padCount;
        PadInfo pad = buildPadInfo(prim, i);

        // [S6-03/04] Exempt NPTH / unplated mechanical pads from empty-pad-number warning
        if (!pad.isNpth) {
            if (pad.number.isEmpty()) {
                violations.append({FootprintViolation::Warning, "Pad has no number.", i, pad.pos});
            } else {
                if (padNumbers.contains(pad.number)) {
                    violations.append({FootprintViolation::Warning,
                                       QString("Duplicate Pad Number '%1' detected.").arg(pad.number),
                                       i, pad.pos});
                }
                padNumbers[pad.number]++;
            }
        }

        // [S6-02] Zero/negative pad dimensions (non-NPTH, non-Custom)
        if (!pad.isNpth && !pad.isCustom && (pad.width <= 0.0 || pad.height <= 0.0)) {
            const QString label = pad.number.isEmpty() ? QString("#%1").arg(i) : pad.number;
            violations.append({FootprintViolation::Error,
                               QString("Pad %1 has zero or negative dimensions (%2 x %3 mm).")
                                   .arg(label)
                                   .arg(pad.width, 0, 'f', 3)
                                   .arg(pad.height, 0, 'f', 3),
                               i, pad.pos});
        }

        // [S6-02] Annular ring & drill sanity for PTH pads
        const bool isPth = (isThroughHolePadType(pad.padType) || pad.drillSize > 0.0) && pad.plated && !pad.isNpth;
        if (isPth && pad.drillSize > 0.0 && !pad.isCustom && pad.width > 0.0 && pad.height > 0.0) {
            const double minDim = std::min(pad.width, pad.height);
            const double effectiveDrill = (pad.drillSizeY > 0.0) ? std::max(pad.drillSize, pad.drillSizeY) : pad.drillSize;
            const QString label = pad.number.isEmpty() ? QString("#%1").arg(i) : pad.number;

            const double drillY = (pad.drillSizeY > 0.0) ? pad.drillSizeY : pad.drillSize;
            if (pad.drillSize >= pad.width || drillY >= pad.height) {
                violations.append({FootprintViolation::Critical,
                                   QString("Pad %1 drill size (%2 mm) meets or exceeds pad dimension (%3 mm).")
                                       .arg(label)
                                       .arg(effectiveDrill, 0, 'f', 3)
                                       .arg(minDim, 0, 'f', 3),
                                   i, pad.pos});
            } else {
                const double annularX = (pad.width - pad.drillSize) * 0.5;
                const double annularY = (pad.height - (pad.drillSizeY > 0.0 ? pad.drillSizeY : pad.drillSize)) * 0.5;
                const double minAnnular = std::min(annularX, annularY);
                if (minAnnular < kMinAnnularRingMm) {
                    violations.append({FootprintViolation::Warning,
                                       QString("Pad %1 annular ring (%2 mm) is below minimum (%3 mm).")
                                           .arg(label)
                                           .arg(minAnnular, 0, 'f', 3)
                                           .arg(kMinAnnularRingMm, 0, 'f', 3),
                                       i, pad.pos});
                }
            }
        }

        pads.append(pad);
    }

    // [S6-01] Pairwise geometry-aware, layer-aware pad overlap & clearance checking
    for (int aIdx = 0; aIdx < pads.size(); ++aIdx) {
        const PadInfo& a = pads[aIdx];
        if (a.worldPath.isEmpty()) continue;

        for (int bIdx = aIdx + 1; bIdx < pads.size(); ++bIdx) {
            const PadInfo& b = pads[bIdx];
            if (b.worldPath.isEmpty()) continue;
            if (!layersConflict(a, b)) continue;

            // Skip intentionally tied same-number pads (already flagged separately if duplicate)
            if (!a.number.isEmpty() && a.number == b.number) continue;

            const auto [overlaps, gap] = computePadSeparation(a, b);
            const QString labelA = a.number.isEmpty() ? QString("#%1").arg(a.index) : a.number;
            const QString labelB = b.number.isEmpty() ? QString("#%1").arg(b.index) : b.number;

            if (overlaps) {
                violations.append({FootprintViolation::Error,
                                   QString("Pad %1 overlaps pad %2.").arg(labelA, labelB),
                                   b.index, b.pos});
            } else {
                const double minClearance = std::max(a.clearance, b.clearance);
                if (gap < minClearance - kEpsilon) {
                    violations.append({FootprintViolation::Warning,
                                       QString("Pad %1 to pad %2 clearance (%3 mm) is below minimum (%4 mm).")
                                           .arg(labelA, labelB)
                                           .arg(gap, 0, 'f', 3)
                                           .arg(minClearance, 0, 'f', 3),
                                       b.index, b.pos});
                }
            }
        }
    }

    // [S6-03/04] Check total pad count, not just named pads
    if (padCount == 0) {
        violations.append({FootprintViolation::Warning, "Footprint has no pads.", -1, QPointF()});
    }
}

void FootprintEngine::checkPhysicalRules(const Model::FootprintDefinition& footprint, QList<FootprintViolation>& violations) {
    QRectF bounds = footprint.boundingRect();
    if (bounds.width() > 200.0 || bounds.height() > 200.0) {
        violations.append({FootprintViolation::Warning, "Footprint is unusually large (>200mm).", -1, bounds.center()});
    }

    // [S6-02] Courtyard outline check
    bool hasCourtyard = false;
    for (const auto& prim : footprint.primitives()) {
        if (isCourtyardLayer(prim.layer)) {
            hasCourtyard = true;
            break;
        }
    }
    if (!hasCourtyard) {
        violations.append({FootprintViolation::Warning, "Footprint has no courtyard outline.", -1, QPointF()});
    }
}

void FootprintEngine::checkSilkscreenOverPads(const Model::FootprintDefinition& footprint, QList<FootprintViolation>& violations) {
    const auto& prims = footprint.primitives();
    QList<PadInfo> pads;
    for (int i = 0; i < prims.size(); ++i) {
        if (prims[i].type == Model::FootprintPrimitive::Pad) {
            PadInfo pad = buildPadInfo(prims[i], i);
            if (!pad.worldPath.isEmpty()) {
                pads.append(pad);
            }
        }
    }
    if (pads.isEmpty()) return;

    for (int i = 0; i < prims.size(); ++i) {
        const auto& prim = prims[i];
        if (prim.type != Model::FootprintPrimitive::Line &&
            prim.type != Model::FootprintPrimitive::Rect &&
            prim.type != Model::FootprintPrimitive::Circle) {
            continue;
        }

        if (prim.layer != Model::FootprintPrimitive::Top_Silkscreen &&
            prim.layer != Model::FootprintPrimitive::Bottom_Silkscreen) {
            continue;
        }
        const QString layerName = Model::FootprintPrimitive::layerToString(prim.layer);

        QPainterPath silkPath;
        QPointF loc;
        if (prim.type == Model::FootprintPrimitive::Line) {
            const QPointF p1(prim.data.value("x1").toDouble(), prim.data.value("y1").toDouble());
            const QPointF p2(prim.data.value("x2").toDouble(), prim.data.value("y2").toDouble());
            loc = (p1 + p2) * 0.5;
            const double lw = std::max(0.05, prim.data.value("lineWidth").toDouble(prim.data.value("width").toDouble(0.15)));
            QPainterPath raw;
            raw.moveTo(p1);
            raw.lineTo(p2);
            QPainterPathStroker stroker;
            stroker.setWidth(lw);
            stroker.setCapStyle(Qt::RoundCap);
            silkPath = stroker.createStroke(raw);
        } else if (prim.type == Model::FootprintPrimitive::Rect) {
            const double rx = prim.data.value("x").toDouble();
            const double ry = prim.data.value("y").toDouble();
            const double rw = prim.data.value("width").toDouble();
            const double rh = prim.data.value("height").toDouble();
            loc = QPointF(rx + rw * 0.5, ry + rh * 0.5);
            if (prim.data.value("filled").toBool(false)) {
                silkPath.addRect(rx, ry, rw, rh);
            } else {
                const double lw = std::max(0.05, prim.data.value("lineWidth").toDouble(0.15));
                QPainterPath raw;
                raw.addRect(rx, ry, rw, rh);
                QPainterPathStroker stroker;
                stroker.setWidth(lw);
                silkPath = stroker.createStroke(raw);
            }
        } else if (prim.type == Model::FootprintPrimitive::Circle) {
            const double cx = prim.data.value("cx").toDouble();
            const double cy = prim.data.value("cy").toDouble();
            const double r = prim.data.value("radius").toDouble();
            loc = QPointF(cx, cy);
            if (r > 0.0) {
                if (prim.data.value("filled").toBool(false)) {
                    silkPath.addEllipse(QPointF(cx, cy), r, r);
                } else {
                    const double lw = std::max(0.05, prim.data.value("lineWidth").toDouble(0.15));
                    QPainterPath raw;
                    raw.addEllipse(QPointF(cx, cy), r, r);
                    QPainterPathStroker stroker;
                    stroker.setWidth(lw);
                    silkPath = stroker.createStroke(raw);
                }
            }
        }

        if (silkPath.isEmpty()) continue;
        const QRectF silkAabb = silkPath.boundingRect();

        for (const PadInfo& pad : pads) {
            if (!silkLayerMatchesPadSide(layerName, pad)) continue;
            if (!silkAabb.intersects(pad.worldAabb)) continue;
            if (silkPath.intersects(pad.worldPath)) {
                const QString padLabel = pad.number.isEmpty() ? QString("#%1").arg(pad.index) : pad.number;
                violations.append({FootprintViolation::Warning,
                                   QString("Silkscreen primitive overlaps pad %1 on %2.").arg(padLabel, layerName),
                                   i, loc});
                break; // One warning per silkscreen primitive is enough
            }
        }
    }
}

void FootprintEngine::checkAnnotations(const Model::FootprintDefinition& footprint, QList<FootprintViolation>& violations) {
    bool hasAnyText = false;
    bool hasRef = false;
    bool hasVal = false;

    for (const auto& prim : footprint.primitives()) {
        if (prim.type != Model::FootprintPrimitive::Text) continue;
        hasAnyText = true;
        const QString text = prim.data.value("text").toString().toUpper();
        if (text.contains("REF") || text.contains("%R")) hasRef = true;
        if (text.contains("VAL") || text.contains("%V")) hasVal = true;
    }

    if (!hasAnyText) {
        violations.append({FootprintViolation::Info, "Footprint has no reference or value text primitives.", -1, QPointF()});
    } else {
        if (!hasRef) {
            violations.append({FootprintViolation::Info, "Footprint has no REF designator text primitive.", -1, QPointF()});
        }
        if (!hasVal) {
            violations.append({FootprintViolation::Info, "Footprint has no VAL text primitive.", -1, QPointF()});
        }
    }
}

} // namespace Analysis
} // namespace Flux
