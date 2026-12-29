/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef WIRE_ROUTER_H
#define WIRE_ROUTER_H

#include <QPointF>
#include <QList>
#include <QRectF>
#include <QGraphicsScene>
#include <QSet>
#include <QHash>
#include <queue>
#include <vector>

class WireRouter {
public:
    struct Obstacle {
        QRectF bounds;
        bool isBlocking;  // Some obstacles might be passable (like other wires)
    };

    struct WireSegment {
        QPointF a;
        QPointF b;
        QString netName;
    };

    struct ConflictStats {
        int crossings = 0;
        int collinearOverlaps = 0;
        int total() const { return crossings + collinearOverlaps; }
    };

    WireRouter(QGraphicsScene* scene = nullptr);

    // Main routing function
    QList<QPointF> routeOrthogonal(const QPointF& start, const QPointF& end,
                                   const QList<Obstacle>& obstacles = QList<Obstacle>(),
                                   qreal gridSize = 10.0,
                                   bool preferredHFirst = true);

    // Set scene for automatic obstacle detection
    void setScene(QGraphicsScene* scene) { m_scene = scene; }

    // Update obstacle list from scene
    void updateObstaclesFromScene();

    // Get current obstacles
    QList<Obstacle> obstacles() const { return m_obstacles; }

    // Set existing wire segments (tagged with netName) for crossing/congestion-aware routing.
    void setExistingWires(const QList<WireSegment>& wires, const QString& currentNet = QString()) {
        m_existingWires = wires;
        m_currentNet = currentNet;
    }
    void clearExistingWires() {
        m_existingWires.clear();
        m_currentNet.clear();
    }

    // Tune routing penalties and search budget (used by rip-up-and-reroute passes).
    void setRoutingWeights(qreal crossingMult, qreal overlapMult,
                           qreal congestionMult = 1.0, qreal searchMarginScale = 1.0,
                           int maxExpandedNodes = 12000, qint64 maxTimeMs = 120) {
        m_crossingMult = crossingMult;
        m_overlapMult = overlapMult;
        m_congestionMult = congestionMult;
        m_searchMarginScale = searchMarginScale;
        m_maxExpandedNodes = maxExpandedNodes;
        m_maxTimeMs = maxTimeMs;
    }

    // Count exact orthogonal crossings and collinear overlaps against foreign-net segments.
    static ConflictStats countForeignWireConflicts(const QList<QPointF>& path,
                                                   const QList<WireSegment>& existingWires,
                                                   const QString& currentNet);

    // Utility functions
    static QString pointToKey(const QPointF& p);

private:
    struct Node {
        QPointF point;
        qreal gCost;  // Cost from start
        qreal hCost;  // Heuristic cost to end
        qreal fCost;  // Total cost
        Node* parent;

        Node(const QPointF& p = QPointF()) : point(p), gCost(0), hCost(0), fCost(0), parent(nullptr) {}
        qreal fCostTotal() const { return gCost + hCost; }

        bool operator==(const Node& other) const {
            return point == other.point;
        }
    };

    // A* pathfinding
    QList<QPointF> findPath(const QPointF& start, const QPointF& end);
    qreal heuristic(const QPointF& a, const QPointF& b);
    bool isValidPosition(const QPointF& point);
    bool isObstacleAt(const QPointF& point);

    // Orthogonal path optimization
    QList<QPointF> optimizeOrthogonalPath(const QList<QPointF>& path);
    QList<QPointF> smoothCorners(const QList<QPointF>& path);

    // Scene interaction
    QGraphicsScene* m_scene;
    QList<Obstacle> m_obstacles;
    qreal m_gridSize;
    qreal m_obstacleMargin;
    QRectF m_searchBounds;
    bool m_hasSearchBounds;
    QPointF m_routeStart;  // Current route endpoints — obstacles containing
    QPointF m_routeEnd;    // these are skipped (wire starts at a pin on the component)
    QList<WireSegment> m_existingWires;
    QString m_currentNet;
    qreal m_crossingMult = 1.0;
    qreal m_overlapMult = 1.0;
    qreal m_congestionMult = 1.0;
    qreal m_searchMarginScale = 1.0;
    int m_maxExpandedNodes = 12000;
    qint64 m_maxTimeMs = 120;

    qreal segmentWirePenalty(const QPointF& a, const QPointF& b) const;
    bool pathHasForeignWireConflict(const QList<QPointF>& path) const;

    // A* algorithm helpers
    QList<QPointF> reconstructPath(Node* endNode);

    // Utility functions
    QPointF snapToGrid(const QPointF& point);
    qreal distance(const QPointF& a, const QPointF& b);
    QList<QPointF> createSimpleOrthogonalPath(const QPointF& start, const QPointF& end, bool hFirst);
    bool isPathObstacleFree(const QList<QPointF>& path);
};

#endif // WIRE_ROUTER_H
