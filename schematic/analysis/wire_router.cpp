/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "wire_router.h"
#include "diagnostics/runtime_diagnostics.h"
#include <QGraphicsItem>
#include <QDebug>
#include <QElapsedTimer>
#include <cmath>
#include <algorithm>
#include "../items/schematic_item.h"

WireRouter::WireRouter(QGraphicsScene* scene)
    : m_scene(scene)
    , m_gridSize(10.0)
    , m_obstacleMargin(5.0)
    , m_hasSearchBounds(false) {
}

QString WireRouter::pointToKey(const QPointF& p) {
    return QString("%1,%2").arg(std::round(p.x())).arg(std::round(p.y()));
}

QList<QPointF> WireRouter::routeOrthogonal(const QPointF& start, const QPointF& end,
                                          const QList<Obstacle>& obstacles,
                                          qreal gridSize,
                                          bool preferredHFirst) {
    FLUX_DIAG_SCOPE("WireRouter::routeOrthogonal");
    m_gridSize = gridSize;
    m_obstacles = obstacles;
    m_routeStart = start;
    m_routeEnd = end;

    if (m_scene && obstacles.isEmpty()) {
        updateObstaclesFromScene();
    }

    // Check if the simple preferred path is obstacle-free (and free of foreign-net
    // wire crossings/overlaps when existing wire context is provided).
    QList<QPointF> simplePath = createSimpleOrthogonalPath(start, end, preferredHFirst);
    if (isPathObstacleFree(simplePath) && !pathHasForeignWireConflict(simplePath)) {
        return simplePath;
    }

    // Find optimal path using A* algorithm
    QList<QPointF> rawPath = findPath(start, end);

    if (rawPath.isEmpty()) {
        // Fallback to simple orthogonal path if A* fails
        rawPath = simplePath;
    }

    // Optimize the path
    QList<QPointF> optimizedPath = optimizeOrthogonalPath(rawPath);

    return optimizedPath;
}

void WireRouter::updateObstaclesFromScene() {
    if (!m_scene) return;

    m_obstacles.clear();

    // Get all items from the scene as obstacles
    QList<QGraphicsItem*> items = m_scene->items();
    for (QGraphicsItem* item : items) {
        SchematicItem* sItem = dynamic_cast<SchematicItem*>(item);
        if (!sItem) continue;

        // Skip wires and other non-obstacle items
        if (sItem->itemType() == SchematicItem::WireType || 
            sItem->itemType() == SchematicItem::JunctionType ||
            sItem->itemType() == SchematicItem::LabelType ||
            sItem->itemType() == SchematicItem::NetLabelType ||
            sItem->itemTypeName() == "BusEntry" ||
            sItem->itemTypeName() == "NoConnect") {
            continue;
        }

        QRectF bounds = sItem->boundingRect();
        bounds = sItem->mapRectToScene(bounds);
        bounds.adjust(-m_obstacleMargin, -m_obstacleMargin,
                     m_obstacleMargin, m_obstacleMargin);

        Obstacle obstacle;
        obstacle.bounds = bounds;
        obstacle.isBlocking = true;

        m_obstacles.append(obstacle);
    }
}

QList<QPointF> WireRouter::findPath(const QPointF& start, const QPointF& end) {
    // Snap points to grid
    QPointF startSnapped = snapToGrid(start);
    QPointF endSnapped = snapToGrid(end);

    if (startSnapped == endSnapped) return {startSnapped};

    // Constrain search area
    const qreal span = qMax(qAbs(endSnapped.x() - startSnapped.x()),
                            qAbs(endSnapped.y() - startSnapped.y()));
    const qreal margin = qMax(300.0, span + (m_gridSize * 30.0)) * m_searchMarginScale;
    m_searchBounds = QRectF(QPointF(qMin(startSnapped.x(), endSnapped.x()) - margin,
                                    qMin(startSnapped.y(), endSnapped.y()) - margin),
                            QPointF(qMax(startSnapped.x(), endSnapped.x()) + margin,
                                    qMax(startSnapped.y(), endSnapped.y()) + margin)).normalized();
    m_hasSearchBounds = true;

    auto cmp = [](Node* a, Node* b) { return a->fCostTotal() > b->fCostTotal(); };
    std::priority_queue<Node*, std::vector<Node*>, decltype(cmp)> openQueue(cmp);
    QHash<QString, Node*> allNodes; // For fast lookup and memory management
    QSet<QString> closedKeys;

    Node* startNode = new Node(startSnapped);
    startNode->gCost = 0;
    startNode->hCost = heuristic(startNode->point, endSnapped);
    
    QString startKey = pointToKey(startSnapped);
    allNodes[startKey] = startNode;
    openQueue.push(startNode);

    QElapsedTimer timer;
    timer.start();
    int expandedNodes = 0;
    const int kMaxExpandedNodes = m_maxExpandedNodes;
    const qint64 kMaxTimeMs = m_maxTimeMs; // Allow complex multi-stage routes to finish

    while (!openQueue.empty()) {
        // Safety breaks
        if (expandedNodes++ > kMaxExpandedNodes || timer.elapsed() > kMaxTimeMs) break;

        Node* currentNode = openQueue.top();
        openQueue.pop();

        QString currentKey = pointToKey(currentNode->point);
        if (closedKeys.contains(currentKey)) continue;
        
        if (currentNode->point == endSnapped) {
            QList<QPointF> path = reconstructPath(currentNode);
            qDeleteAll(allNodes);
            return path;
        }

        closedKeys.insert(currentKey);

        // Directions: Up, Down, Left, Right
        static const QVector<QPointF> directions = { {0, -1}, {0, 1}, {-1, 0}, {1, 0} };

        for (const QPointF& dir : directions) {
            QPointF nextPt = currentNode->point + dir * m_gridSize;
            
            if (!isValidPosition(nextPt)) continue;
            
            QString nextKey = pointToKey(nextPt);
            if (closedKeys.contains(nextKey)) continue;

            qreal tentativeGCost = currentNode->gCost + m_gridSize;
            
            // Penalty for changing direction (prefer straight lines)
            if (currentNode->parent) {
                QPointF currentDir = currentNode->point - currentNode->parent->point;
                if (currentDir != dir * m_gridSize) {
                    tentativeGCost += m_gridSize * 0.5;
                }
            }

            // Crossing, collinear-overlap, and congestion costs against other nets.
            if (!m_existingWires.isEmpty()) {
                tentativeGCost += segmentWirePenalty(currentNode->point, nextPt);
            }

            Node* nextNode = allNodes.value(nextKey, nullptr);
            if (!nextNode) {
                nextNode = new Node(nextPt);
                nextNode->parent = currentNode;
                nextNode->gCost = tentativeGCost;
                nextNode->hCost = heuristic(nextPt, endSnapped);
                allNodes[nextKey] = nextNode;
                openQueue.push(nextNode);
            } else if (tentativeGCost < nextNode->gCost) {
                nextNode->parent = currentNode;
                nextNode->gCost = tentativeGCost;
                openQueue.push(nextNode); // Re-push updated node
            }
        }
    }

    qDeleteAll(allNodes);
    return QList<QPointF>(); // No path found or timed out
}

qreal WireRouter::heuristic(const QPointF& a, const QPointF& b) {
    // Manhattan distance for orthogonal paths
    return qAbs(a.x() - b.x()) + qAbs(a.y() - b.y());
}

bool WireRouter::isValidPosition(const QPointF& point) {
    if (m_hasSearchBounds && !m_searchBounds.contains(point)) {
        return false;
    }

    // Check if point is within reasonable bounds
    if (point.x() < -10000 || point.x() > 10000 ||
        point.y() < -10000 || point.y() > 10000) {
        return false;
    }

    // Check for obstacles
    return !isObstacleAt(point);
}

bool WireRouter::isObstacleAt(const QPointF& point) {
    for (const Obstacle& obstacle : m_obstacles) {
        if (!obstacle.isBlocking) continue;
        // Skip obstacles that contain the route start or end — those are the
        // components whose pins we are connecting, and their bodies naturally
        // enclose the pin positions.
        if (obstacle.bounds.contains(m_routeStart)) continue;
        if (obstacle.bounds.contains(m_routeEnd)) continue;
        if (obstacle.bounds.contains(point)) return true;
    }
    return false;
}

QList<QPointF> WireRouter::reconstructPath(Node* endNode) {
    QList<QPointF> path;
    Node* currentNode = endNode;

    while (currentNode != nullptr) {
        path.prepend(currentNode->point);
        currentNode = currentNode->parent;
    }

    return path;
}

QList<QPointF> WireRouter::optimizeOrthogonalPath(const QList<QPointF>& path) {
    if (path.size() < 3) return path;

    QList<QPointF> optimized = path;

    // Remove unnecessary waypoints (colinear points)
    for (int i = 1; i < optimized.size() - 1; ++i) {
        QPointF prev = optimized[i - 1];
        QPointF curr = optimized[i];
        QPointF next = optimized[i + 1];

        // Check if three points are colinear
        qreal cross = (curr.x() - prev.x()) * (next.y() - prev.y()) -
                     (curr.y() - prev.y()) * (next.x() - prev.x());

        if (qAbs(cross) < 0.1) { // Nearly colinear
            // Check if we can remove the middle point
            bool canRemove = true;

            // Make sure removal doesn't create obstacle collisions
            // Check all four edges of the obstacle rectangle
            QLineF directLine(prev, next);
            for (const Obstacle& obstacle : m_obstacles) {
                if (obstacle.isBlocking) {
                    // Check if the line intersects any edge of the obstacle
                    QRectF rect = obstacle.bounds;
                    QLineF edges[4] = {
                        QLineF(rect.topLeft(), rect.topRight()),
                        QLineF(rect.topRight(), rect.bottomRight()),
                        QLineF(rect.bottomRight(), rect.bottomLeft()),
                        QLineF(rect.bottomLeft(), rect.topLeft())
                    };
                    
                    for (const QLineF& edge : edges) {
                        QPointF intersection;
                        if (directLine.intersects(edge, &intersection) == QLineF::BoundedIntersection) {
                            canRemove = false;
                            break;
                        }
                    }
                    if (!canRemove) break;
                }
            }

            if (canRemove) {
                optimized.removeAt(i);
                i--; // Adjust index after removal
            }
        }
    }

    return optimized;
}

QPointF WireRouter::snapToGrid(const QPointF& point) {
    qreal x = qRound(point.x() / m_gridSize) * m_gridSize;
    qreal y = qRound(point.y() / m_gridSize) * m_gridSize;
    return QPointF(x, y);
}

qreal WireRouter::distance(const QPointF& a, const QPointF& b) {
    return QPointF(a - b).manhattanLength();
}

QList<QPointF> WireRouter::createSimpleOrthogonalPath(const QPointF& start, const QPointF& end, bool hFirst) {
    QList<QPointF> path;
    path.append(start);

    QPointF intermediate;
    if (hFirst) {
        intermediate = QPointF(end.x(), start.y());
    } else {
        intermediate = QPointF(start.x(), end.y());
    }

    // Always include the corner to keep the path orthogonal.
    // isPathObstacleFree will skip obstacles that contain the path
    // endpoints, so a corner inside the start/end component is fine.
    if (intermediate != start && intermediate != end) {
        path.append(intermediate);
    }

    path.append(end);
    return path;
}

bool WireRouter::isPathObstacleFree(const QList<QPointF>& path) {
    if (path.size() < 2) return true;
    const int lastIdx = path.size() - 1;
    for (int i = 0; i < lastIdx; ++i) {
        QLineF segment(path[i], path[i + 1]);
        for (const Obstacle& obstacle : m_obstacles) {
            if (!obstacle.isBlocking) continue;

            const QRectF& rect = obstacle.bounds;

            // The wire starts/ends at a component pin which sits inside that
            // component's body obstacle (especially with margin).  The first
            // and last segments naturally go through the endpoint's own
            // component — skip the obstacle for the endpoint it contains.
            const bool firstSegContainsStart = (i == 0 && rect.contains(path[0]));
            const bool lastSegContainsEnd    = (i == lastIdx - 1 && rect.contains(path[lastIdx]));
            if (firstSegContainsStart || lastSegContainsEnd) continue;

            // For middle points, being inside any obstacle is a real collision.
            if (i > 0 && i < lastIdx) {
                if (rect.contains(path[i])) return false;
                if (rect.contains(path[i + 1])) return false;
            }

            QLineF edges[4] = {
                QLineF(rect.topLeft(), rect.topRight()),
                QLineF(rect.topRight(), rect.bottomRight()),
                QLineF(rect.bottomRight(), rect.bottomLeft()),
                QLineF(rect.bottomLeft(), rect.topLeft())
            };
            for (const QLineF& edge : edges) {
                QPointF intersection;
                if (segment.intersects(edge, &intersection) == QLineF::BoundedIntersection) {
                    return false;
                }
            }
        }
    }
    return true;
}

qreal WireRouter::segmentWirePenalty(const QPointF& a, const QPointF& b) const {
    if (m_existingWires.isEmpty()) return 0.0;

    const bool h1 = qAbs(a.y() - b.y()) < 0.5;
    const bool v1 = qAbs(a.x() - b.x()) < 0.5;
    if (!h1 && !v1) return 0.0;

    const qreal minX1 = qMin(a.x(), b.x());
    const qreal maxX1 = qMax(a.x(), b.x());
    const qreal minY1 = qMin(a.y(), b.y());
    const qreal maxY1 = qMax(a.y(), b.y());

    qreal penalty = 0.0;
    bool nearForeign = false;

    for (const WireSegment& w : m_existingWires) {
        if (!m_currentNet.isEmpty() && w.netName == m_currentNet) {
            continue; // Same net may share trunks/junctions freely.
        }
        const bool h2 = qAbs(w.a.y() - w.b.y()) < 0.5;
        const bool v2 = qAbs(w.a.x() - w.b.x()) < 0.5;
        if (!h2 && !v2) continue;

        const qreal minX2 = qMin(w.a.x(), w.b.x());
        const qreal maxX2 = qMax(w.a.x(), w.b.x());
        const qreal minY2 = qMin(w.a.y(), w.b.y());
        const qreal maxY2 = qMax(w.a.y(), w.b.y());

        if (h1 && h2) {
            if (qAbs(a.y() - w.a.y()) < 0.5) {
                if (qMin(maxX1, maxX2) - qMax(minX1, minX2) > 0.5) {
                    penalty += m_gridSize * 200.0 * m_overlapMult; // Effectively forbid collinear overlap
                }
            } else if (qAbs(a.y() - w.a.y()) <= m_gridSize + 0.5 &&
                       qMin(maxX1, maxX2) - qMax(minX1, minX2) > -0.5) {
                nearForeign = true;
            }
        } else if (v1 && v2) {
            if (qAbs(a.x() - w.a.x()) < 0.5) {
                if (qMin(maxY1, maxY2) - qMax(minY1, minY2) > 0.5) {
                    penalty += m_gridSize * 200.0 * m_overlapMult; // Effectively forbid collinear overlap
                }
            } else if (qAbs(a.x() - w.a.x()) <= m_gridSize + 0.5 &&
                       qMin(maxY1, maxY2) - qMax(minY1, minY2) > -0.5) {
                nearForeign = true;
            }
        } else if (h1 && v2) {
            if (w.a.x() >= minX1 - 0.5 && w.a.x() <= maxX1 + 0.5 &&
                a.y() >= minY2 - 0.5 && a.y() <= maxY2 + 0.5) {
                penalty += m_gridSize * 4.0 * m_crossingMult; // Crossing penalty
            }
        } else if (v1 && h2) {
            if (a.x() >= minX2 - 0.5 && a.x() <= maxX2 + 0.5 &&
                w.a.y() >= minY1 - 0.5 && w.a.y() <= maxY1 + 0.5) {
                penalty += m_gridSize * 4.0 * m_crossingMult; // Crossing penalty
            }
        }
    }

    if (nearForeign) {
        penalty += m_gridSize * 0.75 * m_congestionMult; // Gentle congestion separation
    }
    return penalty;
}

WireRouter::ConflictStats WireRouter::countForeignWireConflicts(
    const QList<QPointF>& path,
    const QList<WireSegment>& existingWires,
    const QString& currentNet) {
    ConflictStats stats;
    if (existingWires.isEmpty() || path.size() < 2) return stats;

    for (int i = 0; i + 1 < path.size(); ++i) {
        const QPointF& a = path[i];
        const QPointF& b = path[i + 1];
        if (qAbs(b.x() - a.x()) < 1e-6 && qAbs(b.y() - a.y()) < 1e-6) continue;

        const bool h1 = qAbs(a.y() - b.y()) < 1e-3;
        const bool v1 = qAbs(a.x() - b.x()) < 1e-3;
        const qreal minX1 = qMin(a.x(), b.x());
        const qreal maxX1 = qMax(a.x(), b.x());
        const qreal minY1 = qMin(a.y(), b.y());
        const qreal maxY1 = qMax(a.y(), b.y());

        for (const WireSegment& w : existingWires) {
            if (!currentNet.isEmpty() && w.netName == currentNet) {
                continue;
            }
            const bool h2 = qAbs(w.a.y() - w.b.y()) < 1e-3;
            const bool v2 = qAbs(w.a.x() - w.b.x()) < 1e-3;
            const qreal minX2 = qMin(w.a.x(), w.b.x());
            const qreal maxX2 = qMax(w.a.x(), w.b.x());
            const qreal minY2 = qMin(w.a.y(), w.b.y());
            const qreal maxY2 = qMax(w.a.y(), w.b.y());

            if (h1 && v2) {
                if (w.a.x() > minX1 + 1e-3 && w.a.x() < maxX1 - 1e-3 &&
                    a.y() > minY2 + 1e-3 && a.y() < maxY2 - 1e-3) {
                    stats.crossings++;
                }
            } else if (v1 && h2) {
                if (a.x() > minX2 + 1e-3 && a.x() < maxX2 - 1e-3 &&
                    w.a.y() > minY1 + 1e-3 && w.a.y() < maxY1 - 1e-3) {
                    stats.crossings++;
                }
            } else if (h1 && h2 && qAbs(a.y() - w.a.y()) < 1e-3) {
                if (qMin(maxX1, maxX2) - qMax(minX1, minX2) > 1.0) {
                    stats.collinearOverlaps++;
                }
            } else if (v1 && v2 && qAbs(a.x() - w.a.x()) < 1e-3) {
                if (qMin(maxY1, maxY2) - qMax(minY1, minY2) > 1.0) {
                    stats.collinearOverlaps++;
                }
            }
        }
    }
    return stats;
}

bool WireRouter::pathHasForeignWireConflict(const QList<QPointF>& path) const {
    if (m_existingWires.isEmpty() || path.size() < 2) return false;
    for (int i = 0; i + 1 < path.size(); ++i) {
        if (segmentWirePenalty(path[i], path[i + 1]) >= m_gridSize * 3.5) {
            return true;
        }
    }
    return false;
}
