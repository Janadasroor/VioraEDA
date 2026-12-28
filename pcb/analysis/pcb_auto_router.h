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
 * Algorithm overview:
 * 1. Build a routing grid from the board outline (Edge.Cuts) or item bounding box
 * 2. Mark obstacles (pads, copper pours, existing traces, vias, board edges)
 * 3. Build per-net copper/via/pour connectivity (DSU) and Prim MST ratsnest
 * 4. For each unrouted connection (shortest-first):
 *    a. Run A* pathfinding on the grid (supports multi-layer via transitions & maxViasPerNet)
 *    b. If path found: emit legal, clearance-checked escape stubs, traces, and vias
 *    c. Incrementally mark newly created traces/vias on the grid
 * 5. Rip-up blocking router-created nets (preserving pre-existing traces) and retry
 * 6. Report accurate statistics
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
        int maxViasPerNet = 10;           // Maximum vias per connection
        bool preferTopLayer = true;       // Prefer routing on top layer
        bool preferBottomLayer = true;    // Also use bottom layer
        QSet<int> enabledLayerIds;        // Active stackup copper layers (F.Cu, B.Cu, In1.Cu..In30.Cu)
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

        // Trace/angle policy
        double minStubAngleDeg = 45.0;            // Minimum allowed trace-to-trace angle for stubs
        bool useLegalAngleEscapeStubs = true;     // Replace direct pad-to-grid snap traces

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
    };

    enum class RoutingPass {
        Initial,        // First pass - no rip-up
        RipUpRetry,     // Subsequent passes - with rip-up
        Final           // Final aggressive pass
    };

    explicit PCBAutoRouter(QGraphicsScene* scene, QObject* parent = nullptr);
    ~PCBAutoRouter();

    /**
     * @brief Run the auto-router on all unrouted connections.
     * @param config Routing configuration
     * @return Statistics about the routing result
     */
    RouteStats routeAll(const RouterConfig& config);

    /**
     * @brief Route a single net by name.
     * @return true if successfully routed
     */
    bool routeNet(const QString& netName, const RouterConfig& config);

    /**
     * @brief Check if routing is currently in progress.
     */
    bool isRunning() const { return m_running; }

    /**
     * @brief Request the router to stop gracefully.
     */
    void requestStop() { m_stopRequested = true; }

    /**
     * @brief Get the current routing progress (0.0 to 1.0).
     */
    double progress() const;

signals:
    /** Emitted when a connection is successfully routed. */
    void connectionRouted(const QString& netName, int current, int total);

    /** Emitted when a connection fails to route. */
    void connectionFailed(const QString& netName, int current, int total);

    /** Emitted periodically with overall progress. */
    void progressChanged(double progress, const QString& status);

    /** Emitted when routing is complete (success or failure). */
    void routingFinished(const RouteStats& stats);

private:
    // Grid representation
    struct GridCell {
        bool blocked = false;            // Obstacle (pad, copper pour, keepout, foreign copper)
        bool isBoardEdge = false;        // Outside Edge.Cuts or inside board-edge keepout
        bool traceOccupied = false;      // Existing trace (route around)
        double occupancyCost = 0.0;      // Soft cost penalty for using this cell
        int layer = 0;                   // Which copper layer this cell belongs to
        QString netName;                 // Net name occupying this cell (empty = anonymous/multi-net)
    };

    // Cached per-net electrical rule (avoids NetClassManager lookups inside A*)
    struct NetRule {
        double clearance = 0.2;
        double traceWidth = 0.25;
    };

    // Lightweight scene caches for O(N) fast via/stub checks without Qt BSP queries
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
    };

    struct PadEndpoint {
        QPointF pos;
        int gridLayer = 0;
        int physicalLayer = 0;
        bool isTH = false;
    };

    // A* node
    struct AStarNode {
        int x = 0, y = 0;                 // Grid coordinates
        int layer = 0;                    // Grid layer index
        double gCost = 0.0;               // Cost from start
        double hCost = 0.0;               // Heuristic cost to goal
        double fCost() const { return gCost + hCost; }
        int parentX = -1, parentY = -1;   // Parent node
        int parentLayer = -1;
        int parentIdx = -1;               // Index of parent node in nodes vector
        int viaCount = 0;                 // Vias used along path to this node
        bool isVia = false;               // True if this node transitions layers
        double extraCost = 0.0;           // Extra via proximity clearance penalty
    };

    struct UnroutedConnection {
        QString netName;
        QPointF start;    // Start pad position
        QPointF end;      // End pad position
        int startLayer = 0;
        int endLayer = 0;
        bool startIsTH = false;
        bool endIsTH = false;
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
    void markBoardEdgeKeepout();
    GridCell* cellAt(int x, int y, int layer);
    const GridCell* cellAt(int x, int y, int layer) const;
    bool isValidCell(int x, int y, int layer) const;
    void markCellOccupied(int x, int y, int layer, const QString& netName);

    // Coordinate conversion
    QPointF gridToScene(int gx, int gy) const;
    QPoint sceneToGrid(QPointF scenePos) const;

    // A* pathfinding
    bool findPath(const UnroutedConnection& conn, QVector<AStarNode>& outPath);
    double heuristic(int x1, int y1, int x2, int y2) const;
    bool isCellPassable(int x, int y, int layer, const QString& netName,
                        QSet<QString>* blockingOut = nullptr) const;
    bool isViaPassable(int cx, int cy, const QString& netName, double* penaltyOut = nullptr) const;
    QList<AStarNode> getNeighbors(const AStarNode& node, const QString& netName) const;

    // Path conversion
    void convertPathToTraces(const QVector<AStarNode>& path, const UnroutedConnection& conn);
    void createTraceFromPoints(const QVector<AStarNode>& points, const UnroutedConnection& conn);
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

    // Duplicate trace prevention committed edge set
    QSet<EdgeKey> m_committedEdges;

    // Items created during the current routing run (protects pre-existing user traces during rip-up)
    QSet<TraceItem*> m_routerCreatedTraces;
    QSet<ViaItem*> m_routerCreatedVias;

    // Board outline extracted from Edge.Cuts
    bool m_hasBoardOutline = false;
    QPainterPath m_boardOutlinePath;
    QVector<QPair<QPointF, QPointF>> m_boardEdgeSegments;

    // Cached rules and geometry
    QHash<QString, NetRule> m_netRules;
    double m_maxNetClearance = 0.2;
    QVector<CachedPad> m_cachedPads;
    QVector<CachedVia> m_cachedVias;

    // Grid
    QVector<GridCell> m_grid;             // Flat grid: [layer][y][x]
    int m_gridWidth = 0;
    int m_gridHeight = 0;
    int m_gridLayers = 2;                 // Top and bottom copper
    double m_gridOriginX = 0.0;
    double m_gridOriginY = 0.0;

    // Progress tracking
    int m_currentConnection = 0;
    int m_totalConnections = 0;

    // Localized collision tracking: mapping failed nets to the nets that blocked them
    QMap<QString, QSet<QString>> m_blockingNets;

    QVector<int> m_activeLayers;
    int gridLayerIndex(int physicalLayer) const;

    // A* open set entry
    struct AStarOpenEntry {
        double fCost;
        int x, y, layer;
        bool operator>(const AStarOpenEntry& other) const { return fCost > other.fCost; }
    };
};

#endif // PCB_AUTO_ROUTER_H
