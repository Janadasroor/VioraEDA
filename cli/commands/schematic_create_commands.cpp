/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_create_commands.h"
#include "common.h"
#include "../command_registry.h"

#include "flux/schematic/io/schematic_file_io.h"
#include "flux/schematic/factories/schematic_item_registry.h"
#include "flux/schematic/items/wire_item.h"
#include "flux/schematic/analysis/schematic_annotator.h"
#include "flux/schematic/analysis/schematic_erc.h"
#include "schematic/items/schematic_item.h"
#include "schematic/items/net_label_item.h"
#include "schematic/items/power_item.h"
#include "schematic/items/schematic_text_item.h"
#include "schematic/items/schematic_spice_directive_item.h"
#include "schematic/analysis/spice_netlist_generator.h"
#include "schematic/analysis/wire_router.h"
#include "schematic/io/netlist_generator.h"

#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <optional>
#include <sstream>

namespace {

constexpr double kGridPitch = 20.0;
constexpr double kPi = 3.14159265358979323846;

struct LoadedSchematic {
    QString pageSize = "A4";
    TitleBlockData titleBlock;
    QString script;
    QMap<QString, QList<QString>> busAliases;
    QSet<QString> ercExclusions;
    QJsonObject simulationSetup;
    bool hasSimSetup = false;
};

bool loadSchematicFull(QGraphicsScene* scene, const QString& path, LoadedSchematic& meta) {
    QJsonObject simSetup;
    if (!SchematicFileIO::loadSchematic(scene, path, meta.pageSize, meta.titleBlock,
                                        &meta.script, &meta.busAliases, &meta.ercExclusions, &simSetup)) {
        return false;
    }
    meta.simulationSetup = simSetup;
    meta.hasSimSetup = !simSetup.isEmpty();
    return true;
}

bool saveSchematicFull(QGraphicsScene* scene, const QString& path, const LoadedSchematic& meta) {
    QFileInfo fi(path);
    if (!fi.dir().exists()) {
        fi.dir().mkpath(".");
    }
    return SchematicFileIO::saveSchematic(
        scene, path,
        meta.pageSize.isEmpty() ? QString("A4") : meta.pageSize,
        meta.script, meta.titleBlock, meta.busAliases, meta.ercExclusions,
        meta.hasSimSetup ? &meta.simulationSetup : nullptr);
}

QPointF snapToGrid(const QPointF& p, double pitch = kGridPitch) {
    return QPointF(std::round(p.x() / pitch) * pitch,
                   std::round(p.y() / pitch) * pitch);
}

bool parsePoint2D(const QString& spec, QPointF& out) {
    const QStringList parts = spec.split(',', Qt::SkipEmptyParts);
    if (parts.size() != 2) return false;
    bool okX = false, okY = false;
    const double x = parts[0].trimmed().toDouble(&okX);
    const double y = parts[1].trimmed().toDouble(&okY);
    if (!okX || !okY) return false;
    out = QPointF(x, y);
    return true;
}

// Parse engineering value strings like "10k", "100nF", "3.3", "10mA", "2.2Meg", "4.7uH".
bool parseEngValue(const QString& raw, double& out) {
    QString s = raw.trimmed();
    if (s.isEmpty()) return false;
    static const QRegularExpression re(
        R"(^([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?)\s*(meg|[a-zA-Zµμ]*)$)",
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(s);
    if (!m.hasMatch()) return false;
    bool ok = false;
    const double num = m.captured(1).toDouble(&ok);
    if (!ok) return false;
    const QString suffix = m.captured(2);
    double mult = 1.0;
    if (suffix.startsWith("meg", Qt::CaseInsensitive)) {
        mult = 1e6;
    } else if (!suffix.isEmpty()) {
        const QChar c = suffix[0];
        if (c == 'T') mult = 1e12;
        else if (c == 'G') mult = 1e9;
        else if (c == 'M') mult = 1e6;
        else if (c == 'k' || c == 'K') mult = 1e3;
        else if (c == 'm') mult = 1e-3;
        else if (c == 'u' || c == 'U' || c == QChar(0x00B5) || c == QChar(0x03BC)) mult = 1e-6;
        else if (c == 'n' || c == 'N') mult = 1e-9;
        else if (c == 'p' || c == 'P') mult = 1e-12;
        else if (c == 'f' || c == 'F') mult = 1e-15;
    }
    out = num * mult;
    return true;
}

QString formatEngValue(double val, const QString& unit = QString()) {
    const double a = std::abs(val);
    struct Scale { double threshold; double div; const char* prefix; };
    static const Scale scales[] = {
        {1e9,   1e9,   "G"},
        {1e6,   1e6,   "Meg"},
        {1e3,   1e3,   "k"},
        {1.0,   1.0,   ""},
        {1e-3,  1e-3,  "m"},
        {1e-6,  1e-6,  "u"},
        {1e-9,  1e-9,  "n"},
        {1e-12, 1e-12, "p"},
        {0.0,   1e-15, "f"},
    };
    if (a == 0.0) return "0" + unit;
    for (const auto& sc : scales) {
        if (a >= sc.threshold) {
            const double scaled = val / sc.div;
            QString numStr = QString::number(scaled, 'g', 4);
            return numStr + QString::fromLatin1(sc.prefix) + unit;
        }
    }
    return QString::number(val, 'g', 4) + unit;
}

// Resolve user-friendly type names / aliases to a registered SchematicItemFactory type.
QString resolveTypeName(const QString& input) {
    auto& factory = SchematicItemFactory::instance();
    if (factory.isTypeRegistered(input)) return input;

    static const QMap<QString, QString> kAliases = {
        {"r", "Resistor"},
        {"res", "Resistor"},
        {"resistor", "Resistor"},
        {"c", "Capacitor"},
        {"cap", "Capacitor"},
        {"capacitor", "Capacitor"},
        {"l", "Inductor"},
        {"ind", "Inductor"},
        {"inductor", "Inductor"},
        {"d", "Diode"},
        {"diode", "Diode"},
        {"led", "LED"},
        {"vdc", "Voltage_Source_DC"},
        {"vsource", "Voltage_Source_DC"},
        {"vsine", "Voltage_Source_Sine"},
        {"vpulse", "Voltage_Source_Pulse"},
        {"vac", "Voltage_Source_AC"},
        {"vpwl", "Voltage_Source_PWL"},
        {"vwav", "Voltage_Source_WaveFile"},
        {"idc", "Current_Source_DC"},
        {"isine", "Current_Source_Sine"},
        {"ipulse", "Current_Source_Pulse"},
        {"gnd", "GND"},
        {"ground", "GND"},
        {"vcc", "VCC"},
        {"vdd", "VDD"},
        {"vss", "VSS"},
        {"5v", "5V"},
        {"3.3v", "3.3V"},
        {"12v", "12V"},
        {"bjt", "Transistor"},
        {"npn", "Transistor"},
        {"pnp", "Transistor_PNP"},
        {"nmos", "Transistor_NMOS"},
        {"pmos", "Transistor_PMOS"},
        {"opamp", "VCVS"},
        {"vcvs", "VCVS"},
        {"avr", "AvrMicrocontroller"},
        {"mcu", "AvrMicrocontroller"},
        {"netlabel", "Net Label"},
        {"label", "Net Label"},
        {"directive", "Spice Directive"},
        {"spice", "Spice Directive"},
        {"text", "Text"},
        {"switch", "Switch"},
        {"button", "PushButton"},
        {"pot", "Potentiometer"},
        {"scope", "Oscilloscope"}
    };

    const QString lower = input.trimmed().toLower();
    if (kAliases.contains(lower) && factory.isTypeRegistered(kAliases.value(lower))) {
        return kAliases.value(lower);
    }

    for (const QString& reg : factory.registeredTypes()) {
        if (reg.compare(input.trimmed(), Qt::CaseInsensitive) == 0) {
            return reg;
        }
    }
    return QString();
}

SchematicItem* findItemByRef(QGraphicsScene* scene, const QString& ref) {
    if (!scene) return nullptr;
    for (QGraphicsItem* gi : scene->items()) {
        if (auto* si = dynamic_cast<SchematicItem*>(gi)) {
            if (si->reference().compare(ref, Qt::CaseInsensitive) == 0) {
                return si;
            }
        }
    }
    return nullptr;
}

QString allocateUniqueReference(QGraphicsScene* scene, const QString& prefix) {
    QSet<QString> used;
    for (QGraphicsItem* gi : scene->items()) {
        if (auto* si = dynamic_cast<SchematicItem*>(gi)) {
            if (!si->reference().isEmpty()) {
                used.insert(si->reference().toUpper());
            }
        }
    }
    const QString base = prefix.isEmpty() ? QString("U") : prefix;
    for (int i = 1; i < 100000; ++i) {
        const QString cand = base + QString::number(i);
        if (!used.contains(cand.toUpper())) {
            return cand;
        }
    }
    return base + "1";
}

QPointF chooseAutoPlacePosition(QGraphicsScene* scene) {
    // Count existing non-wire, non-label components to place neatly on a grid.
    int count = 0;
    for (QGraphicsItem* gi : scene->items()) {
        if (auto* si = dynamic_cast<SchematicItem*>(gi)) {
            const auto t = si->itemType();
            if (t != SchematicItem::WireType && t != SchematicItem::JunctionType &&
                t != SchematicItem::NetLabelType && t != SchematicItem::LabelType) {
                ++count;
            }
        }
    }
    constexpr int cols = 4;
    constexpr double startX = 120.0;
    constexpr double startY = 140.0;
    constexpr double stepX = 160.0;
    constexpr double stepY = 140.0;
    const int col = count % cols;
    const int row = count / cols;
    return snapToGrid(QPointF(startX + col * stepX, startY + row * stepY));
}

struct ResolvedPin {
    SchematicItem* item = nullptr;
    int pinIndex = -1;
    QString pinName;
    QPointF scenePos;
};

// Parse "REF.PIN" (or "REF" for single-pin items like GND/VCC).
std::optional<ResolvedPin> resolvePinEndpoint(QGraphicsScene* scene, const QString& spec, QString* errorOut = nullptr) {
    QString ref = spec.trimmed();
    QString pinSpec;
    const int dot = ref.indexOf('.');
    if (dot >= 0) {
        pinSpec = ref.mid(dot + 1).trimmed();
        ref = ref.left(dot).trimmed();
    }
    SchematicItem* item = findItemByRef(scene, ref);
    if (!item) {
        if (errorOut) *errorOut = QString("Component '%1' not found").arg(ref);
        return std::nullopt;
    }
    const QList<QPointF> cpts = item->connectionPoints();
    if (cpts.isEmpty()) {
        if (errorOut) *errorOut = QString("Component '%1' has no connection pins").arg(ref);
        return std::nullopt;
    }

    int matchedIdx = -1;
    if (pinSpec.isEmpty()) {
        if (cpts.size() == 1) {
            matchedIdx = 0;
        } else {
            if (errorOut) {
                *errorOut = QString("Component '%1' has %2 pins; specify '%1.<pin>'").arg(ref).arg(cpts.size());
            }
            return std::nullopt;
        }
    } else {
        // 1. Exact pin name match
        for (int i = 0; i < cpts.size(); ++i) {
            if (item->pinName(i) == pinSpec) {
                matchedIdx = i;
                break;
            }
        }
        // 2. Case-insensitive pin name match
        if (matchedIdx < 0) {
            for (int i = 0; i < cpts.size(); ++i) {
                if (item->pinName(i).compare(pinSpec, Qt::CaseInsensitive) == 0) {
                    matchedIdx = i;
                    break;
                }
            }
        }
        // 3. 1-based numeric pin index
        if (matchedIdx < 0) {
            bool isNum = false;
            const int idx = pinSpec.toInt(&isNum) - 1;
            if (isNum && idx >= 0 && idx < cpts.size()) {
                matchedIdx = idx;
            }
        }
    }

    if (matchedIdx < 0) {
        QStringList avail;
        for (int i = 0; i < cpts.size(); ++i) {
            const QString pn = item->pinName(i);
            avail << (pn.isEmpty() ? QString::number(i + 1) : QString("%1(%2)").arg(i + 1).arg(pn));
        }
        if (errorOut) {
            *errorOut = QString("Pin '%1' not found on '%2' (available: %3)").arg(pinSpec, ref, avail.join(", "));
        }
        return std::nullopt;
    }

    ResolvedPin rp;
    rp.item = item;
    rp.pinIndex = matchedIdx;
    rp.pinName = item->pinName(matchedIdx);
    if (rp.pinName.isEmpty()) rp.pinName = QString::number(matchedIdx + 1);
    rp.scenePos = item->mapToScene(cpts[matchedIdx]);
    return rp;
}

QJsonArray itemPinsToJson(SchematicItem* item) {
    QJsonArray pins;
    if (!item) return pins;
    const QList<QPointF> cpts = item->connectionPoints();
    for (int i = 0; i < cpts.size(); ++i) {
        const QPointF sp = item->mapToScene(cpts[i]);
        QJsonObject p;
        p["index"] = i + 1;
        p["name"] = item->pinName(i).isEmpty() ? QString::number(i + 1) : item->pinName(i);
        p["x"] = sp.x();
        p["y"] = sp.y();
        pins.append(p);
    }
    return pins;
}

void applyPropertyToItem(SchematicItem* item, const QString& key, const QString& val) {
    const QString k = key.trimmed().toLower();
    if (k == "value" || k == "val") {
        item->setValue(val);
    } else if (k == "ref" || k == "reference") {
        item->setReference(val);
    } else if (k == "footprint" || k == "fp") {
        item->setFootprint(val);
    } else if (k == "model" || k == "spicemodel" || k == "spice_model") {
        item->setSpiceModel(val);
    } else if (k == "manufacturer" || k == "mfr") {
        item->setManufacturer(val);
    } else if (k == "mpn") {
        item->setMpn(val);
    } else if (k == "description" || k == "desc") {
        item->setDescription(val);
    } else if (k == "name") {
        item->setName(val);
    } else if (k == "label") {
        if (auto* nl = dynamic_cast<NetLabelItem*>(item)) {
            nl->setLabel(val);
        } else {
            item->setValue(val);
        }
    } else if (k == "text") {
        item->setValue(val);
    } else {
        item->setParamExpression(key.trimmed(), val);
    }
}

std::optional<PowerItem::PowerType> parsePowerNetType(const QString& netName) {
    const QString up = netName.trimmed().toUpper();
    if (up == "GND" || up == "0" || up == "GROUND") return PowerItem::GND;
    if (up == "VCC") return PowerItem::VCC;
    if (up == "VDD") return PowerItem::VDD;
    if (up == "VSS") return PowerItem::VSS;
    if (up == "VBAT") return PowerItem::VBAT;
    if (up == "3.3V" || up == "+3.3V" || up == "3V3") return PowerItem::THREE_V_THREE;
    if (up == "5V" || up == "+5V") return PowerItem::FIVE_V;
    if (up == "12V" || up == "+12V") return PowerItem::TWELVE_V;
    return std::nullopt;
}

QList<QPointF> routeWirePoints(const QPointF& p1, const QPointF& p2, const QString& style) {
    QList<QPointF> pts;
    pts << p1;
    const QString st = style.trimmed().toLower();
    if (st != "direct" && p1.x() != p2.x() && p1.y() != p2.y()) {
        if (st == "ortho-v") {
            pts << QPointF(p1.x(), p2.y());
        } else {
            pts << QPointF(p2.x(), p1.y());
        }
    }
    pts << p2;
    return pts;
}

QList<QPointF> simplifyOrthogonalPolyline(const QList<QPointF>& raw) {
    QList<QPointF> dedup;
    for (const QPointF& pt : raw) {
        if (dedup.isEmpty() || QLineF(dedup.last(), pt).length() > 1e-3) {
            dedup.append(pt);
        }
    }
    if (dedup.size() <= 2) return dedup;
    QList<QPointF> out;
    out.append(dedup.first());
    for (int i = 1; i + 1 < dedup.size(); ++i) {
        const QPointF& a = out.last();
        const QPointF& b = dedup[i];
        const QPointF& c = dedup[i + 1];
        const bool sameX = std::abs(a.x() - b.x()) < 1e-3 && std::abs(b.x() - c.x()) < 1e-3;
        const bool sameY = std::abs(a.y() - b.y()) < 1e-3 && std::abs(b.y() - c.y()) < 1e-3;
        if (!sameX && !sameY) {
            out.append(b);
        }
    }
    out.append(dedup.last());
    return out;
}

// Return true if any segment of pts passes within keepout px of a pin other than p1/p2.
bool wireCollidesWithForeignPins(QGraphicsScene* scene, const QList<QPointF>& pts,
                                 const QPointF& p1, const QPointF& p2, double keepout = 4.0) {
    if (!scene || pts.size() < 2) return false;
    QList<QPointF> foreignPins;
    for (QGraphicsItem* gi : scene->items()) {
        auto* si = dynamic_cast<SchematicItem*>(gi);
        if (!si) continue;
        const auto t = si->itemType();
        if (t == SchematicItem::WireType || t == SchematicItem::JunctionType ||
            t == SchematicItem::LabelType || t == SchematicItem::NetLabelType) {
            continue;
        }
        for (const QPointF& lp : si->connectionPoints()) {
            const QPointF sp = si->mapToScene(lp);
            if (QLineF(sp, p1).length() <= 2.0 || QLineF(sp, p2).length() <= 2.0) {
                continue;
            }
            foreignPins.append(sp);
        }
    }
    if (foreignPins.isEmpty()) return false;
    for (int i = 0; i + 1 < pts.size(); ++i) {
        const QPointF a = pts[i];
        const QPointF b = pts[i + 1];
        const double dx = b.x() - a.x();
        const double dy = b.y() - a.y();
        const double lenSq = dx * dx + dy * dy;
        for (const QPointF& sp : foreignPins) {
            double tParam = 0.0;
            if (lenSq > 1e-6) {
                tParam = std::clamp(((sp.x() - a.x()) * dx + (sp.y() - a.y()) * dy) / lenSq, 0.0, 1.0);
            }
            const double cx = a.x() + tParam * dx;
            const double cy = a.y() + tParam * dy;
            if (std::hypot(sp.x() - cx, sp.y() - cy) < keepout) {
                return true;
            }
        }
    }
    return false;
}

struct RouteOptions {
    qreal crossingMult = 1.0;
    qreal overlapMult = 1.0;
    qreal congestionMult = 1.0;
    qreal searchMarginScale = 1.0;
    int maxExpandedNodes = 12000;
    qint64 maxTimeMs = 120;
    bool tryBothOrientations = false;
};

qreal polylineManhattanLength(const QList<QPointF>& pts) {
    qreal len = 0.0;
    for (int i = 0; i + 1 < pts.size(); ++i) {
        len += std::abs(pts[i + 1].x() - pts[i].x()) + std::abs(pts[i + 1].y() - pts[i].y());
    }
    return len;
}

// A* obstacle-avoiding orthogonal wire router that avoids component bodies and
// unrelated pins (preventing accidental pin shorts).
QList<QPointF> routeWireSmart(QGraphicsScene* scene, const QPointF& p1, const QPointF& p2,
                              const QString& style = "auto",
                              const QList<WireRouter::WireSegment>& existingWires = {},
                              const QString& currentNet = QString(),
                              const RouteOptions& opts = RouteOptions{}) {
    const QString st = style.trimmed().toLower();
    if (!scene || st == "ortho-h" || st == "ortho-v" || st == "direct") {
        return routeWirePoints(p1, p2, st.isEmpty() ? "ortho-h" : st);
    }

    QList<WireRouter::Obstacle> obstacles;
    for (QGraphicsItem* gi : scene->items()) {
        auto* si = dynamic_cast<SchematicItem*>(gi);
        if (!si) continue;
        const auto t = si->itemType();
        if (t == SchematicItem::WireType || t == SchematicItem::JunctionType ||
            t == SchematicItem::LabelType || t == SchematicItem::NetLabelType) {
            continue;
        }

        // Keep-out around every non-target pin so the wire never shorts a sibling pin.
        for (const QPointF& lp : si->connectionPoints()) {
            const QPointF sp = si->mapToScene(lp);
            if (QLineF(sp, p1).length() <= 2.0 || QLineF(sp, p2).length() <= 2.0) {
                continue;
            }
            WireRouter::Obstacle pinObs;
            pinObs.bounds = QRectF(sp.x() - 7.0, sp.y() - 7.0, 14.0, 14.0);
            pinObs.isBlocking = true;
            obstacles.append(pinObs);
        }

        // Keep-out around non-endpoint component bodies.
        QRectF body = si->mapRectToScene(si->boundingRect()).adjusted(-4.0, -4.0, 4.0, 4.0);
        if (!body.contains(p1) && !body.contains(p2)) {
            WireRouter::Obstacle bodyObs;
            bodyObs.bounds = body;
            bodyObs.isBlocking = true;
            obstacles.append(bodyObs);
        }
    }

    auto bridgeAndValidate = [&](const QList<QPointF>& routed) -> QList<QPointF> {
        if (routed.size() < 2) return {};
        QList<QPointF> full;
        full.append(p1);
        if (QLineF(p1, routed.first()).length() > 1e-3) {
            if (std::abs(p1.x() - routed.first().x()) > 1e-3 && std::abs(p1.y() - routed.first().y()) > 1e-3) {
                full.append(QPointF(routed.first().x(), p1.y()));
            }
        }
        for (const QPointF& pt : routed) {
            full.append(pt);
        }
        if (QLineF(routed.last(), p2).length() > 1e-3) {
            if (std::abs(routed.last().x() - p2.x()) > 1e-3 && std::abs(routed.last().y() - p2.y()) > 1e-3) {
                full.append(QPointF(routed.last().x(), p2.y()));
            }
        }
        full.append(p2);
        const QList<QPointF> simplified = simplifyOrthogonalPolyline(full);
        if (wireCollidesWithForeignPins(scene, simplified, p1, p2)) {
            return {};
        }
        return simplified;
    };

    WireRouter router(scene);
    router.setRoutingWeights(opts.crossingMult, opts.overlapMult, opts.congestionMult,
                             opts.searchMarginScale, opts.maxExpandedNodes, opts.maxTimeMs);
    if (!existingWires.isEmpty()) {
        router.setExistingWires(existingWires, currentNet);
    }

    QList<QPointF> best = bridgeAndValidate(router.routeOrthogonal(p1, p2, obstacles, 10.0, true));
    if (best.size() < 2 || opts.tryBothOrientations) {
        const QList<QPointF> alt = bridgeAndValidate(router.routeOrthogonal(p1, p2, obstacles, 10.0, false));
        if (alt.size() >= 2) {
            if (best.size() < 2) {
                best = alt;
            } else {
                const auto bc = WireRouter::countForeignWireConflicts(best, existingWires, currentNet);
                const auto ac = WireRouter::countForeignWireConflicts(alt, existingWires, currentNet);
                if (ac.total() < bc.total() ||
                    (ac.total() == bc.total() && ac.collinearOverlaps < bc.collinearOverlaps) ||
                    (ac.total() == bc.total() && ac.collinearOverlaps == bc.collinearOverlaps &&
                     polylineManhattanLength(alt) + 1.0 < polylineManhattanLength(best))) {
                    best = alt;
                }
            }
        }
    }
    if (best.size() >= 2) {
        return best;
    }

    const QList<QPointF> oh = routeWirePoints(p1, p2, "ortho-h");
    if (!wireCollidesWithForeignPins(scene, oh, p1, p2)) return oh;
    const QList<QPointF> ov = routeWirePoints(p1, p2, "ortho-v");
    if (!wireCollidesWithForeignPins(scene, ov, p1, p2)) return ov;
    return {};
}

// Attach a PowerItem or NetLabelItem to pinPos (plus optional offset) and ensure
// exact electrical connectivity with a stub wire if the item snaps to grid.
QPointF attachPinNetItem(QGraphicsScene* scene, const QPointF& pinPos, const QString& netName,
                         bool usePower, PowerItem::PowerType powerType,
                         NetLabelItem::LabelScope scope = NetLabelItem::Local,
                         const QPointF& offset = QPointF(0, 0)) {
    const QPointF targetPos = pinPos + offset;
    SchematicItem* placed = nullptr;
    if (usePower) {
        auto* pwr = new PowerItem(targetPos, powerType);
        const auto pwrPins = pwr->connectionPoints();
        if (!pwrPins.isEmpty()) {
            pwr->setPos(targetPos - pwrPins.first());
        }
        pwr->setReference(allocateUniqueReference(scene, "#PWR"));
        scene->addItem(pwr);
        placed = pwr;
    } else {
        auto* lbl = new NetLabelItem(targetPos, netName, nullptr, scope);
        scene->addItem(lbl);
        placed = lbl;
    }

    QPointF actualPin = placed->pos();
    const auto cpts = placed->connectionPoints();
    if (!cpts.isEmpty()) {
        actualPin = placed->mapToScene(cpts.first());
    }
    if (QLineF(pinPos, actualPin).length() > 1e-3) {
        const QList<QPointF> stubPts = routeWirePoints(pinPos, actualPin, "ortho-h");
        auto* stub = new WireItem(stubPts.first(), stubPts.last());
        stub->setPoints(stubPts);
        scene->addItem(stub);
    }
    return actualPin;
}

bool renderSceneToPng(QGraphicsScene* scene, const QString& outPath, qreal scale = 4.0, bool transparent = false,
                      int* widthOut = nullptr, int* heightOut = nullptr) {
    QRectF rect = scene->itemsBoundingRect();
    if (rect.isEmpty()) rect = QRectF(-50, -50, 100, 100);
    rect.adjust(-20, -20, 20, 20);
    const qreal clampedScale = qMax(0.1, scale);
    QImage image(rect.size().toSize() * clampedScale, QImage::Format_ARGB32);
    image.fill(transparent ? Qt::transparent : QColor(20, 20, 25));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    scene->render(&painter, QRectF(), rect);
    painter.end();

    QFileInfo fi(outPath);
    if (!fi.dir().exists()) fi.dir().mkpath(".");
    if (!image.save(outPath)) return false;
    if (widthOut) *widthOut = image.width();
    if (heightOut) *heightOut = image.height();
    return true;
}

// Signal-flow auto-layout: assigns left-to-right column positions and smart
// orientations (vertical shunt for 2-pin passives tied to GND) based on connectivity.
struct AutoPlacement {
    QPointF pos;
    double rot = 0.0;
};

QMap<QString, AutoPlacement> computeSignalFlowLayout(const QJsonObject& spec) {
    QMap<QString, AutoPlacement> result;
    const QJsonArray comps = spec.value("components").toArray();
    if (comps.isEmpty()) return result;

    QStringList refs;
    QMap<QString, QString> refTypes;
    for (const QJsonValue& cv : comps) {
        const QJsonObject c = cv.toObject();
        const QString ref = c.value("ref").toString().trimmed();
        if (ref.isEmpty()) continue;
        refs.append(ref);
        refTypes[ref] = resolveTypeName(c.value("type").toString());
    }

    QMap<QString, QSet<QString>> adj;
    QSet<QString> groundedRefs;
    auto refOf = [](const QString& pinSpec) {
        const int dot = pinSpec.indexOf('.');
        return (dot >= 0 ? pinSpec.left(dot) : pinSpec).trimmed();
    };

    for (const QJsonValue& wv : spec.value("wires").toArray()) {
        QString a, b;
        if (wv.isArray() && wv.toArray().size() >= 2) {
            a = refOf(wv.toArray()[0].toString());
            b = refOf(wv.toArray()[1].toString());
        } else if (wv.isObject()) {
            a = refOf(wv.toObject().value("from").toString());
            b = refOf(wv.toObject().value("to").toString());
        }
        if (!a.isEmpty() && !b.isEmpty() && a != b) {
            adj[a].insert(b);
            adj[b].insert(a);
        }
    }

    const QJsonObject nets = spec.value("nets").toObject();
    for (auto it = nets.begin(); it != nets.end(); ++it) {
        const QString netName = it.key().trimmed();
        const bool isGnd = (netName.compare("GND", Qt::CaseInsensitive) == 0 || netName == "0");
        const bool isPwr = parsePowerNetType(netName).has_value();
        QStringList netRefs;
        for (const QJsonValue& pv : it.value().toArray()) {
            const QString r = refOf(pv.toString());
            if (!r.isEmpty()) {
                netRefs.append(r);
                if (isGnd) groundedRefs.insert(r);
            }
        }
        if (!isPwr) {
            for (int i = 0; i < netRefs.size(); ++i) {
                for (int j = i + 1; j < netRefs.size(); ++j) {
                    if (netRefs[i] != netRefs[j]) {
                        adj[netRefs[i]].insert(netRefs[j]);
                        adj[netRefs[j]].insert(netRefs[i]);
                    }
                }
            }
        }
    }

    // Seed BFS with independent sources in column 0.
    QMap<QString, int> colOf;
    QList<QString> queue;
    for (const QString& r : refs) {
        const QString t = refTypes.value(r);
        if (t.startsWith("Voltage_Source") || t.startsWith("Current_Source") ||
            t == "voltage" || t == "current" || t == "Signal Generator") {
            colOf[r] = 0;
            queue.append(r);
        }
    }
    if (queue.isEmpty() && !refs.isEmpty()) {
        colOf[refs.first()] = 0;
        queue.append(refs.first());
    }

    int head = 0;
    while (head < queue.size()) {
        const QString cur = queue[head++];
        const int nextCol = colOf[cur] + 1;
        for (const QString& nb : adj.value(cur)) {
            if (!colOf.contains(nb)) {
                colOf[nb] = nextCol;
                queue.append(nb);
            }
        }
    }

    int maxCol = 0;
    for (int c : colOf.values()) maxCol = std::max(maxCol, c);
    for (const QString& r : refs) {
        if (!colOf.contains(r)) {
            colOf[r] = ++maxCol;
        }
    }

    QMap<int, QStringList> columns;
    for (const QString& r : refs) {
        columns[colOf[r]].append(r);
    }

    // --- Stage 1A: Sugiyama barycenter crossing reduction (4 forward/backward sweeps) ---
    const QList<int> colKeys = columns.keys();
    auto rowIndexMap = [&]() {
        QMap<QString, int> idx;
        for (int ck : colKeys) {
            const QStringList& list = columns[ck];
            for (int i = 0; i < list.size(); ++i) idx[list[i]] = i;
        }
        return idx;
    };

    auto sortColumnByBarycenter = [&](int ck, int neighborCol, const QMap<QString, int>& posIdx) {
        QStringList& list = columns[ck];
        if (list.size() <= 1) return;
        QMap<QString, double> bary;
        QMap<QString, int> origIdx;
        for (int i = 0; i < list.size(); ++i) {
            const QString& r = list[i];
            origIdx[r] = i;
            double sum = 0.0;
            int cnt = 0;
            for (const QString& nb : adj.value(r)) {
                if (colOf.value(nb, -1) == neighborCol) {
                    sum += posIdx.value(nb, 0);
                    ++cnt;
                }
            }
            // Fallback to all other-column neighbors when no direct link to neighborCol.
            if (cnt == 0) {
                for (const QString& nb : adj.value(r)) {
                    if (colOf.value(nb, -1) != ck) {
                        sum += posIdx.value(nb, 0);
                        ++cnt;
                    }
                }
            }
            bary[r] = (cnt > 0) ? (sum / cnt) : static_cast<double>(i);
        }
        std::sort(list.begin(), list.end(), [&](const QString& a, const QString& b) {
            const double ba = bary.value(a);
            const double bb = bary.value(b);
            if (std::abs(ba - bb) > 1e-6) return ba < bb;
            if (origIdx.value(a) != origIdx.value(b)) return origIdx.value(a) < origIdx.value(b);
            return a < b;
        });
    };

    constexpr int kBarycenterSweeps = 4;
    for (int sweep = 0; sweep < kBarycenterSweeps; ++sweep) {
        // Forward sweep (left -> right)
        for (int ci = 1; ci < colKeys.size(); ++ci) {
            const auto posIdx = rowIndexMap();
            sortColumnByBarycenter(colKeys[ci], colKeys[ci - 1], posIdx);
        }
        // Backward sweep (right -> left)
        for (int ci = colKeys.size() - 2; ci >= 0; --ci) {
            const auto posIdx = rowIndexMap();
            sortColumnByBarycenter(colKeys[ci], colKeys[ci + 1], posIdx);
        }
    }

    // --- Stage 1B: Measure actual post-rotation bounding rects ---
    QMap<QString, double> rotOf;
    QMap<QString, QSizeF> sizeOf;
    QMap<QString, QJsonObject> compSpecOf;
    for (const QJsonValue& cv : spec.value("components").toArray()) {
        const QJsonObject c = cv.toObject();
        const QString r = c.value("ref").toString().trimmed();
        if (!r.isEmpty()) compSpecOf[r] = c;
    }

    auto& factory = SchematicItemFactory::instance();
    for (const QString& r : refs) {
        const QString t = refTypes.value(r);
        const bool isTwoPinPassive = (t == "Resistor" || t == "Capacitor" ||
                                      t == "Inductor" || t == "Diode" || t == "LED");
        const double rot = (isTwoPinPassive && groundedRefs.contains(r)) ? 90.0 : 0.0;
        rotOf[r] = rot;

        QSizeF sz(80.0, 60.0);
        QJsonObject props = compSpecOf.value(r).value("props").toObject();
        if (compSpecOf.value(r).contains("value") && !props.contains("value")) {
            props["value"] = compSpecOf.value(r).value("value").toString();
        }
        if (SchematicItem* probe = factory.createItem(t, QPointF(0, 0), props)) {
            if (rot != 0.0) probe->setRotation(rot);
            const QRectF br = probe->mapRectToScene(probe->boundingRect());
            // Include extra bottom clearance for grounded passives (GND symbol)
            const double extraH = groundedRefs.contains(r) ? 30.0 : 0.0;
            sz = QSizeF(std::max(60.0, br.width()), std::max(50.0, br.height() + extraH));
            delete probe;
        }
        sizeOf[r] = sz;
    }

    // --- Stage 1C: Dynamic column widths (with fanout-aware routing channels) & row heights ---
    auto snap10 = [](double v) { return std::ceil(v / 10.0) * 10.0; };
    constexpr double kStartX = 120.0;
    constexpr double kCenterY = 260.0;
    constexpr double kBaseColGap = 70.0;
    constexpr double kRowGap = 50.0;

    QMap<int, double> colMaxW;
    QMap<int, int> interColEdges; // edges exiting colKeys[ci] toward right
    for (int ci = 0; ci < colKeys.size(); ++ci) {
        const int ck = colKeys[ci];
        double maxW = 60.0;
        for (const QString& r : columns[ck]) {
            maxW = std::max(maxW, sizeOf.value(r).width());
        }
        colMaxW[ck] = maxW;

        int edges = 0;
        if (ci + 1 < colKeys.size()) {
            for (const QString& r : columns[ck]) {
                for (const QString& nb : adj.value(r)) {
                    if (colOf.value(nb, ck) > ck) ++edges;
                }
            }
        }
        interColEdges[ck] = edges;
    }

    double curX = kStartX;
    for (int ci = 0; ci < colKeys.size(); ++ci) {
        const int ck = colKeys[ci];
        const QStringList& colRefs = columns[ck];
        const double colCenterX = snap10(curX + colMaxW[ck] * 0.5);

        double totalH = 0.0;
        for (int row = 0; row < colRefs.size(); ++row) {
            totalH += sizeOf.value(colRefs[row]).height();
            if (row + 1 < colRefs.size()) totalH += kRowGap;
        }

        double curY = kCenterY - totalH * 0.5;
        for (int row = 0; row < colRefs.size(); ++row) {
            const QString& r = colRefs[row];
            const double h = sizeOf.value(r).height();
            AutoPlacement ap;
            ap.pos = snapToGrid(QPointF(colCenterX, curY + h * 0.5));
            ap.rot = rotOf.value(r, 0.0);
            result[r] = ap;
            curY += h + kRowGap;
        }

        const double channelGap = std::min(190.0, kBaseColGap + interColEdges.value(ck) * 18.0);
        curX += colMaxW[ck] + snap10(channelGap);
    }
    return result;
}

// Shared declarative builder used by both `schematic-build` and `schematic-template`.
struct BuildReport {
    int componentsAdded = 0;
    int wiresAdded = 0;
    int junctionsAdded = 0;
    int labelsAdded = 0;
    int directivesAdded = 0;
    QJsonArray ercViolations;
    QString renderedPng;
    QString exportedNetlist;
    QString error;
};


// Post-placement & post-routing clearance pass for GND symbols and component ref/value labels.
void resolveLabelAndPowerCollisions(QGraphicsScene* scene) {
    if (!scene) return;

    auto rectOverlapArea = [](const QRectF& a, const QRectF& b) -> qreal {
        const QRectF inter = a.intersected(b);
        return inter.isEmpty() ? 0.0 : (inter.width() * inter.height());
    };

    QList<SchematicItem*> comps;
    QList<PowerItem*> powerItems;
    QList<QRectF> netLabelRects;
    QList<QRectF> wireSegRects;

    for (QGraphicsItem* gi : scene->items()) {
        auto* si = dynamic_cast<SchematicItem*>(gi);
        if (!si || si->isSubItem()) continue;
        const auto t = si->itemType();
        if (t == SchematicItem::WireType) {
            if (auto* w = dynamic_cast<WireItem*>(si)) {
                const QList<QPointF> pts = w->points();
                for (int i = 0; i + 1 < pts.size(); ++i) {
                    QRectF sr = QRectF(pts[i], pts[i + 1]).normalized();
                    sr.adjust(-2.0, -2.0, 2.0, 2.0);
                    wireSegRects.append(sr);
                }
            }
        } else if (t == SchematicItem::NetLabelType) {
            QRectF nr = si->mapRectToScene(si->boundingRect());
            if (!nr.isEmpty()) netLabelRects.append(nr.adjusted(-1.0, -1.0, 1.0, 1.0));
        } else if (t == SchematicItem::PowerType) {
            if (auto* pwr = dynamic_cast<PowerItem*>(si)) {
                powerItems.append(pwr);
            }
        } else if (t != SchematicItem::JunctionType && t != SchematicItem::LabelType &&
                   t != SchematicItem::SpiceDirectiveType) {
            comps.append(si);
        }
    }

    // Collect component body rects (for GND and label collision checks).
    QVector<QRectF> compBodyRects;
    compBodyRects.reserve(comps.size());
    for (SchematicItem* c : comps) {
        QRectF r = c->mapRectToScene(c->boundingRect());
        compBodyRects.append(r.adjusted(-2.0, -2.0, 2.0, 2.0));
    }

    // Pass A: Nudge any GND symbol overlapping a foreign component body or another power symbol.
    QList<QRectF> placedPowerRects;
    for (PowerItem* pwr : powerItems) {
        QRectF curRect = pwr->mapRectToScene(pwr->boundingRect());
        const auto cpts = pwr->connectionPoints();
        const QPointF origPin = cpts.isEmpty() ? pwr->scenePos() : pwr->mapToScene(cpts.first());

        // Ignore the owning component whose pin directly contacts this power symbol
        // (allow up to 12px so grid-snapped GND stubs from attachPinNetItem still match).
        QSet<int> ownerComps;
        for (int ci = 0; ci < comps.size(); ++ci) {
            for (const QPointF& lp : comps[ci]->connectionPoints()) {
                if (QLineF(comps[ci]->mapToScene(lp), origPin).length() <= 12.0) {
                    ownerComps.insert(ci);
                    break;
                }
            }
        }

        auto scorePowerRect = [&](const QRectF& r) -> qreal {
            qreal s = 0.0;
            for (int ci = 0; ci < comps.size(); ++ci) {
                if (ownerComps.contains(ci)) continue;
                const qreal a = rectOverlapArea(r, compBodyRects[ci]);
                if (a > 0.5) s += 500.0 + a;
            }
            for (const QRectF& pr : placedPowerRects) {
                const qreal a = rectOverlapArea(r, pr);
                if (a > 0.5) s += 600.0 + a;
            }
            return s;
        };

        const bool isOffGridPin = (std::abs(origPin.x() - std::round(origPin.x() / 5.0) * 5.0) > 0.25) ||
                                  (std::abs(origPin.y() - std::round(origPin.y() / 5.0) * 5.0) > 0.25);
        if (pwr->powerType() == PowerItem::GND && !isOffGridPin && scorePowerRect(curRect) > 1.0) {
            static const QList<QPointF> kGndOffsets = {
                {0, 10}, {0, 20}, {0, 30}, {20, 10}, {-20, 10},
                {20, 20}, {-20, 20}, {30, 0}, {-30, 0}, {0, 40}
            };
            qreal bestScore = scorePowerRect(curRect);
            QPointF bestOff(0, 0);
            for (const QPointF& off : kGndOffsets) {
                const QPointF candPin = origPin + off;
                const QList<QPointF> stub = routeWirePoints(origPin, candPin, "ortho-v");
                if (wireCollidesWithForeignPins(scene, stub, origPin, candPin)) continue;
                QRectF candRect = curRect.translated(off);
                qreal s = scorePowerRect(candRect) + (std::abs(off.x()) + std::abs(off.y())) * 0.2;
                if (s + 0.5 < bestScore) {
                    bestScore = s;
                    bestOff = off;
                }
            }
            if (!bestOff.isNull()) {
                const QPointF newPin = origPin + bestOff;
                pwr->setPos(pwr->pos() + bestOff);
                const QList<QPointF> stub = routeWirePoints(origPin, newPin, "ortho-v");
                if (stub.size() >= 2) {
                    auto* wire = new WireItem(stub.first(), stub.last());
                    wire->setPoints(stub);
                    scene->addItem(wire);
                    for (int i = 0; i + 1 < stub.size(); ++i) {
                        QRectF sr = QRectF(stub[i], stub[i + 1]).normalized();
                        sr.adjust(-2.0, -2.0, 2.0, 2.0);
                        wireSegRects.append(sr);
                    }
                }
                curRect = pwr->mapRectToScene(pwr->boundingRect());
            }
        }
        placedPowerRects.append(curRect.adjusted(-2.0, -2.0, 2.0, 2.0));
    }

    // Pass B: Resolve component Reference & Value label overlaps.
    // Process longer labels first (e.g. PULSE(...) sources) so they claim clean open space.
    QList<int> order;
    order.reserve(comps.size());
    for (int i = 0; i < comps.size(); ++i) order.append(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const int la = comps[a]->reference().size() + comps[a]->value().size();
        const int lb = comps[b]->reference().size() + comps[b]->value().size();
        if (la != lb) return la > lb;
        return comps[a]->reference() < comps[b]->reference();
    });

    QList<QRectF> placedLabelRects;
    placedLabelRects.reserve(comps.size() * 2);

    auto placeOneLabel = [&](SchematicItem* comp, SchematicTextItem* lbl, bool isRef) {
        if (!lbl || lbl->text().trimmed().isEmpty()) return;

        const QRectF origScene = lbl->sceneBoundingRect();
        if (origScene.isEmpty()) return;
        const QRectF body = comp->mapRectToScene(comp->boundingRect());
        const qreal w = origScene.width();
        const qreal h = origScene.height();

        auto scoreRect = [&](const QRectF& r) -> qreal {
            qreal s = 0.0;
            // Heavy penalty for overlapping other component labels.
            for (const QRectF& lr : placedLabelRects) {
                const qreal a = rectOverlapArea(r, lr);
                if (a > 0.5) s += 1200.0 + a * 2.0;
            }
            // High penalty for overlapping any component body (including own).
            for (const QRectF& cb : compBodyRects) {
                const qreal a = rectOverlapArea(r, cb);
                if (a > 0.5) s += 500.0 + a;
            }
            // High penalty for overlapping power symbols (GND, VCC, etc.).
            for (const QRectF& pr : placedPowerRects) {
                const qreal a = rectOverlapArea(r, pr);
                if (a > 0.5) s += 500.0 + a;
            }
            // Medium-high penalty for overlapping net labels.
            for (const QRectF& nr : netLabelRects) {
                const qreal a = rectOverlapArea(r, nr);
                if (a > 0.5) s += 350.0 + a;
            }
            // Moderate penalty for crossing wires so labels stay readable.
            for (const QRectF& wr : wireSegRects) {
                const qreal a = rectOverlapArea(r, wr);
                if (a > 0.5) s += 25.0 + a * 0.5;
            }
            const QPointF d = r.topLeft() - origScene.topLeft();
            s += (std::abs(d.x()) + std::abs(d.y())) * 0.08;
            return s;
        };

        const qreal origScore = scoreRect(origScene);
        if (origScore < 1.0) {
            placedLabelRects.append(origScene.adjusted(-2.0, -1.0, 2.0, 1.0));
            return;
        }

        // Candidate top-left positions around the component body in scene coordinates.
        const qreal pad = 4.0;
        QList<QPointF> candidates;
        candidates.append(origScene.topLeft());

        // Centered / left-aligned / right-aligned above and below
        for (qreal extraY : {0.0, 16.0, 32.0, 48.0}) {
            const qreal aboveY = body.top() - h - pad - extraY;
            const qreal belowY = body.bottom() + pad + extraY;
            candidates.append(QPointF(body.center().x() - w * 0.5, aboveY));
            candidates.append(QPointF(body.left(), aboveY));
            candidates.append(QPointF(body.right() - w, aboveY));
            candidates.append(QPointF(body.center().x() - w * 0.5, belowY));
            candidates.append(QPointF(body.left(), belowY));
            candidates.append(QPointF(body.right() - w, belowY));
        }
        // Left and right sides (good for vertical components and short labels)
        for (qreal extraX : {0.0, 16.0}) {
            const qreal leftX = body.left() - w - pad - extraX;
            const qreal rightX = body.right() + pad + extraX;
            candidates.append(QPointF(rightX, body.center().y() - h * 0.5));
            candidates.append(QPointF(rightX, body.top() - 4.0));
            candidates.append(QPointF(rightX, body.bottom() - h + 4.0));
            candidates.append(QPointF(leftX, body.center().y() - h * 0.5));
            candidates.append(QPointF(leftX, body.top() - 4.0));
            candidates.append(QPointF(leftX, body.bottom() - h + 4.0));
        }

        qreal bestScore = origScore;
        QPointF bestTopLeft = origScene.topLeft();
        for (const QPointF& tl : candidates) {
            const QRectF candRect(tl.x(), tl.y(), w, h);
            const qreal s = scoreRect(candRect);
            if (s + 0.25 < bestScore) {
                bestScore = s;
                bestTopLeft = tl;
            }
        }

        const QPointF delta = bestTopLeft - origScene.topLeft();
        if (std::abs(delta.x()) > 0.5 || std::abs(delta.y()) > 0.5) {
            const QPointF newLocal = comp->mapFromScene(lbl->scenePos() + delta);
            if (isRef) {
                comp->setReferenceLabelPos(newLocal);
            } else {
                comp->setValueLabelPos(newLocal);
            }
            lbl->syncUprightTransform();
        }
        placedLabelRects.append(lbl->sceneBoundingRect().adjusted(-2.0, -1.0, 2.0, 1.0));
    };

    for (int idx : order) {
        SchematicItem* c = comps[idx];
        placeOneLabel(c, c->referenceLabelItem(), true);
        placeOneLabel(c, c->valueLabelItem(), false);
    }
}


// Stage 3: Pin-side orientation optimizer for auto-placed components.
// Flips 2-pin passives/diodes (0/180 or 90/270 keeping GND down) strictly when it
// lowers Manhattan pin-to-neighbor distance and backtracking without creating body
// overlaps or unreadable text (transistors/MOSFETs remain unmirrored to preserve
// exact pin coordinates on save/reload).
void optimizePinSideOrientations(QGraphicsScene* scene, const QJsonObject& spec,
                                 const QSet<QString>& explicitTransformRefs) {
    if (!scene) return;

    struct PinRef {
        QString ref;
        QString pin;
    };
    auto parsePinRef = [](const QString& s) -> std::optional<PinRef> {
        const int dot = s.indexOf('.');
        if (dot <= 0) return std::nullopt;
        return PinRef{s.left(dot).trimmed(), s.mid(dot + 1).trimmed()};
    };

    // Map component ref -> list of (pinIndex -> list of neighbor PinRefs)
    QMap<QString, QMap<QString, QList<PinRef>>> pinNeighbors;
    QMap<QString, QSet<QString>> gndPinsOf;

    auto linkPair = [&](const PinRef& a, const PinRef& b) {
        if (a.ref == b.ref) return;
        pinNeighbors[a.ref][a.pin].append(b);
        pinNeighbors[b.ref][b.pin].append(a);
    };

    const QJsonArray wires = spec.value("wires").toArray();
    for (const QJsonValue& wv : wires) {
        QString fromStr, toStr;
        if (wv.isArray() && wv.toArray().size() >= 2) {
            fromStr = wv.toArray()[0].toString();
            toStr = wv.toArray()[1].toString();
        } else if (wv.isObject()) {
            fromStr = wv.toObject().value("from").toString();
            toStr = wv.toObject().value("to").toString();
        }
        auto a = parsePinRef(fromStr);
        auto b = parsePinRef(toStr);
        if (a && b) linkPair(*a, *b);
    }

    const QJsonObject nets = spec.value("nets").toObject();
    for (auto it = nets.begin(); it != nets.end(); ++it) {
        const QString netName = it.key().trimmed();
        const auto powerOpt = parsePowerNetType(netName);
        const bool isGnd = powerOpt.has_value() && *powerOpt == PowerItem::GND;
        const bool isPower = powerOpt.has_value();

        QList<PinRef> members;
        for (const QJsonValue& pv : it.value().toArray()) {
            if (auto pr = parsePinRef(pv.toString())) {
                members.append(*pr);
                if (isGnd) gndPinsOf[pr->ref].insert(pr->pin);
            }
        }
        if (isPower) continue; // Keep signal nets driving orientation
        for (int i = 0; i < members.size(); ++i) {
            for (int j = i + 1; j < members.size(); ++j) {
                linkPair(members[i], members[j]);
            }
        }
    }

    QList<SchematicItem*> comps;
    QMap<QString, SchematicItem*> byRef;
    for (QGraphicsItem* gi : scene->items()) {
        auto* si = dynamic_cast<SchematicItem*>(gi);
        if (!si || si->isSubItem()) continue;
        const auto t = si->itemType();
        if (t == SchematicItem::WireType || t == SchematicItem::JunctionType ||
            t == SchematicItem::LabelType || t == SchematicItem::NetLabelType ||
            t == SchematicItem::PowerType || t == SchematicItem::SpiceDirectiveType) {
            continue;
        }
        comps.append(si);
        if (!si->reference().isEmpty()) {
            byRef[si->reference()] = si;
        }
    }

    auto resolvePinPos = [&](const PinRef& pr) -> std::optional<QPointF> {
        SchematicItem* item = byRef.value(pr.ref, nullptr);
        if (!item) return std::nullopt;
        const auto pts = item->connectionPoints();
        bool ok = false;
        const int idx1 = pr.pin.toInt(&ok);
        if (ok && idx1 >= 1 && idx1 <= pts.size()) {
            return item->mapToScene(pts[idx1 - 1]);
        }
        for (int i = 0; i < pts.size(); ++i) {
            if (item->pinName(i).compare(pr.pin, Qt::CaseInsensitive) == 0) {
                return item->mapToScene(pts[i]);
            }
        }
        return std::nullopt;
    };

    struct TransformCand {
        double rot;
        bool mirrorX;
    };

    auto syncLabels = [](SchematicItem* item) {
        if (auto* rl = item->referenceLabelItem()) rl->syncUprightTransform();
        if (auto* vl = item->valueLabelItem()) vl->syncUprightTransform();
    };

    for (SchematicItem* item : comps) {
        const QString ref = item->reference();
        if (ref.isEmpty() || explicitTransformRefs.contains(ref)) continue;
        if (!pinNeighbors.contains(ref)) continue;

        const QString tname = item->itemTypeName().toLower();
        const int pinCount = item->connectionPoints().size();
        const double origRot = item->rotation();
        const bool origMirrorX = item->isMirroredX();
        const int normRot = ((static_cast<int>(std::round(origRot)) % 360) + 360) % 360;

        // Never rotate or mirror voltage/current sources upside-down.
        if (tname.contains("source") || tname.contains("voltage") ||
            tname.contains("current") || tname.contains("battery") ||
            item->itemType() == SchematicItem::VoltageSourceType ||
            item->itemType() == SchematicItem::CurrentSourceType) {
            continue;
        }

        QList<TransformCand> cands;
        const bool isTransistor = (tname.contains("transistor") || tname.contains("mos") ||
                                   tname.contains("npn") || tname.contains("pnp") || tname.contains("bjt"));
        if (isTransistor) {
            // Keep transistors/MOSFETs unmirrored so pin coordinates stay exact on save/reload.
            continue;
        } else if (pinCount == 2) {
            if (normRot == 0 || normRot == 180) {
                cands.append({0.0, false});
                cands.append({180.0, false});
            } else if (normRot == 90 || normRot == 270) {
                cands.append({90.0, false});
                cands.append({270.0, false});
            }
        }
        if (cands.size() < 2) continue;

        auto hasForeignBodyOverlap = [&](SchematicItem* self) -> bool {
            const QRectF selfRect = self->mapRectToScene(self->boundingRect()).adjusted(-2.0, -2.0, 2.0, 2.0);
            for (SchematicItem* other : comps) {
                if (other == self) continue;
                const QRectF otherRect = other->mapRectToScene(other->boundingRect()).adjusted(-2.0, -2.0, 2.0, 2.0);
                if (selfRect.intersects(otherRect)) return true;
            }
            return false;
        };

        auto scoreCurrentTransform = [&]() -> double {
            const QPointF center = item->mapRectToScene(item->boundingRect()).center();
            const auto pts = item->connectionPoints();
            const QSet<QString>& gndSet = gndPinsOf.value(ref);

            // Never orient a grounded vertical 2-pin passive with its GND pin pointing up.
            if (pinCount == 2 && !gndSet.isEmpty() && (normRot == 90 || normRot == 270)) {
                for (int i = 0; i < pts.size(); ++i) {
                    const QString pnum = QString::number(i + 1);
                    if (gndSet.contains(pnum) || gndSet.contains(item->pinName(i))) {
                        const qreal gndY = item->mapToScene(pts[i]).y();
                        const qreal otherY = item->mapToScene(pts[1 - i]).y();
                        if (gndY + 1.0 < otherY) return 1e12;
                    }
                }
            }

            double cost = 0.0;
            const auto& pmap = pinNeighbors.value(ref);
            for (int i = 0; i < pts.size(); ++i) {
                const QString pnum = QString::number(i + 1);
                const QString pname = item->pinName(i);
                QList<PinRef> nbs = pmap.value(pnum);
                if (nbs.isEmpty() && !pname.isEmpty()) nbs = pmap.value(pname);
                if (nbs.isEmpty()) continue;

                const QPointF pinScene = item->mapToScene(pts[i]);
                double sumX = 0.0, sumY = 0.0;
                int count = 0;
                for (const PinRef& nb : nbs) {
                    if (auto npos = resolvePinPos(nb)) {
                        cost += std::abs(pinScene.x() - npos->x()) + std::abs(pinScene.y() - npos->y());
                        sumX += npos->x();
                        sumY += npos->y();
                        count++;
                    }
                }
                if (count > 0) {
                    const double avgX = sumX / count;
                    const double avgY = sumY / count;
                    // Gentle backtracking penalty when a pin exits away from its neighbor centroid.
                    const double dxPin = pinScene.x() - center.x();
                    const double dxNb  = avgX - center.x();
                    if (std::abs(dxPin) > 8.0 && std::abs(dxNb) > 20.0 && (dxPin * dxNb < 0.0)) {
                        cost += 35.0;
                    }
                    const double dyPin = pinScene.y() - center.y();
                    const double dyNb  = avgY - center.y();
                    if (std::abs(dyPin) > 8.0 && std::abs(dyNb) > 20.0 && (dyPin * dyNb < 0.0)) {
                        cost += 35.0;
                    }
                }
            }
            return cost;
        };

        const bool origOverlap = hasForeignBodyOverlap(item);
        const double origScore = scoreCurrentTransform();
        double bestScore = origScore;
        TransformCand bestCand{origRot, origMirrorX};

        for (const TransformCand& cand : cands) {
            if (std::abs(cand.rot - origRot) < 0.5) continue;
            item->setRotation(cand.rot);
            if (!origOverlap && hasForeignBodyOverlap(item)) continue;
            const double s = scoreCurrentTransform();
            if (s + 15.0 < bestScore) {
                bestScore = s;
                bestCand = cand;
            }
        }

        if (std::abs(bestCand.rot - origRot) >= 0.5) {
            item->setRotation(bestCand.rot);
            syncLabels(item);
        } else {
            item->setRotation(origRot);
        }
    }
}

bool buildSchematicFromSpec(const QJsonObject& spec, QGraphicsScene* scene, LoadedSchematic& meta,
                            bool runAnnotate, bool runErc, const QString& renderPath,
                            const QString& netlistPath, const QString& outPath, bool dryRun,
                            BuildReport& report, bool cliWireNets = false, bool cliAutoLayout = false) {
    if (spec.contains("page")) meta.pageSize = spec.value("page").toString("A4");
    if (spec.contains("title")) {
        meta.titleBlock.projectName = spec.value("title").toString();
        meta.titleBlock.sheetName = spec.value("title").toString();
    }
    if (spec.contains("author")) meta.titleBlock.designer = spec.value("author").toString();
    if (spec.contains("company")) meta.titleBlock.company = spec.value("company").toString();
    if (spec.contains("revision")) meta.titleBlock.revision = spec.value("revision").toString("A");
    if (spec.contains("description")) meta.titleBlock.description = spec.value("description").toString();
    if (meta.titleBlock.date.isEmpty()) meta.titleBlock.date = QDate::currentDate().toString(Qt::ISODate);

    auto& factory = SchematicItemFactory::instance();
    const QJsonArray comps = spec.value("components").toArray();

    bool anyExplicitPos = false;
    for (const QJsonValue& cv : comps) {
        const QJsonObject c = cv.toObject();
        if (c.contains("x") && c.contains("y")) {
            anyExplicitPos = true;
            break;
        }
    }
    const bool useAutoLayout = cliAutoLayout || spec.value("autoLayout").toBool(false) || !anyExplicitPos;
    const QMap<QString, AutoPlacement> layoutMap = useAutoLayout ? computeSignalFlowLayout(spec)
                                                                 : QMap<QString, AutoPlacement>();
    QSet<QString> explicitTransformRefs;

    for (const QJsonValue& cv : comps) {
        const QJsonObject c = cv.toObject();
        const QString rawType = c.value("type").toString();
        const QString resolvedType = resolveTypeName(rawType);
        if (resolvedType.isEmpty()) {
            report.error = QString("Unknown component type: '%1'").arg(rawType);
            return false;
        }

        const QString desiredRef = c.value("ref").toString().trimmed();
        QPointF pos;
        double defaultRot = 0.0;
        if (!cliAutoLayout && !spec.value("autoLayout").toBool(false) && c.contains("x") && c.contains("y")) {
            pos = snapToGrid(QPointF(c.value("x").toDouble(), c.value("y").toDouble()));
        } else if (layoutMap.contains(desiredRef)) {
            pos = layoutMap.value(desiredRef).pos;
            defaultRot = layoutMap.value(desiredRef).rot;
        } else {
            pos = chooseAutoPlacePosition(scene);
        }

        QJsonObject props = c.value("props").toObject();
        if (c.contains("value") && !props.contains("value")) {
            props["value"] = c.value("value").toString();
        }

        SchematicItem* item = factory.createItem(resolvedType, pos, props);
        if (!item) {
            report.error = QString("Factory failed to create component of type '%1'").arg(resolvedType);
            return false;
        }
        item->setPos(pos);

        if (!desiredRef.isEmpty()) {
            item->setReference(desiredRef);
        } else if (item->reference().isEmpty()) {
            item->setReference(allocateUniqueReference(scene, item->referencePrefix()));
        }

        if (c.contains("value")) {
            item->setValue(c.value("value").toString());
        }
        if (c.contains("rot") || c.contains("mirrorX") || c.contains("mirrorY")) {
            explicitTransformRefs.insert(item->reference());
        }
        if (c.contains("rot")) {
            item->setRotation(c.value("rot").toDouble());
        } else if (defaultRot != 0.0) {
            item->setRotation(defaultRot);
        }
        if (c.value("mirrorX").toBool(false)) item->setMirroredX(true);
        if (c.value("mirrorY").toBool(false)) item->setMirroredY(true);
        if (c.contains("footprint")) item->setFootprint(c.value("footprint").toString());
        if (c.contains("model")) item->setSpiceModel(c.value("model").toString());
        for (auto it = props.begin(); it != props.end(); ++it) {
            if (it.key() != "value") {
                applyPropertyToItem(item, it.key(), it.value().toVariant().toString());
            }
        }

        scene->addItem(item);
        report.componentsAdded++;
    }

    if (useAutoLayout) {
        optimizePinSideOrientations(scene, spec, explicitTransformRefs);
    }

    struct RoutedWireRecord {
        WireItem* item = nullptr;
        QPointF p1;
        QPointF p2;
        QString style;
        QString netName;
    };
    QList<WireItem*> addedWires;
    QList<RoutedWireRecord> routedRecords;
    QList<WireRouter::WireSegment> existingWireSegs;
    auto addRoutedWire = [&](const QPointF& p1, const QPointF& p2, const QString& style,
                             const QString& netName = QString()) -> bool {
        const QList<QPointF> pts = routeWireSmart(scene, p1, p2, style, existingWireSegs, netName);
        if (pts.size() < 2) {
            return false;
        }
        auto* wire = new WireItem(pts.first(), pts.last());
        wire->setPoints(pts);
        scene->addItem(wire);
        addedWires.append(wire);
        routedRecords.append({wire, p1, p2, style, netName});
        for (int i = 0; i + 1 < pts.size(); ++i) {
            existingWireSegs.append({pts[i], pts[i + 1], netName});
        }
        report.wiresAdded++;
        return true;
    };

    // Explicit pin-to-pin wires: [["V1.1", "R1.1"], ...] or [{"from": "V1.1", "to": "R1.1", "style": "auto"}]
    // Union-find connected pin endpoints first so explicit wires on the same electrical net
    // share one netName and don't penalize each other as foreign nets during routing/rerouting.
    const QJsonArray wires = spec.value("wires").toArray();
    struct ExplicitWireEntry {
        QString fromSpec;
        QString toSpec;
        QString style;
        QPointF p1;
        QPointF p2;
    };
    QList<ExplicitWireEntry> parsedWires;
    parsedWires.reserve(wires.size());
    QMap<QString, QString> pinParent;
    auto findRoot = [&](const QString& key) -> QString {
        QString cur = key;
        while (pinParent.contains(cur) && pinParent[cur] != cur) {
            cur = pinParent[cur];
        }
        QString walk = key;
        while (pinParent.contains(walk) && pinParent[walk] != cur) {
            QString next = pinParent[walk];
            pinParent[walk] = cur;
            walk = next;
        }
        return cur;
    };
    auto unitePins = [&](const QString& a, const QString& b) {
        if (!pinParent.contains(a)) pinParent[a] = a;
        if (!pinParent.contains(b)) pinParent[b] = b;
        const QString ra = findRoot(a);
        const QString rb = findRoot(b);
        if (ra != rb) {
            if (ra < rb) pinParent[rb] = ra;
            else pinParent[ra] = rb;
        }
    };
    for (const QJsonValue& wv : wires) {
        QString fromSpec, toSpec;
        QString style = "auto";
        if (wv.isArray()) {
            const QJsonArray arr = wv.toArray();
            if (arr.size() < 2) {
                report.error = "Wire entry array must have at least 2 endpoints";
                return false;
            }
            fromSpec = arr[0].toString();
            toSpec = arr[1].toString();
        } else if (wv.isObject()) {
            const QJsonObject wo = wv.toObject();
            fromSpec = wo.value("from").toString();
            toSpec = wo.value("to").toString();
            style = wo.value("style").toString("auto");
        }
        QString err;
        auto p1 = resolvePinEndpoint(scene, fromSpec, &err);
        if (!p1) { report.error = err; return false; }
        auto p2 = resolvePinEndpoint(scene, toSpec, &err);
        if (!p2) { report.error = err; return false; }
        const QString k1 = fromSpec.trimmed().toUpper();
        const QString k2 = toSpec.trimmed().toUpper();
        unitePins(k1, k2);
        parsedWires.append({fromSpec, toSpec, style, p1->scenePos, p2->scenePos});
    }
    for (const ExplicitWireEntry& we : parsedWires) {
        const QString sharedNet = QString("WIRENET_%1").arg(findRoot(we.fromSpec.trimmed().toUpper()));
        if (!addRoutedWire(we.p1, we.p2, we.style, sharedNet)) {
            const QString fallbackNet = QString("NET_%1_%2").arg(we.fromSpec, we.toSpec).replace('.', '_');
            attachPinNetItem(scene, we.p1, fallbackNet, false, PowerItem::GND);
            attachPinNetItem(scene, we.p2, fallbackNet, false, PowerItem::GND);
            report.labelsAdded += 2;
        }
    }

    // Named nets: { "VIN": ["V1.1", "R1.1"], "GND": ["V1.2", "C1.2"] }
    const bool wireNets = cliWireNets || spec.value("wireNets").toBool(false);
    const QJsonObject nets = spec.value("nets").toObject();
    for (auto it = nets.begin(); it != nets.end(); ++it) {
        const QString netName = it.key().trimmed();
        const QJsonArray pinSpecs = it.value().toArray();
        const auto powerOpt = parsePowerNetType(netName);
        const bool isGround = powerOpt.has_value() && *powerOpt == PowerItem::GND;
        const bool isPowerNet = powerOpt.has_value();

        QList<ResolvedPin> resolved;
        for (const QJsonValue& pv : pinSpecs) {
            QString err;
            auto rp = resolvePinEndpoint(scene, pv.toString(), &err);
            if (!rp) { report.error = err; return false; }
            resolved.append(*rp);
        }

        if (wireNets && !isPowerNet && resolved.size() >= 2) {
            // Prim's MST over pin coordinates using Manhattan distance, routed via A*.
            const int n = resolved.size();
            QVector<bool> inTree(n, false);
            QVector<bool> needsLabel(n, false);
            needsLabel[0] = true;
            inTree[0] = true;
            for (int step = 1; step < n; ++step) {
                int bestU = -1, bestV = -1;
                double bestDist = 1e18;
                for (int u = 0; u < n; ++u) {
                    if (!inTree[u]) continue;
                    for (int v = 0; v < n; ++v) {
                        if (inTree[v]) continue;
                        const double d = std::abs(resolved[u].scenePos.x() - resolved[v].scenePos.x()) +
                                         std::abs(resolved[u].scenePos.y() - resolved[v].scenePos.y());
                        if (d < bestDist) {
                            bestDist = d;
                            bestU = u;
                            bestV = v;
                        }
                    }
                }
                if (bestU >= 0 && bestV >= 0) {
                    inTree[bestV] = true;
                    if (!addRoutedWire(resolved[bestU].scenePos, resolved[bestV].scenePos, "auto", netName)) {
                        needsLabel[bestU] = true;
                        needsLabel[bestV] = true;
                    }
                }
            }
            // Place a NetLabel on the first pin and on any endpoint whose wire was skipped to avoid a short.
            for (int i = 0; i < n; ++i) {
                if (needsLabel[i]) {
                    attachPinNetItem(scene, resolved[i].scenePos, netName, false, PowerItem::GND);
                    report.labelsAdded++;
                }
            }
        } else {
            for (const ResolvedPin& rp : resolved) {
                attachPinNetItem(scene, rp.scenePos, netName, isGround,
                                 powerOpt.value_or(PowerItem::GND));
                report.labelsAdded++;
            }
        }
    }

    // Stage 2: Targeted rip-up-and-reroute passes for wires with foreign-net conflicts.
    if (routedRecords.size() >= 2) {
        auto buildSegsExcluding = [&](int skipIdx) -> QList<WireRouter::WireSegment> {
            QList<WireRouter::WireSegment> segs;
            for (int k = 0; k < routedRecords.size(); ++k) {
                if (k == skipIdx || !routedRecords[k].item) continue;
                const QList<QPointF> wpts = routedRecords[k].item->points();
                const QString& net = routedRecords[k].netName;
                for (int i = 0; i + 1 < wpts.size(); ++i) {
                    segs.append({wpts[i], wpts[i + 1], net});
                }
            }
            return segs;
        };

        struct PassConfig {
            qreal crossingMult;
            qreal overlapMult;
            qreal searchMarginScale;
            int maxNodes;
            qint64 maxTimeMs;
        };
        static const PassConfig kPasses[3] = {
            {4.0,  3.0, 1.4, 24000, 200},
            {8.0,  5.0, 1.8, 32000, 250},
            {12.0, 8.0, 2.2, 40000, 300}
        };

        for (const PassConfig& cfg : kPasses) {
            struct Offender {
                int idx;
                WireRouter::ConflictStats conflicts;
                qreal length;
            };
            QList<Offender> offenders;
            for (int i = 0; i < routedRecords.size(); ++i) {
                const auto& rec = routedRecords[i];
                if (!rec.item) continue;
                const QString st = rec.style.trimmed().toLower();
                if (!st.isEmpty() && st != "auto") continue;
                const QList<QPointF> curPts = rec.item->points();
                const auto otherSegs = buildSegsExcluding(i);
                const auto stats = WireRouter::countForeignWireConflicts(curPts, otherSegs, rec.netName);
                if (stats.total() > 0) {
                    offenders.append({i, stats, polylineManhattanLength(curPts)});
                }
            }
            if (offenders.isEmpty()) break;

            std::sort(offenders.begin(), offenders.end(), [](const Offender& a, const Offender& b) {
                if (a.conflicts.total() != b.conflicts.total()) {
                    return a.conflicts.total() > b.conflicts.total();
                }
                if (a.conflicts.collinearOverlaps != b.conflicts.collinearOverlaps) {
                    return a.conflicts.collinearOverlaps > b.conflicts.collinearOverlaps;
                }
                return a.length > b.length;
            });

            bool improvedAny = false;
            RouteOptions opts;
            opts.crossingMult = cfg.crossingMult;
            opts.overlapMult = cfg.overlapMult;
            opts.congestionMult = 1.5;
            opts.searchMarginScale = cfg.searchMarginScale;
            opts.maxExpandedNodes = cfg.maxNodes;
            opts.maxTimeMs = cfg.maxTimeMs;
            opts.tryBothOrientations = true;

            for (const Offender& off : offenders) {
                auto& rec = routedRecords[off.idx];
                const QList<QPointF> curPts = rec.item->points();
                const qreal curLen = polylineManhattanLength(curPts);
                const auto otherSegs = buildSegsExcluding(off.idx);
                const auto curStats = WireRouter::countForeignWireConflicts(curPts, otherSegs, rec.netName);
                if (curStats.total() == 0) continue;

                const QList<QPointF> cand = routeWireSmart(
                    scene, rec.p1, rec.p2, rec.style, otherSegs, rec.netName, opts);
                if (cand.size() < 2) continue;
                // Safety guard: never accept a reroute that passes near a foreign pin.
                if (wireCollidesWithForeignPins(scene, cand, rec.p1, rec.p2)) continue;

                const auto candStats = WireRouter::countForeignWireConflicts(cand, otherSegs, rec.netName);
                const qreal candLen = polylineManhattanLength(cand);
                const bool strictlyBetter =
                    (candStats.total() < curStats.total()) ||
                    (candStats.total() == curStats.total() &&
                     candStats.collinearOverlaps < curStats.collinearOverlaps) ||
                    (candStats.total() == curStats.total() &&
                     candStats.collinearOverlaps == curStats.collinearOverlaps &&
                     candLen + 1.0 < curLen);
                if (strictlyBetter) {
                    rec.item->setPoints(cand);
                    improvedAny = true;
                }
            }
            if (!improvedAny) break;
        }
    }

    // Automatically add junction dots at T-junctions / 3+ way wire vertices.
    if (addedWires.size() >= 2) {
        QMap<QString, int> degree;
        QMap<QString, QPointF> coordMap;
        QMap<QString, WireItem*> ownerWire;
        auto ptKey = [](const QPointF& p) {
            return QString("%1,%2").arg(std::round(p.x() * 10.0)).arg(std::round(p.y() * 10.0));
        };
        for (WireItem* w : addedWires) {
            const QList<QPointF> pts = w->points();
            for (int i = 0; i < pts.size(); ++i) {
                const QString k = ptKey(pts[i]);
                // Endpoints contribute 1 incident segment; interior bend vertices contribute 2.
                const int inc = (i == 0 || i + 1 == pts.size()) ? 1 : 2;
                degree[k] += inc;
                coordMap[k] = pts[i];
                ownerWire[k] = w;
            }
        }
        for (auto it = degree.begin(); it != degree.end(); ++it) {
            if (it.value() >= 3) {
                if (WireItem* w = ownerWire.value(it.key(), nullptr)) {
                    w->addJunction(coordMap.value(it.key()));
                    report.junctionsAdded++;
                }
            }
        }
    }

    // Stage 2: Collision-free GND and component reference/value label placement.
    resolveLabelAndPowerCollisions(scene);

    // SPICE directives: [".tran 10u 5m", ".op"]
    const QJsonArray dirs = spec.value("directives").toArray();
    if (!dirs.isEmpty()) {
        QRectF bounds = scene->itemsBoundingRect();
        double y = bounds.isEmpty() ? 320.0 : snapToGrid(QPointF(0, bounds.bottom() + 40.0)).y();
        double x = bounds.isEmpty() ? 100.0 : snapToGrid(QPointF(bounds.left(), 0)).x();
        for (const QJsonValue& dv : dirs) {
            const QString text = dv.toString().trimmed();
            if (text.isEmpty()) continue;
            auto* dirItem = new SchematicSpiceDirectiveItem(text, QPointF(x, y));
            scene->addItem(dirItem);
            y += 30.0;
            report.directivesAdded++;
        }
    }

    if (runAnnotate) {
        SchematicAnnotator::annotate(scene, false);
    }

    if (runErc) {
        const auto violations = SchematicERC::run(scene);
        for (const auto& v : violations) {
            QJsonObject obj;
            obj["severity"] = (v.severity == ERCViolation::Critical) ? "Critical" :
                              (v.severity == ERCViolation::Error) ? "Error" : "Warning";
            obj["message"] = v.message;
            obj["net"] = v.netName;
            obj["x"] = v.position.x();
            obj["y"] = v.position.y();
            report.ercViolations.append(obj);
        }
    }

    if (!dryRun && !outPath.isEmpty()) {
        if (!saveSchematicFull(scene, outPath, meta)) {
            report.error = QString("Failed to save schematic to '%1': %2").arg(outPath, SchematicFileIO::lastError());
            return false;
        }
    }

    if (!dryRun && !renderPath.isEmpty()) {
        if (!renderSceneToPng(scene, renderPath)) {
            report.error = QString("Failed to render schematic to '%1'").arg(renderPath);
            return false;
        }
        report.renderedPng = renderPath;
    }

    if (!dryRun && !netlistPath.isEmpty()) {
        SpiceNetlistGenerator::SimulationParams sp;
        sp.type = SpiceNetlistGenerator::OP;
        const QString baseDir = outPath.isEmpty() ? QDir::currentPath() : QFileInfo(outPath).absolutePath();
        const auto netRes = SpiceNetlistGenerator::generate(scene, baseDir, nullptr, sp);
        QFileInfo nfi(netlistPath);
        if (!nfi.dir().exists()) nfi.dir().mkpath(".");
        QFile nf(netlistPath);
        if (!nf.open(QIODevice::WriteOnly | QIODevice::Text)) {
            report.error = QString("Failed to write SPICE netlist to '%1'").arg(netlistPath);
            return false;
        }
        nf.write(netRes.netlist.toUtf8());
        nf.close();
        report.exportedNetlist = netlistPath;
    }

    return true;
}

// ---------------------------------------------------------------------------
// 1. schematic-parts
// ---------------------------------------------------------------------------
class SchematicPartsCommand : public CLICommand {
public:
    QString name() const override { return "schematic-parts"; }
    QString description() const override {
        return "List or search available schematic component types, pins, and default values.";
    }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("pins", "Include pin list and coordinates for each part"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"[search]"}},
            {"options", QJsonObject{{"pins", "bool"}, {"json", "bool"}}}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"count", "int"},
            {"parts", "array[{type, prefix, defaultValue, pinCount, pins?}]"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        const QString filter = args.isEmpty() ? QString() : args.at(0).trimmed();
        const bool showPins = parser.isSet("pins") || parser.isSet("json") || !filter.isEmpty();

        auto& factory = SchematicItemFactory::instance();
        QStringList types = factory.registeredTypes();
        types.sort(Qt::CaseInsensitive);

        QJsonArray partsArr;
        for (const QString& t : types) {
            if (!filter.isEmpty() && !t.contains(filter, Qt::CaseInsensitive)) {
                continue;
            }
            QJsonObject entry;
            entry["type"] = t;
            if (showPins) {
                std::unique_ptr<SchematicItem> item(factory.createItem(t, QPointF(0, 0), QJsonObject()));
                if (item) {
                    entry["prefix"] = item->referencePrefix();
                    entry["defaultValue"] = item->value();
                    const QList<QPointF> cpts = item->connectionPoints();
                    entry["pinCount"] = cpts.size();
                    QJsonArray pins;
                    for (int i = 0; i < cpts.size(); ++i) {
                        QJsonObject p;
                        p["index"] = i + 1;
                        p["name"] = item->pinName(i).isEmpty() ? QString::number(i + 1) : item->pinName(i);
                        pins.append(p);
                    }
                    entry["pins"] = pins;
                }
            }
            partsArr.append(entry);
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["count"] = partsArr.size();
            out["parts"] = partsArr;
            printJsonValue(out);
            return 0;
        }

        for (const QJsonValue& v : partsArr) {
            const QJsonObject o = v.toObject();
            if (showPins && o.contains("pinCount")) {
                QStringList pinNames;
                for (const QJsonValue& pv : o["pins"].toArray()) {
                    pinNames << pv.toObject()["name"].toString();
                }
                std::cout << o["type"].toString().toStdString()
                          << "  [" << o["prefix"].toString().toStdString() << "]"
                          << "  pins(" << o["pinCount"].toInt() << "): "
                          << pinNames.join(", ").toStdString()
                          << "  default=" << o["defaultValue"].toString().toStdString()
                          << "\n";
            } else {
                std::cout << o["type"].toString().toStdString() << "\n";
            }
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 2. schematic-new
// ---------------------------------------------------------------------------
class SchematicNewCommand : public CLICommand {
public:
    QString name() const override { return "schematic-new"; }
    QString description() const override { return "Create a new empty schematic (.flxsch) file."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("title", "Project/sheet title", "title", "Untitled"));
        parser.addOption(QCommandLineOption("author", "Designer / author name", "author", ""));
        parser.addOption(QCommandLineOption("company", "Company name", "company", ""));
        parser.addOption(QCommandLineOption("rev", "Revision string", "rev", "A"));
        parser.addOption(QCommandLineOption("description", "Sheet description", "text", ""));
        parser.addOption(QCommandLineOption("page", "Page size (A4|A3|Letter)", "size", "A4"));
        parser.addOption(QCommandLineOption("dry-run", "Validate arguments without writing file"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"out.flxsch"}},
            {"options", QJsonObject{
                {"title", "string"}, {"author", "string"}, {"company", "string"},
                {"rev", "string"}, {"description", "string"}, {"page", "A4|A3|Letter"},
                {"dry-run", "bool"}, {"json", "bool"}
            }}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"pageSize", "string"}, {"title", "string"},
            {"author", "string"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.isEmpty()) {
            std::cerr << "Usage: viora schematic-new <out.flxsch> [--title <name>] [--author <name>] [--page A4|A3|Letter]" << std::endl;
            return 1;
        }
        const QString outPath = args.at(0);
        const bool dryRun = parser.isSet("dry-run");

        LoadedSchematic meta;
        meta.pageSize = parser.value("page").trimmed();
        if (meta.pageSize.isEmpty()) meta.pageSize = "A4";
        meta.titleBlock.projectName = parser.value("title");
        meta.titleBlock.sheetName = parser.value("title");
        meta.titleBlock.designer = parser.value("author");
        meta.titleBlock.company = parser.value("company");
        meta.titleBlock.revision = parser.value("rev");
        meta.titleBlock.description = parser.value("description");
        meta.titleBlock.date = QDate::currentDate().toString(Qt::ISODate);

        QGraphicsScene scene;
        if (!dryRun) {
            if (!saveSchematicFull(&scene, outPath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = outPath;
            out["pageSize"] = meta.pageSize;
            out["title"] = meta.titleBlock.projectName;
            out["author"] = meta.titleBlock.designer;
            out["revision"] = meta.titleBlock.revision;
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would create " : "Created schematic ") + outPath.toStdString());
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 3. schematic-add
// ---------------------------------------------------------------------------
class SchematicAddCommand : public CLICommand {
public:
    QString name() const override { return "schematic-add"; }
    QString description() const override { return "Add a component to an existing schematic file."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("ref", "Reference designator (e.g. R1)", "ref"));
        parser.addOption(QCommandLineOption("value", "Component value (e.g. 10k, 5V)", "val"));
        parser.addOption(QCommandLineOption("at", "Position as x,y in scene units", "x,y"));
        parser.addOption(QCommandLineOption("auto-place", "Automatically place on a clean grid"));
        parser.addOption(QCommandLineOption("rot", "Rotation in degrees (0, 90, 180, 270)", "deg", "0"));
        parser.addOption(QCommandLineOption("mirror-x", "Mirror horizontally"));
        parser.addOption(QCommandLineOption("mirror-y", "Mirror vertically"));
        parser.addOption(QCommandLineOption("footprint", "PCB footprint name", "fp"));
        parser.addOption(QCommandLineOption("model", "SPICE model name", "model"));
        parser.addOption(QCommandLineOption("prop", "Extra property key=val (repeatable)", "key=val"));
        parser.addOption(QCommandLineOption("dry-run", "Validate without writing changes"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file.flxsch", "type"}},
            {"options", QJsonObject{
                {"ref", "string"}, {"value", "string"}, {"at", "x,y"}, {"auto-place", "bool"},
                {"rot", "number"}, {"footprint", "string"}, {"model", "string"},
                {"prop", "array[key=val]"}, {"dry-run", "bool"}, {"json", "bool"}
            }}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"reference", "string"}, {"type", "string"}, {"value", "string"},
            {"x", "number"}, {"y", "number"}, {"rotation", "number"}, {"pins", "array[pin]"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora schematic-add <file.flxsch> <type> [--ref R1] [--value 10k] [--at x,y] [--rot deg]" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString rawType = args.at(1);
        const QString resolvedType = resolveTypeName(rawType);
        if (resolvedType.isEmpty()) {
            std::cerr << "Error: Unknown component type '" << rawType.toStdString()
                      << "'. Run 'viora schematic-parts' to list available types." << std::endl;
            return 1;
        }

        QGraphicsScene scene;
        LoadedSchematic meta;
        if (!loadSchematicFull(&scene, filePath, meta)) {
            std::cerr << "Error loading schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
            return 1;
        }

        QPointF pos;
        if (parser.isSet("at") && !parser.isSet("auto-place")) {
            if (!parsePoint2D(parser.value("at"), pos)) {
                std::cerr << "Error: Invalid --at coordinates '" << parser.value("at").toStdString()
                          << "'. Expected x,y." << std::endl;
                return 1;
            }
            pos = snapToGrid(pos);
        } else {
            pos = chooseAutoPlacePosition(&scene);
        }

        QJsonObject props;
        if (parser.isSet("value")) props["value"] = parser.value("value");
        for (const QString& kv : parser.values("prop")) {
            const int eq = kv.indexOf('=');
            if (eq <= 0) {
                std::cerr << "Error: Invalid --prop '" << kv.toStdString() << "'. Expected key=val." << std::endl;
                return 1;
            }
            props[kv.left(eq).trimmed()] = kv.mid(eq + 1).trimmed();
        }

        SchematicItem* item = SchematicItemFactory::instance().createItem(resolvedType, pos, props);
        if (!item) {
            std::cerr << "Error: Failed to create component of type '" << resolvedType.toStdString() << "'." << std::endl;
            return 1;
        }
        item->setPos(pos);

        if (parser.isSet("ref")) {
            const QString desiredRef = parser.value("ref").trimmed();
            if (findItemByRef(&scene, desiredRef)) {
                delete item;
                std::cerr << "Error: Component with reference '" << desiredRef.toStdString() << "' already exists." << std::endl;
                return 1;
            }
            item->setReference(desiredRef);
        } else {
            item->setReference(allocateUniqueReference(&scene, item->referencePrefix()));
        }

        if (parser.isSet("value")) item->setValue(parser.value("value"));
        if (parser.isSet("rot")) item->setRotation(parser.value("rot").toDouble());
        if (parser.isSet("mirror-x")) item->setMirroredX(true);
        if (parser.isSet("mirror-y")) item->setMirroredY(true);
        if (parser.isSet("footprint")) item->setFootprint(parser.value("footprint"));
        if (parser.isSet("model")) item->setSpiceModel(parser.value("model"));

        for (const QString& kv : parser.values("prop")) {
            const int eq = kv.indexOf('=');
            applyPropertyToItem(item, kv.left(eq).trimmed(), kv.mid(eq + 1).trimmed());
        }

        scene.addItem(item);

        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun) {
            if (!saveSchematicFull(&scene, filePath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["reference"] = item->reference();
            out["type"] = resolvedType;
            out["value"] = item->value();
            out["x"] = item->pos().x();
            out["y"] = item->pos().y();
            out["rotation"] = item->rotation();
            out["pins"] = itemPinsToJson(item);
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would add " : "Added ") +
                         item->reference().toStdString() + " (" + resolvedType.toStdString() +
                         ", value=" + item->value().toStdString() + ") at (" +
                         std::to_string(int(item->pos().x())) + "," + std::to_string(int(item->pos().y())) + ")");
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 4. schematic-connect
// ---------------------------------------------------------------------------
class SchematicConnectCommand : public CLICommand {
public:
    QString name() const override { return "schematic-connect"; }
    QString description() const override { return "Connect two component pins with an orthogonal wire."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("style", "Routing style (auto|ortho-h|ortho-v|direct)", "style", "auto"));
        parser.addOption(QCommandLineOption("net", "Optional net label to place on the wire", "name"));
        parser.addOption(QCommandLineOption("dry-run", "Validate without writing changes"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file.flxsch", "ref1.pin1", "ref2.pin2"}},
            {"options", QJsonObject{{"style", "auto|ortho-h|ortho-v|direct"}, {"net", "string"}, {"dry-run", "bool"}, {"json", "bool"}}}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"from", "string"}, {"to", "string"},
            {"points", "array[{x,y}]"}, {"net", "string"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 3) {
            std::cerr << "Usage: viora schematic-connect <file.flxsch> <ref1.pin1> <ref2.pin2> [--style auto|ortho-h|ortho-v|direct] [--net NAME]" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString fromSpec = args.at(1);
        const QString toSpec = args.at(2);

        QGraphicsScene scene;
        LoadedSchematic meta;
        if (!loadSchematicFull(&scene, filePath, meta)) {
            std::cerr << "Error loading schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
            return 1;
        }

        QString err;
        auto p1 = resolvePinEndpoint(&scene, fromSpec, &err);
        if (!p1) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }
        auto p2 = resolvePinEndpoint(&scene, toSpec, &err);
        if (!p2) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        const QList<QPointF> pts = routeWireSmart(&scene, p1->scenePos, p2->scenePos, parser.value("style"));
        auto* wire = new WireItem(pts.first(), pts.last());
        wire->setPoints(pts);
        scene.addItem(wire);

        const QString netName = parser.value("net").trimmed();
        if (!netName.isEmpty()) {
            attachPinNetItem(&scene, p1->scenePos, netName, false, PowerItem::GND);
        }

        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun) {
            if (!saveSchematicFull(&scene, filePath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["from"] = fromSpec;
            out["to"] = toSpec;
            QJsonArray ptsArr;
            for (const QPointF& pt : pts) {
                ptsArr.append(QJsonObject{{"x", pt.x()}, {"y", pt.y()}});
            }
            out["points"] = ptsArr;
            if (!netName.isEmpty()) out["net"] = netName;
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would connect " : "Connected ") +
                         fromSpec.toStdString() + " <-> " + toSpec.toStdString());
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 5. schematic-label
// ---------------------------------------------------------------------------
class SchematicLabelCommand : public CLICommand {
public:
    QString name() const override { return "schematic-label"; }
    QString description() const override { return "Attach a net label or power symbol (e.g. GND, VCC, VOUT) to a component pin."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("power", "Place a PowerItem symbol instead of a NetLabel when supported (auto for GND)"));
        parser.addOption(QCommandLineOption("net-only", "Force a NetLabelItem even for GND"));
        parser.addOption(QCommandLineOption("global", "Mark net label as global scope"));
        parser.addOption(QCommandLineOption("offset", "Optional stub offset dx,dy from pin", "dx,dy"));
        parser.addOption(QCommandLineOption("dry-run", "Validate without writing changes"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file.flxsch", "ref.pin", "netName"}},
            {"options", QJsonObject{{"power", "bool"}, {"net-only", "bool"}, {"global", "bool"}, {"offset", "dx,dy"}, {"dry-run", "bool"}, {"json", "bool"}}}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"pin", "string"}, {"net", "string"}, {"kind", "power|net_label"},
            {"x", "number"}, {"y", "number"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 3) {
            std::cerr << "Usage: viora schematic-label <file.flxsch> <ref.pin> <netName> [--power] [--global]" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString pinSpec = args.at(1);
        const QString netName = args.at(2).trimmed();

        QGraphicsScene scene;
        LoadedSchematic meta;
        if (!loadSchematicFull(&scene, filePath, meta)) {
            std::cerr << "Error loading schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
            return 1;
        }

        QString err;
        auto rp = resolvePinEndpoint(&scene, pinSpec, &err);
        if (!rp) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        QPointF offset(0, 0);
        if (parser.isSet("offset")) {
            if (!parsePoint2D(parser.value("offset"), offset)) {
                std::cerr << "Error: Invalid --offset '" << parser.value("offset").toStdString() << "'. Expected dx,dy." << std::endl;
                return 1;
            }
        }

        const auto powerOpt = parsePowerNetType(netName);
        const bool usePower = !parser.isSet("net-only") && powerOpt.has_value() &&
                              (parser.isSet("power") || *powerOpt == PowerItem::GND);
        const auto scope = parser.isSet("global") ? NetLabelItem::Global : NetLabelItem::Local;
        const QPointF attachPos = attachPinNetItem(
            &scene, rp->scenePos, netName, usePower,
            powerOpt.value_or(PowerItem::GND), scope, offset);
        const QString kind = usePower ? "power" : "net_label";

        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun) {
            if (!saveSchematicFull(&scene, filePath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["pin"] = pinSpec;
            out["net"] = netName;
            out["kind"] = kind;
            out["x"] = attachPos.x();
            out["y"] = attachPos.y();
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would label " : "Labeled ") +
                         pinSpec.toStdString() + " as " + netName.toStdString() + " (" + kind.toStdString() + ")");
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 6. schematic-edit
// ---------------------------------------------------------------------------
class SchematicEditCommand : public CLICommand {
public:
    QString name() const override { return "schematic-edit"; }
    QString description() const override { return "Edit properties, position, or rotation of an existing component."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("value", "New component value", "val"));
        parser.addOption(QCommandLineOption("rename", "New reference designator", "newRef"));
        parser.addOption(QCommandLineOption("move", "New position x,y", "x,y"));
        parser.addOption(QCommandLineOption("rot", "New rotation in degrees", "deg"));
        parser.addOption(QCommandLineOption("footprint", "New PCB footprint", "fp"));
        parser.addOption(QCommandLineOption("model", "New SPICE model", "model"));
        parser.addOption(QCommandLineOption("prop", "Property key=val (repeatable)", "key=val"));
        parser.addOption(QCommandLineOption("dry-run", "Validate without writing changes"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file.flxsch", "ref"}},
            {"options", QJsonObject{
                {"value", "string"}, {"rename", "string"}, {"move", "x,y"}, {"rot", "number"},
                {"footprint", "string"}, {"model", "string"}, {"prop", "array[key=val]"},
                {"dry-run", "bool"}, {"json", "bool"}
            }}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"reference", "string"}, {"value", "string"},
            {"x", "number"}, {"y", "number"}, {"rotation", "number"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora schematic-edit <file.flxsch> <ref> [--value 4.7k] [--move x,y] [--rot deg] [--prop k=v]" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString ref = args.at(1);

        QGraphicsScene scene;
        LoadedSchematic meta;
        if (!loadSchematicFull(&scene, filePath, meta)) {
            std::cerr << "Error loading schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
            return 1;
        }

        SchematicItem* item = findItemByRef(&scene, ref);
        if (!item) {
            std::cerr << "Error: Component '" << ref.toStdString() << "' not found." << std::endl;
            return 1;
        }

        if (parser.isSet("rename")) {
            const QString newRef = parser.value("rename").trimmed();
            if (newRef.compare(item->reference(), Qt::CaseInsensitive) != 0 && findItemByRef(&scene, newRef)) {
                std::cerr << "Error: Reference '" << newRef.toStdString() << "' already exists." << std::endl;
                return 1;
            }
            item->setReference(newRef);
        }
        if (parser.isSet("value")) item->setValue(parser.value("value"));
        if (parser.isSet("move")) {
            QPointF pt;
            if (!parsePoint2D(parser.value("move"), pt)) {
                std::cerr << "Error: Invalid --move coordinates. Expected x,y." << std::endl;
                return 1;
            }
            item->setPos(snapToGrid(pt));
        }
        if (parser.isSet("rot")) item->setRotation(parser.value("rot").toDouble());
        if (parser.isSet("footprint")) item->setFootprint(parser.value("footprint"));
        if (parser.isSet("model")) item->setSpiceModel(parser.value("model"));
        for (const QString& kv : parser.values("prop")) {
            const int eq = kv.indexOf('=');
            if (eq <= 0) {
                std::cerr << "Error: Invalid --prop '" << kv.toStdString() << "'. Expected key=val." << std::endl;
                return 1;
            }
            applyPropertyToItem(item, kv.left(eq).trimmed(), kv.mid(eq + 1).trimmed());
        }

        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun) {
            if (!saveSchematicFull(&scene, filePath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["reference"] = item->reference();
            out["value"] = item->value();
            out["x"] = item->pos().x();
            out["y"] = item->pos().y();
            out["rotation"] = item->rotation();
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would update " : "Updated ") +
                         item->reference().toStdString() + " (value=" + item->value().toStdString() + ")");
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 7. schematic-rm
// ---------------------------------------------------------------------------
class SchematicRmCommand : public CLICommand {
public:
    QString name() const override { return "schematic-rm"; }
    QString description() const override { return "Remove a component from a schematic by reference designator."; }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("dry-run", "Validate without writing changes"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file.flxsch", "ref"}},
            {"options", QJsonObject{{"dry-run", "bool"}, {"json", "bool"}}}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{{"file", "string"}, {"removed", "string"}, {"type", "string"}, {"dryRun", "bool"}};
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora schematic-rm <file.flxsch> <ref>" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString ref = args.at(1);

        QGraphicsScene scene;
        LoadedSchematic meta;
        if (!loadSchematicFull(&scene, filePath, meta)) {
            std::cerr << "Error loading schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
            return 1;
        }

        SchematicItem* item = findItemByRef(&scene, ref);
        if (!item) {
            std::cerr << "Error: Component '" << ref.toStdString() << "' not found." << std::endl;
            return 1;
        }

        const QString removedRef = item->reference();
        const QString removedType = item->itemTypeName();
        scene.removeItem(item);
        delete item;

        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun) {
            if (!saveSchematicFull(&scene, filePath, meta)) {
                std::cerr << "Error saving schematic: " << SchematicFileIO::lastError().toStdString() << std::endl;
                return 1;
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["removed"] = removedRef;
            out["type"] = removedType;
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Would remove " : "Removed ") + removedRef.toStdString());
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// 8. schematic-build (Declarative Circuit-as-Code)
// ---------------------------------------------------------------------------
QJsonObject extractLastJsonFromText(const QString& text) {
    const QStringList lines = text.split('\n', Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString t = lines[i].trimmed();
        if (t.startsWith('{') && t.endsWith('}')) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(t.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                return doc.object();
            }
        }
    }
    return QJsonObject();
}

QJsonObject runInlineSimulation(const QString& schPath, const QString& analysis,
                                const QString& step, const QString& stop) {
    auto execSelf = [](const QStringList& args) -> std::pair<int, QString> {
        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("VIORA_NO_DAEMON", "1");
        env.insert("QT_QPA_PLATFORM", "offscreen");
        proc.setProcessEnvironment(env);
        proc.start(QCoreApplication::applicationFilePath(), args);
        if (!proc.waitForStarted(10000)) return {-1, QString()};
        proc.closeWriteChannel();
        if (!proc.waitForFinished(60000)) {
            proc.kill();
            proc.waitForFinished(3000);
            return {-1, QString()};
        }
        return {proc.exitCode(), QString::fromUtf8(proc.readAllStandardOutput())};
    };

    const QString an = analysis.trimmed().isEmpty() ? QString("op") : analysis.trimmed().toLower();
    QStringList simArgs = {"netlist-run", schPath, "-a", an, "--json"};
    if (an == "tran") {
        if (!step.isEmpty()) simArgs << "-s" << step;
        if (!stop.isEmpty()) simArgs << "-t" << stop;
    }
    const auto [simRc, simOut] = execSelf(simArgs);
    const QJsonObject simObj = extractLastJsonFromText(simOut);
    QJsonObject res;
    res["analysis"] = an;
    res["ok"] = (simRc == 0) && simObj.value("ok").toBool(false);
    const QString rawPath = simObj.value("rawPath").toString();
    if (!rawPath.isEmpty()) res["rawPath"] = rawPath;
    if (simObj.contains("error")) res["error"] = simObj.value("error");
    if (res["ok"].toBool() && !rawPath.isEmpty()) {
        const auto [stRc, stOut] = execSelf({"raw-stats", rawPath, "--json"});
        if (stRc == 0) {
            res["stats"] = extractLastJsonFromText(stOut).value("stats").toArray();
        }
    }
    return res;
}

class SchematicBuildCommand : public CLICommand {
public:
    QString name() const override { return "schematic-build"; }
    QString description() const override {
        return "Build a complete schematic from a declarative JSON spec file (or '-' for stdin).";
    }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption({"o", "out"}, "Output .flxsch file path", "file"));
        parser.addOption(QCommandLineOption("wire-nets", "Route real A* orthogonal wires + junctions across all pins in each non-power net"));
        parser.addOption(QCommandLineOption("auto-layout", "Auto-place components left-to-right by signal flow with routing channels"));
        parser.addOption(QCommandLineOption("annotate", "Auto-annotate any unnumbered references"));
        parser.addOption(QCommandLineOption("erc", "Run ERC after building and include results"));
        parser.addOption(QCommandLineOption("render", "Also render schematic to PNG", "png"));
        parser.addOption(QCommandLineOption("netlist", "Also export SPICE netlist to file", "cir"));
        parser.addOption(QCommandLineOption("simulate", "Also run SPICE simulation and include waveform stats"));
        parser.addOption(QCommandLineOption({"a", "analysis"}, "Analysis for --simulate (op|tran|ac)", "type", "op"));
        parser.addOption(QCommandLineOption("step", "Transient step for --simulate", "time", "100u"));
        parser.addOption(QCommandLineOption("stop", "Transient stop time for --simulate", "time", "10m"));
        parser.addOption(QCommandLineOption("dry-run", "Validate spec without writing output files"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"spec.json|-"}},
            {"options", QJsonObject{
                {"out", "file.flxsch"}, {"wire-nets", "bool"}, {"auto-layout", "bool"},
                {"annotate", "bool"}, {"erc", "bool"},
                {"render", "out.png"}, {"netlist", "out.cir"},
                {"simulate", "bool"}, {"analysis", "op|tran|ac"}, {"step", "string"}, {"stop", "string"},
                {"dry-run", "bool"}, {"json", "bool"}
            }}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"file", "string"}, {"components", "int"}, {"wires", "int"}, {"junctions", "int"},
            {"labels", "int"}, {"directives", "int"}, {"erc", "array[violation]"},
            {"renderedPng", "string"}, {"exportedNetlist", "string"}, {"simulation", "object"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.isEmpty()) {
            std::cerr << "Usage: viora schematic-build <spec.json|-> -o <out.flxsch> [--wire-nets] [--auto-layout] [--erc] [--render out.png] [--simulate]" << std::endl;
            return 1;
        }
        const QString specPath = args.at(0);
        const QString outPath = parser.value("out").trimmed();
        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun && outPath.isEmpty()) {
            std::cerr << "Error: Output path required (-o <out.flxsch>) unless --dry-run is set." << std::endl;
            return 1;
        }

        QByteArray raw;
        if (specPath == "-") {
            std::ostringstream ss;
            ss << std::cin.rdbuf();
            raw = QByteArray::fromStdString(ss.str());
        } else {
            QFile f(specPath);
            if (!f.open(QIODevice::ReadOnly)) {
                std::cerr << "Error: Unable to read spec file '" << specPath.toStdString() << "'." << std::endl;
                return 1;
            }
            raw = f.readAll();
        }

        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
        if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
            std::cerr << "Error: Invalid JSON spec: " << parseErr.errorString().toStdString() << std::endl;
            return 1;
        }

        QGraphicsScene scene;
        LoadedSchematic meta;
        BuildReport report;
        if (!buildSchematicFromSpec(doc.object(), &scene, meta,
                                    parser.isSet("annotate"), parser.isSet("erc"),
                                    parser.value("render").trimmed(),
                                    parser.value("netlist").trimmed(),
                                    outPath, dryRun, report,
                                    parser.isSet("wire-nets"), parser.isSet("auto-layout"))) {
            std::cerr << "Error building schematic: " << report.error.toStdString() << std::endl;
            return 1;
        }

        QJsonObject simObj;
        bool simOk = true;
        if (!dryRun && parser.isSet("simulate")) {
            simObj = runInlineSimulation(outPath, parser.value("analysis"),
                                         parser.value("step"), parser.value("stop"));
            simOk = simObj.value("ok").toBool(false);
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = outPath;
            out["components"] = report.componentsAdded;
            out["wires"] = report.wiresAdded;
            out["junctions"] = report.junctionsAdded;
            out["labels"] = report.labelsAdded;
            out["directives"] = report.directivesAdded;
            if (parser.isSet("erc")) out["erc"] = report.ercViolations;
            if (!report.renderedPng.isEmpty()) out["renderedPng"] = report.renderedPng;
            if (!report.exportedNetlist.isEmpty()) out["exportedNetlist"] = report.exportedNetlist;
            if (!simObj.isEmpty()) out["simulation"] = simObj;
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Validated spec (" : "Built ") +
                         outPath.toStdString() + ": " +
                         std::to_string(report.componentsAdded) + " components, " +
                         std::to_string(report.wiresAdded) + " wires, " +
                         std::to_string(report.junctionsAdded) + " junctions, " +
                         std::to_string(report.labelsAdded) + " labels");
        }
        return simOk ? 0 : 1;
    }
};

// ---------------------------------------------------------------------------
// 9. schematic-template (Parametric Circuit Templates)
// ---------------------------------------------------------------------------
struct TemplateInfo {
    QString name;
    QString description;
    QMap<QString, QString> defaultParams;
};

QList<TemplateInfo> availableTemplates() {
    return {
        {"voltage-divider", "Resistive voltage divider (computes R2 from Vin, Vout, R1)",
         {{"vin", "12"}, {"vout", "3.3"}, {"r1", "10k"}}},
        {"rc-lowpass", "First-order RC low-pass filter (computes C = 1/(2*pi*fc*R))",
         {{"fc", "1k"}, {"r", "10k"}, {"vin", "1"}, {"freq", "1k"}}},
        {"rlc-bandpass", "Series RLC resonant bandpass filter (computes L and C from f0, Q, R)",
         {{"f0", "10k"}, {"q", "5"}, {"r", "100"}, {"vin", "1"}}},
        {"bjt-led", "NPN low-side LED driver (computes current-limiting and base resistors)",
         {{"vcc", "5"}, {"vf", "2.0"}, {"iled", "10m"}, {"vctrl", "5"}}},
        {"opamp-inv", "Inverting amplifier using ideal VCVS op-amp (computes Rf = gain * Rin)",
         {{"gain", "10"}, {"rin", "10k"}, {"vin", "0.1"}}},
        {"avr-minimal", "Minimal AVR microcontroller board with decoupling cap and LED",
         {{"mcu", "ATmega328P"}, {"vcc", "5"}, {"r_led", "330"}}},
        {"buck-converter", "Asynchronous buck DC-DC converter (computes PWM duty cycle D = Vout/Vin)",
         {{"vin", "12"}, {"vout", "5"}, {"fsw", "100k"}, {"rload", "10"}, {"l", "100u"}, {"c", "47u"}}},
        {"hbridge-spwm", "Full 4-MOSFET H-bridge inverter with LC output filter and complementary PWM",
         {{"vbus", "24"}, {"fsw", "20k"}, {"rload", "8"}, {"l", "1m"}, {"c", "2.2u"}}},
        {"classd-amp", "Mixed-signal AVR Class-D audio amplifier with half-bridge power stage and LC filter",
         {{"mcu", "ATmega328P"}, {"vcc", "5"}, {"vbus", "12"}, {"rload", "8"}, {"l", "22u"}, {"c", "1u"}, {"hex", ""}}}
    };
}

bool generateTemplateSpec(const QString& tmplName, const QMap<QString, QString>& userParams,
                          QJsonObject& specOut, QJsonObject& computedOut, QString& errOut) {
    const QString name = tmplName.trimmed().toLower();
    auto paramStr = [&](const QString& key, const QString& defVal) {
        return userParams.contains(key) ? userParams.value(key) : defVal;
    };
    auto paramVal = [&](const QString& key, const QString& defVal, double& out) -> bool {
        const QString s = paramStr(key, defVal);
        if (!parseEngValue(s, out)) {
            errOut = QString("Invalid numeric value '%1' for parameter '%2'").arg(s, key);
            return false;
        }
        return true;
    };

    if (name == "voltage-divider") {
        double vin = 0, vout = 0, r1 = 0;
        if (!paramVal("vin", "12", vin) || !paramVal("vout", "3.3", vout) || !paramVal("r1", "10k", r1)) return false;
        if (vout <= 0.0 || vout >= vin) {
            errOut = "voltage-divider requires 0 < vout < vin";
            return false;
        }
        const double r2 = r1 * vout / (vin - vout);
        const QString r1Str = formatEngValue(r1);
        const QString r2Str = formatEngValue(r2);
        const QString vinStr = formatEngValue(vin, "V");

        computedOut["vin_V"] = vin;
        computedOut["vout_V"] = vout;
        computedOut["r1_ohm"] = r1;
        computedOut["r2_ohm"] = r2;
        computedOut["r2_formatted"] = r2Str;

        specOut = QJsonObject{
            {"title", QString("Voltage Divider (%1 -> %2V)").arg(vinStr, QString::number(vout, 'g', 4))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", vinStr}, {"x", 120}, {"y", 200}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", r1Str}, {"x", 260}, {"y", 140}, {"rot", 90}},
                QJsonObject{{"ref", "R2"}, {"type", "Resistor"}, {"value", r2Str}, {"x", 260}, {"y", 260}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "R1.1"},
                QJsonArray{"R1.2", "R2.1"}
            }},
            {"nets", QJsonObject{
                {"VIN", QJsonArray{"V1.1"}},
                {"VOUT", QJsonArray{"R1.2"}},
                {"GND", QJsonArray{"V1.2", "R2.2"}}
            }},
            {"directives", QJsonArray{".op"}}
        };
        return true;
    }

    if (name == "rc-lowpass") {
        double fc = 0, r = 0, vin = 0, freq = 0;
        if (!paramVal("fc", "1k", fc) || !paramVal("r", "10k", r) ||
            !paramVal("vin", "1", vin) || !paramVal("freq", "1k", freq)) return false;
        if (fc <= 0.0 || r <= 0.0) {
            errOut = "rc-lowpass requires fc > 0 and r > 0";
            return false;
        }
        const double c = 1.0 / (2.0 * kPi * fc * r);
        const QString rStr = formatEngValue(r);
        const QString cStr = formatEngValue(c, "F");
        const QString sineVal = QString("SINE(0 %1 %2)").arg(QString::number(vin, 'g', 4), formatEngValue(freq));

        computedOut["fc_Hz"] = fc;
        computedOut["r_ohm"] = r;
        computedOut["c_F"] = c;
        computedOut["c_formatted"] = cStr;

        const double period = (freq > 0.0) ? (1.0 / freq) : 1e-3;
        const QString tranDir = QString(".tran %1 %2").arg(formatEngValue(period / 50.0), formatEngValue(period * 5.0));

        specOut = QJsonObject{
            {"title", QString("RC Low-Pass Filter (fc=%1Hz)").arg(formatEngValue(fc))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_Sine"}, {"value", sineVal}, {"x", 120}, {"y", 200}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", rStr}, {"x", 240}, {"y", 140}, {"rot", 0}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", cStr}, {"x", 360}, {"y", 220}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "R1.1"},
                QJsonArray{"R1.2", "C1.1"}
            }},
            {"nets", QJsonObject{
                {"VIN", QJsonArray{"V1.1"}},
                {"VOUT", QJsonArray{"R1.2"}},
                {"GND", QJsonArray{"V1.2", "C1.2"}}
            }},
            {"directives", QJsonArray{tranDir}}
        };
        return true;
    }

    if (name == "rlc-bandpass") {
        double f0 = 0, q = 0, r = 0, vin = 0;
        if (!paramVal("f0", "10k", f0) || !paramVal("q", "5", q) ||
            !paramVal("r", "100", r) || !paramVal("vin", "1", vin)) return false;
        if (f0 <= 0.0 || q <= 0.0 || r <= 0.0) {
            errOut = "rlc-bandpass requires f0 > 0, q > 0, r > 0";
            return false;
        }
        const double l = (q * r) / (2.0 * kPi * f0);
        const double c = 1.0 / (2.0 * kPi * f0 * q * r);
        const QString rStr = formatEngValue(r);
        const QString lStr = formatEngValue(l, "H");
        const QString cStr = formatEngValue(c, "F");
        const QString sineVal = QString("SINE(0 %1 %2)").arg(QString::number(vin, 'g', 4), formatEngValue(f0));

        computedOut["f0_Hz"] = f0;
        computedOut["q"] = q;
        computedOut["r_ohm"] = r;
        computedOut["l_H"] = l;
        computedOut["c_F"] = c;
        computedOut["l_formatted"] = lStr;
        computedOut["c_formatted"] = cStr;

        specOut = QJsonObject{
            {"title", QString("Series RLC Bandpass (f0=%1Hz, Q=%2)").arg(formatEngValue(f0), QString::number(q, 'g', 3))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_Sine"}, {"value", sineVal}, {"x", 100}, {"y", 200}},
                QJsonObject{{"ref", "L1"}, {"type", "Inductor"}, {"value", lStr}, {"x", 220}, {"y", 140}, {"rot", 0}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", cStr}, {"x", 340}, {"y", 140}, {"rot", 0}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", rStr}, {"x", 440}, {"y", 220}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "L1.1"},
                QJsonArray{"L1.2", "C1.1"},
                QJsonArray{"C1.2", "R1.1"}
            }},
            {"nets", QJsonObject{
                {"VIN", QJsonArray{"V1.1"}},
                {"VOUT", QJsonArray{"R1.1"}},
                {"GND", QJsonArray{"V1.2", "R1.2"}}
            }},
            {"directives", QJsonArray{QString(".ac dec 50 %1 %2").arg(formatEngValue(f0 / 10.0), formatEngValue(f0 * 10.0))}}
        };
        return true;
    }

    if (name == "bjt-led") {
        double vcc = 0, vf = 0, iled = 0, vctrl = 0;
        if (!paramVal("vcc", "5", vcc) || !paramVal("vf", "2.0", vf) ||
            !paramVal("iled", "10m", iled) || !paramVal("vctrl", "5", vctrl)) return false;
        if (iled <= 0.0 || vcc <= vf + 0.2) {
            errOut = "bjt-led requires iled > 0 and vcc > vf + 0.2V";
            return false;
        }
        const double rLed = (vcc - vf - 0.2) / iled;
        const double ib = iled / 20.0; // forced beta=20 for saturation
        const double rBase = std::max(100.0, (vctrl - 0.7) / ib);

        computedOut["r_led_ohm"] = rLed;
        computedOut["r_base_ohm"] = rBase;
        computedOut["r_led_formatted"] = formatEngValue(rLed);
        computedOut["r_base_formatted"] = formatEngValue(rBase);

        specOut = QJsonObject{
            {"title", QString("BJT LED Driver (%1V, %2A)").arg(QString::number(vcc, 'g', 3), formatEngValue(iled))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vcc, "V")}, {"x", 100}, {"y", 180}},
                QJsonObject{{"ref", "V2"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vctrl, "V")}, {"x", 100}, {"y", 340}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", formatEngValue(rLed)}, {"x", 320}, {"y", 120}, {"rot", 90}},
                QJsonObject{{"ref", "D1"}, {"type", "LED"}, {"value", "LED"}, {"x", 320}, {"y", 220}, {"rot", 90}},
                QJsonObject{{"ref", "R2"}, {"type", "Resistor"}, {"value", formatEngValue(rBase)}, {"x", 220}, {"y", 340}, {"rot", 0}},
                QJsonObject{{"ref", "Q1"}, {"type", "Transistor"}, {"value", "2N2222"}, {"x", 320}, {"y", 340}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "R1.1"},
                QJsonArray{"R1.2", "D1.1"},
                QJsonObject{{"from", "D1.2"}, {"to", "Q1.1"}, {"style", "ortho-v"}},
                QJsonArray{"V2.1", "R2.1"},
                QJsonObject{{"from", "R2.2"}, {"to", "Q1.2"}, {"style", "ortho-v"}}
            }},
            {"nets", QJsonObject{
                {"VCC", QJsonArray{"V1.1"}},
                {"CTRL", QJsonArray{"V2.1"}},
                {"GND", QJsonArray{"V1.2", "V2.2", "Q1.3"}}
            }},
            {"directives", QJsonArray{
                ".model LED D(Is=1e-20 N=1.8 Rs=2)",
                ".op"
            }}
        };
        return true;
    }

    if (name == "opamp-inv") {
        double gain = 0, rin = 0, vin = 0;
        if (!paramVal("gain", "10", gain) || !paramVal("rin", "10k", rin) || !paramVal("vin", "0.1", vin)) return false;
        if (gain <= 0.0 || rin <= 0.0) {
            errOut = "opamp-inv requires gain > 0 and rin > 0";
            return false;
        }
        const double rf = gain * rin;
        computedOut["gain"] = -gain;
        computedOut["rin_ohm"] = rin;
        computedOut["rf_ohm"] = rf;
        computedOut["expected_vout_V"] = -gain * vin;

        specOut = QJsonObject{
            {"title", QString("Inverting Amplifier (Gain=-%1)").arg(QString::number(gain, 'g', 4))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vin, "V")}, {"x", 100}, {"y", 220}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", formatEngValue(rin)}, {"x", 220}, {"y", 200}, {"rot", 0}},
                QJsonObject{{"ref", "R2"}, {"type", "Resistor"}, {"value", formatEngValue(rf)}, {"x", 340}, {"y", 100}, {"rot", 0}},
                QJsonObject{{"ref", "E1"}, {"type", "VCVS"}, {"value", "1e5"}, {"x", 360}, {"y", 220}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "R1.1"},
                QJsonArray{"R1.2", "R2.1"},
                QJsonObject{{"from", "R1.2"}, {"to", "E1.4"}, {"style", "ortho-v"}},
                QJsonArray{"R2.2", "E1.1"}
            }},
            {"nets", QJsonObject{
                {"VIN", QJsonArray{"V1.1"}},
                {"VOUT", QJsonArray{"E1.1"}},
                {"GND", QJsonArray{"V1.2", "E1.2", "E1.3"}}
            }},
            {"directives", QJsonArray{".op"}}
        };
        return true;
    }

    if (name == "avr-minimal") {
        const QString mcu = paramStr("mcu", "ATmega328P");
        double vcc = 0, rLed = 0;
        if (!paramVal("vcc", "5", vcc) || !paramVal("r_led", "330", rLed)) return false;

        computedOut["mcu"] = mcu;
        computedOut["vcc_V"] = vcc;
        computedOut["r_led_ohm"] = rLed;

        specOut = QJsonObject{
            {"title", QString("Minimal %1 Board").arg(mcu)},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "U1"}, {"type", "AvrMicrocontroller"}, {"value", mcu}, {"x", 300}, {"y", 240}},
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vcc, "V")}, {"x", 100}, {"y", 240}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", "100nF"}, {"x", 180}, {"y", 240}, {"rot", 90}},
                QJsonObject{{"ref", "R1"}, {"type", "Resistor"}, {"value", formatEngValue(rLed)}, {"x", 500}, {"y", 200}, {"rot", 0}},
                QJsonObject{{"ref", "D1"}, {"type", "LED"}, {"value", "LED"}, {"x", 600}, {"y", 260}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "C1.1"},
                QJsonArray{"R1.2", "D1.1"}
            }},
            {"nets", QJsonObject{
                {"VCC", QJsonArray{"V1.1"}},
                {"GND", QJsonArray{"V1.2", "C1.2", "D1.2"}}
            }}
        };
        return true;
    }

    if (name == "buck-converter") {
        double vin = 0, vout = 0, fsw = 0, rload = 0, l = 0, c = 0;
        if (!paramVal("vin", "12", vin) || !paramVal("vout", "5", vout) || !paramVal("fsw", "100k", fsw) ||
            !paramVal("rload", "10", rload) || !paramVal("l", "100u", l) || !paramVal("c", "47u", c)) return false;
        if (vin <= 0.0 || vout <= 0.0 || vout >= vin || fsw <= 0.0) {
            errOut = "buck-converter requires 0 < vout < vin and fsw > 0";
            return false;
        }
        const double duty = vout / vin;
        const double period = 1.0 / fsw;
        const double ton = duty * period;
        const QString pwmStr = QString("PULSE(0 %1 0 50n 50n %2 %3)")
            .arg(QString::number(vin + 10.0, 'g', 4), formatEngValue(ton), formatEngValue(period));

        computedOut["vin_V"] = vin;
        computedOut["vout_target_V"] = vout;
        computedOut["duty_cycle"] = duty;
        computedOut["fsw_Hz"] = fsw;
        computedOut["ton_s"] = ton;

        specOut = QJsonObject{
            {"title", QString("Buck Converter (%1V -> %2V @ %3Hz)")
                .arg(QString::number(vin, 'g', 3), QString::number(vout, 'g', 3), formatEngValue(fsw))},
            {"page", "A4"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vin, "V")}, {"x", 80}, {"y", 220}},
                QJsonObject{{"ref", "VDRV"}, {"type", "Voltage_Source_Pulse"}, {"value", pwmStr}, {"x", 80}, {"y", 360}},
                QJsonObject{{"ref", "M1"}, {"type", "Transistor_NMOS"}, {"value", "NMOS_PWR"}, {"x", 220}, {"y", 180}},
                QJsonObject{{"ref", "D1"}, {"type", "Diode"}, {"value", "SCHOTTKY"}, {"x", 320}, {"y", 280}, {"rot", 270}},
                QJsonObject{{"ref", "L1"}, {"type", "Inductor"}, {"value", formatEngValue(l, "H")}, {"x", 420}, {"y", 180}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", formatEngValue(c, "F")}, {"x", 540}, {"y", 260}, {"rot", 90}},
                QJsonObject{{"ref", "RLOAD"}, {"type", "Resistor"}, {"value", formatEngValue(rload)}, {"x", 640}, {"y", 260}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"V1.1", "M1.1"},
                QJsonArray{"VDRV.1", "M1.2"},
                QJsonArray{"M1.3", "L1.1"},
                QJsonArray{"L1.1", "D1.2"},
                QJsonArray{"L1.2", "C1.1"},
                QJsonArray{"C1.1", "RLOAD.1"}
            }},
            {"nets", QJsonObject{
                {"VIN", QJsonArray{"V1.1"}},
                {"SW", QJsonArray{"L1.1"}},
                {"VOUT", QJsonArray{"RLOAD.1"}},
                {"GND", QJsonArray{"V1.2", "VDRV.2", "D1.1", "C1.2", "RLOAD.2"}}
            }},
            {"directives", QJsonArray{
                ".model NMOS_PWR NMOS(Vto=2.5 Kp=20 Rd=0.05 Rs=0.05)",
                ".model SCHOTTKY D(Is=1e-6 N=1.05 Rs=0.05)",
                QString(".tran %1 %2").arg(formatEngValue(period / 20.0), formatEngValue(period * 100.0))
            }}
        };
        return true;
    }

    if (name == "hbridge-spwm") {
        double vbus = 0, fsw = 0, rload = 0, l = 0, c = 0;
        if (!paramVal("vbus", "24", vbus) || !paramVal("fsw", "20k", fsw) ||
            !paramVal("rload", "8", rload) || !paramVal("l", "1m", l) || !paramVal("c", "2.2u", c)) return false;
        if (vbus <= 0.0 || fsw <= 0.0) {
            errOut = "hbridge-spwm requires vbus > 0 and fsw > 0";
            return false;
        }
        const double period = 1.0 / fsw;
        const QString pwmA = QString("PULSE(0 %1 0 100n 100n %2 %3)")
            .arg(QString::number(vbus + 10.0, 'g', 4), formatEngValue(period * 0.48), formatEngValue(period));
        const QString pwmB = QString("PULSE(0 %1 %2 100n 100n %3 %4)")
            .arg(QString::number(vbus + 10.0, 'g', 4), formatEngValue(period * 0.5),
                 formatEngValue(period * 0.48), formatEngValue(period));

        computedOut["vbus_V"] = vbus;
        computedOut["fsw_Hz"] = fsw;
        computedOut["rload_ohm"] = rload;
        computedOut["l_H"] = l;
        computedOut["c_F"] = c;

        specOut = QJsonObject{
            {"title", QString("H-Bridge SPWM Inverter (%1V @ %2Hz)").arg(QString::number(vbus, 'g', 3), formatEngValue(fsw))},
            {"page", "A3"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "VBUS"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vbus, "V")}, {"x", 80}, {"y", 240}},
                QJsonObject{{"ref", "VDRV_A"}, {"type", "Voltage_Source_Pulse"}, {"value", pwmA}, {"x", 80}, {"y", 400}},
                QJsonObject{{"ref", "VDRV_B"}, {"type", "Voltage_Source_Pulse"}, {"value", pwmB}, {"x", 80}, {"y", 520}},
                QJsonObject{{"ref", "M1"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 260}, {"y", 160}},
                QJsonObject{{"ref", "M2"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 260}, {"y", 340}},
                QJsonObject{{"ref", "M3"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 560}, {"y", 160}},
                QJsonObject{{"ref", "M4"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 560}, {"y", 340}},
                QJsonObject{{"ref", "L1"}, {"type", "Inductor"}, {"value", formatEngValue(l, "H")}, {"x", 380}, {"y", 240}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", formatEngValue(c, "F")}, {"x", 480}, {"y", 240}, {"rot", 90}},
                QJsonObject{{"ref", "RLOAD"}, {"type", "Resistor"}, {"value", formatEngValue(rload)}, {"x", 440}, {"y", 320}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"M1.3", "M2.1"},
                QJsonArray{"M3.3", "M4.1"},
                QJsonArray{"M1.3", "L1.1"},
                QJsonArray{"L1.2", "C1.1"},
                QJsonArray{"L1.2", "RLOAD.1"},
                QJsonArray{"RLOAD.2", "M3.3"}
            }},
            {"nets", QJsonObject{
                {"VBUS", QJsonArray{"VBUS.1", "M1.1", "M3.1"}},
                {"DRV_A", QJsonArray{"VDRV_A.1", "M1.2", "M4.2"}},
                {"DRV_B", QJsonArray{"VDRV_B.1", "M2.2", "M3.2"}},
                {"SW_A", QJsonArray{"L1.1"}},
                {"VOUT", QJsonArray{"L1.2"}},
                {"GND", QJsonArray{"VBUS.2", "VDRV_A.2", "VDRV_B.2", "M2.3", "M4.3", "C1.2"}}
            }},
            {"directives", QJsonArray{
                ".model IRFZ44N NMOS(Vto=3.0 Kp=30 Rd=0.02 Rs=0.02)",
                QString(".tran %1 %2").arg(formatEngValue(period / 20.0), formatEngValue(period * 40.0))
            }}
        };
        return true;
    }

    if (name == "classd-amp") {
        const QString mcu = paramStr("mcu", "ATmega328P");
        const QString hexPath = paramStr("hex", "");
        double vcc = 0, vbus = 0, rload = 0, l = 0, c = 0;
        if (!paramVal("vcc", "5", vcc) || !paramVal("vbus", "12", vbus) ||
            !paramVal("rload", "8", rload) || !paramVal("l", "22u", l) || !paramVal("c", "1u", c)) return false;

        computedOut["mcu"] = mcu;
        computedOut["vcc_V"] = vcc;
        computedOut["vbus_V"] = vbus;
        computedOut["rload_ohm"] = rload;
        computedOut["fc_Hz"] = 1.0 / (2.0 * kPi * std::sqrt(l * c));
        if (!hexPath.isEmpty()) computedOut["firmware_hex"] = hexPath;

        QJsonObject mcuProps;
        if (!hexPath.isEmpty()) mcuProps["firmwarePath"] = hexPath;

        specOut = QJsonObject{
            {"title", QString("Mixed-Signal %1 Class-D Audio Amp (%2V)").arg(mcu, QString::number(vbus, 'g', 3))},
            {"page", "A3"},
            {"components", QJsonArray{
                QJsonObject{{"ref", "U1"}, {"type", "AvrMicrocontroller"}, {"value", mcu}, {"x", 220}, {"y", 260}, {"props", mcuProps}},
                QJsonObject{{"ref", "V1"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vcc, "V")}, {"x", 80}, {"y", 180}},
                QJsonObject{{"ref", "VBUS"}, {"type", "Voltage_Source_DC"}, {"value", formatEngValue(vbus, "V")}, {"x", 80}, {"y", 340}},
                QJsonObject{{"ref", "M1"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 440}, {"y", 180}},
                QJsonObject{{"ref", "M2"}, {"type", "Transistor_NMOS"}, {"value", "IRFZ44N"}, {"x", 440}, {"y", 340}},
                QJsonObject{{"ref", "L1"}, {"type", "Inductor"}, {"value", formatEngValue(l, "H")}, {"x", 560}, {"y", 240}},
                QJsonObject{{"ref", "C1"}, {"type", "Capacitor"}, {"value", formatEngValue(c, "F")}, {"x", 680}, {"y", 300}, {"rot", 90}},
                QJsonObject{{"ref", "RLOAD"}, {"type", "Resistor"}, {"value", formatEngValue(rload)}, {"x", 780}, {"y", 300}, {"rot", 90}}
            }},
            {"wires", QJsonArray{
                QJsonArray{"M1.3", "M2.1"},
                QJsonArray{"M1.3", "L1.1"},
                QJsonArray{"L1.2", "C1.1"},
                QJsonArray{"C1.1", "RLOAD.1"}
            }},
            {"nets", QJsonObject{
                {"VCC", QJsonArray{"V1.1"}},
                {"VBUS", QJsonArray{"VBUS.1", "M1.1"}},
                {"SW", QJsonArray{"L1.1"}},
                {"VOUT", QJsonArray{"RLOAD.1"}},
                {"GND", QJsonArray{"V1.2", "VBUS.2", "M2.3", "C1.2", "RLOAD.2"}}
            }},
            {"directives", QJsonArray{
                ".model IRFZ44N NMOS(Vto=3.0 Kp=30 Rd=0.02 Rs=0.02)",
                ".tran 1u 5m"
            }}
        };
        return true;
    }

    errOut = QString("Unknown template '%1'. Run 'viora schematic-template --list' to see available templates.").arg(tmplName);
    return false;
}

class SchematicTemplateCommand : public CLICommand {
public:
    QString name() const override { return "schematic-template"; }
    QString description() const override {
        return "Generate a parametric circuit schematic from a built-in engineering template.";
    }
    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("list", "List all available parametric templates"));
        parser.addOption(QCommandLineOption({"o", "out"}, "Output .flxsch file path", "file"));
        parser.addOption(QCommandLineOption("param", "Template parameter key=val (repeatable)", "key=val"));
        parser.addOption(QCommandLineOption("erc", "Run ERC after generating"));
        parser.addOption(QCommandLineOption("render", "Also render schematic to PNG", "png"));
        parser.addOption(QCommandLineOption("netlist", "Also export SPICE netlist to file", "cir"));
        parser.addOption(QCommandLineOption("simulate", "Also run SPICE simulation and include waveform stats"));
        parser.addOption(QCommandLineOption({"a", "analysis"}, "Analysis for --simulate (op|tran|ac)", "type", "op"));
        parser.addOption(QCommandLineOption("step", "Transient step for --simulate", "time", "100u"));
        parser.addOption(QCommandLineOption("stop", "Transient stop time for --simulate", "time", "10m"));
        parser.addOption(QCommandLineOption("dry-run", "Compute values and validate without writing files"));
    }
    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"template-name"}},
            {"options", QJsonObject{
                {"list", "bool"}, {"out", "file.flxsch"}, {"param", "array[key=val]"},
                {"erc", "bool"}, {"render", "out.png"}, {"netlist", "out.cir"},
                {"simulate", "bool"}, {"analysis", "op|tran|ac"}, {"step", "string"}, {"stop", "string"},
                {"dry-run", "bool"}, {"json", "bool"}
            }}
        };
    }
    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"template", "string"}, {"file", "string"}, {"computed", "object"},
            {"components", "int"}, {"wires", "int"}, {"labels", "int"},
            {"simulation", "object"}, {"dryRun", "bool"}
        };
    }
    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (parser.isSet("list") || args.isEmpty()) {
            const auto tmpls = availableTemplates();
            if (parser.isSet("json")) {
                QJsonArray arr;
                for (const auto& t : tmpls) {
                    QJsonObject paramsObj;
                    for (auto it = t.defaultParams.begin(); it != t.defaultParams.end(); ++it) {
                        paramsObj[it.key()] = it.value();
                    }
                    arr.append(QJsonObject{
                        {"name", t.name},
                        {"description", t.description},
                        {"defaults", paramsObj}
                    });
                }
                printJsonValue(QJsonObject{{"templates", arr}});
                return 0;
            }
            for (const auto& t : tmpls) {
                QStringList ps;
                for (auto it = t.defaultParams.begin(); it != t.defaultParams.end(); ++it) {
                    ps << QString("%1=%2").arg(it.key(), it.value());
                }
                std::cout << t.name.toStdString() << "  - " << t.description.toStdString()
                          << "\n    defaults: " << ps.join(", ").toStdString() << "\n";
            }
            return parser.isSet("list") ? 0 : 1;
        }

        const QString tmplName = args.at(0);
        const QString outPath = parser.value("out").trimmed();
        const bool dryRun = parser.isSet("dry-run");
        if (!dryRun && outPath.isEmpty()) {
            std::cerr << "Error: Output path required (-o <out.flxsch>) unless --dry-run is set." << std::endl;
            return 1;
        }

        QMap<QString, QString> userParams;
        for (const QString& kv : parser.values("param")) {
            const int eq = kv.indexOf('=');
            if (eq <= 0) {
                std::cerr << "Error: Invalid --param '" << kv.toStdString() << "'. Expected key=val." << std::endl;
                return 1;
            }
            userParams[kv.left(eq).trimmed().toLower()] = kv.mid(eq + 1).trimmed();
        }

        QJsonObject spec, computed;
        QString err;
        if (!generateTemplateSpec(tmplName, userParams, spec, computed, err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        QGraphicsScene scene;
        LoadedSchematic meta;
        BuildReport report;
        if (!buildSchematicFromSpec(spec, &scene, meta,
                                    false, parser.isSet("erc"),
                                    parser.value("render").trimmed(),
                                    parser.value("netlist").trimmed(),
                                    outPath, dryRun, report)) {
            std::cerr << "Error generating template schematic: " << report.error.toStdString() << std::endl;
            return 1;
        }

        QJsonObject simObj;
        bool simOk = true;
        if (!dryRun && parser.isSet("simulate")) {
            simObj = runInlineSimulation(outPath, parser.value("analysis"),
                                         parser.value("step"), parser.value("stop"));
            simOk = simObj.value("ok").toBool(false);
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["template"] = tmplName;
            out["file"] = outPath;
            out["computed"] = computed;
            out["components"] = report.componentsAdded;
            out["wires"] = report.wiresAdded;
            out["labels"] = report.labelsAdded;
            out["directives"] = report.directivesAdded;
            if (parser.isSet("erc")) out["erc"] = report.ercViolations;
            if (!report.renderedPng.isEmpty()) out["renderedPng"] = report.renderedPng;
            if (!report.exportedNetlist.isEmpty()) out["exportedNetlist"] = report.exportedNetlist;
            if (!simObj.isEmpty()) out["simulation"] = simObj;
            out["dryRun"] = dryRun;
            printJsonValue(out);
        } else {
            printInfoStd(std::string(dryRun ? "[dry-run] Generated template " : "Generated ") +
                         tmplName.toStdString() + " -> " + outPath.toStdString());
        }
        return simOk ? 0 : 1;
    }
};

} // namespace

void registerSchematicCreateCommands() {
    auto& reg = CommandRegistry::instance();
    reg.registerCommand(std::make_unique<SchematicPartsCommand>());
    reg.registerCommand(std::make_unique<SchematicNewCommand>());
    reg.registerCommand(std::make_unique<SchematicAddCommand>());
    reg.registerCommand(std::make_unique<SchematicConnectCommand>());
    reg.registerCommand(std::make_unique<SchematicLabelCommand>());
    reg.registerCommand(std::make_unique<SchematicEditCommand>());
    reg.registerCommand(std::make_unique<SchematicRmCommand>());
    reg.registerCommand(std::make_unique<SchematicBuildCommand>());
    reg.registerCommand(std::make_unique<SchematicTemplateCommand>());
}
