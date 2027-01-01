/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_commands.h"
#include "common.h"
#include "../command_registry.h"
#include "footprints/models/footprint_definition.h"
#include "footprints/models/footprint_primitive.h"
#include "footprints/models/footprint_schema.h"
#include "footprints/kicad_footprint_importer.h"
#include "footprints/footprint_library.h"
#include "footprints/footprint_wizard.h"
#include "footprints/analysis/footprint_engine.h"

#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QFileInfo>
#include <QDir>
#include <QPainter>
#include <QPainterPath>
#include <QImage>
#include <QLineF>
#include <QRegularExpression>
#include <QTextStream>
#include <iostream>
#include <cmath>
#include <algorithm>
#include <qmath.h>

using Flux::Model::FootprintDefinition;
using Flux::Model::FootprintPrimitive;
using Flux::Model::Footprint3DModel;

namespace {

constexpr int kMaxRenderDimension = 8192;

QString sanitizeFileName(const QString& name) {
    QString clean = name;
    static const QRegularExpression forbidden(QStringLiteral(R"([/\\:*?"<>|])"));
    clean.replace(forbidden, QStringLiteral("_"));
    clean = clean.trimmed();
    if (clean.isEmpty()) {
        clean = QStringLiteral("footprint");
    }
    return clean;
}

QString escapeSExprString(const QString& value) {
    QString out;
    out.reserve(value.size() + 4);
    for (QChar ch : value) {
        if (ch == QLatin1Char('\\')) {
            out += QStringLiteral("\\\\");
        } else if (ch == QLatin1Char('"')) {
            out += QStringLiteral("\\\"");
        } else if (ch == QLatin1Char('\n')) {
            out += QStringLiteral("\\n");
        } else if (ch == QLatin1Char('\r')) {
            out += QStringLiteral("\\r");
        } else if (ch == QLatin1Char('\t')) {
            out += QStringLiteral("\\t");
        } else {
            out += ch;
        }
    }
    return out;
}

QString fmtNum(double v) {
    if (std::abs(v) < 1e-12) return QStringLiteral("0");
    return QString::number(v, 'g', 6);
}

QString layerToKicadString(FootprintPrimitive::Layer layer) {
    switch (layer) {
    case FootprintPrimitive::Top_Copper:        return QStringLiteral("F.Cu");
    case FootprintPrimitive::Bottom_Copper:     return QStringLiteral("B.Cu");
    case FootprintPrimitive::Top_Silkscreen:    return QStringLiteral("F.SilkS");
    case FootprintPrimitive::Bottom_Silkscreen: return QStringLiteral("B.SilkS");
    case FootprintPrimitive::Top_SolderMask:    return QStringLiteral("F.Mask");
    case FootprintPrimitive::Bottom_SolderMask: return QStringLiteral("B.Mask");
    case FootprintPrimitive::Top_SolderPaste:   return QStringLiteral("F.Paste");
    case FootprintPrimitive::Bottom_SolderPaste:return QStringLiteral("B.Paste");
    case FootprintPrimitive::Top_Adhesive:      return QStringLiteral("F.Adhes");
    case FootprintPrimitive::Bottom_Adhesive:   return QStringLiteral("B.Adhes");
    case FootprintPrimitive::Top_Courtyard:     return QStringLiteral("F.CrtYd");
    case FootprintPrimitive::Bottom_Courtyard:  return QStringLiteral("B.CrtYd");
    case FootprintPrimitive::Top_Fabrication:   return QStringLiteral("F.Fab");
    case FootprintPrimitive::Bottom_Fabrication:return QStringLiteral("B.Fab");
    case FootprintPrimitive::Inner_Copper_1:    return QStringLiteral("In1.Cu");
    case FootprintPrimitive::Inner_Copper_2:    return QStringLiteral("In2.Cu");
    case FootprintPrimitive::Inner_Copper_3:    return QStringLiteral("In3.Cu");
    case FootprintPrimitive::Inner_Copper_4:    return QStringLiteral("In4.Cu");
    }
    return QStringLiteral("F.SilkS");
}

bool saveFootprintJsonAtomic(const FootprintDefinition& fp, const QString& outPath, QString* errOut = nullptr) {
    QFileInfo fi(outPath);
    QDir parent = fi.dir();
    if (!parent.exists() && !parent.mkpath(QStringLiteral("."))) {
        if (errOut) *errOut = QStringLiteral("Cannot create output directory: %1").arg(parent.absolutePath());
        return false;
    }
    QSaveFile outFile(outPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        if (errOut) *errOut = QStringLiteral("Cannot open file for writing: %1").arg(outPath);
        return false;
    }
    QJsonDocument doc(fp.toJson());
    const QByteArray payload = doc.toJson(QJsonDocument::Indented);
    if (outFile.write(payload) != payload.size() || !outFile.commit()) {
        if (errOut) *errOut = QStringLiteral("Failed to save JSON file: %1").arg(outPath);
        return false;
    }
    return true;
}

bool loadFootprintByFileOrName(const QString& input, FootprintDefinition& outFp, QString* sourceOut = nullptr, QString* errOut = nullptr) {
    QFileInfo fi(input);
    if (fi.exists() && fi.isFile()) {
        if (input.endsWith(QStringLiteral(".kicad_mod"), Qt::CaseInsensitive)) {
            FootprintDefinition fp = KicadFootprintImporter::importFootprint(input);
            if (!fp.isValid()) {
                if (errOut) *errOut = QStringLiteral("Failed to import KiCad footprint: %1").arg(input);
                return false;
            }
            if (fp.name().trimmed().isEmpty()) {
                fp.setName(fi.completeBaseName());
            }
            outFp = fp;
            if (sourceOut) *sourceOut = fi.absoluteFilePath();
            return true;
        }
        QFile file(input);
        if (!file.open(QIODevice::ReadOnly)) {
            if (errOut) *errOut = QStringLiteral("Cannot read footprint file: %1").arg(input);
            return false;
        }
        const QByteArray bytes = file.readAll();
        file.close();
        QJsonParseError parseError;
        QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            if (errOut) *errOut = QStringLiteral("Invalid footprint JSON: %1").arg(parseError.errorString());
            return false;
        }
        FootprintDefinition fp = FootprintDefinition::fromJson(doc.object());
        if (fp.name().trimmed().isEmpty()) {
            fp.setName(fi.completeBaseName());
        }
        outFp = fp;
        if (sourceOut) *sourceOut = fi.absoluteFilePath();
        return true;
    }

    FootprintLibraryManager::instance().initialize();
    if (FootprintLibraryManager::instance().hasFootprint(input)) {
        FootprintDefinition fp = FootprintLibraryManager::instance().findFootprint(input);
        if (fp.isValid()) {
            outFp = fp;
            if (sourceOut) *sourceOut = QStringLiteral("library:") + input;
            return true;
        }
    }

    if (errOut) *errOut = QStringLiteral("Footprint not found as file or in library: %1").arg(input);
    return false;
}

bool exportFootprintToKicadMod(const FootprintDefinition& fp, const QString& outPath, QString* errOut = nullptr) {
    QFileInfo fi(outPath);
    QDir parent = fi.dir();
    if (!parent.exists() && !parent.mkpath(QStringLiteral("."))) {
        if (errOut) *errOut = QStringLiteral("Cannot create output directory: %1").arg(parent.absolutePath());
        return false;
    }

    QString content;
    QTextStream s(&content);

    const QString fpName = fp.name().trimmed().isEmpty() ? QStringLiteral("Footprint") : fp.name().trimmed();
    s << "(footprint \"" << escapeSExprString(fpName) << "\" (version 20240108) (generator \"VioraEDA\") (layer \"F.Cu\")\n";
    if (!fp.description().trimmed().isEmpty()) {
        s << "  (descr \"" << escapeSExprString(fp.description()) << "\")\n";
    }
    if (!fp.keywords().isEmpty()) {
        s << "  (tags \"" << escapeSExprString(fp.keywords().join(' ')) << "\")\n";
    }

    // Collect Reference and Value from Text primitives (or emit defaults)
    bool hasRef = false;
    bool hasVal = false;
    for (const auto& prim : fp.primitives()) {
        if (prim.type != FootprintPrimitive::Text) continue;
        const QString text = prim.data.value("text").toString();
        const double x = prim.data.value("x").toDouble();
        const double y = prim.data.value("y").toDouble();
        const double h = prim.data.value("height").toDouble(1.0);
        const double rot = prim.data.value("rotation").toDouble(0.0);
        const QString layerStr = layerToKicadString(prim.layer);

        if (!hasRef && (text == QStringLiteral("REF**") || text == QStringLiteral("U?") || text == QStringLiteral("R?") || text == QStringLiteral("C?") || text == QStringLiteral("Reference"))) {
            s << "  (property \"Reference\" \"" << escapeSExprString(text) << "\" (at "
              << fmtNum(x) << " " << fmtNum(y) << " " << fmtNum(rot) << ") (layer \"" << layerStr
              << "\") (effects (font (size " << fmtNum(h) << " " << fmtNum(h) << ") (thickness 0.15))))\n";
            hasRef = true;
            continue;
        }
        if (!hasVal && (text == fpName || text == QStringLiteral("Value") || text == QStringLiteral("VAL**"))) {
            s << "  (property \"Value\" \"" << escapeSExprString(text) << "\" (at "
              << fmtNum(x) << " " << fmtNum(y) << " " << fmtNum(rot) << ") (layer \"" << layerStr
              << "\") (effects (font (size " << fmtNum(h) << " " << fmtNum(h) << ") (thickness 0.15))))\n";
            hasVal = true;
            continue;
        }
    }
    if (!hasRef) {
        s << "  (property \"Reference\" \"REF**\" (at 0 -2 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";
    }
    if (!hasVal) {
        s << "  (property \"Value\" \"" << escapeSExprString(fpName) << "\" (at 0 2 0) (layer \"F.Fab\") (effects (font (size 1 1) (thickness 0.15))))\n";
    }

    auto readStrokeW = [](const QJsonObject& d, bool allowWidthKey, double fallback = 0.15) {
        if (d.contains("lineWidth")) return d.value("lineWidth").toDouble(fallback);
        if (allowWidthKey && d.contains("width")) return d.value("width").toDouble(fallback);
        return fallback;
    };

    for (const auto& prim : fp.primitives()) {
        const QString layerStr = layerToKicadString(prim.layer);
        switch (prim.type) {
        case FootprintPrimitive::Line: {
            const double x1 = prim.data.value("x1").toDouble();
            const double y1 = prim.data.value("y1").toDouble();
            const double x2 = prim.data.value("x2").toDouble();
            const double y2 = prim.data.value("y2").toDouble();
            const double lw = readStrokeW(prim.data, true, 0.15);
            s << "  (fp_line (start " << fmtNum(x1) << " " << fmtNum(y1)
              << ") (end " << fmtNum(x2) << " " << fmtNum(y2)
              << ") (stroke (width " << fmtNum(lw) << ") (type solid)) (layer \"" << layerStr << "\"))\n";
            break;
        }
        case FootprintPrimitive::Rect: {
            const double x = prim.data.value("x").toDouble();
            const double y = prim.data.value("y").toDouble();
            const double w = prim.data.value("width").toDouble();
            const double h = prim.data.value("height").toDouble();
            const double lw = readStrokeW(prim.data, false, 0.15);
            const bool filled = prim.data.value("filled").toBool(false);
            s << "  (fp_rect (start " << fmtNum(x) << " " << fmtNum(y)
              << ") (end " << fmtNum(x + w) << " " << fmtNum(y + h)
              << ") (stroke (width " << fmtNum(lw) << ") (type solid)) (fill "
              << (filled ? "solid" : "none") << ") (layer \"" << layerStr << "\"))\n";
            break;
        }
        case FootprintPrimitive::Circle: {
            const double cx = prim.data.value("cx").toDouble();
            const double cy = prim.data.value("cy").toDouble();
            const double r = prim.data.value("radius").toDouble();
            const double lw = readStrokeW(prim.data, true, 0.15);
            const bool filled = prim.data.value("filled").toBool(false);
            s << "  (fp_circle (center " << fmtNum(cx) << " " << fmtNum(cy)
              << ") (end " << fmtNum(cx + r) << " " << fmtNum(cy)
              << ") (stroke (width " << fmtNum(lw) << ") (type solid)) (fill "
              << (filled ? "solid" : "none") << ") (layer \"" << layerStr << "\"))\n";
            break;
        }
        case FootprintPrimitive::Arc: {
            const double cx = prim.data.value("cx").toDouble();
            const double cy = prim.data.value("cy").toDouble();
            const double r = prim.data.value("radius").toDouble();
            const double startDeg = prim.data.value("startAngle").toDouble();
            const double spanDeg = prim.data.value("spanAngle").toDouble();
            const double midDeg = startDeg + spanDeg * 0.5;
            const double endDeg = startDeg + spanDeg;
            auto ptAt = [&](double deg) {
                const double rad = deg * M_PI / 180.0;
                return QPointF(cx + r * std::cos(rad), cy - r * std::sin(rad));
            };
            const QPointF p1 = ptAt(startDeg);
            const QPointF p2 = ptAt(midDeg);
            const QPointF p3 = ptAt(endDeg);
            const double lw = readStrokeW(prim.data, true, 0.15);
            s << "  (fp_arc (start " << fmtNum(p1.x()) << " " << fmtNum(p1.y())
              << ") (mid " << fmtNum(p2.x()) << " " << fmtNum(p2.y())
              << ") (end " << fmtNum(p3.x()) << " " << fmtNum(p3.y())
              << ") (stroke (width " << fmtNum(lw) << ") (type solid)) (layer \"" << layerStr << "\"))\n";
            break;
        }
        case FootprintPrimitive::Polygon: {
            const QJsonArray pts = prim.data.value("points").toArray();
            if (pts.isEmpty()) break;
            const double lw = readStrokeW(prim.data, true, 0.15);
            const bool filled = prim.data.value("filled").toBool(true);
            s << "  (fp_poly (pts";
            for (const auto& val : pts) {
                const QJsonObject pt = val.toObject();
                s << " (xy " << fmtNum(pt.value("x").toDouble()) << " " << fmtNum(pt.value("y").toDouble()) << ")";
            }
            s << ") (stroke (width " << fmtNum(lw) << ") (type solid)) (fill "
              << (filled ? "solid" : "none") << ") (layer \"" << layerStr << "\"))\n";
            break;
        }
        case FootprintPrimitive::Text: {
            const QString text = prim.data.value("text").toString();
            const double x = prim.data.value("x").toDouble();
            const double y = prim.data.value("y").toDouble();
            const double h = prim.data.value("height").toDouble(1.0);
            const double rot = prim.data.value("rotation").toDouble(0.0);
            if (text == QStringLiteral("REF**") || text == QStringLiteral("Reference") || text == QStringLiteral("Value") || text == fpName) {
                break;
            }
            s << "  (fp_text user \"" << escapeSExprString(text) << "\" (at "
              << fmtNum(x) << " " << fmtNum(y) << " " << fmtNum(rot) << ") (layer \"" << layerStr
              << "\") (effects (font (size " << fmtNum(h) << " " << fmtNum(h) << ") (thickness 0.15))))\n";
            break;
        }
        case FootprintPrimitive::Pad: {
            const QString num = prim.data.value("number").toString();
            const double px = prim.data.value("x").toDouble();
            const double py = prim.data.value("y").toDouble();
            const double w = prim.data.value("width").toDouble(1.0);
            const double h = prim.data.value("height").toDouble(1.0);
            const double rot = prim.data.value("rotation").toDouble(0.0);
            const double drill = prim.data.value("drill_size").toDouble(0.0);
            const double drillY = prim.data.value("drill_size_y").toDouble(drill);
            const QString rawType = prim.data.value("pad_type").toString().toLower();
            const QString rawShape = prim.data.value("shape").toString().toLower();
            const bool plated = prim.data.value("plated").toBool(true);

            QString kicadType = QStringLiteral("smd");
            if (rawType == QStringLiteral("npth") || rawType == QStringLiteral("np_thru_hole") || (!plated && drill > 0.0)) {
                kicadType = QStringLiteral("np_thru_hole");
            } else if (rawType == QStringLiteral("tht") || rawType == QStringLiteral("thru_hole") || drill > 0.0) {
                kicadType = QStringLiteral("thru_hole");
            }

            QString kicadShape = QStringLiteral("rect");
            if (rawShape == QStringLiteral("circle") || rawShape == QStringLiteral("round")) {
                kicadShape = QStringLiteral("circle");
            } else if (rawShape == QStringLiteral("oval") || rawShape == QStringLiteral("oblong")) {
                kicadShape = QStringLiteral("oval");
            } else if (rawShape == QStringLiteral("roundedrect") || rawShape == QStringLiteral("roundrect")) {
                kicadShape = QStringLiteral("roundrect");
            } else if (rawShape == QStringLiteral("trapezoid")) {
                kicadShape = QStringLiteral("trapezoid");
            } else if (rawShape == QStringLiteral("custom")) {
                kicadShape = QStringLiteral("custom");
            }

            s << "  (pad \"" << escapeSExprString(num) << "\" " << kicadType << " " << kicadShape
              << " (at " << fmtNum(px) << " " << fmtNum(py) << " " << fmtNum(rot)
              << ") (size " << fmtNum(w) << " " << fmtNum(h) << ")";

            if (drill > 0.0) {
                if (std::abs(drillY - drill) > 1e-5 && drillY > 0.0) {
                    s << " (drill oval " << fmtNum(drill) << " " << fmtNum(drillY) << ")";
                } else {
                    s << " (drill " << fmtNum(drill) << ")";
                }
            }

            if (kicadType == QStringLiteral("thru_hole")) {
                s << " (layers \"*.Cu\" \"*.Mask\")";
            } else if (kicadType == QStringLiteral("np_thru_hole")) {
                s << " (layers \"*.Cu\" \"*.Mask\")";
            } else if (prim.layer == FootprintPrimitive::Bottom_Copper) {
                s << " (layers \"B.Cu\" \"B.Paste\" \"B.Mask\")";
            } else {
                s << " (layers \"F.Cu\" \"F.Paste\" \"F.Mask\")";
            }

            if (kicadShape == QStringLiteral("roundrect")) {
                const double minDim = std::min(w, h);
                const double cr = prim.data.value("corner_radius").toDouble(minDim * 0.25);
                const double ratio = (minDim > 0.0) ? std::clamp(cr / minDim, 0.0, 0.5) : 0.25;
                s << " (roundrect_rratio " << fmtNum(ratio) << ")";
            }
            s << ")\n";
            break;
        }
        default:
            break;
        }
    }

    QList<Footprint3DModel> models = fp.models3D();
    if (models.isEmpty() && !fp.model3D().filename.trimmed().isEmpty()) {
        models.append(fp.model3D());
    }
    for (const auto& m : models) {
        if (m.filename.trimmed().isEmpty()) continue;
        s << "  (model \"" << escapeSExprString(m.filename) << "\"\n";
        s << "    (offset (xyz " << fmtNum(m.offset.x()) << " " << fmtNum(m.offset.y()) << " " << fmtNum(m.offset.z()) << "))\n";
        s << "    (scale (xyz " << fmtNum(m.scale.x()) << " " << fmtNum(m.scale.y()) << " " << fmtNum(m.scale.z()) << "))\n";
        s << "    (rotate (xyz " << fmtNum(m.rotation.x()) << " " << fmtNum(m.rotation.y()) << " " << fmtNum(m.rotation.z()) << "))\n";
        s << "  )\n";
    }

    s << ")\n";

    QSaveFile outFile(outPath);
    if (!outFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errOut) *errOut = QStringLiteral("Cannot open file for writing: %1").arg(outPath);
        return false;
    }
    const QByteArray bytes = content.toUtf8();
    if (outFile.write(bytes) != bytes.size() || !outFile.commit()) {
        if (errOut) *errOut = QStringLiteral("Failed to write KiCad footprint: %1").arg(outPath);
        return false;
    }
    return true;
}

QColor getFootprintLayerColor(Flux::Model::FootprintPrimitive::Layer layer) {
    switch (layer) {
    case Flux::Model::FootprintPrimitive::Top_Copper:
        return QColor(203, 75, 75); // red/copper
    case Flux::Model::FootprintPrimitive::Bottom_Copper:
        return QColor(31, 153, 93); // green/copper
    case Flux::Model::FootprintPrimitive::Top_Silkscreen:
        return QColor(240, 240, 200); // warm white/yellow
    case Flux::Model::FootprintPrimitive::Bottom_Silkscreen:
        return QColor(200, 150, 100);
    case Flux::Model::FootprintPrimitive::Top_SolderMask:
        return QColor(153, 51, 153, 120); // purple
    case Flux::Model::FootprintPrimitive::Bottom_SolderMask:
        return QColor(102, 51, 153, 120);
    case Flux::Model::FootprintPrimitive::Top_Courtyard:
        return QColor(255, 105, 180, 150); // pink
    case Flux::Model::FootprintPrimitive::Bottom_Courtyard:
        return QColor(255, 182, 193, 150);
    case Flux::Model::FootprintPrimitive::Top_Fabrication:
        return QColor(100, 149, 237); // cornflower blue
    case Flux::Model::FootprintPrimitive::Bottom_Fabrication:
        return QColor(70, 130, 180);
    default:
        return QColor(200, 200, 200); // light gray
    }
}

bool renderFootprintToPng(const FootprintDefinition& footprint, const QString& outPath, bool transparent = false, qreal scale = 20.0) {
    QRectF rect = footprint.boundingRect();
    if (rect.isNull() || rect.width() <= 0 || rect.height() <= 0) {
        rect = QRectF(-10, -10, 20, 20);
    }

    const qreal margin = 2.0; // 2mm margin
    const qreal worldW = rect.width() + margin * 2.0;
    const qreal worldH = rect.height() + margin * 2.0;
    qreal effScale = std::max<qreal>(scale, 0.1);
    if (worldW * effScale > kMaxRenderDimension || worldH * effScale > kMaxRenderDimension) {
        const qreal clampRatio = std::min(static_cast<qreal>(kMaxRenderDimension) / worldW,
                                          static_cast<qreal>(kMaxRenderDimension) / worldH);
        effScale = std::max<qreal>(clampRatio, 0.01);
    }

    const int imgW = std::clamp(qCeil(worldW * effScale), 1, kMaxRenderDimension);
    const int imgH = std::clamp(qCeil(worldH * effScale), 1, kMaxRenderDimension);
    QImage image(QSize(imgW, imgH), QImage::Format_ARGB32);
    if (image.isNull()) {
        return false;
    }
    image.fill(transparent ? Qt::transparent : QColor(30, 30, 30));

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    // Scale and translate to center the footprint in the image
    painter.scale(effScale, effScale);
    painter.translate(-rect.x() + margin, -rect.y() + margin);

    auto parsePoints = [](const QJsonArray& arr) {
        QPolygonF poly;
        for (const auto& val : arr) {
            QJsonObject pt = val.toObject();
            poly << QPointF(pt.value("x").toDouble(), pt.value("y").toDouble());
        }
        return poly;
    };

    auto getLineWidth = [](const QJsonObject& data, bool allowWidthFallback, qreal fallback = 0.15) {
        if (data.contains("lineWidth")) {
            return data.value("lineWidth").toDouble(fallback);
        }
        if (allowWidthFallback && data.contains("width")) {
            return data.value("width").toDouble(fallback);
        }
        return fallback;
    };

    auto drawPrimitiveShape = [&](QPainter& p, const FootprintPrimitive& prim, QColor overrideColor = QColor()) {
        QColor color = overrideColor.isValid() ? overrideColor : getFootprintLayerColor(prim.layer);
        switch (prim.type) {
        case FootprintPrimitive::Line: {
            qreal x1 = prim.data.value("x1").toDouble();
            qreal y1 = prim.data.value("y1").toDouble();
            qreal x2 = prim.data.value("x2").toDouble();
            qreal y2 = prim.data.value("y2").toDouble();
            qreal w = getLineWidth(prim.data, true, 0.15);
            p.setPen(QPen(color, w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
            break;
        }
        case FootprintPrimitive::Rect: {
            qreal x = prim.data.value("x").toDouble();
            qreal y = prim.data.value("y").toDouble();
            qreal w = prim.data.value("width").toDouble();
            qreal h = prim.data.value("height").toDouble();
            qreal lw = getLineWidth(prim.data, false, 0.15);
            bool filled = prim.data.value("filled").toBool();
            p.setPen(QPen(color, lw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(filled ? QBrush(color) : QBrush(Qt::NoBrush));
            p.drawRect(QRectF(x, y, w, h));
            break;
        }
        case FootprintPrimitive::Circle: {
            qreal cx = prim.data.value("cx").toDouble();
            qreal cy = prim.data.value("cy").toDouble();
            qreal r = prim.data.value("radius").toDouble();
            qreal lw = getLineWidth(prim.data, true, 0.15);
            bool filled = prim.data.value("filled").toBool();
            p.setPen(QPen(color, lw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(filled ? QBrush(color) : QBrush(Qt::NoBrush));
            p.drawEllipse(QPointF(cx, cy), r, r);
            break;
        }
        case FootprintPrimitive::Arc: {
            qreal cx = prim.data.value("cx").toDouble();
            qreal cy = prim.data.value("cy").toDouble();
            qreal r = prim.data.value("radius").toDouble();
            qreal lw = getLineWidth(prim.data, true, 0.15);
            qreal startAngle = prim.data.value("startAngle").toDouble();
            qreal spanAngle = prim.data.value("spanAngle").toDouble();
            p.setPen(QPen(color, lw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), qRound(startAngle * 16.0), qRound(spanAngle * 16.0));
            break;
        }
        case FootprintPrimitive::Polygon: {
            QPolygonF poly = parsePoints(prim.data.value("points").toArray());
            bool filled = prim.data.value("filled").toBool(true);
            qreal lw = getLineWidth(prim.data, true, 0.15);
            p.setPen(QPen(color, lw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (filled) {
                p.setBrush(color);
                p.drawPolygon(poly);
            } else {
                p.setBrush(Qt::NoBrush);
                p.drawPolyline(poly);
            }
            break;
        }
        default:
            break;
        }
    };

    for (const auto& prim : footprint.primitives()) {
        switch (prim.type) {
        case FootprintPrimitive::Line:
        case FootprintPrimitive::Rect:
        case FootprintPrimitive::Circle:
        case FootprintPrimitive::Arc:
        case FootprintPrimitive::Polygon: {
            drawPrimitiveShape(painter, prim);
            break;
        }
        case FootprintPrimitive::Text: {
            const qreal x = prim.data.value("x").toDouble();
            const qreal y = prim.data.value("y").toDouble();
            const qreal height = std::max<qreal>(0.1, prim.data.value("height").toDouble(1.0));
            const qreal rotation = prim.data.value("rotation").toDouble(0.0);
            const QString text = prim.data.value("text").toString();
            if (!text.isEmpty()) {
                painter.save();
                painter.translate(x, y);
                if (qAbs(rotation) > 0.01) {
                    painter.rotate(rotation);
                }
                painter.setPen(getFootprintLayerColor(prim.layer));
                QFont font = painter.font();
                font.setPointSizeF(height);
                painter.setFont(font);
                painter.drawText(QPointF(0, 0), text);
                painter.restore();
            }
            break;
        }
        case FootprintPrimitive::Pad: {
            qreal px = prim.data.value("x").toDouble();
            qreal py = prim.data.value("y").toDouble();
            qreal w = prim.data.value("width").toDouble();
            qreal h = prim.data.value("height").toDouble();
            QString shape = prim.data.value("shape").toString();
            QString num = prim.data.value("number").toString();
            qreal drill = prim.data.value("drill_size").toDouble();
            qreal rotation = prim.data.value("rotation").toDouble(0.0);
            bool isThroughHole = (drill > 0.001);

            QColor padColor = isThroughHole ? QColor(0, 150, 136) : getFootprintLayerColor(prim.layer);

            painter.save();
            painter.translate(px, py);
            if (qAbs(rotation) > 0.01) {
                painter.rotate(rotation);
            }

            painter.setPen(QPen(padColor.darker(150), 0.05));
            painter.setBrush(padColor);

            QRectF padRect(-w / 2.0, -h / 2.0, w, h);
            if (shape == "Circle" || shape == "Round" || shape == "Oval") {
                painter.drawEllipse(padRect);
            } else if (shape == "Oblong") {
                qreal r = std::min(w, h) / 2.0;
                painter.drawRoundedRect(padRect, r, r);
            } else if (shape == "RoundedRect") {
                const qreal maxR = std::min(w, h) / 2.0;
                const qreal fallbackR = std::min(w, h) * 0.25;
                qreal r = prim.data.contains("corner_radius")
                    ? prim.data.value("corner_radius").toDouble(fallbackR)
                    : fallbackR;
                r = std::clamp<qreal>(r, 0.0, maxR);
                painter.drawRoundedRect(padRect, r, r);
            } else if (shape == "Trapezoid") {
                const qreal dx = prim.data.value("trapezoid_delta_x").toDouble(0.0);
                const qreal topHalfW = std::max<qreal>(0.0, w / 2.0 - dx);
                const qreal botHalfW = std::max<qreal>(0.0, w / 2.0 + dx);
                QPolygonF trap;
                trap << QPointF(-topHalfW, -h / 2.0)
                     << QPointF(topHalfW, -h / 2.0)
                     << QPointF(botHalfW, h / 2.0)
                     << QPointF(-botHalfW, h / 2.0);
                painter.drawPolygon(trap);
            } else if (shape == "Custom") {
                bool drewCustom = false;
                if (prim.data.contains("points")) {
                    QPolygonF poly = parsePoints(prim.data.value("points").toArray());
                    if (!poly.isEmpty()) {
                        painter.drawPolygon(poly);
                        drewCustom = true;
                    }
                }
                if (prim.data.contains("custom_primitives")) {
                    QJsonArray customPrims = prim.data.value("custom_primitives").toArray();
                    for (const auto& val : customPrims) {
                        FootprintPrimitive subP = FootprintPrimitive::fromJson(val.toObject());
                        drawPrimitiveShape(painter, subP, padColor);
                        drewCustom = true;
                    }
                }
                if (!drewCustom) {
                    painter.drawRect(padRect);
                }
            } else {
                painter.drawRect(padRect);
            }

            if (isThroughHole) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(transparent ? QColor(0, 0, 0, 0) : QColor(30, 30, 30));
                if (transparent) {
                    painter.setCompositionMode(QPainter::CompositionMode_Clear);
                }
                qreal offsetX = prim.data.value("drill_offset_x").toDouble(0.0);
                qreal offsetY = prim.data.value("drill_offset_y").toDouble(0.0);
                qreal drillY = prim.data.value("drill_size_y").toDouble(drill);
                if (std::abs(drillY - drill) > 1e-4 && drillY > 0.0) {
                    QRectF drillRect(offsetX - drill / 2.0, offsetY - drillY / 2.0, drill, drillY);
                    qreal r = std::min(drill, drillY) / 2.0;
                    painter.drawRoundedRect(drillRect, r, r);
                } else {
                    painter.drawEllipse(QPointF(offsetX, offsetY), drill / 2.0, drill / 2.0);
                }
                if (transparent) {
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                }
            }

            // Draw pad number (rendered in both GUI and offscreen headless mode)
            if (!num.isEmpty()) {
                painter.setPen(padColor.lightness() < 140 ? Qt::white : Qt::black);
                qreal fontSize = std::max<qreal>(0.1, std::min(w, h) * 0.4);
                QFont numFont = painter.font();
                numFont.setPointSizeF(fontSize);
                painter.setFont(numFont);
                painter.drawText(padRect, Qt::AlignCenter, num);
            }

            painter.restore();
            break;
        }
        case FootprintPrimitive::Via: {
            const qreal vx = prim.data.value("x").toDouble();
            const qreal vy = prim.data.value("y").toDouble();
            const qreal diameter = prim.data.contains("diameter")
                ? prim.data.value("diameter").toDouble(0.6)
                : prim.data.value("width").toDouble(0.6);
            const qreal drill = prim.data.value("drill_size").toDouble(diameter * 0.5);
            const QColor viaColor(0, 150, 136);
            painter.save();
            painter.setPen(QPen(viaColor.darker(140), 0.04));
            painter.setBrush(viaColor);
            painter.drawEllipse(QPointF(vx, vy), diameter / 2.0, diameter / 2.0);
            if (drill > 0.001) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(30, 30, 30));
                painter.drawEllipse(QPointF(vx, vy), drill / 2.0, drill / 2.0);
            }
            painter.restore();
            break;
        }
        case FootprintPrimitive::Dimension: {
            const qreal x1 = prim.data.value("x1").toDouble();
            const qreal y1 = prim.data.value("y1").toDouble();
            const qreal x2 = prim.data.value("x2").toDouble();
            const qreal y2 = prim.data.value("y2").toDouble();
            const qreal lw = getLineWidth(prim.data, true, 0.08);
            const QColor dimColor(180, 220, 255);
            painter.save();
            painter.setPen(QPen(dimColor, lw, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawLine(QPointF(x1, y1), QPointF(x2, y2));
            const qreal len = QLineF(QPointF(x1, y1), QPointF(x2, y2)).length();
            const QString label = prim.data.contains("text") && !prim.data.value("text").toString().isEmpty()
                ? prim.data.value("text").toString()
                : QString::number(len, 'f', 2) + QStringLiteral(" mm");
            QFont dimFont = painter.font();
            dimFont.setPointSizeF(0.6);
            painter.setFont(dimFont);
            painter.setPen(dimColor);
            painter.drawText(QPointF((x1 + x2) / 2.0, (y1 + y2) / 2.0), label);
            painter.restore();
            break;
        }
        default:
            break;
        }
    }

    painter.end();
    return image.save(outPath);
}

QJsonObject validationReportToJson(const FootprintDefinition& fp, const QList<Flux::Analysis::FootprintViolation>& violations) {
    int critical = 0;
    int errors = 0;
    int warnings = 0;
    int info = 0;
    QJsonArray issues;
    for (const auto& v : violations) {
        switch (v.severity) {
        case Flux::Analysis::FootprintViolation::Critical: ++critical; break;
        case Flux::Analysis::FootprintViolation::Error:    ++errors; break;
        case Flux::Analysis::FootprintViolation::Warning:  ++warnings; break;
        case Flux::Analysis::FootprintViolation::Info:     ++info; break;
        }
        QJsonObject item;
        item["severity"] = v.severityString();
        item["message"] = v.message;
        item["primitiveIndex"] = v.primitiveIndex;
        item["x"] = v.location.x();
        item["y"] = v.location.y();
        issues.append(item);
    }

    QJsonObject summary;
    summary["critical"] = critical;
    summary["errors"] = errors;
    summary["warnings"] = warnings;
    summary["info"] = info;
    summary["count"] = violations.size();

    QJsonObject out;
    out["name"] = fp.name();
    out["valid"] = (critical == 0 && errors == 0);
    out["summary"] = summary;
    out["issues"] = issues;
    return out;
}

class FootprintRenderCommand : public CLICommand {
public:
    QString name() const override { return "footprint-render"; }
    QString description() const override { return "Render a footprint definition (.json) to PNG."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("transparent", "Render PNG with transparent background"));
        parser.addOption(QCommandLineOption("scale", "Render scale (default 20.0 for mm units)", "scale", "20"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{{"args", QJsonArray{"file.json", "out.png"}}, {"options", QJsonObject{{"transparent", "bool"}, {"json", "bool"}, {"scale", "number"}}}};
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{{"file", "string"}, {"output", "string"}, {"transparent", "bool"}, {"scale", "number"}};
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora footprint-render <file.json> <out.png> [options]" << std::endl;
            return 1;
        }
        const QString filePath = args.at(0);
        const QString outPath = args.at(1);
        FootprintDefinition footprint;
        QString err;
        if (!loadFootprintByFileOrName(filePath, footprint, nullptr, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        const bool transparent = parser.isSet("transparent");
        bool ok = false;
        qreal scale = parser.value("scale").toDouble(&ok);
        if (!ok || scale <= 0.1) {
            scale = 20.0;
        }

        if (!renderFootprintToPng(footprint, outPath, transparent, scale)) {
            std::cerr << "Error: Failed to render footprint to " << outPath.toStdString() << std::endl;
            return 1;
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["file"] = filePath;
            out["output"] = outPath;
            out["transparent"] = transparent;
            out["scale"] = scale;
            printJsonValue(out);
        } else {
            printInfoStd("Rendered footprint to " + outPath.toStdString());
        }
        return 0;
    }
};

class FootprintImportCommand : public CLICommand {
public:
    QString name() const override { return "footprint-import"; }
    QString description() const override { return "Import KiCad footprint (.kicad_mod) to VioraEDA (.json)."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("render", "Auto-render imported footprints to PNG"));
        parser.addOption(QCommandLineOption("limit", "Limit number of footprints to process (default: unlimited)", "limit"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{{"args", QJsonArray{"input_path", "output_dir"}}, {"options", QJsonObject{{"render", "bool"}, {"limit", "number"}, {"json", "bool"}}}};
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{{"imported", "number"}, {"rendered", "number"}, {"results", "array"}};
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora footprint-import <input_path> <output_dir> [options]" << std::endl;
            return 1;
        }

        const QString inputPath = args.at(0);
        const QString outputDir = args.at(1);

        QDir outDir(outputDir);
        if (!outDir.exists() && !outDir.mkpath(".")) {
            std::cerr << "Error: Cannot create output directory: " << outputDir.toStdString() << std::endl;
            return 1;
        }

        QStringList filesToProcess;
        QFileInfo inputInfo(inputPath);
        if (inputInfo.isDir()) {
            QDir dir(inputPath);
            QStringList filters;
            filters << "*.kicad_mod";
            dir.setNameFilters(filters);
            QFileInfoList entryList = dir.entryInfoList(QDir::Files, QDir::Name);
            for (const auto& info : entryList) {
                filesToProcess << info.absoluteFilePath();
            }
        } else if (inputInfo.exists()) {
            filesToProcess << inputInfo.absoluteFilePath();
        } else {
            std::cerr << "Error: Input path does not exist: " << inputPath.toStdString() << std::endl;
            return 1;
        }

        int limit = -1;
        if (parser.isSet("limit")) {
            bool ok = false;
            limit = parser.value("limit").toInt(&ok);
            if (!ok || limit < 0) {
                std::cerr << "Error: Invalid --limit value (must be an integer >= 0)." << std::endl;
                return 1;
            }
        }

        const bool autoRender = parser.isSet("render");
        int importedCount = 0;
        int renderedCount = 0;
        QJsonArray resultsArray;

        auto writeOne = [&](FootprintDefinition& footprint, const QString& fallbackName) {
            if (!footprint.isValid()) return false;
            QString fpName = footprint.name();
            if (fpName.isEmpty()) {
                fpName = fallbackName;
                footprint.setName(fpName);
            }
            const QString cleanName = sanitizeFileName(fpName);
            const QString outPath = outDir.filePath(cleanName + ".json");
            QString saveErr;
            if (!saveFootprintJsonAtomic(footprint, outPath, &saveErr)) {
                std::cerr << "Error: " << saveErr.toStdString() << std::endl;
                return false;
            }

            QJsonObject item;
            item["name"] = fpName;
            item["file"] = outPath;
            importedCount++;

            if (autoRender) {
                const QString pngPath = outDir.filePath(cleanName + ".png");
                if (renderFootprintToPng(footprint, pngPath, true, 20.0)) {
                    item["rendered"] = pngPath;
                    renderedCount++;
                }
            }
            resultsArray.append(item);
            return true;
        };

        for (const QString& filePath : filesToProcess) {
            if (limit >= 0 && importedCount >= limit) {
                break;
            }

            QStringList fpNames = KicadFootprintImporter::getFootprintNames(filePath);
            if (fpNames.isEmpty()) {
                FootprintDefinition footprint = KicadFootprintImporter::importFootprint(filePath);
                writeOne(footprint, QFileInfo(filePath).completeBaseName());
            } else {
                for (const QString& fpName : fpNames) {
                    if (limit >= 0 && importedCount >= limit) {
                        break;
                    }
                    FootprintDefinition footprint = KicadFootprintImporter::importFootprint(filePath, fpName);
                    writeOne(footprint, fpName);
                }
            }
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["imported"] = importedCount;
            out["rendered"] = renderedCount;
            out["results"] = resultsArray;
            printJsonValue(out);
        } else {
            printInfoStd("Successfully imported " + std::to_string(importedCount) + " footprints.");
            if (autoRender) {
                printInfoStd("Successfully rendered " + std::to_string(renderedCount) + " footprints to PNG.");
            }
        }

        if (!filesToProcess.isEmpty() && limit != 0 && importedCount == 0) {
            return 1;
        }
        return 0;
    }
};

class FootprintListCommand : public CLICommand {
public:
    QString name() const override { return "footprint-list"; }
    QString description() const override { return "List and search available footprints."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("query", "Search query for footprint names", "query"));
        parser.addOption(QCommandLineOption("limit", "Maximum number of footprints to return", "limit", "-1"));
        parser.addOption(QCommandLineOption("offset", "Number of footprints to skip", "offset", "0"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"options", QJsonObject{
                {"query", "string"},
                {"limit", "int"},
                {"offset", "int"},
                {"json", "bool"}
            }}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"footprints", "array"},
            {"totalCount", "int"},
            {"limit", "int"},
            {"offset", "int"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        Q_UNUSED(args);
        FootprintLibraryManager::instance().initialize();

        struct FootprintItem {
            QString name;
            QString library;
        };

        QList<FootprintItem> allFootprints;
        for (auto* lib : FootprintLibraryManager::instance().libraries()) {
            for (const QString& fpName : lib->getFootprintNames()) {
                allFootprints.append({fpName, lib->name()});
            }
        }

        QString query = parser.value("query");
        QList<FootprintItem> filtered;
        for (const auto& fp : allFootprints) {
            if (query.isEmpty() || fp.name.contains(query, Qt::CaseInsensitive)) {
                filtered.append(fp);
            }
        }

        std::sort(filtered.begin(), filtered.end(), [](const FootprintItem& a, const FootprintItem& b) {
            const int cmp = QString::compare(a.name, b.name, Qt::CaseInsensitive);
            if (cmp != 0) return cmp < 0;
            return QString::compare(a.library, b.library, Qt::CaseInsensitive) < 0;
        });

        int totalCount = filtered.size();

        bool okOffset = false;
        int offset = parser.value("offset").toInt(&okOffset);
        if (!okOffset || offset < 0) offset = 0;

        bool okLimit = true;
        int limit = parser.isSet("limit") ? parser.value("limit").toInt(&okLimit) : totalCount;
        if (!okLimit || limit < 0) limit = totalCount;

        QJsonArray footprintsArray;
        int end = std::min(offset + limit, totalCount);
        for (int i = offset; i < end; ++i) {
            QJsonObject fpObj;
            fpObj["name"] = filtered[i].name;
            fpObj["library"] = filtered[i].library;
            footprintsArray.append(fpObj);
        }

        QJsonObject out;
        out["footprints"] = footprintsArray;
        out["totalCount"] = totalCount;
        out["limit"] = limit;
        out["offset"] = offset;

        if (parser.isSet("json")) {
            printJsonValue(out);
        } else {
            if (!g_quiet) {
                std::cout << "Available footprints (showing " << (end - offset) << " of " << totalCount << "):" << std::endl;
                for (int i = offset; i < end; ++i) {
                    std::cout << "  - " << filtered[i].name.toStdString() << " (Library: " << filtered[i].library.toStdString() << ")" << std::endl;
                }
            }
        }

        return 0;
    }
};

class FootprintValidateCommand : public CLICommand {
public:
    QString name() const override { return "footprint-validate"; }
    QString description() const override { return "Validate a footprint file or library footprint with FootprintEngine FRC."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("strict", "Treat Warning violations as failure (exit code 1)"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file|name"}},
            {"options", QJsonObject{{"strict", "bool"}, {"json", "bool"}}}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"name", "string"},
            {"valid", "bool"},
            {"summary", "object"},
            {"issues", "array"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.isEmpty()) {
            std::cerr << "Usage: viora footprint-validate <file|name> [--strict] [--json]" << std::endl;
            return 1;
        }
        FootprintDefinition fp;
        QString err;
        if (!loadFootprintByFileOrName(args.at(0), fp, nullptr, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        const auto violations = Flux::Analysis::FootprintEngine::checkFootprint(fp);
        const QJsonObject out = validationReportToJson(fp, violations);
        const QJsonObject summary = out["summary"].toObject();
        const int critical = summary["critical"].toInt();
        const int errors = summary["errors"].toInt();
        const int warnings = summary["warnings"].toInt();
        const bool strict = parser.isSet("strict");
        const bool failed = (critical > 0 || errors > 0 || (strict && warnings > 0));

        if (parser.isSet("json")) {
            printJsonValue(out);
        } else {
            printJsonValue(out);
        }

        return failed ? 1 : 0;
    }
};

class FootprintQueryCommand : public CLICommand {
public:
    QString name() const override { return "footprint-query"; }
    QString description() const override { return "Inspect metadata, pads, bounding rect, and 3D models of a footprint."; }

    void setupParser(QCommandLineParser& parser) override { Q_UNUSED(parser); }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"file|name"}},
            {"options", QJsonObject{{"json", "bool"}}}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"name", "string"},
            {"description", "string"},
            {"category", "string"},
            {"classification", "string"},
            {"primitiveCount", "int"},
            {"padCount", "int"},
            {"boundingRect", "object"},
            {"pads", "array"},
            {"models3D", "array"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        Q_UNUSED(parser);
        if (args.isEmpty()) {
            std::cerr << "Usage: viora footprint-query <file|name> [--json]" << std::endl;
            return 1;
        }
        FootprintDefinition fp;
        QString err;
        if (!loadFootprintByFileOrName(args.at(0), fp, nullptr, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        QJsonArray padsArray;
        int padCount = 0;
        for (const auto& prim : fp.primitives()) {
            if (prim.type != FootprintPrimitive::Pad) continue;
            ++padCount;
            QJsonObject padObj;
            padObj["number"] = prim.data.value("number").toString();
            padObj["shape"] = prim.data.value("shape").toString();
            padObj["padType"] = prim.data.value("pad_type").toString();
            padObj["layer"] = FootprintPrimitive::layerToString(prim.layer);
            padObj["x"] = prim.data.value("x").toDouble();
            padObj["y"] = prim.data.value("y").toDouble();
            padObj["width"] = prim.data.value("width").toDouble();
            padObj["height"] = prim.data.value("height").toDouble();
            padObj["rotation"] = prim.data.value("rotation").toDouble(0.0);
            padObj["drill"] = prim.data.value("drill_size").toDouble(0.0);
            padsArray.append(padObj);
        }

        QJsonArray modelsArray;
        for (const auto& m : fp.models3D()) {
            modelsArray.append(m.toJson());
        }

        const QRectF br = fp.boundingRect();
        QJsonObject brObj;
        brObj["x"] = br.x();
        brObj["y"] = br.y();
        brObj["width"] = br.width();
        brObj["height"] = br.height();

        QJsonObject out;
        out["name"] = fp.name();
        out["description"] = fp.description();
        out["category"] = fp.category();
        out["classification"] = fp.classification();
        out["primitiveCount"] = fp.primitives().size();
        out["padCount"] = padCount;
        out["boundingRect"] = brObj;
        out["pads"] = padsArray;
        out["models3D"] = modelsArray;

        printJsonValue(out);
        return 0;
    }
};

class FootprintWizardCommand : public CLICommand {
public:
    QString name() const override { return "footprint-wizard"; }
    QString description() const override { return "Generate an IPC footprint from the FootprintWizard and save as JSON."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("pins", "Override pin count", "pins"));
        parser.addOption(QCommandLineOption("pitch", "Override pin pitch (mm)", "pitch"));
        parser.addOption(QCommandLineOption("pad-w", "Override pad width (mm)", "pad-w"));
        parser.addOption(QCommandLineOption("pad-h", "Override pad height (mm)", "pad-h"));
        parser.addOption(QCommandLineOption("body-w", "Override body width (mm)", "body-w"));
        parser.addOption(QCommandLineOption("body-h", "Override body height (mm)", "body-h"));
        parser.addOption(QCommandLineOption("name", "Override footprint name", "name"));
        parser.addOption(QCommandLineOption("render", "Render PNG preview to path", "render"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"package", "out.json"}},
            {"options", QJsonObject{
                {"pins", "int"}, {"pitch", "number"}, {"pad-w", "number"}, {"pad-h", "number"},
                {"body-w", "number"}, {"body-h", "number"}, {"name", "string"}, {"render", "string"}, {"json", "bool"}
            }}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"ok", "bool"}, {"name", "string"}, {"package", "string"}, {"output", "string"},
            {"padCount", "int"}, {"primitiveCount", "int"}, {"drcErrors", "int"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora footprint-wizard <package> <out.json> [options]" << std::endl;
            return 1;
        }
        const QString package = args.at(0);
        const QString outPath = args.at(1);

        FootprintWizard::WizardParams params = FootprintWizard::getPredefined(package);
        if (parser.isSet("pins")) {
            bool ok = false;
            int v = parser.value("pins").toInt(&ok);
            if (!ok || v <= 0) {
                std::cerr << "Error: Invalid --pins value." << std::endl;
                return 1;
            }
            params.pinCount = v;
        }
        if (parser.isSet("pitch")) {
            bool ok = false;
            double v = parser.value("pitch").toDouble(&ok);
            if (!ok || v <= 0.0) {
                std::cerr << "Error: Invalid --pitch value." << std::endl;
                return 1;
            }
            params.pitch = v;
        }
        if (parser.isSet("pad-w")) {
            bool ok = false;
            double v = parser.value("pad-w").toDouble(&ok);
            if (!ok || v <= 0.0) {
                std::cerr << "Error: Invalid --pad-w value." << std::endl;
                return 1;
            }
            params.padWidth = v;
        }
        if (parser.isSet("pad-h")) {
            bool ok = false;
            double v = parser.value("pad-h").toDouble(&ok);
            if (!ok || v <= 0.0) {
                std::cerr << "Error: Invalid --pad-h value." << std::endl;
                return 1;
            }
            params.padHeight = v;
        }
        if (parser.isSet("body-w")) {
            bool ok = false;
            double v = parser.value("body-w").toDouble(&ok);
            if (!ok || v <= 0.0) {
                std::cerr << "Error: Invalid --body-w value." << std::endl;
                return 1;
            }
            params.bodyWidth = v;
        }
        if (parser.isSet("body-h")) {
            bool ok = false;
            double v = parser.value("body-h").toDouble(&ok);
            if (!ok || v <= 0.0) {
                std::cerr << "Error: Invalid --body-h value." << std::endl;
                return 1;
            }
            params.bodyHeight = v;
        }

        FootprintDefinition fp = FootprintWizard::generate(params);
        if (parser.isSet("name") && !parser.value("name").trimmed().isEmpty()) {
            fp.setName(parser.value("name").trimmed());
        } else if (fp.name().trimmed().isEmpty()) {
            fp.setName(package);
        }

        QString err;
        if (!saveFootprintJsonAtomic(fp, outPath, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        if (parser.isSet("render")) {
            const QString pngPath = parser.value("render");
            if (!renderFootprintToPng(fp, pngPath, false, 20.0)) {
                std::cerr << "Error: Failed to render PNG to " << pngPath.toStdString() << std::endl;
                return 1;
            }
        }

        int padCount = 0;
        for (const auto& prim : fp.primitives()) {
            if (prim.type == FootprintPrimitive::Pad) ++padCount;
        }

        const auto violations = Flux::Analysis::FootprintEngine::checkFootprint(fp);
        int drcErrors = 0;
        for (const auto& v : violations) {
            if (v.severity == Flux::Analysis::FootprintViolation::Critical ||
                v.severity == Flux::Analysis::FootprintViolation::Error) {
                ++drcErrors;
            }
        }

        QJsonObject out;
        out["ok"] = true;
        out["name"] = fp.name();
        out["package"] = package;
        out["output"] = outPath;
        out["padCount"] = padCount;
        out["primitiveCount"] = fp.primitives().size();
        out["drcErrors"] = drcErrors;
        printJsonValue(out);
        return 0;
    }
};

class FootprintCreateCommand : public CLICommand {
public:
    QString name() const override { return "footprint-create"; }
    QString description() const override { return "Create a footprint JSON from a spec JSON file with optional PNG and KiCad export."; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("spec", "Input footprint spec JSON file", "spec"));
        parser.addOption(QCommandLineOption("name", "Override footprint name", "name"));
        parser.addOption(QCommandLineOption("render", "Render PNG preview to path", "render"));
        parser.addOption(QCommandLineOption("kicad-out", "Export KiCad .kicad_mod to path", "kicad-out"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"out.json"}},
            {"options", QJsonObject{{"spec", "string"}, {"name", "string"}, {"render", "string"}, {"kicad-out", "string"}, {"json", "bool"}}}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"ok", "bool"}, {"name", "string"}, {"output", "string"}, {"primitiveCount", "int"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.isEmpty() || !parser.isSet("spec")) {
            std::cerr << "Usage: viora footprint-create <out.json> --spec <spec.json> [--name NAME] [--render out.png] [--kicad-out out.kicad_mod]" << std::endl;
            return 1;
        }
        const QString outPath = args.at(0);
        const QString specPath = parser.value("spec");

        FootprintDefinition fp;
        QString err;
        if (!loadFootprintByFileOrName(specPath, fp, nullptr, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        if (parser.isSet("name") && !parser.value("name").trimmed().isEmpty()) {
            fp.setName(parser.value("name").trimmed());
        }

        if (!saveFootprintJsonAtomic(fp, outPath, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        QJsonObject out;
        out["ok"] = true;
        out["name"] = fp.name();
        out["output"] = outPath;
        out["primitiveCount"] = fp.primitives().size();

        if (parser.isSet("render")) {
            const QString pngPath = parser.value("render");
            if (!renderFootprintToPng(fp, pngPath, false, 20.0)) {
                std::cerr << "Error: Failed to render PNG to " << pngPath.toStdString() << std::endl;
                return 1;
            }
            out["rendered"] = pngPath;
        }

        if (parser.isSet("kicad-out")) {
            const QString kicadPath = parser.value("kicad-out");
            if (!exportFootprintToKicadMod(fp, kicadPath, &err)) {
                std::cerr << "Error: " << err.toStdString() << std::endl;
                return 1;
            }
            out["kicadOut"] = kicadPath;
        }

        printJsonValue(out);
        return 0;
    }
};

class FootprintExportCommand : public CLICommand {
public:
    QString name() const override { return "footprint-export"; }
    QString description() const override { return "Export a footprint JSON or library footprint to KiCad .kicad_mod format."; }

    void setupParser(QCommandLineParser& parser) override { Q_UNUSED(parser); }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"in.json|name", "out.kicad_mod"}},
            {"options", QJsonObject{{"json", "bool"}}}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"ok", "bool"}, {"name", "string"}, {"output", "string"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        if (args.size() < 2) {
            std::cerr << "Usage: viora footprint-export <in.json|name> <out.kicad_mod>" << std::endl;
            return 1;
        }
        const QString inArg = args.at(0);
        const QString outPath = args.at(1);

        FootprintDefinition fp;
        QString err;
        if (!loadFootprintByFileOrName(inArg, fp, nullptr, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        if (!exportFootprintToKicadMod(fp, outPath, &err)) {
            std::cerr << "Error: " << err.toStdString() << std::endl;
            return 1;
        }

        if (parser.isSet("json")) {
            QJsonObject out;
            out["ok"] = true;
            out["name"] = fp.name();
            out["output"] = outPath;
            printJsonValue(out);
        } else {
            printInfoStd("Exported footprint to " + outPath.toStdString());
        }
        return 0;
    }
};

} // namespace

void registerFootprintCommands() {
    auto& reg = CommandRegistry::instance();
    reg.registerCommand(std::make_unique<FootprintRenderCommand>());
    reg.registerCommand(std::make_unique<FootprintImportCommand>());
    reg.registerCommand(std::make_unique<FootprintListCommand>());
    reg.registerCommand(std::make_unique<FootprintValidateCommand>());
    reg.registerCommand(std::make_unique<FootprintQueryCommand>());
    reg.registerCommand(std::make_unique<FootprintWizardCommand>());
    reg.registerCommand(std::make_unique<FootprintCreateCommand>());
    reg.registerCommand(std::make_unique<FootprintExportCommand>());
}
