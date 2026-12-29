/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_auto_router.h"
#include "net_class.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../items/pad_item.h"
#include "../items/component_item.h"
#include "../items/copper_pour_item.h"
#include "../items/shape_item.h"
#include "../items/pcb_item.h"
#include "../layers/pcb_layer.h"
#include "../models/trace_model.h"
#include "../models/via_model.h"
#include "../analysis/pcb_ratsnest_manager.h"

#include <QGraphicsScene>
#include <QtMath>
#include <QVector>
#include <QElapsedTimer>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <queue>

namespace {

double pointToSegmentDistSq(const QPointF& p, const QPointF& a, const QPointF& b) {
    const double dx = b.x() - a.x();
    const double dy = b.y() - a.y();
    const double lenSq = dx * dx + dy * dy;
    if (lenSq < 1e-12) {
        const double ex = p.x() - a.x();
        const double ey = p.y() - a.y();
        return ex * ex + ey * ey;
    }
    const double t = qBound(0.0, ((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / lenSq, 1.0);
    const double projX = a.x() + t * dx;
    const double projY = a.y() + t * dy;
    const double ex = p.x() - projX;
    const double ey = p.y() - projY;
    return ex * ex + ey * ey;
}

double pointToRectDist(const QPointF& p, const QRectF& r) {
    const double dx = qMax(0.0, qMax(r.left() - p.x(), p.x() - r.right()));
    const double dy = qMax(0.0, qMax(r.top() - p.y(), p.y() - r.bottom()));
    return std::hypot(dx, dy);
}

bool segmentsIntersect(const QPointF& a1, const QPointF& a2, const QPointF& b1, const QPointF& b2) {
    auto cross = [](const QPointF& o, const QPointF& a, const QPointF& b) {
        return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
    };
    auto onSeg = [](const QPointF& a, const QPointF& b, const QPointF& p) {
        return p.x() >= qMin(a.x(), b.x()) - 1e-9 && p.x() <= qMax(a.x(), b.x()) + 1e-9 &&
               p.y() >= qMin(a.y(), b.y()) - 1e-9 && p.y() <= qMax(a.y(), b.y()) + 1e-9;
    };
    const double d1 = cross(b1, b2, a1);
    const double d2 = cross(b1, b2, a2);
    const double d3 = cross(a1, a2, b1);
    const double d4 = cross(a1, a2, b2);
    if (((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) &&
        ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0))) {
        return true;
    }
    if (std::abs(d1) < 1e-9 && onSeg(b1, b2, a1)) return true;
    if (std::abs(d2) < 1e-9 && onSeg(b1, b2, a2)) return true;
    if (std::abs(d3) < 1e-9 && onSeg(a1, a2, b1)) return true;
    if (std::abs(d4) < 1e-9 && onSeg(a1, a2, b2)) return true;
    return false;
}

double segmentToSegmentDist(const QPointF& a1, const QPointF& a2, const QPointF& b1, const QPointF& b2) {
    if (segmentsIntersect(a1, a2, b1, b2)) return 0.0;
    double dSq = pointToSegmentDistSq(a1, b1, b2);
    dSq = qMin(dSq, pointToSegmentDistSq(a2, b1, b2));
    dSq = qMin(dSq, pointToSegmentDistSq(b1, a1, a2));
    dSq = qMin(dSq, pointToSegmentDistSq(b2, a1, a2));
    return std::sqrt(dSq);
}

double segmentToRectDist(const QPointF& a, const QPointF& b, const QRectF& r) {
    if (r.contains(a) || r.contains(b)) return 0.0;
    const QPointF tl = r.topLeft();
    const QPointF tr = r.topRight();
    const QPointF br = r.bottomRight();
    const QPointF bl = r.bottomLeft();
    double d = segmentToSegmentDist(a, b, tl, tr);
    d = qMin(d, segmentToSegmentDist(a, b, tr, br));
    d = qMin(d, segmentToSegmentDist(a, b, br, bl));
    d = qMin(d, segmentToSegmentDist(a, b, bl, tl));
    return d;
}

struct DisjointSet {
    QVector<int> parent;
    explicit DisjointSet(int n) : parent(n) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(int a, int b) {
        int ra = find(a);
        int rb = find(b);
        if (ra != rb) parent[rb] = ra;
    }
};

} // namespace

// ============================================================================
// Construction
// ============================================================================

PCBAutoRouter::PCBAutoRouter(QGraphicsScene* scene, QObject* parent)
    : QObject(parent), m_scene(scene)
{
}

PCBAutoRouter::~PCBAutoRouter() = default;

double PCBAutoRouter::progress() const {
    if (m_totalConnections == 0) return 1.0;
    return qBound(0.0, static_cast<double>(m_currentConnection) / m_totalConnections, 1.0);
}

// ============================================================================
// Main routing entry point
// ============================================================================

PCBAutoRouter::RouteStats PCBAutoRouter::routeAll(const RouterConfig& config) {
    if (!m_scene) return m_stats;

    m_config = config;
    if (m_config.allowViaInPad) {
        m_config.allowBlindBuriedVias = true;
    }
    const RouterConfig baseConfig = m_config;
    m_stats = RouteStats();
    m_running = true;
    m_stopRequested = false;
    m_blockingNets.clear();
    m_routerCreatedTraces.clear();
    m_routerCreatedVias.clear();
    m_allowNegotiatedOverlap = false;
    m_negotiatedConflictNets.clear();
    m_historyCost.clear();

    // Step 1: Build routing grid, Edge.Cuts distance field, and net caches
    cacheNetRules();
    extractBoardOutline();
    buildGrid();
    m_historyCost.assign(m_grid.size(), 0.0f);
    markObstacles();
    rebuildCommittedEdgeSet();

    // Step 2: Discover unrouted connections (real DSU + Prim MST)
    QList<UnroutedConnection> connections = findUnroutedConnections();
    m_totalConnections = connections.size();
    m_stats.totalConnections = connections.size();

    if (connections.isEmpty()) {
        updateStats();
        m_running = false;
        emit routingFinished(m_stats);
        return m_stats;
    }

    emit progressChanged(0.0, QString("Starting auto-router: %1 connections to route").arg(connections.size()));

    const int maxRipUpRounds = qMax(0, config.maxRipUpRounds);
    const int totalPasses = 1 + maxRipUpRounds;

    for (int passIdx = 0; passIdx < totalPasses; ++passIdx) {
        if (m_stopRequested) break;

        const bool isInitial = (passIdx == 0);
        const bool isFinalAggressive = (passIdx > 0 && passIdx == totalPasses - 1);

        QString passName;
        if (isInitial) {
            passName = "Initial pass";
        } else if (isFinalAggressive) {
            passName = QString("Final aggressive pass (round %1/%2)").arg(passIdx).arg(maxRipUpRounds);
        } else {
            passName = QString("Rip-up and retry (round %1/%2)").arg(passIdx).arg(maxRipUpRounds);
        }
        emit progressChanged(progress(), QString("Pass: %1").arg(passName));

        if (!isInitial && !connections.isEmpty()) {
            const int ripCount = qMin(m_config.maxRipUpCount, qMax(1, connections.size() * 2));
            QSet<QString> failedNetSet;
            for (const auto& c : connections) {
                failedNetSet.insert(c.netName);
            }
            const int actuallyRipped = ripUpWorstTraces(ripCount, failedNetSet);
            m_stats.ripUpCount += actuallyRipped;

            if (actuallyRipped > 0) {
                buildGrid();
                markObstacles();
                rebuildCommittedEdgeSet();
                connections = findUnroutedConnections();
            } else if (!isFinalAggressive) {
                passIdx = totalPasses - 2;
                continue;
            }
        }

        m_currentConnection = 0;
        RouterConfig passConfig = baseConfig;
        if (isFinalAggressive) {
            passConfig.maxIterations = qMax(baseConfig.maxIterations * 2, baseConfig.maxIterations);
            passConfig.allowDiagonals = true;
        }
        m_config = passConfig;
        m_allowNegotiatedOverlap = false;
        m_blockingNets.clear();

        QList<UnroutedConnection> stillFailed;
        const int passTotal = qMax(1, static_cast<int>(connections.size()));

        for (int i = 0; i < connections.size(); ++i) {
            if (m_stopRequested) break;

            m_currentConnection = i + 1;
            const auto& conn = connections[i];

            QVector<AStarNode> path;
            bool ok = findPath(conn, path);

            if (ok && !path.isEmpty() && convertPathToTraces(path, conn)) {
                emit connectionRouted(conn.netName, m_currentConnection, passTotal);
            } else {
                stillFailed.append(conn);
                emit connectionFailed(conn.netName, m_currentConnection, passTotal);
            }

            if (config.reportProgress && config.progressInterval > 0 && (i % config.progressInterval == 0)) {
                emit progressChanged(static_cast<double>(i + 1) / passTotal,
                    QString("%1: %2/%3").arg(passName).arg(i + 1).arg(passTotal));
            }
        }

        connections = stillFailed;
        if (connections.isEmpty()) break;

        // PathFinder Negotiated Congestion rounds right after Initial Pass when enabled
        if (isInitial && baseConfig.enableNegotiatedCongestion && !connections.isEmpty() && !m_stopRequested) {
            const int pfRounds = qMax(1, baseConfig.maxNegotiationRounds);
            for (int pf = 0; pf < pfRounds && !connections.isEmpty() && !m_stopRequested; ++pf) {
                emit progressChanged(progress(),
                    QString("PathFinder negotiation round %1/%2").arg(pf + 1).arg(pfRounds));

                m_config = baseConfig;
                m_config.allowDiagonals = true;
                m_allowNegotiatedOverlap = true;
                m_presentCongestionCost = 8.0 * std::pow(1.6, pf);
                const float historyStep = 2.5f * static_cast<float>(pf + 1);
                m_blockingNets.clear();

                QSet<QString> roundConflictNets;
                QSet<QString> stillBlockedNets;

                for (int ci = 0; ci < connections.size() && !m_stopRequested; ++ci) {
                    const auto& conn = connections[ci];
                    QVector<AStarNode> path;
                    if (findPath(conn, path) && !path.isEmpty()) {
                        // Detect which router-created foreign nets this negotiated path overlaps
                        const int32_t connNetId = netIdFor(conn.netName);
                        bool overlapped = false;
                        for (const auto& node : path) {
                            const int layerOff = node.layer * m_gridHeight * m_gridWidth;
                            const int y0 = qMax(0, node.y - 1);
                            const int y1 = qMin(m_gridHeight - 1, node.y + 1);
                            const int x0 = qMax(0, node.x - 1);
                            const int x1 = qMin(m_gridWidth - 1, node.x + 1);
                            for (int ny = y0; ny <= y1; ++ny) {
                                for (int nx = x0; nx <= x1; ++nx) {
                                    const int idx = layerOff + ny * m_gridWidth + nx;
                                    const GridCell& gc = m_grid[idx];
                                    if (gc.traceOccupied && (gc.blocked & 2) == 0 &&
                                        gc.netId != 0 && gc.netId != connNetId) {
                                        overlapped = true;
                                        if (gc.netId < m_netNameById.size()) {
                                            roundConflictNets.insert(m_netNameById[gc.netId]);
                                        }
                                        if (idx < static_cast<int>(m_historyCost.size())) {
                                            m_historyCost[idx] += historyStep;
                                        }
                                    }
                                }
                            }
                        }
                        if (overlapped) {
                            roundConflictNets.insert(conn.netName);
                        } else {
                            // Clean path even in negotiated mode: commit immediately!
                            convertPathToTraces(path, conn);
                        }
                    } else {
                        stillBlockedNets.insert(conn.netName);
                    }
                }

                // Also accumulate history cost on blockers of unroutable nets
                if (!stillBlockedNets.isEmpty()) {
                    QSet<QString> blockerTargets;
                    for (const QString& fn : stillBlockedNets) {
                        blockerTargets.unite(m_blockingNets.value(fn));
                    }
                    accumulatePathFinderHistory(blockerTargets, historyStep * 0.6f);
                    for (const QString& bn : blockerTargets) {
                        if (roundConflictNets.size() < baseConfig.maxRipUpCount) {
                            roundConflictNets.insert(bn);
                        }
                    }
                }

                m_allowNegotiatedOverlap = false;
                if (roundConflictNets.isEmpty()) {
                    connections = findUnroutedConnections();
                    break;
                }

                // Rip conflicted router nets, rebuild grid preserving m_historyCost, and re-route strictly!
                const int ripped = ripUpSpecificNets(roundConflictNets);
                m_stats.ripUpCount += ripped;
                if (ripped <= 0) {
                    connections = findUnroutedConnections();
                    break;
                }

                buildGrid();
                markObstacles();
                rebuildCommittedEdgeSet();
                connections = findUnroutedConnections();

                // Strict legalization pass using updated m_historyCost (failed nets prioritized first!)
                std::stable_sort(connections.begin(), connections.end(),
                    [&](const UnroutedConnection& a, const UnroutedConnection& b) {
                        const bool aFailed = stillBlockedNets.contains(a.netName);
                        const bool bFailed = stillBlockedNets.contains(b.netName);
                        if (aFailed != bFailed) return aFailed;
                        return QLineF(a.start, a.end).length() < QLineF(b.start, b.end).length();
                    });

                QList<UnroutedConnection> pfStillFailed;
                for (int ci = 0; ci < connections.size() && !m_stopRequested; ++ci) {
                    const auto& conn = connections[ci];
                    QVector<AStarNode> path;
                    if (findPath(conn, path) && !path.isEmpty() && convertPathToTraces(path, conn)) {
                        // legally committed
                    } else {
                        pfStillFailed.append(conn);
                    }
                }
                connections = pfStillFailed;
            }
            m_allowNegotiatedOverlap = false;
            if (connections.isEmpty()) break;
        }
    }

    m_stats.failedNets.clear();
    QSet<QString> uniqueFailedNets;
    for (const auto& c : connections) {
        uniqueFailedNets.insert(c.netName);
    }
    m_stats.failedNets = uniqueFailedNets.values();
    std::sort(m_stats.failedNets.begin(), m_stats.failedNets.end());
    m_stats.failedConnections = connections.size();
    m_stats.routedConnections = qMax(0, m_stats.totalConnections - m_stats.failedConnections);

    updateStats();
    m_running = false;

    emit progressChanged(1.0, QString("Routing complete: %1/%2 routed")
        .arg(m_stats.routedConnections).arg(m_stats.totalConnections));
    emit routingFinished(m_stats);

    return m_stats;
}

bool PCBAutoRouter::routeNet(const QString& netName, const RouterConfig& config) {
    if (!m_scene) return false;

    m_config = config;
    if (m_config.allowViaInPad) {
        m_config.allowBlindBuriedVias = true;
    }
    m_allowNegotiatedOverlap = false;
    m_historyCost.clear();
    m_routerCreatedTraces.clear();
    m_routerCreatedVias.clear();

    cacheNetRules();
    extractBoardOutline();
    buildGrid();
    markObstacles();
    rebuildCommittedEdgeSet();

    auto connections = findUnroutedConnections();
    connections.erase(std::remove_if(connections.begin(), connections.end(),
        [&netName](const UnroutedConnection& c) { return c.netName != netName; }),
        connections.end());

    bool allOk = true;
    for (const auto& conn : connections) {
        QVector<AStarNode> path;
        if (findPath(conn, path) && !path.isEmpty() && convertPathToTraces(path, conn)) {
            // committed
        } else {
            allOk = false;
        }
    }
    return allOk;
}

// ============================================================================
// Grid management, rich Edge.Cuts extraction, and obstacle caching
// ============================================================================

int32_t PCBAutoRouter::getOrRegisterNetId(const QString& netName) {
    if (netName.isEmpty()) return 0;
    auto it = m_netIdByName.constFind(netName);
    if (it != m_netIdByName.constEnd()) return it.value();
    const int32_t id = static_cast<int32_t>(m_netNameById.size());
    m_netIdByName.insert(netName, id);
    m_netNameById.append(netName);
    NetRule rule = netRuleFor(netName);
    m_netRulesById.append(rule);
    return id;
}

int32_t PCBAutoRouter::netIdFor(const QString& netName) const {
    if (netName.isEmpty()) return 0;
    auto it = m_netIdByName.constFind(netName);
    return (it != m_netIdByName.constEnd()) ? it.value() : 0;
}

void PCBAutoRouter::cacheNetRules() {
    m_netRules.clear();
    m_netIdByName.clear();
    m_netNameById.clear();
    m_netRulesById.clear();
    m_maxNetClearance = qMax(0.05, m_config.clearance);

    // Index 0 = anonymous/un-netted default rule
    NetRule defaultRule;
    defaultRule.clearance = m_maxNetClearance;
    defaultRule.traceWidth = 0.25;
    defaultRule.maxExistingWidth = 0.25;
    m_netNameById.append(QString());
    m_netRulesById.append(defaultRule);

    if (!m_scene) return;
    QSet<QString> netNames;
    QHash<QString, double> widestTraceByNet;

    for (auto* item : m_scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            if (!pad->netName().isEmpty()) netNames.insert(pad->netName());
        } else if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue;
            const QString net = trace->netName();
            if (!net.isEmpty()) {
                netNames.insert(net);
                widestTraceByNet[net] = qMax(widestTraceByNet.value(net, 0.0), trace->width());
            }
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            if (!via->netName().isEmpty()) netNames.insert(via->netName());
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            if (!pour->netName().isEmpty()) netNames.insert(pour->netName());
        }
    }

    for (const QString& net : netNames) {
        NetClass nc = NetClassManager::instance().getClassForNet(net);
        NetRule rule;
        rule.clearance = qMax(m_config.clearance, nc.clearance);
        rule.traceWidth = (nc.traceWidth > 0.001) ? nc.traceWidth : 0.25;
        rule.maxExistingWidth = qMax(rule.traceWidth, widestTraceByNet.value(net, rule.traceWidth));
        m_netRules.insert(net, rule);
        const int32_t nid = static_cast<int32_t>(m_netNameById.size());
        m_netIdByName.insert(net, nid);
        m_netNameById.append(net);
        m_netRulesById.append(rule);
        m_maxNetClearance = qMax(m_maxNetClearance, rule.clearance);
    }
}

PCBAutoRouter::NetRule PCBAutoRouter::netRuleFor(const QString& netName) const {
    auto it = m_netRules.constFind(netName);
    if (it != m_netRules.constEnd()) {
        return it.value();
    }
    NetRule fallback;
    fallback.clearance = qMax(0.05, m_config.clearance);
    fallback.traceWidth = 0.25;
    fallback.maxExistingWidth = 0.25;
    return fallback;
}

void PCBAutoRouter::extractBoardOutline() {
    m_hasBoardOutline = false;
    m_hasAnyEdges = false;
    m_boardOutlinePath = QPainterPath();
    m_boardOutlinePath.setFillRule(Qt::OddEvenFill);
    m_boardEdgeSegments.clear();

    if (!m_scene) return;

    QList<QPair<QPointF, QPointF>> openSegments;
    bool hasClosedArea = false;

    for (auto* item : m_scene->items()) {
        auto* pcbItem = dynamic_cast<PCBItem*>(item);
        if (!pcbItem || pcbItem->layer() != PCBLayerManager::EdgeCuts) continue;

        if (auto* trace = dynamic_cast<TraceItem*>(pcbItem)) {
            const QPointF p1 = trace->mapToScene(trace->startPoint());
            const QPointF p2 = trace->mapToScene(trace->endPoint());
            if (QLineF(p1, p2).length() > 1e-5) {
                openSegments.append({p1, p2});
                m_boardEdgeSegments.append({p1, p2});
            }
        } else if (auto* shapeItem = dynamic_cast<PCBShapeItem*>(pcbItem)) {
            const QTransform xf = shapeItem->sceneTransform();
            const QSizeF sz = shapeItem->sizeMm();
            const double rx = sz.width() * 0.5;
            const double ry = sz.height() * 0.5;

            if (shapeItem->shapeKind() == PCBShapeItem::ShapeKind::Line) {
                const QPointF p1 = xf.map(QPointF(-rx, 0.0));
                const QPointF p2 = xf.map(QPointF(rx, 0.0));
                if (QLineF(p1, p2).length() > 1e-5) {
                    openSegments.append({p1, p2});
                    m_boardEdgeSegments.append({p1, p2});
                }
            } else if (shapeItem->shapeKind() == PCBShapeItem::ShapeKind::Circle) {
                // Sample true centerline ellipse (supports circular boards & internal circular cutouts)
                constexpr int kSteps = 36;
                QPolygonF poly;
                poly.reserve(kSteps + 1);
                for (int s = 0; s <= kSteps; ++s) {
                    const double ang = (2.0 * M_PI * s) / kSteps;
                    poly << xf.map(QPointF(rx * std::cos(ang), ry * std::sin(ang)));
                }
                for (int s = 0; s < kSteps; ++s) {
                    if (QLineF(poly[s], poly[s + 1]).length() > 1e-5) {
                        m_boardEdgeSegments.append({poly[s], poly[s + 1]});
                    }
                }
                m_boardOutlinePath.addPolygon(poly);
                hasClosedArea = true;
            } else if (shapeItem->shapeKind() == PCBShapeItem::ShapeKind::Arc) {
                // Sample true centerline arc in Qt angle convention (CCW from +X, y-down -> sin negated)
                const double span = shapeItem->spanAngleDeg();
                const int steps = qBound(8, static_cast<int>(std::ceil(std::abs(span) / 7.5)), 48);
                QPointF prev;
                for (int s = 0; s <= steps; ++s) {
                    const double deg = shapeItem->startAngleDeg() + (span * s) / steps;
                    const double rad = qDegreesToRadians(deg);
                    const QPointF pt = xf.map(QPointF(rx * std::cos(rad), -ry * std::sin(rad)));
                    if (s > 0 && QLineF(prev, pt).length() > 1e-5) {
                        openSegments.append({prev, pt});
                        m_boardEdgeSegments.append({prev, pt});
                    }
                    prev = pt;
                }
            }
        } else {
            const QPainterPath mapped = pcbItem->sceneTransform().map(pcbItem->shape());
            for (const QPolygonF& poly : mapped.toSubpathPolygons()) {
                if (poly.size() < 2) continue;
                const bool closed = (poly.size() >= 3 && QLineF(poly.first(), poly.last()).length() < 0.05);
                for (int k = 0; k + 1 < poly.size(); ++k) {
                    if (QLineF(poly[k], poly[k + 1]).length() > 1e-5) {
                        m_boardEdgeSegments.append({poly[k], poly[k + 1]});
                        if (!closed) openSegments.append({poly[k], poly[k + 1]});
                    }
                }
                if (closed) {
                    double area2 = 0.0;
                    for (int k = 0; k < poly.size(); ++k) {
                        const QPointF& a = poly[k];
                        const QPointF& b = poly[(k + 1) % poly.size()];
                        area2 += (a.x() * b.y() - b.x() * a.y());
                    }
                    if (std::abs(area2) > 1e-2) {
                        m_boardOutlinePath.addPolygon(poly);
                        hasClosedArea = true;
                    }
                }
            }
        }
    }

    // Chain open Edge.Cuts lines & arcs into closed contours (outer board + internal cutouts via OddEvenFill)
    // Any remaining unclosed segments (e.g. internal milled slots) remain enforced in m_boardEdgeSegments!
    if (!openSegments.isEmpty()) {
        constexpr double kEndpointTol = 0.08; // 80 um snapping tolerance (handles arc-to-line joins)
        QVector<bool> used(openSegments.size(), false);
        for (int i = 0; i < openSegments.size(); ++i) {
            if (used[i]) continue;
            used[i] = true;
            QPolygonF loop;
            loop << openSegments[i].first << openSegments[i].second;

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
                for (int j = 0; j < openSegments.size(); ++j) {
                    if (used[j]) continue;
                    const double dStart = QLineF(tail, openSegments[j].first).length();
                    const double dEnd = QLineF(tail, openSegments[j].second).length();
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
                    loop << (reverseSeg ? openSegments[bestIdx].first : openSegments[bestIdx].second);
                    extended = true;
                }
            }

            if (loop.size() >= 4 && QLineF(loop.first(), loop.last()).length() <= kEndpointTol) {
                loop.last() = loop.first();
                m_boardOutlinePath.addPolygon(loop);
                hasClosedArea = true;
            }
        }
    }

    m_hasBoardOutline = hasClosedArea;
    m_hasAnyEdges = !m_boardEdgeSegments.isEmpty() || m_hasBoardOutline;
}

void PCBAutoRouter::buildGrid() {
    double minX = 0, minY = 0, maxX = 100, maxY = 100;
    bool first = true;

    if (m_hasBoardOutline) {
        const QRectF bRect = m_boardOutlinePath.boundingRect();
        minX = bRect.left();
        minY = bRect.top();
        maxX = bRect.right();
        maxY = bRect.bottom();
        first = false;
    } else {
        for (auto* item : m_scene->items()) {
            auto* pcbItem = dynamic_cast<PCBItem*>(item);
            if (!pcbItem) continue;

            const QRectF rect = item->sceneBoundingRect();
            if (first) {
                minX = rect.left(); minY = rect.top();
                maxX = rect.right(); maxY = rect.bottom();
                first = false;
            } else {
                minX = qMin(minX, rect.left());
                minY = qMin(minY, rect.top());
                maxX = qMax(maxX, rect.right());
                maxY = qMax(maxY, rect.bottom());
            }
        }
        const double margin = qMax(m_config.clearance, m_config.viaClearance) * 3.0;
        minX -= margin; minY -= margin;
        maxX += margin; maxY += margin;
    }

    const double spacing = qMax(0.025, m_config.gridSpacing);
    m_config.gridSpacing = spacing;

    m_gridOriginX = minX;
    m_gridOriginY = minY;

    m_gridWidth = qBound(2, static_cast<int>(std::ceil((maxX - minX) / spacing)) + 2, m_config.maxGridWidth);
    m_gridHeight = qBound(2, static_cast<int>(std::ceil((maxY - minY) / spacing)) + 2, m_config.maxGridHeight);

    // Sync stackup copper layer count when targetLayerCount or inner enabledLayerIds require it
    int requiredLayers = PCBLayerManager::instance().copperLayerCount();
    if (m_config.targetLayerCount >= 2) {
        requiredLayers = qMax(requiredLayers, m_config.targetLayerCount);
    }
    for (int id : m_config.enabledLayerIds) {
        if (id >= 101 && id <= 130) {
            requiredLayers = qMax(requiredLayers, (id - 100) + 2);
        }
    }
    if (m_config.targetLayerCount >= 2 && m_config.targetLayerCount != PCBLayerManager::instance().copperLayerCount()) {
        PCBLayerManager::instance().setCopperLayerCount(qBound(2, requiredLayers, 32));
    } else if (requiredLayers > PCBLayerManager::instance().copperLayerCount()) {
        PCBLayerManager::instance().setCopperLayerCount(qBound(2, requiredLayers, 32));
    }

    m_activeLayers.clear();
    const auto copperLayers = PCBLayerManager::instance().copperLayers();
    for (const PCBLayer* layer : copperLayers) {
        if (!layer) continue;
        if (!m_config.enabledLayerIds.isEmpty()) {
            if (m_config.enabledLayerIds.contains(layer->id())) {
                m_activeLayers.append(layer->id());
            }
        } else {
            if (layer->id() == PCBLayerManager::TopCopper && !m_config.preferTopLayer) continue;
            if (layer->id() == PCBLayerManager::BottomCopper && !m_config.preferBottomLayer) continue;
            m_activeLayers.append(layer->id());
        }
    }
    if (m_activeLayers.isEmpty()) {
        m_activeLayers.append(PCBLayerManager::TopCopper);
        m_activeLayers.append(PCBLayerManager::BottomCopper);
    }
    m_gridLayers = m_activeLayers.size();
    m_stats.activeLayerCount = m_gridLayers;
    m_layerSegmentCounts.fill(0, m_gridLayers);

    const int totalCells = m_gridWidth * m_gridHeight * m_gridLayers;
    m_grid.resize(totalCells);
    std::fill(m_grid.begin(), m_grid.end(), GridCell{});
    m_edgeDistGrid.fill(std::numeric_limits<float>::max(), m_gridWidth * m_gridHeight);

    // Precompute nearBlocked halo radius covering both trace clearance and via clearance checks
    const double maxHaloMm = qMax(m_maxNetClearance, m_config.viaClearance)
                           + qMax(m_config.viaRadius + m_config.viaPreferredClearanceMargin, 0.50)
                           + spacing * 0.5;
    m_nearHaloRadius = qBound(2, static_cast<int>(std::ceil(maxHaloMm / spacing)), 6);

    // Allocate reusable generation-stamped A* scratch buffers ONCE per buildGrid()
    if (static_cast<int>(m_astarOpenGen.size()) != totalCells) {
        m_astarOpenGen.assign(static_cast<size_t>(totalCells), 0u);
        m_astarOpenIdx.assign(static_cast<size_t>(totalCells), -1);
        m_astarClosedGen.assign(static_cast<size_t>(totalCells), 0u);
        m_astarStamp = 0;
    }
}

void PCBAutoRouter::buildEdgeDistanceField() {
    if (!m_hasAnyEdges) return;

    const int nSeg = m_boardEdgeSegments.size();
    for (int y = 0; y < m_gridHeight; ++y) {
        for (int x = 0; x < m_gridWidth; ++x) {
            const QPointF pt = gridToScene(x, y);
            const int idx = y * m_gridWidth + x;

            // Check closed-contour containment (outer board + internal cutouts via OddEvenFill)
            if (m_hasBoardOutline && !m_boardOutlinePath.contains(pt)) {
                bool insidePad = false;
                for (const auto& pad : m_cachedPads) {
                    if (pad.sceneRect.contains(pt)) {
                        insidePad = true;
                        break;
                    }
                }
                if (!insidePad) {
                    m_edgeDistGrid[idx] = -1.0f;
                    for (int l = 0; l < m_gridLayers; ++l) {
                        GridCell* cell = cellAt(x, y, l);
                        if (cell) {
                            cell->isBoardEdge = true;
                            cell->blocked = true;
                        }
                    }
                    continue;
                }
            }

            // Compute exact Euclidean distance to nearest Edge.Cuts segment (outer edge, cutout, or open slot)
            double minDistSq = std::numeric_limits<double>::max();
            for (int s = 0; s < nSeg; ++s) {
                const double dSq = pointToSegmentDistSq(pt, m_boardEdgeSegments[s].first, m_boardEdgeSegments[s].second);
                if (dSq < minDistSq) minDistSq = dSq;
            }
            m_edgeDistGrid[idx] = (minDistSq < std::numeric_limits<double>::max())
                                      ? static_cast<float>(std::sqrt(minDistSq))
                                      : std::numeric_limits<float>::max();
        }
    }
}

float PCBAutoRouter::edgeDistAt(int x, int y) const {
    if (x < 0 || x >= m_gridWidth || y < 0 || y >= m_gridHeight) return -1.0f;
    const int idx = y * m_gridWidth + x;
    if (idx < 0 || idx >= m_edgeDistGrid.size()) return std::numeric_limits<float>::max();
    return m_edgeDistGrid[idx];
}

bool PCBAutoRouter::segmentClearsEdges(const QPointF& a, const QPointF& b, double minClearance) const {
    if (!m_hasAnyEdges || m_boardEdgeSegments.isEmpty()) return true;
    for (const auto& seg : m_boardEdgeSegments) {
        if (segmentToSegmentDist(a, b, seg.first, seg.second) < minClearance - 1e-5) {
            return false;
        }
    }
    return true;
}

void PCBAutoRouter::markPadOnGrid(PadItem* pad) {
    if (!pad) return;
    const QRectF sceneRect = pad->sceneBoundingRect();
    const bool isTH = (pad->drillSize() > 0.001);

    CachedPad cp;
    cp.sceneRect = sceneRect;
    cp.netName = pad->netName();
    cp.netId = getOrRegisterNetId(pad->netName());
    cp.physicalLayer = pad->layer();
    cp.isTH = isTH;
    m_cachedPads.append(cp);

    const QPoint gMin = sceneToGrid(sceneRect.topLeft());
    const QPoint gMax = sceneToGrid(sceneRect.bottomRight());

    const int xMin = qBound(0, qMin(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int xMax = qBound(0, qMax(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int yMin = qBound(0, qMin(gMin.y(), gMax.y()), m_gridHeight - 1);
    const int yMax = qBound(0, qMax(gMin.y(), gMax.y()), m_gridHeight - 1);

    const double halfGrid = m_config.gridSpacing * 0.5;
    const QRectF cellHitRect = sceneRect.adjusted(-halfGrid * 0.45, -halfGrid * 0.45, halfGrid * 0.45, halfGrid * 0.45);
    const QPoint gCenter = sceneToGrid(sceneRect.center());
    const int cx = qBound(0, gCenter.x(), m_gridWidth - 1);
    const int cy = qBound(0, gCenter.y(), m_gridHeight - 1);

    const int padGridLayer = gridLayerIndex(pad->layer());
    for (int l = 0; l < m_gridLayers; ++l) {
        if (!isTH && l != padGridLayer) continue;
        bool markedAny = false;
        for (int y = yMin; y <= yMax; ++y) {
            for (int x = xMin; x <= xMax; ++x) {
                if (cellHitRect.contains(gridToScene(x, y))) {
                    markCellOccupied(x, y, l, pad->netName());
                    markedAny = true;
                }
            }
        }
        if (!markedAny) {
            markCellOccupied(cx, cy, l, pad->netName());
        }
    }
}

void PCBAutoRouter::markCopperPourOnGrid(CopperPourItem* pour) {
    if (!pour || pour->itemType() != PCBItem::CopperPourType) return;
    const int layerIdx = gridLayerIndex(pour->layer());
    if (layerIdx < 0) return;

    const QPainterPath scenePath = pour->sceneTransform().map(pour->shape());
    const QRectF rect = scenePath.boundingRect();
    const QPoint g1 = sceneToGrid(rect.topLeft());
    const QPoint g2 = sceneToGrid(rect.bottomRight());

    const int xMin = qBound(0, qMin(g1.x(), g2.x()), m_gridWidth - 1);
    const int xMax = qBound(0, qMax(g1.x(), g2.x()), m_gridWidth - 1);
    const int yMin = qBound(0, qMin(g1.y(), g2.y()), m_gridHeight - 1);
    const int yMax = qBound(0, qMax(g1.y(), g2.y()), m_gridHeight - 1);

    for (int y = yMin; y <= yMax; ++y) {
        for (int x = xMin; x <= xMax; ++x) {
            if (scenePath.contains(gridToScene(x, y))) {
                markCellOccupied(x, y, layerIdx, pour->netName());
            }
        }
    }
}

void PCBAutoRouter::markViaOnGrid(ViaItem* via, bool appendToCache) {
    if (!via) return;
    const QPointF center = via->scenePos();
    const double radius = qMax(via->diameter() * 0.5, 0.10);

    if (appendToCache) {
        CachedVia cv;
        cv.scenePos = center;
        cv.radius = radius;
        cv.netName = via->netName();
        cv.netId = getOrRegisterNetId(via->netName());
        int zMin = m_gridLayers - 1;
        int zMax = 0;
        bool anySpanned = false;
        for (int li = 0; li < m_gridLayers && li < m_activeLayers.size(); ++li) {
            if (via->spansLayer(m_activeLayers[li])) {
                zMin = qMin(zMin, li);
                zMax = qMax(zMax, li);
                anySpanned = true;
            }
        }
        cv.startLayerIdx = anySpanned ? zMin : 0;
        cv.endLayerIdx = anySpanned ? zMax : qMax(0, m_gridLayers - 1);
        const int viaIdx = m_cachedVias.size();
        m_cachedVias.append(cv);
        indexViaInSpatialGrid(viaIdx);
    }

    const QRectF copperRect(center.x() - radius, center.y() - radius, radius * 2.0, radius * 2.0);
    const QPoint gMin = sceneToGrid(copperRect.topLeft());
    const QPoint gMax = sceneToGrid(copperRect.bottomRight());

    const int xMin = qBound(0, qMin(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int xMax = qBound(0, qMax(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int yMin = qBound(0, qMin(gMin.y(), gMax.y()), m_gridHeight - 1);
    const int yMax = qBound(0, qMax(gMin.y(), gMax.y()), m_gridHeight - 1);
    const double radSq = radius * radius;
    const QPoint gCenter = sceneToGrid(center);

    for (int layerIdx = 0; layerIdx < m_gridLayers && layerIdx < m_activeLayers.size(); ++layerIdx) {
        if (!via->spansLayer(m_activeLayers[layerIdx])) continue;
        for (int y = yMin; y <= yMax; ++y) {
            for (int x = xMin; x <= xMax; ++x) {
                const QPointF pt = gridToScene(x, y);
                const double dx = pt.x() - center.x();
                const double dy = pt.y() - center.y();
                if (dx * dx + dy * dy <= radSq + 1e-6 || (x == gCenter.x() && y == gCenter.y())) {
                    markCellOccupied(x, y, layerIdx, via->netName());
                }
            }
        }
    }
}

void PCBAutoRouter::markTraceOnGrid(TraceItem* trace) {
    if (!trace || trace->layer() == PCBLayerManager::EdgeCuts) return;
    const int layerIdx = gridLayerIndex(trace->layer());
    if (layerIdx < 0) return;

    const QPointF p1 = trace->mapToScene(trace->startPoint());
    const QPointF p2 = trace->mapToScene(trace->endPoint());
    const double halfW = qMax(trace->width() * 0.5, 0.05);
    const double halfGrid = m_config.gridSpacing * 0.5;
    const double markRadius = (halfW > halfGrid) ? (halfW + halfGrid) : halfW;
    const double halfWSq = markRadius * markRadius;

    // Update cached widest trace for this net (including padless pre-existing bold traces)
    if (!trace->netName().isEmpty()) {
        auto it = m_netRules.find(trace->netName());
        if (it == m_netRules.end()) {
            NetRule r = netRuleFor(trace->netName());
            r.maxExistingWidth = qMax(r.maxExistingWidth, trace->width());
            m_netRules.insert(trace->netName(), r);
        } else if (trace->width() > it->maxExistingWidth) {
            it->maxExistingWidth = trace->width();
        }
    }

    // Rasterize actual trace copper capsule (no clearance double-inflation)
    const QRectF segRect = QRectF(p1, p2).normalized().adjusted(-markRadius, -markRadius, markRadius, markRadius);
    const QPoint gMin = sceneToGrid(segRect.topLeft());
    const QPoint gMax = sceneToGrid(segRect.bottomRight());

    const int xMin = qBound(0, qMin(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int xMax = qBound(0, qMax(gMin.x(), gMax.x()), m_gridWidth - 1);
    const int yMin = qBound(0, qMin(gMin.y(), gMax.y()), m_gridHeight - 1);
    const int yMax = qBound(0, qMax(gMin.y(), gMax.y()), m_gridHeight - 1);

    const bool isFixedTrace = !m_routerCreatedTraces.contains(trace);
    for (int y = yMin; y <= yMax; ++y) {
        for (int x = xMin; x <= xMax; ++x) {
            const QPointF pt = gridToScene(x, y);
            if (pointToSegmentDistSq(pt, p1, p2) <= halfWSq + 1e-6) {
                markCellOccupied(x, y, layerIdx, trace->netName(), isFixedTrace);
                GridCell* cell = cellAt(x, y, layerIdx);
                if (cell) {
                    cell->traceOccupied = true;
                    cell->occupancyCost = 5.0;
                }
            }
        }
    }

    // Ensure Bresenham centerline cells are always marked even for very thin traces
    const QPoint gStart = sceneToGrid(p1);
    const QPoint gEnd = sceneToGrid(p2);
    int dx = qAbs(gEnd.x() - gStart.x());
    int dy = qAbs(gEnd.y() - gStart.y());
    int sx = gStart.x() < gEnd.x() ? 1 : -1;
    int sy = gStart.y() < gEnd.y() ? 1 : -1;
    int err = dx - dy;
    int x = gStart.x(), y = gStart.y();
    while (true) {
        if (isValidCell(x, y, layerIdx)) {
            markCellOccupied(x, y, layerIdx, trace->netName(), isFixedTrace);
            GridCell* cell = cellAt(x, y, layerIdx);
            if (cell) {
                cell->traceOccupied = true;
                cell->occupancyCost = 5.0;
            }
        }
        if (x == gEnd.x() && y == gEnd.y()) break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 < dx) { err += dx; y += sy; }
    }
}

void PCBAutoRouter::markObstacles() {
    m_cachedPads.clear();
    m_cachedVias.clear();
    m_viaBuckets.clear();
    m_viaBucketSizeMm = qMax(1.5, m_config.gridSpacing * 6.0);

    for (auto* item : m_scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            markPadOnGrid(pad);
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            markCopperPourOnGrid(pour);
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            markViaOnGrid(via, true);
        }
    }

    // Build 2D spatial pad index for fast local clearance & via keepout queries
    buildPadSpatialIndex();

    // Build exact per-cell Edge.Cuts distance field after m_cachedPads is populated
    buildEdgeDistanceField();

    // Mark existing traces
    markExistingTraces();
}

void PCBAutoRouter::markExistingTraces() {
    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            markTraceOnGrid(trace);
        }
    }
}

PCBAutoRouter::GridCell* PCBAutoRouter::cellAt(int x, int y, int layer) {
    if (!isValidCell(x, y, layer)) return nullptr;
    return &m_grid[(layer * m_gridHeight + y) * m_gridWidth + x];
}

const PCBAutoRouter::GridCell* PCBAutoRouter::cellAt(int x, int y, int layer) const {
    if (!isValidCell(x, y, layer)) return nullptr;
    return &m_grid[(layer * m_gridHeight + y) * m_gridWidth + x];
}

bool PCBAutoRouter::isValidCell(int x, int y, int layer) const {
    return x >= 0 && x < m_gridWidth && y >= 0 && y < m_gridHeight && layer >= 0 && layer < m_gridLayers;
}

void PCBAutoRouter::markCellOccupied(int x, int y, int layer, const QString& netName, bool isFixed) {
    if (!isValidCell(x, y, layer)) return;
    const int layerOff = layer * m_gridHeight * m_gridWidth;
    GridCell* cell = &m_grid[layerOff + y * m_gridWidth + x];

    const bool wasBlocked = (cell->blocked != 0);
    const uint8_t mask = isFixed ? static_cast<uint8_t>(3) : static_cast<uint8_t>(1);
    const int32_t nid = getOrRegisterNetId(netName);

    if (nid == 0) {
        cell->blocked |= mask;
        cell->netId = 0;
    } else if (wasBlocked && cell->netId == 0) {
        cell->blocked |= mask;
        return;
    } else if (cell->netId == 0) {
        cell->netId = nid;
        cell->blocked |= mask;
    } else if (cell->netId != nid) {
        cell->netId = 0;
        cell->blocked |= mask;
    } else {
        cell->blocked |= mask;
    }

    if (!wasBlocked && cell->blocked) {
        const int r = m_nearHaloRadius;
        const int y0 = qMax(0, y - r);
        const int y1 = qMin(m_gridHeight - 1, y + r);
        const int x0 = qMax(0, x - r);
        const int x1 = qMin(m_gridWidth - 1, x + r);
        for (int hy = y0; hy <= y1; ++hy) {
            GridCell* row = &m_grid[layerOff + hy * m_gridWidth];
            for (int hx = x0; hx <= x1; ++hx) {
                row[hx].nearBlocked = 1;
            }
        }
    }
}

QPointF PCBAutoRouter::gridToScene(int gx, int gy) const {
    return QPointF(m_gridOriginX + gx * m_config.gridSpacing,
                   m_gridOriginY + gy * m_config.gridSpacing);
}

QPoint PCBAutoRouter::sceneToGrid(QPointF scenePos) const {
    const int gx = qRound((scenePos.x() - m_gridOriginX) / m_config.gridSpacing);
    const int gy = qRound((scenePos.y() - m_gridOriginY) / m_config.gridSpacing);
    return QPoint(gx, gy);
}

// ============================================================================
// Connection discovery (deduplicated pads + real DSU connectivity + Prim MST)
// ============================================================================

QMultiMap<QString, QPointF> PCBAutoRouter::groupPadsByNet() {
    QMultiMap<QString, QPointF> netPads;
    if (!m_scene) return netPads;

    for (auto* item : m_scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            const QString net = pad->netName();
            if (!net.isEmpty()) {
                netPads.insert(net, pad->scenePos());
            }
        }
    }

    return netPads;
}

bool PCBAutoRouter::arePadsConnected(QPointF p1, QPointF p2, const QString& netName) const {
    if (!m_scene || netName.isEmpty()) return false;
    if (QLineF(p1, p2).length() < 0.05) return true;

    struct NetSeg { QPointF a, b; int layer; double halfW; };
    struct NetVia { QPointF pos; double rad; ViaItem* item; };
    struct NetPour { QPainterPath path; int layer; };

    QVector<NetSeg> segs;
    QVector<NetVia> vias;
    QVector<NetPour> pours;
    int p1Layer = -1, p2Layer = -1;
    bool p1TH = false, p2TH = false;
    QRectF p1Rect(p1.x() - 0.25, p1.y() - 0.25, 0.5, 0.5);
    QRectF p2Rect(p2.x() - 0.25, p2.y() - 0.25, 0.5, 0.5);

    for (auto* item : m_scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            if (pad->netName() != netName) continue;
            if (QLineF(pad->scenePos(), p1).length() < 0.1) {
                p1Layer = pad->layer();
                p1TH = (pad->drillSize() > 0.001);
                p1Rect = pad->sceneBoundingRect();
            }
            if (QLineF(pad->scenePos(), p2).length() < 0.1) {
                p2Layer = pad->layer();
                p2TH = (pad->drillSize() > 0.001);
                p2Rect = pad->sceneBoundingRect();
            }
        } else if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->netName() != netName || trace->layer() == PCBLayerManager::EdgeCuts) continue;
            segs.append({trace->mapToScene(trace->startPoint()),
                         trace->mapToScene(trace->endPoint()),
                         trace->layer(),
                         qMax(trace->width() * 0.5, 0.1)});
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            if (via->netName() != netName) continue;
            vias.append({via->scenePos(), qMax(via->diameter() * 0.5, 0.2), via});
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            if (pour->netName() != netName || !pour->filled()) continue;
            pours.append({pour->sceneTransform().map(pour->shape()), pour->layer()});
        }
    }

    const int nSeg = segs.size();
    const int nVia = vias.size();
    const int nPour = pours.size();
    const int baseSeg = 2;
    const int baseVia = baseSeg + nSeg;
    const int basePour = baseVia + nVia;
    DisjointSet dsu(basePour + nPour);

    const double tol = qMax(0.15, m_config.gridSpacing * 0.6);

    auto padTouchesSeg = [&](const QRectF& rect, int padLayer, bool isTH, const NetSeg& s) {
        if (!isTH && padLayer >= 0 && padLayer != s.layer) return false;
        return segmentToRectDist(s.a, s.b, rect) <= s.halfW + tol;
    };
    auto padTouchesVia = [&](const QRectF& rect, int padLayer, bool isTH, const NetVia& v) {
        if (!isTH && padLayer >= 0 && !v.item->spansLayer(padLayer)) return false;
        return pointToRectDist(v.pos, rect) <= v.rad + tol;
    };

    for (int i = 0; i < nSeg; ++i) {
        if (padTouchesSeg(p1Rect, p1Layer, p1TH, segs[i])) dsu.unite(0, baseSeg + i);
        if (padTouchesSeg(p2Rect, p2Layer, p2TH, segs[i])) dsu.unite(1, baseSeg + i);
        for (int j = i + 1; j < nSeg; ++j) {
            if (segs[i].layer != segs[j].layer) continue;
            if (segmentToSegmentDist(segs[i].a, segs[i].b, segs[j].a, segs[j].b) <= segs[i].halfW + segs[j].halfW + tol) {
                dsu.unite(baseSeg + i, baseSeg + j);
            }
        }
        for (int v = 0; v < nVia; ++v) {
            if (!vias[v].item->spansLayer(segs[i].layer)) continue;
            const double d = std::sqrt(pointToSegmentDistSq(vias[v].pos, segs[i].a, segs[i].b));
            if (d <= segs[i].halfW + vias[v].rad + tol) {
                dsu.unite(baseSeg + i, baseVia + v);
            }
        }
        for (int p = 0; p < nPour; ++p) {
            if (pours[p].layer != segs[i].layer) continue;
            if (pours[p].path.contains(segs[i].a) || pours[p].path.contains(segs[i].b)) {
                dsu.unite(baseSeg + i, basePour + p);
            }
        }
    }
    for (int v = 0; v < nVia; ++v) {
        if (padTouchesVia(p1Rect, p1Layer, p1TH, vias[v])) dsu.unite(0, baseVia + v);
        if (padTouchesVia(p2Rect, p2Layer, p2TH, vias[v])) dsu.unite(1, baseVia + v);
        for (int p = 0; p < nPour; ++p) {
            if (vias[v].item->spansLayer(pours[p].layer) && pours[p].path.contains(vias[v].pos)) {
                dsu.unite(baseVia + v, basePour + p);
            }
        }
    }
    for (int p = 0; p < nPour; ++p) {
        if ((p1TH || p1Layer == pours[p].layer) && pours[p].path.contains(p1)) dsu.unite(0, basePour + p);
        if ((p2TH || p2Layer == pours[p].layer) && pours[p].path.contains(p2)) dsu.unite(1, basePour + p);
    }

    return dsu.find(0) == dsu.find(1);
}

QList<PCBAutoRouter::UnroutedConnection> PCBAutoRouter::findUnroutedConnections() {
    QList<UnroutedConnection> connections;
    if (!m_scene) return connections;

    struct NetPadInfo {
        QPointF pos;
        QRectF rect;
        double minDim = 1.0;
        int physicalLayer = 0;
        int gridLayer = 0;
        bool isTH = false;
    };
    struct NetSegInfo { QPointF a, b; int layer; double halfW; };
    struct NetViaInfo { QPointF pos; double rad; ViaItem* item; };
    struct NetPourInfo { QPainterPath path; int layer; };

    QMap<QString, QVector<NetPadInfo>> padsByNet;
    QMap<QString, QVector<NetSegInfo>> segsByNet;
    QMap<QString, QVector<NetViaInfo>> viasByNet;
    QMap<QString, QVector<NetPourInfo>> poursByNet;

    for (auto* item : m_scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            const QString net = pad->netName();
            if (net.isEmpty()) continue;
            NetPadInfo info;
            info.pos = pad->scenePos();
            info.rect = pad->sceneBoundingRect();
            info.minDim = qMax(0.2, qMin(info.rect.width(), info.rect.height()));
            info.physicalLayer = pad->layer();
            const int gl = gridLayerIndex(pad->layer());
            info.gridLayer = (gl >= 0) ? gl : 0;
            info.isTH = (pad->drillSize() > 0.001);
            padsByNet[net].append(info);
        } else if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            const QString net = trace->netName();
            if (net.isEmpty() || trace->layer() == PCBLayerManager::EdgeCuts) continue;
            segsByNet[net].append({trace->mapToScene(trace->startPoint()),
                                   trace->mapToScene(trace->endPoint()),
                                   trace->layer(),
                                   qMax(trace->width() * 0.5, 0.1)});
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            const QString net = via->netName();
            if (net.isEmpty()) continue;
            viasByNet[net].append({via->scenePos(), qMax(via->diameter() * 0.5, 0.2), via});
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            const QString net = pour->netName();
            if (net.isEmpty() || !pour->filled()) continue;
            poursByNet[net].append({pour->sceneTransform().map(pour->shape()), pour->layer()});
        }
    }

    auto isPowerOrGroundNet = [](const QString& name) {
        const QString up = name.trimmed().toUpper();
        if (up.isEmpty()) return false;
        static const QStringList kPwrTokens = {
            "GND", "AGND", "DGND", "PGND", "VSS", "AVSS", "DVSS",
            "VCC", "VDD", "AVDD", "DVDD", "VBUS", "VBAT", "VIN", "VOUT",
            "PWR", "POWER", "3V3", "3.3V", "5V", "12V", "24V", "+3V3", "+5V", "+12V"
        };
        for (const QString& tok : kPwrTokens) {
            if (up == tok || up.startsWith(tok + "_") || up.endsWith("_" + tok) ||
                up.startsWith("+" + tok) || up.startsWith("-" + tok)) {
                return true;
            }
        }
        return false;
    };

    const double tol = qMax(0.15, m_config.gridSpacing * 0.6);

    for (auto it = padsByNet.cbegin(); it != padsByNet.cend(); ++it) {
        const QString& netName = it.key();
        if (m_config.netScope == RouterConfig::NetScope::SignalOnly && isPowerOrGroundNet(netName)) {
            continue;
        }
        if (m_config.netScope == RouterConfig::NetScope::PowerGroundOnly && !isPowerOrGroundNet(netName)) {
            continue;
        }

        const auto& pads = it.value();
        const int nPads = pads.size();
        if (nPads < 2) continue;

        const auto& segs = segsByNet[netName];
        const auto& vias = viasByNet[netName];
        const auto& pours = poursByNet[netName];
        const int nSeg = segs.size();
        const int nVia = vias.size();
        const int nPour = pours.size();

        const int baseSeg = nPads;
        const int baseVia = baseSeg + nSeg;
        const int basePour = baseVia + nVia;
        DisjointSet dsu(basePour + nPour);

        for (int i = 0; i < nPads; ++i) {
            for (int j = i + 1; j < nPads; ++j) {
                if (!pads[i].isTH && !pads[j].isTH && pads[i].physicalLayer != pads[j].physicalLayer) continue;
                if (pads[i].rect.adjusted(-0.05, -0.05, 0.05, 0.05).intersects(pads[j].rect)) {
                    dsu.unite(i, j);
                }
            }
        }

        for (int s = 0; s < nSeg; ++s) {
            for (int p = 0; p < nPads; ++p) {
                if (!pads[p].isTH && pads[p].physicalLayer != segs[s].layer) continue;
                if (segmentToRectDist(segs[s].a, segs[s].b, pads[p].rect) <= segs[s].halfW + tol) {
                    dsu.unite(p, baseSeg + s);
                }
            }
            for (int s2 = s + 1; s2 < nSeg; ++s2) {
                if (segs[s].layer != segs[s2].layer) continue;
                if (segmentToSegmentDist(segs[s].a, segs[s].b, segs[s2].a, segs[s2].b) <= segs[s].halfW + segs[s2].halfW + tol) {
                    dsu.unite(baseSeg + s, baseSeg + s2);
                }
            }
            for (int v = 0; v < nVia; ++v) {
                if (!vias[v].item->spansLayer(segs[s].layer)) continue;
                if (std::sqrt(pointToSegmentDistSq(vias[v].pos, segs[s].a, segs[s].b)) <= segs[s].halfW + vias[v].rad + tol) {
                    dsu.unite(baseSeg + s, baseVia + v);
                }
            }
            for (int pr = 0; pr < nPour; ++pr) {
                if (pours[pr].layer != segs[s].layer) continue;
                if (pours[pr].path.contains(segs[s].a) || pours[pr].path.contains(segs[s].b)) {
                    dsu.unite(baseSeg + s, basePour + pr);
                }
            }
        }

        for (int v = 0; v < nVia; ++v) {
            for (int p = 0; p < nPads; ++p) {
                if (!pads[p].isTH && !vias[v].item->spansLayer(pads[p].physicalLayer)) continue;
                if (pointToRectDist(vias[v].pos, pads[p].rect) <= vias[v].rad + tol) {
                    dsu.unite(p, baseVia + v);
                }
            }
            for (int pr = 0; pr < nPour; ++pr) {
                if (vias[v].item->spansLayer(pours[pr].layer) && pours[pr].path.contains(vias[v].pos)) {
                    dsu.unite(baseVia + v, basePour + pr);
                }
            }
        }

        for (int pr = 0; pr < nPour; ++pr) {
            for (int p = 0; p < nPads; ++p) {
                if (!pads[p].isTH && pads[p].physicalLayer != pours[pr].layer) continue;
                if (pours[pr].path.contains(pads[p].pos)) {
                    dsu.unite(p, basePour + pr);
                }
            }
        }

        QVector<bool> inTree(nPads, false);
        QVector<double> minCost(nPads, std::numeric_limits<double>::max());
        QVector<int> parentPad(nPads, -1);
        minCost[0] = 0.0;

        const NetRule rule = netRuleFor(netName);

        for (int step = 0; step < nPads; ++step) {
            int u = -1;
            double best = std::numeric_limits<double>::max();
            for (int i = 0; i < nPads; ++i) {
                if (!inTree[i] && minCost[i] < best) {
                    best = minCost[i];
                    u = i;
                }
            }
            if (u < 0) break;
            inTree[u] = true;

            if (parentPad[u] >= 0 && best > 0.0) {
                const auto& a = pads[parentPad[u]];
                const auto& b = pads[u];
                UnroutedConnection conn;
                conn.netName = netName;
                conn.start = a.pos;
                conn.end = b.pos;
                conn.startLayer = a.gridLayer;
                conn.endLayer = b.gridLayer;
                conn.startIsTH = a.isTH;
                conn.endIsTH = b.isTH;
                conn.startPadMinDim = a.minDim;
                conn.endPadMinDim = b.minDim;
                conn.traceWidth = rule.traceWidth;
                conn.startClearance = rule.clearance;
                connections.append(conn);
            }

            for (int v = 0; v < nPads; ++v) {
                if (inTree[v]) continue;
                const double w = (dsu.find(u) == dsu.find(v)) ? 0.0 : QLineF(pads[u].pos, pads[v].pos).length();
                if (w < minCost[v]) {
                    minCost[v] = w;
                    parentPad[v] = u;
                }
            }
        }
    }

    // Route wider (bold) power/bus nets first or shortest-first?
    // Shortest-first with slight priority to wider nets so bold trunks claim clean corridors before thin signals.
    std::sort(connections.begin(), connections.end(),
              [](const UnroutedConnection& a, const UnroutedConnection& b) {
                  const bool aBold = (a.traceWidth >= 0.5);
                  const bool bBold = (b.traceWidth >= 0.5);
                  if (aBold != bBold) return aBold;
                  const double la = QLineF(a.start, a.end).length();
                  const double lb = QLineF(b.start, b.end).length();
                  if (std::abs(la - lb) > 1e-6) return la < lb;
                  return a.netName < b.netName;
              });

    return connections;
}

// ============================================================================
// A* Pathfinding (with neck-down escape zones & full-board detour fallback)
// ============================================================================

void PCBAutoRouter::buildPadSpatialIndex() {
    m_padBuckets.clear();
    m_padBucketSizeMm = qMax(1.5, m_config.gridSpacing * 6.0);
    m_padVisitGen.assign(static_cast<size_t>(m_cachedPads.size()), 0u);
    m_padVisitStamp = 0;
    const double invB = 1.0 / m_padBucketSizeMm;

    for (int i = 0; i < m_cachedPads.size(); ++i) {
        const QRectF& r = m_cachedPads[i].sceneRect;
        const int bx0 = static_cast<int>(std::floor(r.left() * invB));
        const int bx1 = static_cast<int>(std::floor(r.right() * invB));
        const int by0 = static_cast<int>(std::floor(r.top() * invB));
        const int by1 = static_cast<int>(std::floor(r.bottom() * invB));
        for (int by = by0; by <= by1; ++by) {
            for (int bx = bx0; bx <= bx1; ++bx) {
                const qint64 key = (static_cast<qint64>(bx) << 32) ^ static_cast<quint32>(by);
                m_padBuckets[key].append(i);
            }
        }
    }
}

void PCBAutoRouter::indexViaInSpatialGrid(int viaIdx) {
    if (viaIdx < 0 || viaIdx >= m_cachedVias.size()) return;
    const auto& v = m_cachedVias[viaIdx];
    const double invB = 1.0 / m_viaBucketSizeMm;
    const double r = v.radius;
    const int bx0 = static_cast<int>(std::floor((v.scenePos.x() - r) * invB));
    const int bx1 = static_cast<int>(std::floor((v.scenePos.x() + r) * invB));
    const int by0 = static_cast<int>(std::floor((v.scenePos.y() - r) * invB));
    const int by1 = static_cast<int>(std::floor((v.scenePos.y() + r) * invB));
    for (int by = by0; by <= by1; ++by) {
        for (int bx = bx0; bx <= bx1; ++bx) {
            const qint64 key = (static_cast<qint64>(bx) << 32) ^ static_cast<quint32>(by);
            m_viaBuckets[key].append(viaIdx);
        }
    }
}

QVector<PCBAutoRouter::EscapeCandidate> PCBAutoRouter::collectSafeEscapeCells(
    const QPointF& padPos, int padLayer, bool isTH,
    const QString& netName, double clearance, double neckWidth) const
{
    QVector<EscapeCandidate> results;
    QPoint gCenter = sceneToGrid(padPos);
    gCenter.setX(qBound(0, gCenter.x(), m_gridWidth - 1));
    gCenter.setY(qBound(0, gCenter.y(), m_gridHeight - 1));

    const double halfW = neckWidth * 0.5;
    const double reqCl = qMax(0.0, clearance);
    const double shortFloor = 0.005; // strictly no physical short with any foreign pad/via/edge

    QVector<int> layersToCheck;
    if (isTH && m_gridLayers > 1) {
        for (int l = 0; l < m_gridLayers; ++l) layersToCheck.append(l);
    } else {
        layersToCheck.append(qBound(0, padLayer, m_gridLayers - 1));
    }

    // Determine pad's own half-dimensions so elongated fine-pitch pads (QFN/SO-DIMM/M.2) escape past their tips
    const int32_t netId = netIdFor(netName);
    double padHalfW = 0.25, padHalfH = 0.25;
    {
        const QRectF probe(padPos.x() - 0.1, padPos.y() - 0.1, 0.2, 0.2);
        forEachPadInRect(probe, [&](int pIdx) {
            const auto& cp = m_cachedPads[pIdx];
            if (cp.netId == netId && cp.sceneRect.contains(padPos)) {
                padHalfW = qMax(padHalfW, cp.sceneRect.width() * 0.5);
                padHalfH = qMax(padHalfH, cp.sceneRect.height() * 0.5);
            }
            return true;
        });
    }
    const int radX = qBound(1, static_cast<int>(std::ceil((padHalfW + m_config.clearance + m_config.gridSpacing) / m_config.gridSpacing)), 5);
    const int radY = qBound(1, static_cast<int>(std::ceil((padHalfH + m_config.clearance + m_config.gridSpacing) / m_config.gridSpacing)), 5);
    const double maxEscapeDist = std::hypot(padHalfW, padHalfH) + m_config.gridSpacing * 2.5 + m_config.clearance;

    for (int l : layersToCheck) {
        const int physLayer = (l >= 0 && l < m_activeLayers.size()) ? m_activeLayers[l] : -1;
        QVector<EscapeCandidate> passableFullCl;
        QVector<EscapeCandidate> passableShortFree;
        EscapeCandidate bestCenterFallback;
        bool hasCenterFallback = false;

        for (int dy = -radY; dy <= radY; ++dy) {
            const int gy = gCenter.y() + dy;
            if (gy < 0 || gy >= m_gridHeight) continue;
            for (int dx = -radX; dx <= radX; ++dx) {
                const int gx = gCenter.x() + dx;
                if (gx < 0 || gx >= m_gridWidth) continue;

                const GridCell* cell = cellAt(gx, gy, l);
                if (!cell || cell->isBoardEdge) continue;
                if (cell->netId != 0 && cell->netId != netId) continue;

                const QPointF gPos = gridToScene(gx, gy);
                const double dist = QLineF(padPos, gPos).length();
                if (dist > maxEscapeDist) continue;

                // Evaluate best short-free stub from padPos to gPos
                QVector<QPointF> stub = makeLegalStub(padPos, gPos, QPointF(), true,
                                                      physLayer, netName, reqCl, neckWidth);
                const double gap = stubMinForeignClearance(stub, physLayer, netName, halfW);
                if (gap <= shortFloor) {
                    continue; // Reject any candidate whose stub shorts a foreign pad/via/edge
                }

                const bool passable = isCellPassable(gx, gy, l, netId, nullptr, halfW);
                EscapeCandidate cand;
                cand.x = gx;
                cand.y = gy;
                cand.layer = l;
                cand.minGap = gap;
                cand.stubCost = dist + ((gap < reqCl - 1e-4) ? (reqCl - gap) * 8.0 : 0.0);

                if (passable) {
                    if (gap >= reqCl - 1e-4) {
                        passableFullCl.append(cand);
                    } else {
                        passableShortFree.append(cand);
                    }
                } else if (dx == 0 && dy == 0) {
                    bestCenterFallback = cand;
                    hasCenterFallback = true;
                }
            }
        }

        auto sortByCost = [](const EscapeCandidate& a, const EscapeCandidate& b) {
            return a.stubCost < b.stubCost;
        };
        std::sort(passableFullCl.begin(), passableFullCl.end(), sortByCost);
        std::sort(passableShortFree.begin(), passableShortFree.end(), sortByCost);

        // Keep up to 4 best passable escape cells per layer
        int added = 0;
        for (const auto& c : passableFullCl) {
            results.append(c);
            if (++added >= 4) break;
        }
        if (added < 2) {
            for (const auto& c : passableShortFree) {
                results.append(c);
                if (++added >= 3) break;
            }
        }
        // HDI Microvia-in-Pad (VIPPO): if pad center can drop a blind microvia to an adjacent inner layer,
        // include gCenter on this outer layer so A* can immediately dive off trapped fine-pitch SMD pads.
        if (m_config.allowViaInPad && !isTH && m_gridLayers >= 2) {
            const GridCell* centerCell = cellAt(gCenter.x(), gCenter.y(), l);
            if (centerCell && !centerCell->isBoardEdge &&
                (centerCell->netId == 0 || centerCell->netId == netId)) {
                const int adjL = (l == 0) ? 1 : (l == m_gridLayers - 1 ? m_gridLayers - 2 : -1);
                if (adjL >= 0 && isViaPassable(gCenter.x(), gCenter.y(), netId, nullptr, l, adjL)) {
                    const QPointF gPos = gridToScene(gCenter.x(), gCenter.y());
                    QVector<QPointF> stub = makeLegalStub(padPos, gPos, QPointF(), true,
                                                          physLayer, netName, reqCl, neckWidth);
                    const double gap = stubMinForeignClearance(stub, physLayer, netName, halfW);
                    if (gap > shortFloor) {
                        bool alreadyPresent = false;
                        for (const auto& existing : results) {
                            if (existing.x == gCenter.x() && existing.y == gCenter.y() && existing.layer == l) {
                                alreadyPresent = true;
                                break;
                            }
                        }
                        if (!alreadyPresent) {
                            EscapeCandidate vippo;
                            vippo.x = gCenter.x();
                            vippo.y = gCenter.y();
                            vippo.layer = l;
                            vippo.minGap = gap;
                            vippo.stubCost = QLineF(padPos, gPos).length() + 0.15;
                            results.append(vippo);
                            added++;
                        }
                    }
                }
            }
        }
        if (hasCenterFallback && added < 3) {
            bestCenterFallback.stubCost += 0.25;
            results.append(bestCenterFallback);
        }
    }

    return results;
}

double PCBAutoRouter::computeNeckWidth(double targetWidth, double padMinDim) const {
    if (!m_config.enablePadNeckDown || targetWidth <= padMinDim * 1.02) {
        return targetWidth;
    }
    const double floorW = qMax(0.10, m_config.minNeckDownWidth);
    return qBound(floorW, padMinDim * 0.90, targetWidth);
}

bool PCBAutoRouter::findPath(const UnroutedConnection& conn, QVector<AStarNode>& outPath) {
    QPoint gStart = sceneToGrid(conn.start);
    QPoint gEnd = sceneToGrid(conn.end);
    gStart.setX(qBound(0, gStart.x(), m_gridWidth - 1));
    gStart.setY(qBound(0, gStart.y(), m_gridHeight - 1));
    gEnd.setX(qBound(0, gEnd.x(), m_gridWidth - 1));
    gEnd.setY(qBound(0, gEnd.y(), m_gridHeight - 1));

    const int marginCells = std::max(15, static_cast<int>(20.0 / m_config.gridSpacing));
    const int bMinX = std::max(0, std::min(gStart.x(), gEnd.x()) - marginCells);
    const int bMaxX = std::min(m_gridWidth - 1, std::max(gStart.x(), gEnd.x()) + marginCells);
    const int bMinY = std::max(0, std::min(gStart.y(), gEnd.y()) - marginCells);
    const int bMaxY = std::min(m_gridHeight - 1, std::max(gStart.y(), gEnd.y()) + marginCells);

    const int itersBefore = m_stats.iterations;
    bool hitBounds = false;
    if (findPathBounded(conn, outPath, bMinX, bMaxX, bMinY, bMaxY, &hitBounds)) {
        return true;
    }
    const int itersUsed = m_stats.iterations - itersBefore;

    // Only retry full-board if bounded A* actually hit the search window boundary
    // (avoids wasting full-board retries on completely trapped local pad escapes).
    if (hitBounds && itersUsed < m_config.maxIterations &&
        (bMinX > 0 || bMaxX < m_gridWidth - 1 || bMinY > 0 || bMaxY < m_gridHeight - 1)) {
        return findPathBounded(conn, outPath, 0, m_gridWidth - 1, 0, m_gridHeight - 1, nullptr);
    }
    return false;
}

bool PCBAutoRouter::findPathBounded(const UnroutedConnection& conn, QVector<AStarNode>& outPath,
                                    int bMinX, int bMaxX, int bMinY, int bMaxY, bool* hitBoundsOut) {
    QPoint gStart = sceneToGrid(conn.start);
    QPoint gEnd = sceneToGrid(conn.end);

    gStart.setX(qBound(0, gStart.x(), m_gridWidth - 1));
    gStart.setY(qBound(0, gStart.y(), m_gridHeight - 1));
    gEnd.setX(qBound(0, gEnd.x(), m_gridWidth - 1));
    gEnd.setY(qBound(0, gEnd.y(), m_gridHeight - 1));

    const int startLayer = qBound(0, conn.startLayer, m_gridLayers - 1);
    const int endLayer = qBound(0, conn.endLayer, m_gridLayers - 1);
    const bool startIsTH = conn.startIsTH;
    const bool endIsTH = conn.endIsTH;

    const double startNeckW = computeNeckWidth(conn.traceWidth, conn.startPadMinDim);
    const double endNeckW = computeNeckWidth(conn.traceWidth, conn.endPadMinDim);
    const bool hasStartNeck = (startNeckW < conn.traceWidth - 1e-4);
    const bool hasEndNeck = (endNeckW < conn.traceWidth - 1e-4);
    const int escapeRadiusCells = qMax(2, static_cast<int>(std::ceil((conn.traceWidth * 0.5 + conn.startClearance + 0.5) / m_config.gridSpacing)) + 1);
    const int escapeRadiusSq = escapeRadiusCells * escapeRadiusCells;

    const int32_t connNetId = getOrRegisterNetId(conn.netName);
    const int totalCells = m_gridWidth * m_gridHeight * m_gridLayers;
    if (static_cast<int>(m_astarOpenGen.size()) != totalCells) {
        m_astarOpenGen.assign(static_cast<size_t>(totalCells), 0u);
        m_astarOpenIdx.assign(static_cast<size_t>(totalCells), -1);
        m_astarClosedGen.assign(static_cast<size_t>(totalCells), 0u);
        m_astarStamp = 0;
    }
    if (++m_astarStamp == 0) {
        std::fill(m_astarOpenGen.begin(), m_astarOpenGen.end(), 0u);
        std::fill(m_astarClosedGen.begin(), m_astarClosedGen.end(), 0u);
        m_astarStamp = 1;
    }
    const uint32_t stamp = m_astarStamp;
    m_astarNodes.clear();
    if (m_astarNodes.capacity() < 2048) m_astarNodes.reserve(2048);
    auto& nodes = m_astarNodes;
    std::priority_queue<AStarOpenEntry, std::vector<AStarOpenEntry>, std::greater<AStarOpenEntry>> openQueue;

    auto flatIndex = [this, totalCells](int x, int y, int layer) -> int {
        if (x < 0 || x >= m_gridWidth || y < 0 || y >= m_gridHeight || layer < 0 || layer >= m_gridLayers) return -1;
        const int idx = (layer * m_gridHeight + y) * m_gridWidth + x;
        return (idx >= 0 && idx < totalCells) ? idx : -1;
    };

    const QVector<EscapeCandidate> startEscapes = collectSafeEscapeCells(
        conn.start, startLayer, startIsTH, conn.netName, conn.startClearance, startNeckW);
    const QVector<EscapeCandidate> endEscapes = collectSafeEscapeCells(
        conn.end, endLayer, endIsTH, conn.netName, conn.startClearance, endNeckW);

    if (startEscapes.isEmpty() || endEscapes.isEmpty()) {
        return false;
    }

    // Build fast goal lookup set from verified short-free end escape cells
    QSet<int> goalKeys;
    for (const auto& ec : endEscapes) {
        const int gk = flatIndex(ec.x, ec.y, ec.layer);
        if (gk >= 0) goalKeys.insert(gk);
    }

    for (const auto& sc : startEscapes) {
        const int idxKey = flatIndex(sc.x, sc.y, sc.layer);
        if (idxKey < 0) continue;
        AStarNode startNode;
        startNode.x = sc.x;
        startNode.y = sc.y;
        startNode.layer = sc.layer;
        startNode.gCost = sc.stubCost;
        startNode.hCost = heuristic(sc.x, sc.y, gEnd.x(), gEnd.y());
        startNode.viaCount = 0;
        const int nodeIdx = static_cast<int>(nodes.size());
        nodes.push_back(startNode);
        if (m_astarOpenGen[idxKey] != stamp || startNode.gCost < nodes[m_astarOpenIdx[idxKey]].gCost) {
            m_astarOpenGen[idxKey] = stamp;
            m_astarOpenIdx[idxKey] = nodeIdx;
            openQueue.push({startNode.fCost(), startNode.x, startNode.y, startNode.layer});
        }
    }

    static const int dx4[] = {0, 0, 1, -1};
    static const int dy4[] = {1, -1, 0, 0};
    static const int dx8[] = {0, 0, 1, -1, 1, 1, -1, -1};
    static const int dy8[] = {1, -1, 0, 0, 1, -1, 1, -1};

    const int* dxArr = m_config.allowDiagonals ? dx8 : dx4;
    const int* dyArr = m_config.allowDiagonals ? dy8 : dy4;
    const int dirCount = m_config.allowDiagonals ? 8 : 4;
    const double edgeCl = qMax(0.0, m_config.edgeClearance);
    const double slotCheckThresh = m_config.gridSpacing * 1.5 + conn.traceWidth * 0.5 + edgeCl;

    QSet<QString>& blockingSet = m_blockingNets[conn.netName];

    int iterations = 0;
    int goalNodeIdx = -1;

    while (!openQueue.empty() && iterations < m_config.maxIterations) {
        iterations++;
        m_stats.iterations++;

        const AStarOpenEntry currentEntry = openQueue.top();
        openQueue.pop();

        const int cKey = flatIndex(currentEntry.x, currentEntry.y, currentEntry.layer);
        if (cKey < 0 || m_astarClosedGen[cKey] == stamp) continue;
        if (m_astarOpenGen[cKey] != stamp) continue;

        const int currentIdx = m_astarOpenIdx[cKey];
        if (currentIdx < 0 || currentIdx >= static_cast<int>(nodes.size())) continue;

        const AStarNode current = nodes[currentIdx];

        if (goalKeys.contains(cKey)) {
            goalNodeIdx = currentIdx;
            break;
        }

        m_astarClosedGen[cKey] = stamp;

        auto relaxNeighbor = [&](int nx, int ny, int nLayer, bool isVia, double viaExtraCost, double congestionExtra = 0.0) {
            const int nKey = flatIndex(nx, ny, nLayer);
            if (nKey < 0 || m_astarClosedGen[nKey] == stamp) return;

            double moveCost = m_config.gridSpacing;
            if (!isVia) {
                if (nx != current.x && ny != current.y) {
                    moveCost *= 1.41421356237;
                }
                if (m_config.enableDirectionalBias) {
                    const int layerId = (nLayer >= 0 && nLayer < m_activeLayers.size()) ? m_activeLayers[nLayer] : -1;
                    const bool isHorizontalMove = (nx != current.x);
                    const bool isVerticalMove = (ny != current.y);

                    bool preferHorizontal = false;
                    if (layerId == PCBLayerManager::TopCopper) {
                        preferHorizontal = true;
                    } else if (layerId == PCBLayerManager::BottomCopper) {
                        preferHorizontal = false;
                    } else {
                        preferHorizontal = (nLayer % 2 == 0);
                    }

                    if ((preferHorizontal && isVerticalMove) || (!preferHorizontal && isHorizontalMove)) {
                        moveCost *= m_config.directionalBiasPenalty;
                    }
                }

                if (current.parentX != -1 && current.parentY != -1) {
                    const int prevDx = current.x - current.parentX;
                    const int prevDy = current.y - current.parentY;
                    const int newDx = nx - current.x;
                    const int newDy = ny - current.y;

                    const int prevDirX = (prevDx > 0) ? 1 : ((prevDx < 0) ? -1 : 0);
                    const int prevDirY = (prevDy > 0) ? 1 : ((prevDy < 0) ? -1 : 0);
                    const int newDirX = (newDx > 0) ? 1 : ((newDx < 0) ? -1 : 0);
                    const int newDirY = (newDy > 0) ? 1 : ((newDy < 0) ? -1 : 0);

                    if (prevDirX != newDirX || prevDirY != newDirY) {
                        moveCost += m_config.gridSpacing * 2.0;
                    }
                }
            } else {
                moveCost = viaExtraCost;
            }

            const GridCell* cell = cellAt(nx, ny, nLayer);
            if (cell) moveCost += cell->occupancyCost;
            if (nKey >= 0 && nKey < static_cast<int>(m_historyCost.size())) {
                moveCost += static_cast<double>(m_historyCost[nKey]);
            }
            moveCost += congestionExtra;

            const double tentativeG = current.gCost + moveCost;
            const bool isOpen = (m_astarOpenGen[nKey] == stamp);
            if (!isOpen || tentativeG < nodes[m_astarOpenIdx[nKey]].gCost) {
                AStarNode newNode;
                newNode.x = nx;
                newNode.y = ny;
                newNode.layer = nLayer;
                newNode.gCost = tentativeG;
                newNode.hCost = heuristic(nx, ny, gEnd.x(), gEnd.y());
                newNode.parentX = current.x;
                newNode.parentY = current.y;
                newNode.parentLayer = current.layer;
                newNode.parentIdx = currentIdx;
                newNode.viaCount = current.viaCount + (isVia ? 1 : 0);
                newNode.isVia = isVia;
                newNode.extraCost = viaExtraCost;

                const int nodeIdx = static_cast<int>(nodes.size());
                nodes.push_back(newNode);
                m_astarOpenGen[nKey] = stamp;
                m_astarOpenIdx[nKey] = nodeIdx;
                openQueue.push({newNode.fCost(), newNode.x, newNode.y, newNode.layer});
            }
        };

        const QPointF currScenePt = gridToScene(current.x, current.y);
        const float currEdgeDist = m_hasAnyEdges ? edgeDistAt(current.x, current.y) : std::numeric_limits<float>::max();

        // Planar moves
        for (int i = 0; i < dirCount; ++i) {
            const int nx = current.x + dxArr[i];
            const int ny = current.y + dyArr[i];
            if (nx < bMinX || nx > bMaxX || ny < bMinY || ny > bMaxY) {
                if (hitBoundsOut) *hitBoundsOut = true;
                continue;
            }

            // Compute effective half-width (supports neck-down inside start/end pad escape zones)
            double effHalfW = conn.traceWidth * 0.5;
            if (hasStartNeck) {
                const int dxs = nx - gStart.x();
                const int dys = ny - gStart.y();
                if (dxs * dxs + dys * dys <= escapeRadiusSq) {
                    effHalfW = qMin(effHalfW, startNeckW * 0.5);
                }
            }
            if (hasEndNeck) {
                const int dxe = nx - gEnd.x();
                const int dye = ny - gEnd.y();
                if (dxe * dxe + dye * dye <= escapeRadiusSq) {
                    effHalfW = qMin(effHalfW, endNeckW * 0.5);
                }
            }

            const int nKeyCheck = flatIndex(nx, ny, current.layer);
            const bool isGoalCell = (nKeyCheck >= 0 && goalKeys.contains(nKeyCheck));
            double congestionPen = 0.0;
            if (isGoalCell) {
                const GridCell* gc = cellAt(nx, ny, current.layer);
                if (!gc || (gc->netId != 0 && gc->netId != connNetId)) continue;
            } else {
                if (!isCellPassable(nx, ny, current.layer, connNetId, &blockingSet, effHalfW, &congestionPen)) continue;
                if (dxArr[i] != 0 && dyArr[i] != 0) {
                    double diagPen1 = 0.0, diagPen2 = 0.0;
                    if (!isCellPassable(current.x + dxArr[i], current.y, current.layer, connNetId, nullptr, effHalfW, &diagPen1) ||
                        !isCellPassable(current.x, current.y + dyArr[i], current.layer, connNetId, nullptr, effHalfW, &diagPen2)) {
                        continue;
                    }
                    congestionPen += 0.5 * (diagPen1 + diagPen2);
                }
            }

            // Prevent stepping or slicing across thin open milled slots or cutouts when near any edge
            if (m_hasAnyEdges && currEdgeDist < slotCheckThresh) {
                if (!segmentClearsEdges(currScenePt, gridToScene(nx, ny), edgeCl + effHalfW)) {
                    continue;
                }
            }

            relaxNeighbor(nx, ny, current.layer, false, 0.0, congestionPen);
        }

        // Via transitions: enforce maxViasPerNet, blind/buried Z-span, and multi-layer load spreading
        if (m_gridLayers > 1 && current.viaCount < m_config.maxViasPerNet && !current.isVia) {
            int totalSegs = 0;
            if (m_gridLayers >= 4 && m_config.layerLoadBalanceWeight > 0.0) {
                for (int c : m_layerSegmentCounts) totalSegs += c;
            }
            auto layerSpreadCost = [&](int targetL) -> double {
                if (m_gridLayers < 4 || totalSegs == 0 || m_config.layerLoadBalanceWeight <= 0.0) return 0.0;
                const double loadFrac = double(m_layerSegmentCounts[targetL]) / double(totalSegs);
                return m_config.layerLoadBalanceWeight * loadFrac * m_config.gridSpacing * 4.0;
            };

            if (!m_config.allowBlindBuriedVias) {
                double viaPenalty = 0.0;
                if (isViaPassable(current.x, current.y, connNetId, &viaPenalty)) {
                    const double viaCost = m_config.viaBasePenaltyMm + viaPenalty;
                    for (int l = 0; l < m_gridLayers; ++l) {
                        if (l == current.layer) continue;
                        relaxNeighbor(current.x, current.y, l, true, viaCost + layerSpreadCost(l));
                    }
                }
            } else {
                // Propagate outward in Z from current.layer; stop extending if an intermediate layer is blocked
                for (int l = current.layer + 1; l < m_gridLayers; ++l) {
                    double viaPenalty = 0.0;
                    if (!isViaPassable(current.x, current.y, connNetId, &viaPenalty, current.layer, l)) {
                        break;
                    }
                    const double viaCost = m_config.viaBasePenaltyMm + viaPenalty + layerSpreadCost(l);
                    relaxNeighbor(current.x, current.y, l, true, viaCost);
                }
                for (int l = current.layer - 1; l >= 0; --l) {
                    double viaPenalty = 0.0;
                    if (!isViaPassable(current.x, current.y, connNetId, &viaPenalty, current.layer, l)) {
                        break;
                    }
                    const double viaCost = m_config.viaBasePenaltyMm + viaPenalty + layerSpreadCost(l);
                    relaxNeighbor(current.x, current.y, l, true, viaCost);
                }
            }
        }
    }

    if (goalNodeIdx < 0) return false;

    outPath.clear();
    int idx = goalNodeIdx;
    while (idx >= 0 && idx < static_cast<int>(nodes.size())) {
        outPath.append(nodes[idx]);
        if (nodes[idx].parentIdx == idx) break;
        idx = nodes[idx].parentIdx;
    }
    std::reverse(outPath.begin(), outPath.end());

    return !outPath.isEmpty();
}

double PCBAutoRouter::heuristic(int x1, int y1, int x2, int y2) const {
    const double w = qMax(1.0, m_config.heuristicWeight);
    if (m_config.optimizeTraceLength) {
        return w * m_config.gridSpacing * std::hypot(double(x2 - x1), double(y2 - y1));
    }
    return w * m_config.gridSpacing * (qAbs(x2 - x1) + qAbs(y2 - y1));
}

int PCBAutoRouter::gridLayerIndex(int physicalLayer) const {
    for (int i = 0; i < m_activeLayers.size(); ++i) {
        if (m_activeLayers[i] == physicalLayer) {
            return i;
        }
    }
    return -1;
}

bool PCBAutoRouter::isCellPassable(int x, int y, int layer, int32_t netId,
                                   QSet<QString>* blockingOut,
                                   double overrideHalfWidth,
                                   double* congestionPenaltyOut) const {
    if (congestionPenaltyOut) *congestionPenaltyOut = 0.0;
    if (!isValidCell(x, y, layer)) return false;

    const int layerOff = layer * m_gridHeight * m_gridWidth;
    const GridCell* cell = &m_grid[layerOff + y * m_gridWidth + x];
    if (cell->isBoardEdge) return false;
    if (cell->blocked && cell->netId == 0) return false;
    if (cell->netId != 0 && cell->netId != netId) {
        if (blockingOut && cell->netId < m_netNameById.size()) {
            blockingOut->insert(m_netNameById[cell->netId]);
        }
        // In PathFinder negotiation mode, router-created traces (blocked bit 1 == 0) are soft-negotiable
        if (m_allowNegotiatedOverlap && cell->traceOccupied && (cell->blocked & 2) == 0) {
            if (congestionPenaltyOut) *congestionPenaltyOut += m_presentCongestionCost;
        } else {
            return false;
        }
    }

    const NetRule& ruleA = netRuleById(netId);
    const double clA = ruleA.clearance;
    const double halfWA = (overrideHalfWidth > 0.0) ? overrideHalfWidth : (ruleA.traceWidth * 0.5);

    // Width-aware Edge.Cuts / cutout / milled-slot clearance check
    if (m_hasAnyEdges) {
        const float eDist = edgeDistAt(x, y);
        const double reqEdge = qMax(0.0, m_config.edgeClearance) + halfWA;
        if (eDist < 0.0f || static_cast<double>(eDist) < reqEdge - 1e-4) {
            return false;
        }
    }

    // Dynamic symmetric clearance check against actual copper & anonymous keepouts
    const double spacing = m_config.gridSpacing;
    const double halfGrid = spacing * 0.5;
    const double maxSearchDist = qMax(clA, m_maxNetClearance) + halfWA + halfGrid;
    const int k = qMax(1, static_cast<int>(std::ceil(maxSearchDist / spacing)));

    // O(1) fast path: skip entire (2k+1)^2 neighbor loop when no blocked cell is within halo!
    if (k <= m_nearHaloRadius && !cell->nearBlocked) {
        return true;
    }

    const double spacingSq = spacing * spacing;
    const double anonReqSq = (clA + halfWA + halfGrid) * (clA + halfWA + halfGrid);
    const int y0 = qMax(0, y - k);
    const int y1 = qMin(m_gridHeight - 1, y + k);
    const int x0 = qMax(0, x - k);
    const int x1 = qMin(m_gridWidth - 1, x + k);
    bool chargedNeighborPenalty = false;

    for (int ny = y0; ny <= y1; ++ny) {
        const int dy = ny - y;
        const int dy2 = dy * dy;
        const GridCell* row = &m_grid[layerOff + ny * m_gridWidth];

        for (int nx = x0; nx <= x1; ++nx) {
            const GridCell& neighbor = row[nx];
            if (!neighbor.blocked || neighbor.isBoardEdge) continue;
            const int dx = nx - x;
            if (dx == 0 && dy == 0) continue;

            const double distSq = double(dx * dx + dy2) * spacingSq;

            if (neighbor.netId == 0) {
                if (distSq < anonReqSq) {
                    return false;
                }
            } else if (neighbor.netId != netId) {
                const NetRule& ruleB = netRuleById(neighbor.netId);
                const double halfWBResidual = qMin(ruleB.maxExistingWidth * 0.5, halfGrid);
                const double req = qMax(clA, ruleB.clearance) + halfWA + halfWBResidual;
                if (distSq < req * req) {
                    if (blockingOut && neighbor.netId < m_netNameById.size()) {
                        blockingOut->insert(m_netNameById[neighbor.netId]);
                    }
                    if (m_allowNegotiatedOverlap && neighbor.traceOccupied && (neighbor.blocked & 2) == 0) {
                        if (!chargedNeighborPenalty && congestionPenaltyOut) {
                            *congestionPenaltyOut += m_presentCongestionCost * 0.6;
                            chargedNeighborPenalty = true;
                        }
                    } else {
                        return false;
                    }
                }
            }
        }
    }

    return true;
}

bool PCBAutoRouter::isViaPassable(int cx, int cy, int32_t netId, double* penaltyOut,
                                  int fromLayerIdx, int toLayerIdx) const {
    if (penaltyOut) {
        *penaltyOut = 0.0;
    }

    if (!isValidCell(cx, cy, 0)) {
        return false;
    }

    int zMin = 0;
    int zMax = m_gridLayers - 1;
    if (m_config.allowBlindBuriedVias && fromLayerIdx >= 0 && toLayerIdx >= 0) {
        zMin = qBound(0, qMin(fromLayerIdx, toLayerIdx), m_gridLayers - 1);
        zMax = qBound(0, qMax(fromLayerIdx, toLayerIdx), m_gridLayers - 1);
    }

    if (m_grid[cy * m_gridWidth + cx].isBoardEdge) {
        return false;
    }

    // Width-aware via-to-edge / cutout / milled-slot clearance
    if (m_hasAnyEdges) {
        const float eDist = edgeDistAt(cx, cy);
        const double reqEdge = qMax(0.0, m_config.edgeClearance) + m_config.viaRadius;
        if (eDist < 0.0f || static_cast<double>(eDist) < reqEdge - 1e-4) {
            return false;
        }
    }

    const QPointF pos = gridToScene(cx, cy);
    const NetRule& ruleA = netRuleById(netId);
    const double effViaClearance = qMax(m_config.viaClearance, ruleA.clearance);

    // 1. Zero-allocation spatial via-to-via spacing check (respecting Z-span for blind/buried vias)
    const double prefViaSpacing = m_config.viaToViaSpacing + m_config.viaPreferredClearanceMargin;
    const double minViaSpSq = m_config.viaToViaSpacing * m_config.viaToViaSpacing;
    const double prefViaSpSq = prefViaSpacing * prefViaSpacing;
    bool viaBlocked = false;
    {
        const QRectF viaBox(pos.x() - prefViaSpacing, pos.y() - prefViaSpacing,
                            prefViaSpacing * 2.0, prefViaSpacing * 2.0);
        forEachViaInRect(viaBox, [&](int vIdx) {
            const auto& otherVia = m_cachedVias[vIdx];
            if (m_config.allowBlindBuriedVias &&
                (otherVia.endLayerIdx < zMin || otherVia.startLayerIdx > zMax)) {
                return true;
            }
            const double dx = otherVia.scenePos.x() - pos.x();
            const double dy = otherVia.scenePos.y() - pos.y();
            const double dSq = dx * dx + dy * dy;
            if (dSq < minViaSpSq) {
                viaBlocked = true;
                return false;
            }
            if (penaltyOut && dSq < prefViaSpSq) {
                const double d = std::sqrt(dSq);
                const double deficit = prefViaSpacing - d;
                *penaltyOut += m_config.viaProximityPenalty * (deficit * deficit) / prefViaSpSq;
            }
            return true;
        });
    }
    if (viaBlocked) return false;

    // 2. Zero-allocation spatial pad/drill keepout check (SMD pads only block if inside via Z-span)
    const double foreignKeepout = m_config.allowViaInPad
        ? (m_config.viaRadius + effViaClearance + 0.01)
        : qMax(m_config.viaRadius + effViaClearance + 0.01, m_config.viaDrillKeepoutRadius);
    const double sameNetKeepout = m_config.viaDrillKeepoutRadius;
    const double queryR = qMax(foreignKeepout, sameNetKeepout);
    bool padBlocked = false;
    {
        const QRectF padQueryRect(pos.x() - queryR, pos.y() - queryR, queryR * 2.0, queryR * 2.0);
        forEachPadInRect(padQueryRect, [&](int pIdx) {
            const auto& pad = m_cachedPads[pIdx];
            if (!pad.isTH && m_config.allowBlindBuriedVias) {
                const int padLayerIdx = gridLayerIndex(pad.physicalLayer);
                if (padLayerIdx >= 0 && (padLayerIdx < zMin || padLayerIdx > zMax)) {
                    return true;
                }
            }
            const bool isSameNet = (pad.netId != 0 && pad.netId == netId);
            // HDI VIPPO: microvias are permitted inside same-net SMD pads (TH pads still keep drill clearance)
            if (m_config.allowViaInPad && isSameNet && !pad.isTH) {
                return true;
            }
            const double kMargin = isSameNet ? sameNetKeepout : foreignKeepout;
            if (pad.sceneRect.adjusted(-kMargin, -kMargin, kMargin, kMargin).contains(pos)) {
                padBlocked = true;
                return false;
            }
            return true;
        });
    }
    if (padBlocked) return false;

    // 3. Grid copper clearance check across spanned layers (O(1) skip via nearBlocked!)
    const double hardMinimum = m_config.viaRadius + effViaClearance;
    const double preferred = hardMinimum + m_config.viaPreferredClearanceMargin;
    const double spacing = m_config.gridSpacing;
    const int cellRadius = qMax(1, static_cast<int>(std::ceil(preferred / spacing)));
    const int cellRadiusSq = cellRadius * cellRadius;
    const double spacingSq = spacing * spacing;
    const double hardMinSq = hardMinimum * hardMinimum;
    const double prefSq = preferred * preferred;
    const int y0 = qMax(0, cy - cellRadius);
    const int y1 = qMin(m_gridHeight - 1, cy + cellRadius);
    const int x0 = qMax(0, cx - cellRadius);
    const int x1 = qMin(m_gridWidth - 1, cx + cellRadius);

    for (int l = zMin; l <= zMax; ++l) {
        const int layerOff = l * m_gridHeight * m_gridWidth;
        if (cellRadius <= m_nearHaloRadius && !m_grid[layerOff + cy * m_gridWidth + cx].nearBlocked) {
            continue;
        }
        for (int ny = y0; ny <= y1; ++ny) {
            const int dy = ny - cy;
            const int dy2 = dy * dy;
            const GridCell* row = &m_grid[layerOff + ny * m_gridWidth];

            for (int nx = x0; nx <= x1; ++nx) {
                const int dx = nx - cx;
                const int r2 = dx * dx + dy2;
                if (r2 > cellRadiusSq) continue;

                const GridCell& cell = row[nx];
                if (!cell.blocked || cell.isBoardEdge) continue;

                const double distSq = double(r2) * spacingSq;

                // On outer pad layers in VIPPO mode, exact geometric foreign-pad clearance was already
                // verified in Step 2; avoid rejecting quantized adjacent pad cells while keeping traces/pours strict
                const bool skipQuantizedPadHalo = m_config.allowViaInPad && !cell.traceOccupied &&
                                                  (l == zMin || l == zMax) && r2 > 0 && cell.netId != 0;
                if (cell.netId == 0) {
                    if (distSq < hardMinSq) return false;
                } else if (cell.netId != netId) {
                    if (!skipQuantizedPadHalo && distSq < hardMinSq) return false;
                    if (penaltyOut && distSq < prefSq) {
                        const double dist = std::sqrt(distSq);
                        const double deficit = preferred - dist;
                        *penaltyOut += m_config.viaProximityPenalty * (deficit * deficit) / prefSq;
                    }
                }
            }
        }
    }

    return true;
}

QList<PCBAutoRouter::AStarNode> PCBAutoRouter::getNeighbors(const AStarNode& node, const QString& netName) const {
    QList<AStarNode> neighbors;
    const int32_t netId = netIdFor(netName);

    static const int dx4[] = {0, 0, 1, -1};
    static const int dy4[] = {1, -1, 0, 0};
    static const int dx8[] = {0, 0, 1, -1, 1, 1, -1, -1};
    static const int dy8[] = {1, -1, 0, 0, 1, -1, 1, -1};

    const int* dx = m_config.allowDiagonals ? dx8 : dx4;
    const int* dy = m_config.allowDiagonals ? dy8 : dy4;
    const int count = m_config.allowDiagonals ? 8 : 4;

    for (int i = 0; i < count; ++i) {
        const int nx = node.x + dx[i];
        const int ny = node.y + dy[i];

        if (!isValidCell(nx, ny, node.layer)) continue;
        if (!isCellPassable(nx, ny, node.layer, netId)) continue;

        if (dx[i] != 0 && dy[i] != 0) {
            if (!isCellPassable(node.x + dx[i], node.y, node.layer, netId) ||
                !isCellPassable(node.x, node.y + dy[i], node.layer, netId)) {
                continue;
            }
        }

        AStarNode n;
        n.x = nx; n.y = ny; n.layer = node.layer;
        n.isVia = false;
        neighbors.append(n);
    }

    if (m_gridLayers > 1 && node.viaCount < m_config.maxViasPerNet && !node.isVia) {
        double viaPenalty = 0.0;
        if (isViaPassable(node.x, node.y, netId, &viaPenalty)) {
            for (int l = 0; l < m_gridLayers; ++l) {
                if (l == node.layer) continue;
                AStarNode n;
                n.x = node.x; n.y = node.y; n.layer = l;
                n.isVia = true;
                n.parentX = node.x; n.parentY = node.y; n.parentLayer = node.layer;
                n.extraCost = m_config.viaBasePenaltyMm + viaPenalty;
                neighbors.append(n);
            }
        }
    }

    return neighbors;
}

// ============================================================================
// Path to trace conversion (with automatic thin-to-bold pad neck-down)
// ============================================================================

static double traceAngleDeg(const QPointF& a, const QPointF& b, const QPointF& c) {
    const QPointF u = b - a;
    const QPointF v = c - b;

    const double lu = QLineF(QPointF(0, 0), u).length();
    const double lv = QLineF(QPointF(0, 0), v).length();

    if (lu < 1e-6 || lv < 1e-6) return 180.0;

    double dot = QPointF::dotProduct(u, v) / (lu * lv);
    dot = qBound(-1.0, dot, 1.0);

    const double vectorAngle = qRadiansToDegrees(std::acos(dot));
    if (vectorAngle < 0.001) return 180.0;
    if (vectorAngle > 179.999) return 0.0;

    return qMin(vectorAngle, 180.0 - vectorAngle);
}

bool PCBAutoRouter::stubAnglesLegal(const QVector<QPointF>& points) const {
    for (int i = 1; i + 1 < points.size(); ++i) {
        const double angle = traceAngleDeg(points[i - 1], points[i], points[i + 1]);
        if (angle < m_config.minStubAngleDeg) {
            return false;
        }
    }
    return true;
}

double PCBAutoRouter::segmentMinForeignAndEdgeClearance(const QPointF& a, const QPointF& b,
                                                        int physicalLayer, const QString& netName,
                                                        double halfWidth) const {
    double minGap = std::numeric_limits<double>::max();
    const double segLen = QLineF(a, b).length();
    if (segLen < 0.01) return minGap;

    const int32_t netId = netIdFor(netName);
    const double queryExpand = halfWidth + qMax(m_maxNetClearance, m_config.clearance) + 1.0;
    const QRectF segBox(QPointF(qMin(a.x(), b.x()) - queryExpand, qMin(a.y(), b.y()) - queryExpand),
                        QPointF(qMax(a.x(), b.x()) + queryExpand, qMax(a.y(), b.y()) + queryExpand));

    forEachPadInRect(segBox, [&](int pIdx) {
        const auto& pad = m_cachedPads[pIdx];
        if (pad.netId != 0 && pad.netId == netId) return true;
        if (!pad.isTH && physicalLayer >= 0 && pad.physicalLayer != physicalLayer) return true;
        const double d = segmentToRectDist(a, b, pad.sceneRect) - halfWidth;
        if (d < minGap) minGap = d;
        return true;
    });

    const int segLayerIdx = (physicalLayer >= 0) ? gridLayerIndex(physicalLayer) : -1;
    forEachViaInRect(segBox, [&](int vIdx) {
        const auto& via = m_cachedVias[vIdx];
        if (via.netId != 0 && via.netId == netId) return true;
        if (m_config.allowBlindBuriedVias && segLayerIdx >= 0 &&
            (segLayerIdx < via.startLayerIdx || segLayerIdx > via.endLayerIdx)) {
            return true;
        }
        const double d = std::sqrt(pointToSegmentDistSq(via.scenePos, a, b)) - via.radius - halfWidth;
        if (d < minGap) minGap = d;
        return true;
    });

    // Check foreign routed traces occupying nearby grid cells on this layer
    if (segLayerIdx >= 0 && segLayerIdx < m_gridLayers && m_gridWidth > 0 && m_gridHeight > 0) {
        const int layerOff = segLayerIdx * m_gridHeight * m_gridWidth;
        const int steps = qMax(1, static_cast<int>(std::ceil(segLen / qMax(0.05, m_config.gridSpacing * 0.4))));
        const int rad = qMax(1, static_cast<int>(std::ceil((halfWidth + m_config.clearance + m_config.gridSpacing * 0.5) / m_config.gridSpacing)));
        for (int s = 0; s <= steps; ++s) {
            const double t = double(s) / double(steps);
            const QPointF pt = a + (b - a) * t;
            const QPoint gp = sceneToGrid(pt);
            const int cy0 = qBound(0, gp.y(), m_gridHeight - 1);
            const int cx0 = qBound(0, gp.x(), m_gridWidth - 1);
            if (rad <= m_nearHaloRadius && !m_grid[layerOff + cy0 * m_gridWidth + cx0].nearBlocked) {
                continue;
            }
            const int ny0 = qMax(0, gp.y() - rad);
            const int ny1 = qMin(m_gridHeight - 1, gp.y() + rad);
            const int nx0 = qMax(0, gp.x() - rad);
            const int nx1 = qMin(m_gridWidth - 1, gp.x() + rad);
            for (int ny = ny0; ny <= ny1; ++ny) {
                const GridCell* row = &m_grid[layerOff + ny * m_gridWidth];
                for (int nx = nx0; nx <= nx1; ++nx) {
                    const GridCell& c = row[nx];
                    if (!c.traceOccupied) continue;
                    if (c.netId != 0 && c.netId == netId) continue;
                    const double otherHalfW = (c.netId == 0)
                        ? (m_config.gridSpacing * 0.5)
                        : (netRuleById(c.netId).maxExistingWidth * 0.5);
                    const QPointF cp = gridToScene(nx, ny);
                    const double d = std::sqrt(pointToSegmentDistSq(cp, a, b)) - otherHalfW - halfWidth;
                    if (d < minGap) minGap = d;
                }
            }
        }
    }

    // O(1) Edge.Cuts distance pre-check before iterating all edge segments
    if (m_hasAnyEdges) {
        const QPoint midG = sceneToGrid((a + b) * 0.5);
        const float midEdgeD = edgeDistAt(qBound(0, midG.x(), m_gridWidth - 1),
                                          qBound(0, midG.y(), m_gridHeight - 1));
        const double edgeThresh = segLen * 0.5 + halfWidth + qMax(m_config.edgeClearance, m_config.clearance) + m_config.gridSpacing;
        if (midEdgeD < 0.0f || static_cast<double>(midEdgeD) <= edgeThresh) {
            for (const auto& seg : m_boardEdgeSegments) {
                const double d = segmentToSegmentDist(a, b, seg.first, seg.second) - halfWidth;
                if (d < minGap) minGap = d;
            }
        }
    }
    return minGap;
}

double PCBAutoRouter::stubMinForeignClearance(const QVector<QPointF>& points, int physicalLayer,
                                              const QString& netName, double halfWidth) const {
    if (points.size() < 2 || netName.isEmpty()) return std::numeric_limits<double>::max();

    double minGap = std::numeric_limits<double>::max();
    for (int i = 1; i < points.size(); ++i) {
        const double g = segmentMinForeignAndEdgeClearance(points[i - 1], points[i], physicalLayer, netName, halfWidth);
        if (g < minGap) minGap = g;
    }
    return minGap;
}

QVector<QPointF> PCBAutoRouter::makeLegalStub(
    const QPointF& pad,
    const QPointF& gridNode,
    const QPointF& neighborGridPoint,
    bool isStart,
    int physicalLayer,
    const QString& netName,
    double clearance,
    double traceWidth) const
{
    auto appendPoint = [](QVector<QPointF>& pts, const QPointF& p) {
        if (pts.isEmpty() || QLineF(pts.last(), p).length() > 0.01) {
            pts.append(p);
        }
    };

    auto pathLength = [](const QVector<QPointF>& pts) {
        double len = 0.0;
        for (int i = 1; i < pts.size(); ++i) {
            len += QLineF(pts[i - 1], pts[i]).length();
        }
        return len;
    };

    auto fullStubWithNeighbor = [&](const QVector<QPointF>& stub) {
        QVector<QPointF> full;
        if (!isStart && !neighborGridPoint.isNull()) {
            full.append(neighborGridPoint);
        }
        full.append(stub);
        if (isStart && !neighborGridPoint.isNull()) {
            full.append(neighborGridPoint);
        }
        return full;
    };

    auto isAngleLegal = [&](const QVector<QPointF>& stub) {
        return stubAnglesLegal(fullStubWithNeighbor(stub));
    };

    auto minAngle = [&](const QVector<QPointF>& stub) {
        const QVector<QPointF> full = fullStubWithNeighbor(stub);
        double worst = 180.0;
        for (int i = 1; i + 1 < full.size(); ++i) {
            worst = qMin(worst, traceAngleDeg(full[i - 1], full[i], full[i + 1]));
        }
        return worst;
    };

    QVector<QPointF> direct;
    appendPoint(direct, pad);
    appendPoint(direct, gridNode);

    QVector<QPointF> hv;
    appendPoint(hv, pad);
    appendPoint(hv, QPointF(gridNode.x(), pad.y()));
    appendPoint(hv, gridNode);

    QVector<QPointF> vh;
    appendPoint(vh, pad);
    appendPoint(vh, QPointF(pad.x(), gridNode.y()));
    appendPoint(vh, gridNode);

    const QVector<QVector<QPointF>> candidates = {direct, hv, vh};
    const double halfW = traceWidth * 0.5;
    const double reqCl = qMax(0.0, clearance);

    int bestIdx = -1;
    double bestScore = -std::numeric_limits<double>::max();

    for (int i = 0; i < candidates.size(); ++i) {
        const bool angleOk = isAngleLegal(candidates[i]);
        const double gap = stubMinForeignClearance(candidates[i], physicalLayer, netName, halfW);
        const bool clOk = (gap >= reqCl - 1e-4);
        const double len = pathLength(candidates[i]);

        double score = 0.0;
        if (clOk && angleOk) {
            score = 10000.0 - len;
        } else if (clOk) {
            score = 5000.0 + minAngle(candidates[i]) - len;
        } else if (angleOk) {
            score = 1000.0 + gap * 100.0 - len;
        } else {
            score = gap * 100.0 + minAngle(candidates[i]) - len;
        }

        if (score > bestScore) {
            bestScore = score;
            bestIdx = i;
        }
    }

    return (bestIdx >= 0) ? candidates[bestIdx] : direct;
}

EdgeKey PCBAutoRouter::makeEdgeKey(const QPointF& a, const QPointF& b, int layer) const {
    auto quantize = [](double v) -> qint64 {
        return qint64(qRound(v * 100.0));
    };

    qint64 x1 = quantize(a.x());
    qint64 y1 = quantize(a.y());
    qint64 x2 = quantize(b.x());
    qint64 y2 = quantize(b.y());

    if (x1 > x2 || (x1 == x2 && y1 > y2)) {
        std::swap(x1, x2);
        std::swap(y1, y2);
    }

    EdgeKey key;
    key.x1 = x1;
    key.y1 = y1;
    key.x2 = x2;
    key.y2 = y2;
    key.layer = layer;
    return key;
}

void PCBAutoRouter::rebuildCommittedEdgeSet() {
    m_committedEdges.clear();
    if (!m_scene) return;

    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            const QPointF s = trace->mapToScene(trace->startPoint());
            const QPointF e = trace->mapToScene(trace->endPoint());
            m_committedEdges.insert(makeEdgeKey(s, e, trace->layer()));
        }
    }
}

bool PCBAutoRouter::convertPathToTraces(const QVector<AStarNode>& path, const UnroutedConnection& conn) {
    if (path.isEmpty()) return false;

    const double startNeckW = computeNeckWidth(conn.traceWidth, conn.startPadMinDim);
    const double endNeckW = computeNeckWidth(conn.traceWidth, conn.endPadMinDim);

    // Pre-compute and validate BOTH escape stubs before committing any copper to the scene
    const QPointF firstGridPos = gridToScene(path[0].x, path[0].y);
    const int startLayer = m_activeLayers[path[0].layer];
    const QPointF startNeighbor = (path.size() >= 2) ? gridToScene(path[1].x, path[1].y) : conn.end;

    QVector<QPointF> startStub;
    if (m_config.useLegalAngleEscapeStubs) {
        startStub = makeLegalStub(conn.start, firstGridPos, startNeighbor, true,
                                  startLayer, conn.netName, conn.startClearance, startNeckW);
    } else {
        startStub = {conn.start, firstGridPos};
    }

    const QPointF lastGridPos = gridToScene(path.last().x, path.last().y);
    const int finalLayer = m_activeLayers[path.last().layer];
    const QPointF endNeighbor = (path.size() >= 2) ? gridToScene(path[path.size() - 2].x, path[path.size() - 2].y) : conn.start;

    QVector<QPointF> endStub;
    if (m_config.useLegalAngleEscapeStubs) {
        endStub = makeLegalStub(conn.end, lastGridPos, endNeighbor, false,
                                finalLayer, conn.netName, conn.startClearance, endNeckW);
    } else {
        endStub = {conn.end, lastGridPos};
    }

    // Zero-short guard: refuse to emit any escape stub that physically shorts a foreign pad/via/edge
    if (stubMinForeignClearance(startStub, startLayer, conn.netName, startNeckW * 0.5) <= 0.005 ||
        stubMinForeignClearance(endStub, finalLayer, conn.netName, endNeckW * 0.5) <= 0.005) {
        return false;
    }

    for (int i = 1; i < startStub.size(); ++i) {
        TraceItem* t = createTraceSegment(startStub[i - 1], startStub[i], startLayer, conn.netName, startNeckW);
        if (t) {
            m_stats.traceSegmentCount++;
            m_stats.totalTraceLength += QLineF(startStub[i - 1], startStub[i]).length();
        }
    }

    QVector<AStarNode> segmentPoints;
    segmentPoints.append(path[0]);

    for (int i = 1; i < path.size(); ++i) {
        const auto& curr = path[i];

        if (curr.isVia) {
            if (segmentPoints.size() >= 2) {
                createTraceFromPoints(segmentPoints, conn, startNeckW, endNeckW);
            }
            segmentPoints.clear();

            const int viaStartLayer = m_activeLayers[curr.parentLayer];
            const int viaEndLayer = m_activeLayers[curr.layer];
            const QPointF viaPos = gridToScene(curr.x, curr.y);
            ViaItem* via = createVia(viaPos, viaStartLayer, viaEndLayer, conn.netName);
            if (via) m_stats.viaCount++;

            segmentPoints.append(curr);
        } else {
            if (segmentPoints.size() < 2) {
                segmentPoints.append(curr);
            } else {
                const auto& prev = segmentPoints[segmentPoints.size() - 2];
                const auto& last = segmentPoints.last();

                const int dx1 = last.x - prev.x;
                const int dy1 = last.y - prev.y;
                const int dx2 = curr.x - last.x;
                const int dy2 = curr.y - last.y;

                const bool sameLayer = (curr.layer == last.layer && last.layer == prev.layer);
                const bool collinear = (dx1 * dy2 == dx2 * dy1);
                const bool sameDirection = ((dx1 >= 0 && dx2 >= 0) || (dx1 <= 0 && dx2 <= 0)) &&
                                           ((dy1 >= 0 && dy2 >= 0) || (dy1 <= 0 && dy2 <= 0));

                if (sameLayer && collinear && sameDirection) {
                    segmentPoints.last() = curr;
                } else {
                    segmentPoints.append(curr);
                }
            }
        }
    }

    if (segmentPoints.size() >= 2) {
        createTraceFromPoints(segmentPoints, conn, startNeckW, endNeckW);
    }

    std::reverse(endStub.begin(), endStub.end());

    for (int i = 1; i < endStub.size(); ++i) {
        TraceItem* t = createTraceSegment(endStub[i - 1], endStub[i], finalLayer, conn.netName, endNeckW);
        if (t) {
            m_stats.traceSegmentCount++;
            m_stats.totalTraceLength += QLineF(endStub[i - 1], endStub[i]).length();
        }
    }
    return true;
}

void PCBAutoRouter::createTraceFromPoints(const QVector<AStarNode>& points, const UnroutedConnection& conn,
                                          double startNeckW, double endNeckW) {
    const bool hasStartNeck = (startNeckW < conn.traceWidth - 1e-4);
    const bool hasEndNeck = (endNeckW < conn.traceWidth - 1e-4);
    const double escapeMm = conn.traceWidth * 0.5 + conn.startClearance + m_config.gridSpacing * 1.5;

    for (int i = 0; i < points.size() - 1; ++i) {
        const QPointF start = gridToScene(points[i].x, points[i].y);
        const QPointF end = gridToScene(points[i + 1].x, points[i + 1].y);
        const int layer = m_activeLayers[points[i + 1].layer];
        const double segLen = QLineF(start, end).length();
        if (segLen < 0.01) continue;

        // Check if this segment begins inside the start neck-down zone or ends inside the end neck-down zone
        const bool nearStart = hasStartNeck && (QLineF(start, conn.start).length() < escapeMm);
        const bool nearEnd = hasEndNeck && (QLineF(end, conn.end).length() < escapeMm);

        if ((nearStart || nearEnd) && segLen > escapeMm * 1.25) {
            // Split cleanly along the collinear segment: neck-down near the small pad, full bold width in open copper!
            const QPointF dir = (end - start) / segLen;
            QPointF pA = start;
            QPointF pB = end;

            if (nearStart) {
                const double splitLen = qMin(escapeMm, segLen * 0.35);
                const QPointF midStart = start + dir * splitLen;
                if (TraceItem* t = createTraceSegment(pA, midStart, layer, conn.netName, startNeckW)) {
                    m_stats.traceSegmentCount++;
                    m_stats.totalTraceLength += QLineF(pA, midStart).length();
                }
                pA = midStart;
            }
            if (nearEnd) {
                const double splitLen = qMin(escapeMm, QLineF(pA, pB).length() * 0.35);
                const QPointF midEnd = pB - dir * splitLen;
                if (TraceItem* t = createTraceSegment(pA, midEnd, layer, conn.netName, conn.traceWidth)) {
                    m_stats.traceSegmentCount++;
                    m_stats.totalTraceLength += QLineF(pA, midEnd).length();
                }
                if (TraceItem* t = createTraceSegment(midEnd, pB, layer, conn.netName, endNeckW)) {
                    m_stats.traceSegmentCount++;
                    m_stats.totalTraceLength += QLineF(midEnd, pB).length();
                }
            } else {
                if (TraceItem* t = createTraceSegment(pA, pB, layer, conn.netName, conn.traceWidth)) {
                    m_stats.traceSegmentCount++;
                    m_stats.totalTraceLength += QLineF(pA, pB).length();
                }
            }
        } else {
            double segW = conn.traceWidth;
            if (nearStart) segW = qMin(segW, startNeckW);
            if (nearEnd) segW = qMin(segW, endNeckW);
            if (TraceItem* trace = createTraceSegment(start, end, layer, conn.netName, segW)) {
                m_stats.traceSegmentCount++;
                m_stats.totalTraceLength += segLen;
            }
        }
    }
}

TraceItem* PCBAutoRouter::createTraceSegment(QPointF start, QPointF end, int layer,
                                              const QString& netName, double width) {
    if (!m_scene) return nullptr;
    if (QLineF(start, end).length() < 0.01) return nullptr;

    const EdgeKey key = makeEdgeKey(start, end, layer);
    if (m_committedEdges.contains(key)) {
        return nullptr;
    }
    m_committedEdges.insert(key);

    TraceItem* trace = new TraceItem(start, end);
    trace->setLayer(layer);
    trace->setWidth(width);
    trace->setNetName(netName);
    trace->updateConnectivity();

    m_scene->addItem(trace);
    m_routerCreatedTraces.insert(trace);

    markTraceOnGrid(trace);
    m_stats.tracesPerLayer[layer]++;
    const int gIdx = gridLayerIndex(layer);
    if (gIdx >= 0 && gIdx < m_layerSegmentCounts.size()) {
        m_layerSegmentCounts[gIdx]++;
    }
    return trace;
}

ViaItem* PCBAutoRouter::createVia(QPointF pos, int startLayer, int endLayer, const QString& netName) {
    if (!m_scene) return nullptr;

    ViaItem* via = new ViaItem(pos);
    if (m_config.allowBlindBuriedVias) {
        via->setStartLayer(startLayer);
        via->setEndLayer(endLayer);
    } else {
        via->setStartLayer(PCBLayerManager::TopCopper);
        via->setEndLayer(PCBLayerManager::BottomCopper);
    }
    via->setNetName(netName);

    const NetClass nc = NetClassManager::instance().getClassForNet(netName);
    if (via->model()) {
        double dia = (nc.viaDiameter > 0.001) ? nc.viaDiameter : 0.6;
        double drill = (nc.viaDrill > 0.001) ? nc.viaDrill : 0.3;
        if (m_config.allowBlindBuriedVias || m_config.allowViaInPad) {
            if (m_config.viaRadius > 0.05) {
                dia = qMin(dia, m_config.viaRadius * 2.0);
            }
            drill = qMax(0.10, qMin(drill, dia * 0.55));
        } else if (m_config.viaRadius > 0.05 && m_config.viaRadius * 2.0 < dia) {
            dia = m_config.viaRadius * 2.0;
            drill = qMax(0.15, qMin(drill, dia * 0.55));
        }
        via->model()->setDiameter(dia);
        via->model()->setDrillSize(drill);
    }

    m_scene->addItem(via);
    m_routerCreatedVias.insert(via);

    markViaOnGrid(via, true);
    return via;
}

// ============================================================================
// Rip-up and retry (preserves pre-existing user traces; rips whole blocking nets)
// ============================================================================

int PCBAutoRouter::ripUpWorstTraces(int count, const QSet<QString>& failedNets) {
    if (count <= 0 || m_routerCreatedTraces.isEmpty()) return 0;

    int removed = 0;

    QSet<QString> blockerNets;
    for (const QString& failedNet : failedNets) {
        blockerNets.unite(m_blockingNets.value(failedNet));
    }

    QMap<QString, QList<TraceItem*>> routerTracesByNet;
    for (auto* trace : m_routerCreatedTraces) {
        if (trace && trace->scene() == m_scene) {
            routerTracesByNet[trace->netName()].append(trace);
        }
    }

    QStringList orderedNets;
    for (const QString& net : blockerNets) {
        if (routerTracesByNet.contains(net)) orderedNets.append(net);
    }
    for (const QString& net : failedNets) {
        if (routerTracesByNet.contains(net) && !blockerNets.contains(net)) orderedNets.append(net);
    }
    for (auto it = routerTracesByNet.cbegin(); it != routerTracesByNet.cend(); ++it) {
        if (!blockerNets.contains(it.key()) && !failedNets.contains(it.key())) {
            orderedNets.append(it.key());
        }
    }

    for (const QString& net : orderedNets) {
        if (removed >= count) break;
        const auto traces = routerTracesByNet.value(net);
        for (TraceItem* t : traces) {
            m_routerCreatedTraces.remove(t);
            m_scene->removeItem(t);
            delete t;
            removed++;
        }
    }

    QHash<QString, QVector<QPair<QPointF, QPointF>>> traceEndpointsByNet;
    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue;
            traceEndpointsByNet[trace->netName()].append(
                {trace->mapToScene(trace->startPoint()), trace->mapToScene(trace->endPoint())});
        }
    }

    QList<ViaItem*> orphanVias;
    for (ViaItem* via : m_routerCreatedVias) {
        if (!via || via->scene() != m_scene) continue;
        const QPointF vPos = via->scenePos();
        bool connected = false;
        auto it = traceEndpointsByNet.constFind(via->netName());
        if (it != traceEndpointsByNet.constEnd()) {
            for (const auto& ep : it.value()) {
                if (QLineF(ep.first, vPos).length() < 0.5 || QLineF(ep.second, vPos).length() < 0.5) {
                    connected = true;
                    break;
                }
            }
        }
        if (!connected) orphanVias.append(via);
    }

    for (ViaItem* via : orphanVias) {
        m_routerCreatedVias.remove(via);
        m_scene->removeItem(via);
        delete via;
        removed++;
    }

    return removed;
}

void PCBAutoRouter::accumulatePathFinderHistory(const QSet<QString>& conflictNets, float historyStep) {
    if (conflictNets.isEmpty() || m_historyCost.size() != m_grid.size() || historyStep <= 0.0f) {
        return;
    }
    QSet<int32_t> targetIds;
    for (const QString& n : conflictNets) {
        const int32_t nid = netIdFor(n);
        if (nid > 0) targetIds.insert(nid);
    }
    if (targetIds.isEmpty()) return;

    const size_t total = m_grid.size();
    for (size_t idx = 0; idx < total; ++idx) {
        const GridCell& gc = m_grid[idx];
        if (gc.traceOccupied && (gc.blocked & 2) == 0 && targetIds.contains(gc.netId)) {
            m_historyCost[idx] += historyStep;
        }
    }
}

int PCBAutoRouter::ripUpSpecificNets(const QSet<QString>& netsToRip) {
    if (netsToRip.isEmpty() || m_routerCreatedTraces.isEmpty()) return 0;

    int removed = 0;
    QList<TraceItem*> toRemove;
    for (auto* trace : m_routerCreatedTraces) {
        if (trace && trace->scene() == m_scene && netsToRip.contains(trace->netName())) {
            toRemove.append(trace);
        }
    }
    for (TraceItem* t : toRemove) {
        m_routerCreatedTraces.remove(t);
        m_scene->removeItem(t);
        delete t;
        removed++;
    }

    if (removed == 0) return 0;

    QHash<QString, QVector<QPair<QPointF, QPointF>>> traceEndpointsByNet;
    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue;
            traceEndpointsByNet[trace->netName()].append(
                {trace->mapToScene(trace->startPoint()), trace->mapToScene(trace->endPoint())});
        }
    }

    QList<ViaItem*> orphanVias;
    for (ViaItem* via : m_routerCreatedVias) {
        if (!via || via->scene() != m_scene) continue;
        const QPointF vPos = via->scenePos();
        bool connected = false;
        auto it = traceEndpointsByNet.constFind(via->netName());
        if (it != traceEndpointsByNet.constEnd()) {
            for (const auto& ep : it.value()) {
                if (QLineF(ep.first, vPos).length() < 0.5 || QLineF(ep.second, vPos).length() < 0.5) {
                    connected = true;
                    break;
                }
            }
        }
        if (!connected) orphanVias.append(via);
    }

    for (ViaItem* via : orphanVias) {
        m_routerCreatedVias.remove(via);
        m_scene->removeItem(via);
        delete via;
        removed++;
    }

    return removed;
}

// ============================================================================
// Statistics
// ============================================================================

void PCBAutoRouter::updateStats() {
    m_stats.viaCount = 0;
    m_stats.traceSegmentCount = 0;
    m_stats.totalTraceLength = 0.0;

    if (!m_scene) return;

    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue;
            m_stats.traceSegmentCount++;
            const QPointF s = trace->mapToScene(trace->startPoint());
            const QPointF e = trace->mapToScene(trace->endPoint());
            m_stats.totalTraceLength += QLineF(s, e).length();
        } else if (dynamic_cast<ViaItem*>(item)) {
            m_stats.viaCount++;
        }
    }
}
