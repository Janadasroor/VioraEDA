/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_ratsnest_manager.h"
#include "ratsnest_item.h"
#include "pad_item.h"
#include "trace_item.h"
#include "via_item.h"
#include "copper_pour_item.h"
#include <QSet>
#include <limits>
#include <QHash>
#include <cmath>

namespace {
struct DisjointSet {
    QVector<int> p;
    QVector<int> r;
    explicit DisjointSet(int n = 0) : p(n), r(n, 0) {
        for (int i = 0; i < n; ++i) p[i] = i;
    }
    int find(int x) {
        if (p[x] == x) return x;
        p[x] = find(p[x]);
        return p[x];
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (r[a] < r[b]) std::swap(a, b);
        p[b] = a;
        if (r[a] == r[b]) r[a]++;
    }
};

QString pointKey(const QPointF& p, double eps = 0.01) {
    const qint64 x = static_cast<qint64>(std::llround(p.x() / eps));
    const qint64 y = static_cast<qint64>(std::llround(p.y() / eps));
    return QString::number(x) + ":" + QString::number(y);
}
}

PCBRatsnestManager& PCBRatsnestManager::instance() {
    static PCBRatsnestManager instance;
    return instance;
}

PCBRatsnestManager::PCBRatsnestManager(QObject* parent)
    : QObject(parent), m_scene(nullptr), m_visible(true) {
}

PCBRatsnestManager::~PCBRatsnestManager() {
    clearRatsnest();
}

void PCBRatsnestManager::setScene(QGraphicsScene* scene) {
    if (m_scene != scene) {
        clearRatsnest();
        if (m_scene) {
            disconnect(m_scene, &QObject::destroyed, this, &PCBRatsnestManager::onSceneDestroyed);
        }
        m_scene = scene;
        if (m_scene) {
            connect(m_scene, &QObject::destroyed, this, &PCBRatsnestManager::onSceneDestroyed);
        }
        update();
    }
}

void PCBRatsnestManager::setVisible(bool visible) {
    if (m_visible != visible) {
        m_visible = visible;
        for (auto it = m_netItems.begin(); it != m_netItems.end(); ++it) {
            for (auto* item : it.value()) {
                item->setVisible(visible);
            }
        }
    }
}

void PCBRatsnestManager::clearRatsnest() {
    for (auto it = m_netItems.begin(); it != m_netItems.end(); ++it) {
        for (auto* item : it.value()) {
            if (m_scene) m_scene->removeItem(item);
            delete item;
        }
    }
    m_netItems.clear();
}

void PCBRatsnestManager::update() {
    if (!m_scene) return;

    // 1. Group all copper items (Pads, Vias, Traces) by net
    QMap<QString, QList<PadItem*>> netPads;
    QMap<QString, QList<TraceItem*>> netTraces;
    QMap<QString, QList<ViaItem*>> netVias;
    
    for (auto* item : m_scene->items()) {
        PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
        if (!pcbItem) continue;
        
        QString net = pcbItem->netName();
        if (net.isEmpty() || net == "No Net") continue;

        if (PadItem* pad = dynamic_cast<PadItem*>(pcbItem)) netPads[net].append(pad);
        else if (TraceItem* trace = dynamic_cast<TraceItem*>(pcbItem)) netTraces[net].append(trace);
        else if (ViaItem* via = dynamic_cast<ViaItem*>(pcbItem)) netVias[net].append(via);
    }

    clearRatsnest();
    
    // 2. For each net, find unrouted clusters
    QSet<QString> allNets;
    for (const QString& net : netPads.keys()) allNets.insert(net);
    for (const QString& net : netVias.keys()) allNets.insert(net);

    for (const QString& netName : allNets) {
        QList<PCBItem*> targets;
        if (netPads.contains(netName)) {
            for (auto* p : netPads[netName]) targets.append(p);
        }
        if (netVias.contains(netName)) {
            for (auto* v : netVias[netName]) targets.append(v);
        }

        if (targets.size() < 2) continue;
        calculateMST(netName, targets);
    }
}

void PCBRatsnestManager::updateNet(const QString& netName) {
    if (!m_scene || netName.isEmpty() || netName == "No Net") return;

    // Remove old lines for this net
    if (m_netItems.contains(netName)) {
        for (auto* item : m_netItems[netName]) {
            m_scene->removeItem(item);
            delete item;
        }
        m_netItems.remove(netName);
    }

    // Find all pads/vias for this net
    QList<PCBItem*> targets;
    for (auto* item : m_scene->items()) {
        if (PCBItem* pcbItem = dynamic_cast<PCBItem*>(item)) {
            if (pcbItem->netName() == netName && 
               (pcbItem->itemType() == PCBItem::PadType || pcbItem->itemType() == PCBItem::ViaType)) {
                targets.append(pcbItem);
            }
        }
    }

    if (targets.size() > 1) {
        calculateMST(netName, targets);
    }
}

void PCBRatsnestManager::calculateMST(const QString& netName, const QList<PCBItem*>& targets) {
    if (targets.isEmpty()) return;

    // Build endpoint graph from already-routed traces on this net.
    QHash<QString, int> nodeIndex;
    QVector<QString> nodes;
    auto ensureNode = [&](const QString& key) -> int {
        if (nodeIndex.contains(key)) return nodeIndex.value(key);
        const int idx = nodes.size();
        nodeIndex.insert(key, idx);
        nodes.append(key);
        return idx;
    };

    QList<TraceItem*> netTraces;
    if (m_scene) {
        for (QGraphicsItem* item : m_scene->items()) {
            if (TraceItem* trace = dynamic_cast<TraceItem*>(item)) {
                if (trace->netName() == netName) {
                    netTraces.append(trace);
                    const QString ks = pointKey(trace->mapToScene(trace->startPoint()));
                    const QString ke = pointKey(trace->mapToScene(trace->endPoint()));
                    ensureNode(ks);
                    ensureNode(ke);
                }
            }
        }
    }

    QList<CopperPourItem*> netPours;
    if (m_scene) {
        for (QGraphicsItem* item : m_scene->items()) {
            if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
                if (pour->filled() && pour->netName() == netName) {
                    netPours.append(pour);
                }
            }
        }
    }

    // Build unified node indices: [0..targets-1] targets, [targets..targets+traces-1] traces, [..+pours-1] pours
    const int nT = targets.size();
    const int nTr = netTraces.size();
    const int nP = netPours.size();
    DisjointSet dsu(nT + nTr + nP);

    auto pointToSegDist = [](const QPointF& p, const QPointF& a, const QPointF& b) -> double {
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double lenSq = dx * dx + dy * dy;
        if (lenSq < 1e-12) return QLineF(p, a).length();
        const double t = qBound(0.0, ((p.x() - a.x()) * dx + (p.y() - a.y()) * dy) / lenSq, 1.0);
        return QLineF(p, QPointF(a.x() + t * dx, a.y() + t * dy)).length();
    };

    auto segToSegDist = [&](QPointF a1, QPointF a2, QPointF b1, QPointF b2) {
        auto cross = [](QPointF u, QPointF v) { return u.x() * v.y() - u.y() * v.x(); };
        const QPointF r = a2 - a1;
        const QPointF s = b2 - b1;
        const double denom = cross(r, s);
        if (std::abs(denom) > 1e-9) {
            const double t = cross(b1 - a1, s) / denom;
            const double u = cross(b1 - a1, r) / denom;
            if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0) {
                return 0.0;
            }
        }
        return std::min({pointToSegDist(a1, b1, b2),
                         pointToSegDist(a2, b1, b2),
                         pointToSegDist(b1, a1, a2),
                         pointToSegDist(b2, a1, a2)});
    };

    QVector<QPointF> trA(nTr), trB(nTr);
    for (int i = 0; i < nTr; ++i) {
        trA[i] = netTraces[i]->mapToScene(netTraces[i]->startPoint());
        trB[i] = netTraces[i]->mapToScene(netTraces[i]->endPoint());
    }

    const double tol = 0.05;
    // Target - Target (Pad/Via overlapping on shared layer)
    for (int i = 0; i < nT; ++i) {
        auto* p1 = dynamic_cast<PadItem*>(targets[i]);
        auto* v1 = dynamic_cast<ViaItem*>(targets[i]);
        const double r1 = p1 ? std::max(p1->size().width(), p1->size().height()) * 0.5
                             : (v1 ? v1->diameter() * 0.5 : 0.0);
        const QPointF pos1 = targets[i]->scenePos();
        for (int j = i + 1; j < nT; ++j) {
            auto* p2 = dynamic_cast<PadItem*>(targets[j]);
            auto* v2 = dynamic_cast<ViaItem*>(targets[j]);
            bool sharedLayer = false;
            if (p1 && p2) {
                sharedLayer = (p1->layer() == p2->layer()) || (p1->drillSize() > 0.001) || (p2->drillSize() > 0.001);
            } else if (p1 && v2) {
                sharedLayer = (p1->drillSize() > 0.001) || v2->spansLayer(p1->layer());
            } else if (v1 && p2) {
                sharedLayer = (p2->drillSize() > 0.001) || v1->spansLayer(p2->layer());
            } else if (v1 && v2) {
                sharedLayer = v1->spansLayer(v2->startLayer()) || v1->spansLayer(v2->endLayer()) ||
                              v2->spansLayer(v1->startLayer()) || v2->spansLayer(v1->endLayer());
            }
            if (!sharedLayer) continue;
            const double r2 = p2 ? std::max(p2->size().width(), p2->size().height()) * 0.5
                                 : (v2 ? v2->diameter() * 0.5 : 0.0);
            if (QLineF(pos1, targets[j]->scenePos()).length() <= r1 + r2 + tol) {
                dsu.unite(i, j);
            }
        }
    }

    // Trace - Trace (same layer, shared endpoint, touching, or X-crossing)
    for (int i = 0; i < nTr; ++i) {
        for (int j = i + 1; j < nTr; ++j) {
            if (netTraces[i]->layer() != netTraces[j]->layer()) continue;
            const double thr = (netTraces[i]->width() + netTraces[j]->width()) * 0.5 + tol;
            if (segToSegDist(trA[i], trB[i], trA[j], trB[j]) <= thr) {
                dsu.unite(nT + i, nT + j);
            }
        }
    }

    // Target (Pad/Via) - Trace (layer-matched, within pad/via radius)
    for (int i = 0; i < nT; ++i) {
        const QPointF tp = targets[i]->scenePos();
        if (auto* pad = dynamic_cast<PadItem*>(targets[i])) {
            const double rad = std::max(pad->size().width(), pad->size().height()) * 0.5;
            for (int j = 0; j < nTr; ++j) {
                if ((pad->layer() == netTraces[j]->layer() || pad->drillSize() > 0.001) &&
                    pointToSegDist(tp, trA[j], trB[j]) <= rad + netTraces[j]->width() * 0.5 + tol) {
                    dsu.unite(i, nT + j);
                }
            }
        } else if (auto* via = dynamic_cast<ViaItem*>(targets[i])) {
            const double rad = via->diameter() * 0.5;
            for (int j = 0; j < nTr; ++j) {
                if (via->spansLayer(netTraces[j]->layer()) &&
                    pointToSegDist(tp, trA[j], trB[j]) <= rad + netTraces[j]->width() * 0.5 + tol) {
                    dsu.unite(i, nT + j);
                }
            }
        }
    }

    // Filled same-net CopperPours unite contained targets & traces on matching layers
    for (int p = 0; p < nP; ++p) {
        CopperPourItem* pour = netPours[p];
        const QPainterPath shape = pour->shape();
        for (int i = 0; i < nT; ++i) {
            bool onLayer = false;
            double hitRad = 0.05;
            if (auto* pad = dynamic_cast<PadItem*>(targets[i])) {
                onLayer = (pad->layer() == pour->layer() || pad->drillSize() > 0.001);
                hitRad = std::max(0.05, std::max(pad->size().width(), pad->size().height()) * 0.5);
            } else if (auto* via = dynamic_cast<ViaItem*>(targets[i])) {
                onLayer = via->spansLayer(pour->layer());
                hitRad = std::max(0.05, via->diameter() * 0.5);
            }
            if (onLayer) {
                const QPointF lp = pour->mapFromScene(targets[i]->scenePos());
                const QRectF hitBox(lp.x() - hitRad, lp.y() - hitRad, hitRad * 2.0, hitRad * 2.0);
                if (shape.contains(lp) || shape.intersects(hitBox)) {
                    dsu.unite(i, nT + nTr + p);
                }
            }
        }
        for (int j = 0; j < nTr; ++j) {
            if (netTraces[j]->layer() == pour->layer() &&
                (shape.contains(pour->mapFromScene(trA[j])) ||
                 shape.contains(pour->mapFromScene(trB[j])) ||
                 shape.contains(pour->mapFromScene((trA[j] + trB[j]) * 0.5)))) {
                dsu.unite(nT + j, nT + nTr + p);
            }
        }
    }

    // Cluster pads/vias by routed connectivity (through traces and pours).
    QHash<int, QList<PCBItem*>> clustersByRoot;
    for (int i = 0; i < targets.size(); ++i) {
        const int root = dsu.find(i);
        clustersByRoot[root].append(targets[i]);
    }

    QList<QList<PCBItem*>> clusters;
    clusters.reserve(clustersByRoot.size());
    for (auto it = clustersByRoot.begin(); it != clustersByRoot.end(); ++it) {
        clusters.append(it.value());
    }

    // Already fully connected: no airwires needed.
    if (clusters.size() < 2) return;

    // Build MST across disconnected clusters only.
    const int cN = clusters.size();
    QVector<double> minDist(cN, std::numeric_limits<double>::max());
    QVector<int> parent(cN, -1);
    QVector<QPointF> edgeP1(cN), edgeP2(cN);
    QVector<bool> visited(cN, false);
    minDist[0] = 0.0;

    for (int i = 0; i < cN; ++i) {
        int u = -1;
        for (int j = 0; j < cN; ++j) {
            if (!visited[j] && (u == -1 || minDist[j] < minDist[u])) u = j;
        }
        if (u < 0 || minDist[u] == std::numeric_limits<double>::max()) break;
        visited[u] = true;

        if (parent[u] != -1) {
            RatsnestItem* item = new RatsnestItem(edgeP1[u], edgeP2[u]);
            item->setNetName(netName);
            item->setVisible(m_visible);
            m_scene->addItem(item);
            m_netItems[netName].append(item);
        }

        for (int v = 0; v < cN; ++v) {
            if (visited[v] || u == v) continue;

            double best = std::numeric_limits<double>::max();
            QPointF bestA, bestB;
            for (PCBItem* a : clusters[u]) {
                for (PCBItem* b : clusters[v]) {
                    const QPointF pa = a->scenePos();
                    const QPointF pb = b->scenePos();
                    const double d = QLineF(pa, pb).length();
                    if (d < best) {
                        best = d;
                        bestA = pa;
                        bestB = pb;
                    }
                }
            }

            if (best < minDist[v]) {
                minDist[v] = best;
                parent[v] = u;
                edgeP1[v] = bestA;
                edgeP2[v] = bestB;
            }
        }
    }
}
