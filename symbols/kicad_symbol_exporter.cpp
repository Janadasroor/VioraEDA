/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "kicad_symbol_exporter.h"

#include <QJsonArray>
#include <QMap>
#include <QPair>
#include <QSaveFile>
#include <QTextStream>
#include <cmath>

using Flux::Model::SymbolDefinition;
using Flux::Model::SymbolPrimitive;

namespace {

constexpr double kKiCadScale = 10.0;

QString escapeQuoted(const QString& s) {
    QString out = s;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    out.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    return out;
}

QString fmtNum(double v) {
    if (std::abs(v) < 1e-6) v = 0.0;
    QString s = QString::number(v, 'f', 4);
    while (s.contains(QLatin1Char('.')) && (s.endsWith(QLatin1Char('0')) || s.endsWith(QLatin1Char('.')))) {
        s.chop(1);
    }
    return s.isEmpty() ? QStringLiteral("0") : s;
}

QString mapElectricalTypeToKiCad(const QString& raw) {
    QString t = raw.trimmed().toLower();
    t.remove(QLatin1Char(' '));
    t.remove(QLatin1Char('-'));
    t.remove(QLatin1Char('_'));
    if (t == "input") return QStringLiteral("input");
    if (t == "output") return QStringLiteral("output");
    if (t == "bidirectional") return QStringLiteral("bidirectional");
    if (t == "tristate") return QStringLiteral("tri_state");
    if (t == "powerinput" || t == "power") return QStringLiteral("power_in");
    if (t == "poweroutput") return QStringLiteral("power_out");
    if (t == "opencollector") return QStringLiteral("open_collector");
    if (t == "openemitter") return QStringLiteral("open_emitter");
    if (t == "unconnected" || t == "notconnected" || t == "nc") return QStringLiteral("no_connect");
    if (t == "free") return QStringLiteral("free");
    return QStringLiteral("passive");
}

QString mapPinShapeToKiCad(const QString& raw) {
    QString s = raw.trimmed().toLower();
    s.remove(QLatin1Char(' '));
    s.remove(QLatin1Char('-'));
    s.remove(QLatin1Char('_'));
    if (s == "inverted") return QStringLiteral("inverted");
    if (s == "clock") return QStringLiteral("clock");
    if (s == "invertedclock") return QStringLiteral("inverted_clock");
    if (s == "inputlow") return QStringLiteral("input_low");
    if (s == "clocklow") return QStringLiteral("clock_low");
    if (s == "outputlow") return QStringLiteral("output_low");
    if (s == "edgeclockhigh") return QStringLiteral("edge_clock_high");
    if (s == "nonlogic") return QStringLiteral("non_logic");
    return QStringLiteral("line");
}

int orientationToKiCadAngle(const QString& orient) {
    if (orient == "Up") return 90;
    if (orient == "Left") return 180;
    if (orient == "Down") return 270;
    return 0; // Right
}

QString strokeTypeToKiCad(const QString& style) {
    const QString s = style.trimmed().toLower();
    if (s == "dash") return QStringLiteral("dash");
    if (s == "dot") return QStringLiteral("dot");
    if (s == "dashdot") return QStringLiteral("dash_dot");
    return QStringLiteral("default");
}

QString pinNumberString(const SymbolPrimitive& prim) {
    const QJsonValue numVal = prim.data.value("number");
    if (numVal.isString() && !numVal.toString().trimmed().isEmpty()) {
        return numVal.toString().trimmed();
    }
    const QString alt = prim.data.value("num").toString().trimmed();
    if (!alt.isEmpty()) return alt;
    return QString::number(numVal.toInt());
}

void writePrimitive(QTextStream& out, const SymbolPrimitive& prim, const QString& indent) {
    const double strokeW = prim.data.contains("lineWidth")
        ? prim.data.value("lineWidth").toDouble(1.5) / kKiCadScale
        : prim.data.value("width").toDouble(1.5) / kKiCadScale;
    const QString strokeStyle = strokeTypeToKiCad(
        prim.data.contains("lineStyle") ? prim.data.value("lineStyle").toString() : prim.data.value("style").toString());
    const QString fillStr = prim.data.value("filled").toBool() ? QStringLiteral("background") : QStringLiteral("none");

    switch (prim.type) {
        case SymbolPrimitive::Rect: {
            const double x = prim.data.value("x").toDouble() / kKiCadScale;
            const double y = -prim.data.value("y").toDouble() / kKiCadScale;
            const double w = (prim.data.contains("width") ? prim.data.value("width").toDouble() : prim.data.value("w").toDouble()) / kKiCadScale;
            const double h = (prim.data.contains("height") ? prim.data.value("height").toDouble() : prim.data.value("h").toDouble()) / kKiCadScale;
            out << indent << "(rectangle (start " << fmtNum(x) << " " << fmtNum(y)
                << ") (end " << fmtNum(x + w) << " " << fmtNum(y - h) << ")\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type " << fillStr << "))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Line: {
            const double x1 = prim.data.value("x1").toDouble() / kKiCadScale;
            const double y1 = -prim.data.value("y1").toDouble() / kKiCadScale;
            const double x2 = prim.data.value("x2").toDouble() / kKiCadScale;
            const double y2 = -prim.data.value("y2").toDouble() / kKiCadScale;
            out << indent << "(polyline\n"
                << indent << "  (pts (xy " << fmtNum(x1) << " " << fmtNum(y1) << ") (xy " << fmtNum(x2) << " " << fmtNum(y2) << "))\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type none))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Polygon: {
            const QJsonArray pts = prim.data.value("points").toArray();
            if (pts.size() < 2) break;
            out << indent << "(polyline\n" << indent << "  (pts";
            for (const QJsonValue& v : pts) {
                const QJsonObject o = v.toObject();
                out << " (xy " << fmtNum(o.value("x").toDouble() / kKiCadScale)
                    << " " << fmtNum(-o.value("y").toDouble() / kKiCadScale) << ")";
            }
            // Close polygon explicitly if filled or >2 vertices
            if (pts.size() >= 3) {
                const QJsonObject first = pts.first().toObject();
                const QJsonObject last = pts.last().toObject();
                if (first.value("x").toDouble() != last.value("x").toDouble() ||
                    first.value("y").toDouble() != last.value("y").toDouble()) {
                    out << " (xy " << fmtNum(first.value("x").toDouble() / kKiCadScale)
                        << " " << fmtNum(-first.value("y").toDouble() / kKiCadScale) << ")";
                }
            }
            out << ")\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type " << fillStr << "))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Circle: {
            const double cx = (prim.data.contains("centerX") ? prim.data.value("centerX").toDouble() : prim.data.value("cx").toDouble()) / kKiCadScale;
            const double cy = -(prim.data.contains("centerY") ? prim.data.value("centerY").toDouble() : prim.data.value("cy").toDouble()) / kKiCadScale;
            const double r = (prim.data.contains("radius") ? prim.data.value("radius").toDouble() : prim.data.value("r").toDouble()) / kKiCadScale;
            out << indent << "(circle (center " << fmtNum(cx) << " " << fmtNum(cy)
                << ") (radius " << fmtNum(r) << ")\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type " << fillStr << "))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Arc: {
            const double x = prim.data.value("x").toDouble();
            const double y = prim.data.value("y").toDouble();
            const double w = prim.data.contains("width") ? prim.data.value("width").toDouble() : prim.data.value("w").toDouble();
            const double h = prim.data.contains("height") ? prim.data.value("height").toDouble() : prim.data.value("h").toDouble();
            const double cx = x + w * 0.5;
            const double cy = y + h * 0.5;
            const double rx = std::abs(w * 0.5);
            const double ry = std::abs(h * 0.5);
            double startDeg = prim.data.value("startAngle").toDouble();
            double spanDeg = prim.data.value("spanAngle").toDouble();
            if (std::abs(startDeg) >= 360.0 || std::abs(spanDeg) >= 360.0) {
                startDeg /= 16.0;
                spanDeg /= 16.0;
            }
            const double midDeg = startDeg + spanDeg * 0.5;
            const double endDeg = startDeg + spanDeg;
            auto ptAt = [&](double deg) -> QPair<double, double> {
                const double rad = deg * M_PI / 180.0;
                const double px = cx + rx * std::cos(rad);
                const double py = cy - ry * std::sin(rad);
                return {px / kKiCadScale, -py / kKiCadScale};
            };
            const auto pStart = ptAt(startDeg);
            const auto pMid = ptAt(midDeg);
            const auto pEnd = ptAt(endDeg);
            out << indent << "(arc (start " << fmtNum(pStart.first) << " " << fmtNum(pStart.second)
                << ") (mid " << fmtNum(pMid.first) << " " << fmtNum(pMid.second)
                << ") (end " << fmtNum(pEnd.first) << " " << fmtNum(pEnd.second) << ")\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type " << fillStr << "))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Bezier: {
            out << indent << "(bezier\n"
                << indent << "  (pts"
                << " (xy " << fmtNum(prim.data.value("x1").toDouble() / kKiCadScale) << " " << fmtNum(-prim.data.value("y1").toDouble() / kKiCadScale) << ")"
                << " (xy " << fmtNum(prim.data.value("x2").toDouble() / kKiCadScale) << " " << fmtNum(-prim.data.value("y2").toDouble() / kKiCadScale) << ")"
                << " (xy " << fmtNum(prim.data.value("x3").toDouble() / kKiCadScale) << " " << fmtNum(-prim.data.value("y3").toDouble() / kKiCadScale) << ")"
                << " (xy " << fmtNum(prim.data.value("x4").toDouble() / kKiCadScale) << " " << fmtNum(-prim.data.value("y4").toDouble() / kKiCadScale) << ")"
                << ")\n"
                << indent << "  (stroke (width " << fmtNum(strokeW) << ") (type " << strokeStyle << "))\n"
                << indent << "  (fill (type none))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Text: {
            const QString text = prim.data.value("text").toString();
            const double x = prim.data.value("x").toDouble() / kKiCadScale;
            const double y = -prim.data.value("y").toDouble() / kKiCadScale;
            const double fontSize = prim.data.value("fontSize").toDouble(12.7) / kKiCadScale;
            const double rot = prim.data.value("rotation").toDouble(0.0);
            out << indent << "(text \"" << escapeQuoted(text) << "\" (at " << fmtNum(x) << " " << fmtNum(y) << " " << fmtNum(rot) << ")\n"
                << indent << "  (effects (font (size " << fmtNum(fontSize) << " " << fmtNum(fontSize) << ")))\n"
                << indent << ")\n";
            break;
        }
        case SymbolPrimitive::Pin: {
            const QString elec = mapElectricalTypeToKiCad(prim.data.value("electricalType").toString("Passive"));
            const QString shape = mapPinShapeToKiCad(prim.data.value("pinShape").toString("Line"));
            const double x = prim.data.value("x").toDouble() / kKiCadScale;
            const double y = -prim.data.value("y").toDouble() / kKiCadScale;
            const int angle = orientationToKiCadAngle(prim.data.value("orientation").toString("Right"));
            const double len = prim.data.value("length").toDouble(20.0) / kKiCadScale;
            const QString name = prim.data.value("name").toString();
            const QString num = pinNumberString(prim);
            const double nameSize = prim.data.value("nameSize").toDouble(12.7) / kKiCadScale;
            const double numSize = prim.data.value("numSize").toDouble(12.7) / kKiCadScale;
            const bool visible = prim.data.value("visible").toBool(true);
            const bool hideName = prim.data.value("hideName").toBool(false);
            const bool hideNum = prim.data.value("hideNum").toBool(false);

            out << indent << "(pin " << elec << " " << shape << " (at " << fmtNum(x) << " " << fmtNum(y) << " " << angle << ") (length " << fmtNum(len) << ")";
            if (!visible) out << " hide";
            out << "\n";
            out << indent << "  (name \"" << escapeQuoted(name) << "\" (effects (font (size " << fmtNum(nameSize) << " " << fmtNum(nameSize) << "))"
                << (hideName ? " hide" : "") << "))\n";
            out << indent << "  (number \"" << escapeQuoted(num) << "\" (effects (font (size " << fmtNum(numSize) << " " << fmtNum(numSize) << "))"
                << (hideNum ? " hide" : "") << "))\n";
            out << indent << ")\n";
            break;
        }
        default:
            break;
    }
}

} // namespace

QString KicadSymbolExporter::toSExpr(const SymbolDefinition& symbol) {
    QString outStr;
    QTextStream out(&outStr);

    const QString symName = symbol.name().isEmpty() ? QStringLiteral("Unnamed") : symbol.name();
    const QString refPrefix = symbol.referencePrefix().isEmpty() ? QStringLiteral("U") : symbol.referencePrefix();

    out << "  (symbol \"" << escapeQuoted(symName) << "\"";
    if (symbol.isPowerSymbol()) {
        out << " (power)";
    }
    out << " (in_bom yes) (on_board yes)\n";

    // Standard KiCad properties
    const QPointF refPos = symbol.referencePos();
    const QPointF valPos = symbol.namePos();
    out << "    (property \"Reference\" \"" << escapeQuoted(refPrefix)
        << "\" (at " << fmtNum(refPos.x() / kKiCadScale) << " " << fmtNum(-refPos.y() / kKiCadScale) << " 0)\n"
        << "      (effects (font (size 1.27 1.27)))\n"
        << "    )\n";
    out << "    (property \"Value\" \"" << escapeQuoted(symName)
        << "\" (at " << fmtNum(valPos.x() / kKiCadScale) << " " << fmtNum(-valPos.y() / kKiCadScale) << " 0)\n"
        << "      (effects (font (size 1.27 1.27)))\n"
        << "    )\n";
    out << "    (property \"Footprint\" \"" << escapeQuoted(symbol.defaultFootprint())
        << "\" (at 0 0 0)\n"
        << "      (effects (font (size 1.27 1.27)) hide)\n"
        << "    )\n";
    out << "    (property \"Datasheet\" \"" << escapeQuoted(symbol.datasheet())
        << "\" (at 0 0 0)\n"
        << "      (effects (font (size 1.27 1.27)) hide)\n"
        << "    )\n";
    if (!symbol.description().isEmpty()) {
        out << "    (property \"Description\" \"" << escapeQuoted(symbol.description())
            << "\" (at 0 0 0)\n"
            << "      (effects (font (size 1.27 1.27)) hide)\n"
            << "    )\n";
    }
    if (!symbol.footprintFilters().isEmpty()) {
        out << "    (property \"ki_fp_filters\" \"" << escapeQuoted(symbol.footprintFilters().join(QLatin1Char(' ')))
            << "\" (at 0 0 0)\n"
            << "      (effects (font (size 1.27 1.27)) hide)\n"
            << "    )\n";
    }
    const auto custom = symbol.customFields();
    for (auto it = custom.constBegin(); it != custom.constEnd(); ++it) {
        out << "    (property \"" << escapeQuoted(it.key()) << "\" \"" << escapeQuoted(it.value())
            << "\" (at 0 0 0)\n"
            << "      (effects (font (size 1.27 1.27)) hide)\n"
            << "    )\n";
    }

    // Group primitives by (unit, bodyStyle)
    QMap<QPair<int, int>, QList<SymbolPrimitive>> groups;
    for (const SymbolPrimitive& prim : symbol.effectivePrimitives()) {
        const int u = qMax(0, prim.unit());
        const int s = qMax(0, prim.bodyStyle());
        groups[{u, s}].append(prim);
    }

    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        const int u = it.key().first;
        const int s = it.key().second;
        out << "    (symbol \"" << escapeQuoted(symName) << "_" << u << "_" << s << "\"\n";
        for (const SymbolPrimitive& prim : it.value()) {
            writePrimitive(out, prim, QStringLiteral("      "));
        }
        out << "    )\n";
    }

    out << "  )\n";
    return outStr;
}

bool KicadSymbolExporter::exportSymbol(const SymbolDefinition& symbol, const QString& filePath, QString* error) {
    return exportLibrary(QList<SymbolDefinition>{symbol}, filePath, error);
}

bool KicadSymbolExporter::exportLibrary(const QList<SymbolDefinition>& symbols, const QString& filePath, QString* error) {
    if (filePath.isEmpty()) {
        if (error) *error = QStringLiteral("Empty output path.");
        return false;
    }

    QString content;
    QTextStream out(&content);
    out << "(kicad_symbol_lib\n"
        << "  (version 20231120)\n"
        << "  (generator \"VioraEDA\")\n"
        << "  (generator_version \"1.0\")\n";

    for (const SymbolDefinition& sym : symbols) {
        out << toSExpr(sym);
    }
    out << ")\n";

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray utf8 = content.toUtf8();
    if (file.write(utf8) != utf8.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}
