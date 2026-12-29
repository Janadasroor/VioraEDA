/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCB_AUTO_ROUTER_H
#define PCB_AUTO_ROUTER_H

#include <QObject>
#include <QGraphicsScene>
#include <QVector>
#include <QMap>
#include <QHash>
#include <QSet>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QSize>
#include <QPainterPath>
#include <functional>

class TraceItem;
class ViaItem;
class PadItem;
class CopperPourItem;
class PCBItem;
class TestPCBSystem;

struct EdgeKey {
    qint64 x1 = 0;
    qint64 y1 = 0;
    qint64 x2 = 0;
    qint64 y2 = 0;
    int layer = -1;

    bool operator==(const EdgeKey& other) const {
        return x1 == other.x1 &&
               y1 == other.y1 &&
               x2 == other.x2 &&
               y2 == other.y2 &&
               layer == other.layer;
    }
};

inline uint qHash(const EdgeKey& key, uint seed = 0) noexcept {
    uint h = qHash(key.x1, seed);
    h = qHash(key.y1, h);
    h = qHash(key.x2, h);
    h = qHash(key.y2, h);
    h = qHash(key.layer, h);
    return h;
}

/**
 * @brief Grid-based A* auto-router with rip-up and retry strategy.
 *
 * Supports:
 * - Multi-layer routing with automatic via insertion & maxViasPerNet enforcement
 * - Mixed thin/bold trace widths with automatic pad-entry neck-down transitions
 * - Exact per-cell Edge.Cuts distance field supporting L/U-notches, arcs, circular cutouts, and open milled slots
 * - Real DSU copper/via/pour connectivity & Prim MST ratsnest
 * - Existing trace preservation during rip-up
 */
class PCBAutoRouter : public QObject {
    Q_OBJECT
    friend class TestPCBSystem;

public:
    struct RouterConfig {
        // Grid settings
        double gridSpacing = 0.25;        // Grid cell size in mm (default 0.25mm)
        int maxGridWidth = 2000;          // Max grid width to limit memory
        int maxGridHeight = 2000;         // Max grid height

        // Routing parameters
        int maxIterations = 50000;        // Max A* iterations per connection
        int maxRipUpRounds = 3;           // Max rip-up and retry rounds
        int maxRipUpCount = 100;          // Max traces to rip up per round

        // DRC parameters
        double clearance = 0.2;           // Minimum clearance in mm
        double viaClearance = 0.3;        // Via clearance in mm
        double edgeClearance = 0.25;      // Minimum copper-to-board-edge / cutout / slot clearance in mm
        int maxViasPerNet = 10;           // Maximum vias per connection
        bool preferTopLayer = true;       // Prefer routing on top layer
        bool preferBottomLayer = true;    // Also use bottom layer
        int targetLayerCount = 0;         // 0 = use PCBLayerManager count; or explicit 2/4/6/8..32
        QSet<int> enabledLayerIds;        // Active stackup copper layers (F.Cu, B.Cu, In1.Cu..In30.Cu)
        bool allowBlindBuriedVias = false;// false = through-hole vias; true = HDI blind/buried vias
        double layerLoadBalanceWeight = 0.08; // Mild load-spreading weight across 4-8+ layers
        bool enableDirectionalBias = true; // Apply orthogonal Manhattan direction preference per layer
        double directionalBiasPenalty = 1.6; // Penalty multiplier for off-direction moves on a layer
        bool allowDiagonals = false;      // Allow 45-degree diagonal moves
        bool optimizeTraceLength = true;  // Prioritize shorter traces

        // Via geometry and clearance policy
        double viaRadius = 0.40;                  // Via copper/diameter equivalent radius in mm
        double viaToViaSpacing = 0.65;            // Minimum via-to-via center spacing in mm
        double viaDrillKeepoutRadius = 0.40;      // Hard keepout around pads/drills for via centers
        double viaPreferredClearanceMargin = 0.15;// Extra preferred clearance beyond hard minimum
        double viaProximityPenalty = 25.0;        // Cost penalty gain for via near foreign copper
        double viaBasePenaltyMm = 1.25;           // Base cost for layer change, excluding clearance penalty

        // Trace/angle & neck-down policy
        double minStubAngleDeg = 45.0;            // Minimum allowed trace-to-trace angle for stubs
        bool useLegalAngleEscapeStubs = true;     // Replace direct pad-to-grid snap traces
        bool enablePadNeckDown = true;            // Automatically neck down bold traces entering smaller pads
        double minNeckDownWidth = 0.15;           // Minimum allowed neck-down trace width in mm

        // Net target filtering
        enum class NetScope {
            AllNets = 0,
            SignalOnly = 1,
            PowerGroundOnly = 2
        };
        NetScope netScope = NetScope::AllNets;

        // Progress
        bool reportProgress = true;
        int progressInterval = 100;       // Report progress every N connections
    };

    struct RouteStats {
        int totalConnections = 0;
        int routedConnections = 0;
        int failedConnections = 0;
        int ripUpCount = 0;
        int viaCount = 0;
        int traceSegmentCount = 0;
        double totalTraceLength = 0.0;
        QStringList failedNets;           // Net names that couldn't be routed
        int iterations = 0;
        int activeLayerCount = 0;
        QMap<int, int> tracesPerLayer;    // Physical PCBLayer ID -> routed trace segment count
    };

    enum class RoutingPass {
        Initial,        // First pass - no rip-up
        RipUpRetry,     // Subsequent passes - with rip-up
        Final           // Final aggressive pass
    };

    explicit PCBAutoRouter(QGraphicsScene* scene, QObject* parent = nullptr);
    ~PCBAutoRouter();

    RouteStats routeAll(const RouterConfig& config);
    bool routeNet(const QString& netName, const RouterConfig& config);

    bool isRunning() const { return m_running; }
    void requestStop() { m_stopRequested = true; }
    double progress() const;

signals:
    void connectionRouted(const QString& netName, int current, int total);
    void connectionFailed(const QString& netName, int current, int total);
    void progressChanged(double progress, const QString& status);
    void routingFinished(const RouteStats& stats);

private:
    struct GridCell {
        bool blocked = false;            // Obstacle (pad, copper pour, keepout, foreign copper)
        bool isBoardEdge = false;        // Outside closed Edge.Cuts contour
        bool traceOccupied = false;      // Existing trace
        double occupancyCost = 0.0;      // Soft cost penalty
        int layer = 0;                   // Grid layer index
        QString netName;                 // Owning net name (empty = anonymous/multi-net)
    };

    struct NetRule {
        double clearance = 0.2;
        double traceWidth = 0.25;
        double maxExistingWidth = 0.25;
    };

    struct CachedPad {
        QRectF sceneRect;
        QString netName;
        int physicalLayer = 0;
        bool isTH = false;
    };

    struct CachedVia {
        QPointF scenePos;
        double radius = 0.4;
        QString netName;
        int startLayerIdx = 0;
        int endLayerIdx = 0;
    };

    struct AStarNode {
        int x = 0, y = 0;
        int layer = 0;
        double gCost = 0.0;
        double hCost = 0.0;
        double fCost() const { return gCost + hCost; }
        int parentX = -1, parentY = -1;
        int parentLayer = -1;
        int parentIdx = -1;
        int viaCount = 0;
        bool isVia = false;
        double extraCost = 0.0;
    };

    struct UnroutedConnection {
        QString netName;
        QPointF start;
        QPointF end;
        int startLayer = 0;
        int endLayer = 0;
        bool startIsTH = false;
        bool endIsTH = false;
        double startPadMinDim = 1.0;
        double endPadMinDim = 1.0;
        double startClearance = 0.2;
        double traceWidth = 0.25;
    };

    // Grid management
    void buildGrid();
    void extractBoardOutline();
    void cacheNetRules();
    NetRule netRuleFor(const QString& netName) const;
    void markObstacles();
    void markExistingTraces();
    void markPadOnGrid(PadItem* pad);
    void markCopperPourOnGrid(CopperPourItem* pour);
    void markViaOnGrid(ViaItem* via, bool appendToCache = false);
    void markTraceOnGrid(TraceItem* trace);
    void buildEdgeDistanceField();
    float edgeDistAt(int x, int y) const;
    bool segmentClearsEdges(const QPointF& a, const QPointF& b, double minClearance) const;
    GridCell* cellAt(int x, int y, int layer);
    const GridCell* cellAt(int x, int y, int layer) const;
    bool isValidCell(int x, int y, int layer) const;
    void markCellOccupied(int x, int y, int layer, const QString& netName);

    // Coordinate conversion
    QPointF gridToScene(int gx, int gy) const;
    QPoint sceneToGrid(QPointF scenePos) const;

    // A* pathfinding
    bool findPath(const UnroutedConnection& conn, QVector<AStarNode>& outPath);
    bool findPathBounded(const UnroutedConnection& conn, QVector<AStarNode>& outPath,
                         int bMinX, int bMaxX, int bMinY, int bMaxY);
    double heuristic(int x1, int y1, int x2, int y2) const;
    bool isCellPassable(int x, int y, int layer, const QString& netName,
                        QSet<QString>* blockingOut = nullptr,
                        double overrideHalfWidth = -1.0) const;
    bool isViaPassable(int cx, int cy, const QString& netName, double* penaltyOut = nullptr, int fromLayerIdx = -1, int toLayerIdx = -1) const;
    QList<AStarNode> getNeighbors(const AStarNode& node, const QString& netName) const;

    struct EscapeCandidate {
        int x = 0;
        int y = 0;
        int layer = 0;
        double stubCost = 0.0;
        double minGap = 0.0;
    };

    // Spatial pad index for fast O(1) local clearance & via keepout queries
    void buildPadSpatialIndex();
    QVector<int> queryPadIndicesInRect(const QRectF& rect) const;

    // Fine-pitch safe pad escape discovery
    QVector<EscapeCandidate> collectSafeEscapeCells(const QPointF& padPos, int padLayer, bool isTH,
                                                    const QString& netName, double clearance,
                                                    double neckWidth) const;

    // Path conversion & mixed-width neck-down
    double computeNeckWidth(double targetWidth, double padMinDim) const;
    double segmentMinForeignAndEdgeClearance(const QPointF& a, const QPointF& b,
                                             int physicalLayer, const QString& netName,
                                             double halfWidth) const;
    bool convertPathToTraces(const QVector<AStarNode>& path, const UnroutedConnection& conn);
    void createTraceFromPoints(const QVector<AStarNode>& points, const UnroutedConnection& conn,
                               double startNeckW, double endNeckW);
    TraceItem* createTraceSegment(QPointF start, QPointF end, int layer, const QString& netName, double width);
    ViaItem* createVia(QPointF pos, int startLayer, int endLayer, const QString& netName);

    // Rip-up and retry
    int ripUpWorstTraces(int count, const QSet<QString>& failedNets);

    // Connection discovery
    QList<UnroutedConnection> findUnroutedConnections();
    QMultiMap<QString, QPointF> groupPadsByNet();
    bool arePadsConnected(QPointF p1, QPointF p2, const QString& netName) const;

    // Escape routing and duplicate check helpers
    EdgeKey makeEdgeKey(const QPointF& a, const QPointF& b, int layer) const;
    bool stubAnglesLegal(const QVector<QPointF>& points) const;
    double stubMinForeignClearance(const QVector<QPointF>& points, int physicalLayer,
                                   const QString& netName, double halfWidth) const;
    QVector<QPointF> makeLegalStub(const QPointF& pad, const QPointF& gridNode,
                                   const QPointF& neighborGridPoint, bool isStart,
                                   int physicalLayer = -1, const QString& netName = QString(),
                                   double clearance = 0.0, double traceWidth = 0.25) const;
    void rebuildCommittedEdgeSet();

    // Statistics
    void updateStats();

    QGraphicsScene* m_scene;
    RouterConfig m_config;
    RouteStats m_stats;
    bool m_running = false;
    bool m_stopRequested = false;

    QSet<EdgeKey> m_committedEdges;
    QSet<TraceItem*> m_routerCreatedTraces;
    QSet<ViaItem*> m_routerCreatedVias;

    // Board outline & edges (outer boundary, chamfers, arcs, circular cutouts, open milled slots)
    bool m_hasBoardOutline = false;
    bool m_hasAnyEdges = false;
    QPainterPath m_boardOutlinePath;
    QVector<QPair<QPointF, QPointF>> m_boardEdgeSegments;
    QVector<float> m_edgeDistGrid;        // [y * m_gridWidth + x]: mm to nearest edge, -1 if outside board

    // Cached rules and geometry
    QHash<QString, NetRule> m_netRules;
    double m_maxNetClearance = 0.2;
    QVector<CachedPad> m_cachedPads;
    QVector<CachedVia> m_cachedVias;
    double m_padBucketSizeMm = 2.0;
    QHash<qint64, QVector<int>> m_padBuckets;

    // Grid
    QVector<GridCell> m_grid;             // Flat grid: [layer][y][x]
    int m_gridWidth = 0;
    int m_gridHeight = 0;
    int m_gridLayers = 2;
    double m_gridOriginX = 0.0;
    double m_gridOriginY = 0.0;

    int m_currentConnection = 0;
    int m_totalConnections = 0;
    QMap<QString, QSet<QString>> m_blockingNets;

    QVector<int> m_activeLayers;
    QVector<int> m_layerSegmentCounts;
    int gridLayerIndex(int physicalLayer) const;

    struct AStarOpenEntry {
        double fCost;
        int x, y, layer;
        bool operator>(const AStarOpenEntry& other) const { return fCost > other.fCost; }
    };
};

#endif // PCB_AUTO_ROUTER_H
