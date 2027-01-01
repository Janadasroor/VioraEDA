/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "nc_drill_exporter.h"
#include "../items/via_item.h"
#include "../items/pad_item.h"
#include "../items/pcb_item.h"
#include "../items/component_item.h"
#include "../layers/pcb_layer.h"
#include <QGraphicsScene>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QDateTime>
#include <QTextStream>
#include <QtMath>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>

// ============================================================================
// Main export entry point
// ============================================================================

NCDrillExporter::DrillExportResult NCDrillExporter::exportDrills(QGraphicsScene* scene,
                                                                  const QString& outputDirectory,
                                                                  const DrillOptions& options) {
    DrillExportResult result;

    if (!scene) {
        result.error = "Invalid scene.";
        return result;
    }
    if (outputDirectory.isEmpty()) {
        result.error = "Output directory is empty.";
        return result;
    }

    QDir dir(outputDirectory);
    if (!dir.exists() && !dir.mkpath(".")) {
        result.error = "Cannot create output directory: " + outputDirectory;
        return result;
    }

    // Generate file names
    result.pthFilePath = generatePTHFileName(outputDirectory, options);
    if (options.separatePTH && hasNonPlatedHoles(scene)) {
        result.npthFilePath = generateNPTHFileName(outputDirectory, options);
    }

    // Collect holes and build tool tables
    QList<DrillHole> pthHoles = collectHoles(scene, true);
    QList<DrillHole> npthHoles;
    QMap<double, int> pthTools;
    QMap<double, int> npthTools;

    auto quantizeDrill = [](double d) -> double {
        if (!std::isfinite(d) || d <= 0.001) return 0.0;
        return std::round(d * 10000.0) / 10000.0; // 0.1 um resolution
    };

    if (options.separatePTH) {
        npthHoles = collectHoles(scene, false);
        pthTools = collectToolTable(scene, true);
        npthTools = collectToolTable(scene, false);
    } else {
        // Merge non-plated holes into the single combined drill file
        pthHoles.append(collectHoles(scene, false));
        QSet<double> allSizes;
        for (DrillHole& h : pthHoles) {
            h.diameter = quantizeDrill(h.diameter);
            if (h.diameter > 0.001) allSizes.insert(h.diameter);
        }
        QList<double> sortedSizes = allSizes.values();
        std::sort(sortedSizes.begin(), sortedSizes.end());
        int toolCode = 1;
        for (double sz : sortedSizes) {
            pthTools[sz] = toolCode++;
        }
        std::sort(pthHoles.begin(), pthHoles.end(), [&pthTools](const DrillHole& a, const DrillHole& b) {
            int ta = pthTools.value(a.diameter, 999);
            int tb = pthTools.value(b.diameter, 999);
            if (ta != tb) return ta < tb;
            return a.diameter < b.diameter;
        });
    }

    // Write PTH file atomically
    {
        QSaveFile pthFile(result.pthFilePath);
        if (!pthFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            result.error = "Cannot open PTH file: " + result.pthFilePath;
            return result;
        }
        QTextStream out(&pthFile);
        writeHeader(out, options);
        writeToolTable(out, pthTools, options);
        writeHoles(out, pthHoles, pthTools, options);
        if (options.includeToolList && !pthTools.isEmpty()) {
            out << "; Tool List:\n";
            for (auto it = pthTools.begin(); it != pthTools.end(); ++it) {
                double sizeMm = it.key();
                int toolCode = it.value();
                double displaySize = (options.unit == Inches) ? (sizeMm / 25.4) : sizeMm;
                QString unitStr = (options.unit == Inches) ? "in" : "mm";
                out << "; T" << toolCode << " = " << QString::number(displaySize, 'f', 3) << " " << unitStr << "\n";
            }
        }
        writeFooter(out, options);
        out.flush();
        if (out.status() != QTextStream::Ok || !pthFile.commit()) {
            result.error = "Failed to write PTH file: " + result.pthFilePath;
            return result;
        }
    }

    // Write NPTH file (if separate and has holes) atomically
    if (!npthTools.isEmpty() && !npthHoles.isEmpty()) {
        QSaveFile npthFile(result.npthFilePath);
        if (!npthFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            result.error = "Cannot open NPTH file: " + result.npthFilePath;
            return result;
        }
        QTextStream out(&npthFile);
        writeHeader(out, options);
        writeToolTable(out, npthTools, options);
        writeHoles(out, npthHoles, npthTools, options);
        if (options.includeToolList && !npthTools.isEmpty()) {
            out << "; Tool List:\n";
            for (auto it = npthTools.begin(); it != npthTools.end(); ++it) {
                double sizeMm = it.key();
                int toolCode = it.value();
                double displaySize = (options.unit == Inches) ? (sizeMm / 25.4) : sizeMm;
                QString unitStr = (options.unit == Inches) ? "in" : "mm";
                out << "; T" << toolCode << " = " << QString::number(displaySize, 'f', 3) << " " << unitStr << "\n";
            }
        }
        writeFooter(out, options);
        out.flush();
        if (out.status() != QTextStream::Ok || !npthFile.commit()) {
            result.error = "Failed to write NPTH file: " + result.npthFilePath;
            return result;
        }
    }

    // Compute statistics
    result.totalHoles = pthHoles.size() + npthHoles.size();
    result.totalSlots = std::count_if(pthHoles.begin(), pthHoles.end(), [](const DrillHole& h) { return h.isSlot; }) +
                        std::count_if(npthHoles.begin(), npthHoles.end(), [](const DrillHole& h) { return h.isSlot; });
    result.toolCount = pthTools.size() + npthTools.size();
    result.success = true;

    // Summary
    result.summary = QString("Exported %1 holes (%2 PTH, %3 NPTH) using %4 tools")
        .arg(result.totalHoles).arg(pthHoles.size()).arg(npthHoles.size()).arg(result.toolCount);
    if (result.totalSlots > 0) {
        result.summary += QString(", %1 slots").arg(result.totalSlots);
    }

    return result;
}

// ============================================================================
// Content generation (string only, no file I/O)
// ============================================================================

QString NCDrillExporter::generateDrillContent(QGraphicsScene* scene, bool plated,
                                                const DrillOptions& options) {
    QString content;
    QTextStream out(&content);

    QList<DrillHole> holes = collectHoles(scene, plated);
    QMap<double, int> tools = collectToolTable(scene, plated);

    writeHeader(out, options);
    writeToolTable(out, tools, options);
    writeHoles(out, holes, tools, options);
    writeFooter(out, options);

    return content;
}

// ============================================================================
// Tool table collection
// ============================================================================

static constexpr int kPlatedDataKey = 0x4E50; // 'NP' — non-plated flag

static bool isItemPlated(QGraphicsItem* gItem) {
    if (!gItem) return true;
    const QVariant platedData = gItem->data(kPlatedDataKey);
    if (platedData.isValid() && !platedData.toBool()) {
        return false;
    }
    if (auto* pad = dynamic_cast<PadItem*>(gItem)) {
        if (auto* parent = dynamic_cast<ComponentItem*>(pad->parentItem())) {
            const QString ref = parent->name();
            if (ref.contains("MTG", Qt::CaseInsensitive) || ref.contains("HOLE", Qt::CaseInsensitive)) {
                return false;
            }
        }
        if (pad->padShape().compare("mountinghole", Qt::CaseInsensitive) == 0) {
            return false;
        }
    }
    return true;
}

QMap<double, int> NCDrillExporter::collectToolTable(QGraphicsScene* scene, bool plated) {
    QMap<double, int> toolTable;
    if (!scene) return toolTable;
    int toolCode = 1;

    QSet<double> uniqueSizes;

    for (auto* item : scene->items()) {
        double drill = 0;

        if (auto* via = dynamic_cast<ViaItem*>(item)) {
            drill = via->drillSize();
        } else if (auto* pad = dynamic_cast<PadItem*>(item)) {
            drill = pad->drillSize();
        } else {
            continue;
        }

        const bool isPlated = isItemPlated(item);
        if (std::isfinite(drill) && drill > 0.001 && isPlated == plated) {
            uniqueSizes.insert(std::round(drill * 10000.0) / 10000.0);
        }
    }

    // Sort sizes ascending and assign tool codes
    QList<double> sortedSizes = uniqueSizes.values();
    std::sort(sortedSizes.begin(), sortedSizes.end());

    for (double size : sortedSizes) {
        toolTable[size] = toolCode++;
    }

    return toolTable;
}

bool NCDrillExporter::hasNonPlatedHoles(QGraphicsScene* scene) {
    if (!scene) return false;

    for (auto* gItem : scene->items()) {
        double drill = 0.0;
        if (auto* via = dynamic_cast<ViaItem*>(gItem)) {
            drill = via->drillSize();
        } else if (auto* pad = dynamic_cast<PadItem*>(gItem)) {
            drill = pad->drillSize();
        } else {
            continue;
        }
        if (drill > 0.001 && !isItemPlated(gItem)) {
            return true;
        }
    }
    return false;
}

// ============================================================================
// Hole collection
// ============================================================================

QList<NCDrillExporter::DrillHole> NCDrillExporter::collectHoles(QGraphicsScene* scene, bool plated) {
    QList<DrillHole> holes;
    if (!scene) return holes;

    for (auto* gItem : scene->items()) {
        DrillHole hole;
        bool isPlated = true;
        double drill = 0;
        bool isSlot = false;
        double slotLength = 0;
        QPointF pos;
        QString netName;
        QString itemName;
        bool isBlindBuried = false;
        bool isMicrovia = false;
        int startLayer = 0;
        int endLayer = 1;

        if (auto* via = dynamic_cast<ViaItem*>(gItem)) {
            drill = via->drillSize();
            pos = via->scenePos();
            netName = via->netName();
            itemName = "Via";
            startLayer = via->startLayer();
            endLayer = via->endLayer();
            isBlindBuried = via->viaType() != "Through";
            isMicrovia = via->isMicrovia();
            isPlated = isItemPlated(via);
            hole.rotation = 0;
        } else if (auto* pad = dynamic_cast<PadItem*>(gItem)) {
            drill = pad->drillSize();
            if (drill <= 0.001) continue; // SMD pad, no drill

            pos = pad->scenePos();
            netName = pad->netName();
            
            // Extract total rotation from scene transform
            QTransform t = pad->sceneTransform();
            hole.rotation = qRadiansToDegrees(qAtan2(t.m12(), t.m11()));

            // Find parent component for reference designator
            if (auto* parent = dynamic_cast<ComponentItem*>(pad->parentItem())) {
                itemName = parent->name();
            } else {
                itemName = "Pad";
            }

            // Consistent PTH/NPTH classification
            isPlated = isItemPlated(pad);

            // Check for oblong/slot pads
            QString shape = pad->padShape().toLower();
            if (shape == "oblong" || shape == "slot") {
                isSlot = true;
                // Accurate slot length from pad size
                QSizeF size = pad->size();
                if (size.width() < size.height()) {
                    slotLength = size.height();
                    hole.rotation += 90.0; // Adjust for vertical internal orientation
                } else {
                    slotLength = size.width();
                }
            }
        } else {
            continue;
        }

        if (isPlated == plated && drill > 0.001) {
            hole.pos = pos;
            hole.diameter = drill;
            hole.isSlot = isSlot;
            hole.slotLength = slotLength;
            hole.netName = netName;
            hole.itemName = itemName;
            hole.isPlated = isPlated;
            hole.isBlindBuried = isBlindBuried;
            hole.isMicrovia = isMicrovia;
            hole.startLayer = startLayer;
            hole.endLayer = endLayer;
            holes.append(hole);
        }
    }

    // Sort holes by tool code (drill size) for efficient drilling
    QMap<double, int> toolTable = collectToolTable(scene, plated);
    std::sort(holes.begin(), holes.end(), [&toolTable](const DrillHole& a, const DrillHole& b) {
        int toolA = toolTable.value(a.diameter, 999);
        int toolB = toolTable.value(b.diameter, 999);
        if (toolA != toolB) return toolA < toolB;
        return a.diameter < b.diameter;
    });

    return holes;
}

// ============================================================================
// Coordinate formatting
// ============================================================================

QString NCDrillExporter::formatCoordinate(double value, const DrillOptions& options) {
    if (!std::isfinite(value)) {
        return QStringLiteral("0");
    }
    // Convert to target unit
    double coord = value;
    if (options.unit == Inches) {
        coord = value / 25.4; // mm to inches
    }

    const int integerDigits = qMax(1, options.integerDigits);
    const int decimalDigits = qMax(0, options.decimalDigits);
    const int totalDigits = integerDigits + decimalDigits;

    const bool isNegative = coord < 0.0;
    const double scale = qPow(10.0, decimalDigits);
    const double rawScaled = qAbs(coord) * scale;
    constexpr double kMaxScaled = 9.0e15;
    if (!std::isfinite(rawScaled) || rawScaled > kMaxScaled) {
        return QStringLiteral("0");
    }
    const long long scaled = static_cast<long long>(std::llround(rawScaled));

    QString result = QString("%1").arg(scaled, totalDigits, 10, QChar('0'));
    if (options.zeroSuppression == LeadingZeros) {
        // LZ: omit leading zeros (keep at least one digit)
        while (result.length() > 1 && result[0] == '0') {
            result.remove(0, 1);
        }
    } else {
        // TZ: omit trailing zeros after full integer+decimal padding (keep at least one digit)
        while (result.length() > 1 && result.endsWith('0')) {
            result.chop(1);
        }
    }

    if (isNegative && scaled != 0) {
        result.prepend('-');
    }
    return result;
}

// ============================================================================
// File name generation
// ============================================================================

QString NCDrillExporter::generatePTHFileName(const QString& outputDirectory, const DrillOptions& options) {
    Q_UNUSED(options);
    return QDir(outputDirectory).filePath("PTH.drl");
}

QString NCDrillExporter::generateNPTHFileName(const QString& outputDirectory, const DrillOptions& options) {
    Q_UNUSED(options);
    return QDir(outputDirectory).filePath("NPTH.drl");
}

// ============================================================================
// Header writing
// ============================================================================

void NCDrillExporter::writeHeader(QTextStream& out, const DrillOptions& options) {
    const QString unitStr = (options.unit == Millimeters) ? "METRIC" : "INCH";
    const QString zeroStr = (options.zeroSuppression == LeadingZeros) ? "LZ" : "TZ";

    if (!options.includeHeaderComments) {
        out << "M48\n";
        out << QString("FMAT,%1\n").arg(options.format == Excellon2 ? 2 : 1);
        out << QString("%1,%2\n").arg(unitStr, zeroStr);
        return;
    }

    // Excellon specification requires M48 as the first header record
    out << "M48\n";
    out << ";================================================================\n";
    out << "; NC Drill File (Excellon-2 Format)\n";
    out << "; Generated by VioraEDA\n";
    out << "; Date: " << QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss") << "\n";
    out << ";================================================================\n";

    if (!options.partName.isEmpty()) {
        out << "; PARTNAME: " << options.partName << "\n";
    }
    out << "; DRILL file for VioraEDA PCB\n";
    out << QString("; FORMAT={%1:%2/ absolute / %3 / %4}\n")
        .arg(options.integerDigits)
        .arg(options.decimalDigits)
        .arg(options.unit == Millimeters ? "metric" : "inch")
        .arg(options.zeroSuppression == LeadingZeros ? "suppress leading" : "suppress trailing");
    out << QString("FMAT,%1\n").arg(options.format == Excellon2 ? 2 : 1);
    out << QString("%1,%2\n").arg(unitStr, zeroStr);

    if (options.programmingOrigin != QPointF(0, 0)) {
        out << QString("; PROGRAMMING ORIGIN: X=%1 Y=%2\n")
            .arg(options.programmingOrigin.x(), 0, 'f', 3)
            .arg(options.programmingOrigin.y(), 0, 'f', 3);
    }
}

// ============================================================================
// Tool table writing (closes M48 header block with '%' before body commands)
// ============================================================================

void NCDrillExporter::writeToolTable(QTextStream& out, const QMap<double, int>& toolTable,
                                      const DrillOptions& options) {
    for (auto it = toolTable.begin(); it != toolTable.end(); ++it) {
        double sizeMm = it.key();
        int toolCode = it.value();

        // Convert to display unit
        double displaySize = sizeMm;
        if (options.unit == Inches) {
            displaySize = sizeMm / 25.4;
        }

        // T{code}C{diameter} - Circular hole (must appear inside M48..% header)
        out << QString("T%1C%2\n").arg(toolCode).arg(displaySize, 0, 'f', options.decimalDigits);
    }

    out << "%\n";
    out << "G90\n"; // Absolute positioning mode
    out << "G05\n"; // Drill mode
}

// ============================================================================
// Hole writing
// ============================================================================

void NCDrillExporter::writeHoles(QTextStream& out, const QList<DrillHole>& holes,
                                  const QMap<double, int>& toolTable, const DrillOptions& options) {
    int currentTool = -1;

    for (const DrillHole& hole : holes) {
        int toolCode = toolTable.value(hole.diameter, -1);
        if (toolCode < 0) continue;

        // Tool change if needed
        if (toolCode != currentTool) {
            out << QString("T%1\n").arg(toolCode);
            currentTool = toolCode;
        }

        // Apply programming origin offset
        QPointF offsetPos = hole.pos - options.programmingOrigin;

        const double halfLen = (hole.slotLength - hole.diameter) / 2.0;
        if (hole.isSlot && options.includeSlotRouting && halfLen > 0.001) {
            // Standard Excellon-2 single-block G85 slot routing: X<sx>Y<sy>G85X<ex>Y<ey>
            double rad = qDegreesToRadians(hole.rotation);
            QPointF dir(cos(rad), sin(rad));

            QPointF startPos = offsetPos - dir * halfLen;
            QPointF endPos = offsetPos + dir * halfLen;

            // Negate Y to align Qt scene Y-down with Gerber/Excellon Y-up
            out << QString("X%1Y%2G85X%3Y%4\n")
                .arg(formatCoordinate(startPos.x(), options))
                .arg(formatCoordinate(-startPos.y(), options))
                .arg(formatCoordinate(endPos.x(), options))
                .arg(formatCoordinate(-endPos.y(), options));
            out << "G05\n"; // Back to drill mode
        } else {
            // Standard drill (Y negated for Gerber/Excellon Y-up alignment)
            out << QString("X%1Y%2\n")
                .arg(formatCoordinate(offsetPos.x(), options))
                .arg(formatCoordinate(-offsetPos.y(), options));
        }
    }
}

// ============================================================================
// Footer writing
// ============================================================================

void NCDrillExporter::writeFooter(QTextStream& out, const DrillOptions& options) {
    Q_UNUSED(options);
    out << "T0\n";    // Deselect tool
    out << "M30\n";   // End of program
}
