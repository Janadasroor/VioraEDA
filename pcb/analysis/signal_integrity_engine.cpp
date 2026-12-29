/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "signal_integrity_engine.h"
#include "../items/trace_item.h"
#include <QGraphicsScene>
#include <cmath>
#include <algorithm>

namespace Flux {
namespace Analysis {

double SignalIntegrityEngine::calculateCharacteristicImpedance(double width, double h, double er, double t) {
    if (!std::isfinite(width) || !std::isfinite(h) || !std::isfinite(er) || !std::isfinite(t)) return 0.0;
    if (h <= 0.0 || width <= 0.0 || er < 1.0) return 0.0;

    // Effective trace width correction for finite copper thickness t (guarded against t >= 2h)
    double w_eff = width;
    if (t > 0.0 && t < h) {
        const double deltaW = (t / M_PI) * (1.0 + std::log(2.0 * h / t));
        if (std::isfinite(deltaW) && deltaW > 0.0) {
            w_eff = width + deltaW;
        }
    }

    const double u = w_eff / h;
    if (!std::isfinite(u) || u <= 0.0) return 0.0;

    // Hammerstad-Jensen effective dielectric constant
    double e_eff = (er + 1.0) / 2.0 + ((er - 1.0) / 2.0) * std::pow(1.0 + 12.0 / u, -0.5);
    if (u < 1.0) {
        e_eff += ((er - 1.0) / 2.0) * 0.04 * std::pow(1.0 - u, 2.0);
    }
    if (!std::isfinite(e_eff) || e_eff < 1.0) e_eff = 1.0;

    // Hammerstad-Jensen / Wheeler microstrip impedance:
    // narrow regime (w_eff/h <= 1) vs wide regime (w_eff/h > 1)
    double z0 = 0.0;
    if (u <= 1.0) {
        z0 = (60.0 / std::sqrt(e_eff)) * std::log(8.0 / u + 0.25 * u);
    } else {
        const double denom = u + 1.393 + 0.667 * std::log(u + 1.444);
        z0 = (denom > 0.0) ? ((120.0 * M_PI) / (std::sqrt(e_eff) * denom)) : 0.0;
    }

    return (std::isfinite(z0) && z0 > 0.0) ? z0 : 0.0;
}

double SignalIntegrityEngine::calculateStriplineImpedance(double width, double b, double er, double t) {
    if (!std::isfinite(width) || !std::isfinite(b) || !std::isfinite(er) || !std::isfinite(t)) return 0.0;
    if (width <= 0.0 || b <= 0.0 || er < 1.0) return 0.0;
    if (t < 0.0) t = 0.0;
    if (b <= t + 1e-6) return 0.0;

    const double u = width / (b - t);
    double z0 = 0.0;
    if (u < 0.35) {
        const double arg = (4.0 * b) / (0.67 * M_PI * (0.8 * width + t));
        if (arg > 1.0) {
            z0 = (60.0 / std::sqrt(er)) * std::log(arg);
        }
    }
    if (z0 <= 0.0 || !std::isfinite(z0)) {
        // Cohn wide-stripline formula (monotonically decreasing for all w / (b - t))
        const double denom = u + (2.0 * std::log(2.0) / M_PI);
        z0 = (denom > 0.0) ? ((30.0 * M_PI) / (std::sqrt(er) * denom)) : 0.0;
    }
    return (std::isfinite(z0) && z0 > 0.0) ? z0 : 0.0;
}

double SignalIntegrityEngine::estimateCrosstalk(double s, double w, double h, double length) {
    Q_UNUSED(w);
    Q_UNUSED(length);
    if (!std::isfinite(s) || !std::isfinite(h) || s <= 0.0 || h <= 0.0) return 1.0;

    // --- Empirical Crosstalk Coefficient (NEXT/FEXT approximation) ---
    // K = 1 / (1 + (s/h)^2)
    double ratio = s / h;
    double couplingCoeff = 1.0 / (1.0 + ratio * ratio);
    return std::isfinite(couplingCoeff) ? std::clamp(couplingCoeff, 0.0, 1.0) : 0.0;
}

SignalIntegrityEngine::SIRadarResults SignalIntegrityEngine::analyzeLive(QGraphicsScene* scene, const QPointF& pos, double width, int layerId, const PCBLayerManager::BoardStackup& stackup, const QString& currentNet) {
    SIRadarResults results;
    results.characteristicImpedance = 0.0;
    results.propagationDelay = 0.0;
    results.crosstalkCoupling = 0.0;
    if (!std::isfinite(width) || width <= 0.0) {
        results.valid = false;
        return results;
    }

    auto isDielectricLayer = [](const QString& type) {
        return type.compare("Dielectric", Qt::CaseInsensitive) == 0 ||
               type.compare("Prepreg", Qt::CaseInsensitive) == 0 ||
               type.compare("Core", Qt::CaseInsensitive) == 0;
    };

    // 1. Identify physical parameters for this layer (microstrip vs inner stripline)
    double h = 0.2;   // Default 0.2mm dielectric
    double er = 4.2;  // Default FR4
    double t = 0.035; // Default 1oz copper
    bool isStripline = false;
    double striplineB = 0.0;

    for (int i = 0; i < stackup.stack.size(); ++i) {
        if (stackup.stack[i].layerId == layerId) {
            if (stackup.stack[i].thickness > 0.0 && std::isfinite(stackup.stack[i].thickness)) {
                t = stackup.stack[i].thickness;
            }
            bool hasAbove = false, hasBelow = false;
            double hAbove = 0.0, erAbove = 4.2;
            double hBelow = 0.0, erBelow = 4.2;

            for (int j = i - 1; j >= 0; --j) {
                if (isDielectricLayer(stackup.stack[j].type) && stackup.stack[j].thickness > 0.0) {
                    hAbove = stackup.stack[j].thickness;
                    erAbove = (stackup.stack[j].dielectricConstant >= 1.0) ? stackup.stack[j].dielectricConstant : 4.2;
                    hasAbove = true;
                    break;
                }
            }
            for (int j = i + 1; j < stackup.stack.size(); ++j) {
                if (isDielectricLayer(stackup.stack[j].type) && stackup.stack[j].thickness > 0.0) {
                    hBelow = stackup.stack[j].thickness;
                    erBelow = (stackup.stack[j].dielectricConstant >= 1.0) ? stackup.stack[j].dielectricConstant : 4.2;
                    hasBelow = true;
                    break;
                }
            }

            if (hasAbove && hasBelow) {
                // Inner copper layer sandwiched between two dielectrics -> stripline
                isStripline = true;
                striplineB = hAbove + hBelow + t;
                h = std::min(hAbove, hBelow);
                er = 0.5 * (erAbove + erBelow);
            } else if (hasBelow) {
                // Top outer copper layer -> surface microstrip
                h = hBelow;
                er = erBelow;
            } else if (hasAbove) {
                // Bottom outer copper layer -> surface microstrip referencing dielectric above
                h = hAbove;
                er = erAbove;
            }
            break;
        }
    }

    // 2. Calculate Z0 and Propagation Delay
    if (isStripline) {
        results.characteristicImpedance = calculateStriplineImpedance(width, striplineB, er, t);
        results.propagationDelay = (1000.0 / 299.79) * std::sqrt(er); // ps/mm
    } else {
        results.characteristicImpedance = calculateCharacteristicImpedance(width, h, er, t);
        const double u = width / h;
        double e_eff = (er + 1.0) / 2.0 + ((er - 1.0) / 2.0) * std::pow(1.0 + 12.0 / u, -0.5);
        if (!std::isfinite(e_eff) || e_eff < 1.0) e_eff = 1.0;
        results.propagationDelay = (1000.0 / 299.79) * std::sqrt(e_eff); // ps/mm
    }
    
    // 3. Crosstalk Radar (Nearest Neighbor search)
    if (scene) {
        double searchRadius = 2.0; // mm
        QList<QGraphicsItem*> near = scene->items(QRectF(pos.x() - searchRadius, pos.y() - searchRadius, searchRadius*2, searchRadius*2));
        
        double minSep = 1e9;
        QString victimNet;
        
        for (auto* item : near) {
            if (TraceItem* trace = dynamic_cast<TraceItem*>(item)) {
                if (trace->layer() != layerId || trace->netName() == currentNet || trace->netName() == "No Net") continue;
                
                // Simple distance from point to line segment
                QLineF line(trace->mapToScene(trace->startPoint()), trace->mapToScene(trace->endPoint()));
                
                // Calculate distance from pos to line
                // ... (using standard point-to-line-segment distance)
                double dist = 1e9;
                double l2 = std::pow(line.dx(), 2) + std::pow(line.dy(), 2);
                if (l2 == 0) dist = QLineF(pos, line.p1()).length();
                else {
                    double t_proj = ((pos.x() - line.x1()) * line.dx() + (pos.y() - line.y1()) * line.dy()) / l2;
                    t_proj = std::max(0.0, std::min(1.0, t_proj));
                    dist = QLineF(pos, QPointF(line.x1() + t_proj * line.dx(), line.y1() + t_proj * line.dy())).length();
                }

                // Edge-to-edge separation
                double sep = dist - (width / 2.0) - (trace->width() / 2.0);
                if (sep < minSep) {
                    minSep = sep;
                    victimNet = trace->netName();
                }
            }
        }
        
        if (minSep < searchRadius) {
            results.crosstalkCoupling = estimateCrosstalk(std::max(0.01, minSep), width, h, 10.0);
            results.nearestVictimNet = victimNet;
        }
    }

    results.valid = true;
    return results;
}

} // namespace Analysis
} // namespace Flux
