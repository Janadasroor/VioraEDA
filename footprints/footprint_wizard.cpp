/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_wizard.h"
#include <QRegularExpression>
#include <QtMath>

using namespace Flux::Model;

namespace {
QString bgaRowLabel(int rowIndex) {
    // JEDEC/IPC-7351 BGA row letters omit I, O, Q, S, X, Z (20-letter alphabet).
    static const char kRowAlphabet[] = "ABCDEFGHJKLMNPRTUVWY";
    constexpr int kBase = 20;
    if (rowIndex < 0) return QStringLiteral("A");
    QString label;
    int n = rowIndex;
    do {
        label.prepend(QLatin1Char(kRowAlphabet[n % kBase]));
        n = (n / kBase) - 1;
    } while (n >= 0);
    return label;
}

int parseTrailingPinCount(const QString& packageName, int fallback) {
    static const QRegularExpression re(QStringLiteral("(\\d+)$"));
    const QRegularExpressionMatch m = re.match(packageName);
    if (m.hasMatch()) {
        bool ok = false;
        const int pins = m.captured(1).toInt(&ok);
        if (ok && pins > 0) return pins;
    }
    return fallback;
}
} // namespace

// ============================================================================
// Layer helpers
// ============================================================================

Flux::Model::FootprintPrimitive::Layer FootprintWizard::topCopper() { return FootprintPrimitive::Top_Copper; }
Flux::Model::FootprintPrimitive::Layer FootprintWizard::bottomCopper() { return FootprintPrimitive::Bottom_Copper; }
Flux::Model::FootprintPrimitive::Layer FootprintWizard::topSilkscreen() { return FootprintPrimitive::Top_Silkscreen; }
Flux::Model::FootprintPrimitive::Layer FootprintWizard::topCourtyard() { return FootprintPrimitive::Top_Courtyard; }
Flux::Model::FootprintPrimitive::Layer FootprintWizard::topFabrication() { return FootprintPrimitive::Top_Fabrication; }

// ============================================================================
// Helper utilities
// ============================================================================

void FootprintWizard::addSilkscreenOutline(Flux::Model::FootprintDefinition& fp, QRectF rect, double lineWidth) {
    // Top line
    FootprintPrimitive t = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.left(), rect.top()), QPointF(rect.right(), rect.top()), lineWidth);
    t.layer = topSilkscreen();
    fp.addPrimitive(t);

    // Right line
    FootprintPrimitive r = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.right(), rect.top()), QPointF(rect.right(), rect.bottom()), lineWidth);
    r.layer = topSilkscreen();
    fp.addPrimitive(r);

    // Bottom line
    FootprintPrimitive b = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.right(), rect.bottom()), QPointF(rect.left(), rect.bottom()), lineWidth);
    b.layer = topSilkscreen();
    fp.addPrimitive(b);

    // Left line (with gap for pin 1)
    double gapSize = 0.6;
    double gapCenter = rect.top() + rect.height() * 0.3;
    FootprintPrimitive l1 = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.left(), rect.bottom()), QPointF(rect.left(), gapCenter + gapSize / 2), lineWidth);
    l1.layer = topSilkscreen();
    fp.addPrimitive(l1);

    FootprintPrimitive l2 = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.left(), gapCenter - gapSize / 2), QPointF(rect.left(), rect.top()), lineWidth);
    l2.layer = topSilkscreen();
    fp.addPrimitive(l2);
}

void FootprintWizard::addFabricationOutline(Flux::Model::FootprintDefinition& fp, QRectF rect, double lineWidth) {
    FootprintPrimitive body = Flux::Model::FootprintPrimitive::createRect(rect.normalized(), false, lineWidth);
    body.layer = topFabrication();
    fp.addPrimitive(body);
}

void FootprintWizard::addCourtyard(Flux::Model::FootprintDefinition& fp, QRectF rect, double lineWidth) {
    FootprintPrimitive t = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.left(), rect.top()), QPointF(rect.right(), rect.top()), lineWidth);
    t.layer = topCourtyard();
    fp.addPrimitive(t);

    FootprintPrimitive r = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.right(), rect.top()), QPointF(rect.right(), rect.bottom()), lineWidth);
    r.layer = topCourtyard();
    fp.addPrimitive(r);

    FootprintPrimitive b = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.right(), rect.bottom()), QPointF(rect.left(), rect.bottom()), lineWidth);
    b.layer = topCourtyard();
    fp.addPrimitive(b);

    FootprintPrimitive l = Flux::Model::FootprintPrimitive::createLine(
        QPointF(rect.left(), rect.bottom()), QPointF(rect.left(), rect.top()), lineWidth);
    l.layer = topCourtyard();
    fp.addPrimitive(l);
}

void FootprintWizard::addReferenceText(Flux::Model::FootprintDefinition& fp, const QString& refDes, QPointF pos, double height) {
    FootprintPrimitive txt = Flux::Model::FootprintPrimitive::createText(refDes, pos, height);
    txt.layer = topSilkscreen();
    fp.addPrimitive(txt);
}

void FootprintWizard::addValueText(Flux::Model::FootprintDefinition& fp, const QString& value, QPointF pos, double height) {
    FootprintPrimitive txt = Flux::Model::FootprintPrimitive::createText(value, pos, height);
    txt.layer = topSilkscreen();
    fp.addPrimitive(txt);
}

void FootprintWizard::addPin1Marker(Flux::Model::FootprintDefinition& fp, QPointF pos, double size) {
    // Small circle to indicate pin 1
    FootprintPrimitive circle = Flux::Model::FootprintPrimitive::createCircle(pos, size, false, 0.1);
    circle.layer = topSilkscreen();
    fp.addPrimitive(circle);
}

// ============================================================================
// DIP (Dual Inline Package)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateDIP(const WizardParams& p) {
    const int pinCount = qMax(2, p.pinCount);
    const double pitch = p.pitch > 0 ? p.pitch : 2.54;
    const double padW = p.padWidth > 0 ? p.padWidth : 1.0;
    const double drill = p.drillSize > 0 ? p.drillSize : 0.8;
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : (pinCount <= 18 ? 6.35 : 14.0);
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    FootprintDefinition fp(QString("DIP-%1").arg(pinCount));
    fp.setDescription(QString("Dual Inline Package, %1 pins, %2mm pitch").arg(pinCount).arg(pitch));
    fp.setCategory("IC");
    fp.setClassification("Through-Hole");

    const int effectivePins = qMax(2, (pinCount % 2 == 0) ? pinCount : pinCount + 1);
    const int halfPins = effectivePins / 2;
    const double rowSpan = p.rowSpan > 0 ? p.rowSpan : 7.62; // Standard DIP row span

    // Generate pads in standard CCW order: left row top-to-bottom (1..N/2),
    // right row bottom-to-top (N/2+1..N).
    for (int i = 0; i < halfPins; ++i) {
        const double y = (i - (halfPins - 1) / 2.0) * pitch;

        // Left row (pins 1..N/2, top-to-bottom)
        FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-rowSpan / 2, -y), QString::number(i + 1), (i == 0) ? "Rect" : "Round",
            QSizeF(padW, padW));
        pad.layer = topCopper();
        pad.data["drill_size"] = drill;
        pad.data["pad_type"] = "Through-Hole";
        fp.addPrimitive(pad);

        // Right row (pins N/2+1..N, bottom-to-top)
        FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(rowSpan / 2, y), QString::number(halfPins + i + 1), "Round",
            QSizeF(padW, padW));
        pad2.layer = topCopper();
        pad2.data["drill_size"] = drill;
        pad2.data["pad_type"] = "Through-Hole";
        fp.addPrimitive(pad2);
    }

    // Body outline (fabrication + silkscreen clear of pads)
    const double bodyHalfH = (halfPins - 1) * pitch / 2.0 + 1.5;
    const QRectF fabRect(-bodyW / 2, -bodyHalfH, bodyW, bodyHalfH * 2);
    addFabricationOutline(fp, fabRect);

    const double silkHalfW = qMin(bodyW / 2, qMax(0.2, rowSpan / 2 - padW / 2 - 0.25));
    addSilkscreenOutline(fp, QRectF(-silkHalfW, -bodyHalfH, silkHalfW * 2, bodyHalfH * 2));

    // Pin 1 marker
    const double pin1Y = (halfPins - 1) * pitch / 2.0;
    addPin1Marker(fp, QPointF(-rowSpan / 2 - padW / 2 - 0.5, pin1Y), 0.4);

    // Courtyard
    addCourtyard(fp, QRectF(-rowSpan / 2 - padW / 2 - cyExtra, -bodyHalfH - cyExtra,
                             rowSpan + padW + cyExtra * 2, bodyHalfH * 2 + cyExtra * 2));

    // Reference designator & Value
    addReferenceText(fp, "U?", QPointF(0, bodyHalfH + 1.5), 1.0);
    addValueText(fp, "Value", QPointF(0, -bodyHalfH - 1.0), 1.0);

    return fp;
}

// ============================================================================
// SOIC / SOP (Small Outline IC)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateSOIC(const WizardParams& p) {
    const int pinCount = qMax(2, p.pinCount);
    const double pitch = p.pitch > 0 ? p.pitch : 1.27;
    const double padW = p.padWidth > 0 ? p.padWidth : 0.6;
    const double padH = p.padHeight > 0 ? p.padHeight : 1.5;
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : 3.9;
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    FootprintDefinition fp(QString("SOIC-%1").arg(pinCount));
    fp.setDescription(QString("Small Outline IC, %1 pins, %2mm pitch").arg(pinCount).arg(pitch));
    fp.setCategory("IC");
    fp.setClassification("SMD");

    const int effectivePins = qMax(2, (pinCount % 2 == 0) ? pinCount : pinCount + 1);
    const int halfPins = effectivePins / 2;
    const double rowSpan = p.rowSpan > 0 ? p.rowSpan : 5.3; // Standard SOIC-8 row span

    // Generate pads (gull-wing style) in standard CCW order:
    // left row top-to-bottom (1..N/2), right row bottom-to-top (N/2+1..N).
    for (int i = 0; i < halfPins; ++i) {
        const double y = (i - (halfPins - 1) / 2.0) * pitch;

        // Left row (top-to-bottom)
        FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-rowSpan / 2, -y), QString::number(i + 1), "Rect",
            QSizeF(padH, padW));
        pad.layer = topCopper();
        fp.addPrimitive(pad);

        // Right row (bottom-to-top)
        FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(rowSpan / 2, y), QString::number(halfPins + i + 1), "Rect",
            QSizeF(padH, padW));
        pad2.layer = topCopper();
        fp.addPrimitive(pad2);
    }

    // Body outline (fabrication + silkscreen clear of pads)
    const double bodyHalfH = p.bodyHeight > 0 ? p.bodyHeight / 2.0 : ((halfPins - 1) * pitch / 2.0 + 0.5);
    addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyHalfH, bodyW, bodyHalfH * 2));

    const double silkHalfW = qMin(bodyW / 2, qMax(0.2, rowSpan / 2 - padH / 2 - 0.2));
    addSilkscreenOutline(fp, QRectF(-silkHalfW, -bodyHalfH, silkHalfW * 2, bodyHalfH * 2));

    // Pin 1 marker
    const double pin1Y = (halfPins - 1) * pitch / 2.0;
    addPin1Marker(fp, QPointF(-qMax(bodyW / 2, rowSpan / 2 + padH / 2) - 0.5, pin1Y), 0.3);

    // Courtyard (use half pad extent from pad center)
    const double cyHalfW = rowSpan / 2 + padH / 2 + cyExtra;
    const double cyHalfH = qMax(bodyHalfH, (halfPins - 1) * pitch / 2.0 + padW / 2) + cyExtra;
    addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));

    addReferenceText(fp, "U?", QPointF(0, bodyHalfH + 1.5), 1.0);
    addValueText(fp, "Value", QPointF(0, -bodyHalfH - 1.0), 1.0);

    return fp;
}

// ============================================================================
// QFP (Quad Flat Package)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateQFP(const WizardParams& p) {
    const int pinCount = qMax(4, p.pinCount);
    const double pitch = p.pitch > 0 ? p.pitch : 0.8;
    const double padW = p.padWidth > 0 ? p.padWidth : 0.5;
    const double padH = p.padHeight > 0 ? p.padHeight : 1.2;
    const int effectivePins = qMax(4, ((pinCount + 3) / 4) * 4);
    const int pinsPerSide = effectivePins / 4;
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : (pinsPerSide * pitch + 1.0);
    const double bodyH = p.bodyHeight > 0 ? p.bodyHeight : bodyW;
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    FootprintDefinition fp(QString("QFP-%1").arg(pinCount));
    fp.setDescription(QString("Quad Flat Package, %1 pins, %2mm pitch").arg(pinCount).arg(pitch));
    fp.setCategory("IC");
    fp.setClassification("SMD");

    const double rowSpan = p.rowSpan > 0 ? p.rowSpan : bodyW + padH + 0.5;

    // Generate pads on all 4 sides with properly oriented pad dimensions
    int pinNum = 1;
    for (int side = 0; side < 4; ++side) {
        for (int i = 0; i < pinsPerSide; ++i) {
            const double pos = (i - (pinsPerSide - 1) / 2.0) * pitch;
            QPointF padPos;
            QSizeF padSize;

            if (side == 0) { // Top: left to right (narrow X, long Y)
                padPos = QPointF(pos, -rowSpan / 2);
                padSize = QSizeF(padW, padH);
            } else if (side == 1) { // Right: top to bottom (long X, narrow Y)
                padPos = QPointF(rowSpan / 2, pos);
                padSize = QSizeF(padH, padW);
            } else if (side == 2) { // Bottom: right to left (narrow X, long Y)
                padPos = QPointF(-pos, rowSpan / 2);
                padSize = QSizeF(padW, padH);
            } else { // Left: bottom to top (long X, narrow Y)
                padPos = QPointF(-rowSpan / 2, -pos);
                padSize = QSizeF(padH, padW);
            }

            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                padPos, QString::number(pinNum++), "Rect", padSize);
            pad.layer = topCopper();
            fp.addPrimitive(pad);
        }
    }

    // Body outline (fabrication + silkscreen)
    addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
    addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));

    // Pin 1 marker
    const double pin1X = -(pinsPerSide - 1) * pitch / 2.0;
    addPin1Marker(fp, QPointF(pin1X, -rowSpan / 2 - padH / 2 - 0.5), 0.3);

    // Courtyard (use padH/2 outward extent from rowSpan/2)
    const double cyHalf = rowSpan / 2 + padH / 2 + cyExtra;
    addCourtyard(fp, QRectF(-cyHalf, -cyHalf, cyHalf * 2, cyHalf * 2));

    addReferenceText(fp, "U?", QPointF(0, bodyH / 2 + padH + 1.2), 1.0);
    addValueText(fp, "Value", QPointF(0, -bodyH / 2 - padH - 1.0), 1.0);

    return fp;
}

// ============================================================================
// QFN (Quad Flat No-lead)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateQFN(const WizardParams& p) {
    const int pinCount = qMax(4, p.pinCount);
    const double pitch = p.pitch > 0 ? p.pitch : 0.5;
    const double padW = p.padWidth > 0 ? p.padWidth : 0.3;
    const double padH = p.padHeight > 0 ? p.padHeight : 0.8;
    const int effectivePins = qMax(4, ((pinCount + 3) / 4) * 4);
    const int pinsPerSide = effectivePins / 4;
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : (pinsPerSide * pitch + 1.0);
    const double bodyH = p.bodyHeight > 0 ? p.bodyHeight : bodyW;
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    FootprintDefinition fp(QString("QFN-%1").arg(pinCount));
    fp.setDescription(QString("Quad Flat No-lead, %1 pins, %2mm pitch").arg(pinCount).arg(pitch));
    fp.setCategory("IC");
    fp.setClassification("SMD");

    // Seat QFN pads flush to body edge (with slight outward heel/toe extension)
    const double rowSpanX = p.rowSpan > 0 ? p.rowSpan : bodyW;
    const double rowSpanY = p.rowSpan > 0 ? p.rowSpan : bodyH;

    // Generate pads on all 4 sides with properly oriented pad dimensions
    int pinNum = 1;
    for (int side = 0; side < 4; ++side) {
        for (int i = 0; i < pinsPerSide; ++i) {
            const double pos = (i - (pinsPerSide - 1) / 2.0) * pitch;
            QPointF padPos;
            QSizeF padSize;

            if (side == 0) { // Top: narrow X, long Y
                padPos = QPointF(pos, -rowSpanY / 2);
                padSize = QSizeF(padW, padH);
            } else if (side == 1) { // Right: long X, narrow Y
                padPos = QPointF(rowSpanX / 2, pos);
                padSize = QSizeF(padH, padW);
            } else if (side == 2) { // Bottom: narrow X, long Y
                padPos = QPointF(-pos, rowSpanY / 2);
                padSize = QSizeF(padW, padH);
            } else { // Left: long X, narrow Y
                padPos = QPointF(-rowSpanX / 2, -pos);
                padSize = QSizeF(padH, padW);
            }

            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                padPos, QString::number(pinNum++), "Rect", padSize);
            pad.layer = topCopper();
            fp.addPrimitive(pad);
        }
    }

    // Exposed thermal pad (center), sized from both bodyWidth and bodyHeight
    const double thermalW = bodyW * 0.6;
    const double thermalH = bodyH * 0.6;
    if (thermalW > 0 && thermalH > 0) {
        FootprintPrimitive thermal = Flux::Model::FootprintPrimitive::createPad(
            QPointF(0, 0), "EP", "Rect", QSizeF(thermalW, thermalH));
        thermal.layer = topCopper();
        fp.addPrimitive(thermal);
    }

    // Body outline (fabrication + silkscreen)
    addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
    addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));

    // Pin 1 marker
    const double pin1X = -(pinsPerSide - 1) * pitch / 2.0;
    addPin1Marker(fp, QPointF(pin1X, -rowSpanY / 2 - padH / 2 - 0.4), 0.3);

    // Courtyard (use padH/2 outward extent from rowSpan/2)
    const double cyHalfW = qMax(bodyW / 2, rowSpanX / 2 + padH / 2) + cyExtra;
    const double cyHalfH = qMax(bodyH / 2, rowSpanY / 2 + padH / 2) + cyExtra;
    addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));

    addReferenceText(fp, "U?", QPointF(0, cyHalfH + 1.0), 1.0);
    addValueText(fp, "Value", QPointF(0, -cyHalfH - 1.0), 1.0);

    return fp;
}

// ============================================================================
// BGA (Ball Grid Array)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateBGA(const WizardParams& p) {
    if (p.pinCount <= 0) {
        FootprintDefinition empty("BGA-0");
        empty.setDescription("Invalid BGA (pinCount <= 0)");
        empty.setCategory("IC");
        empty.setClassification("SMD");
        return empty;
    }

    const int pinCount = p.pinCount;
    const double pitch = p.pitch > 0 ? p.pitch : 1.0;
    const double padW = p.padWidth > 0 ? p.padWidth : 0.5;
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    // Calculate grid dimensions
    const int gridSize = qCeil(qSqrt(pinCount));
    FootprintDefinition fp(QString("BGA-%1").arg(pinCount));
    fp.setDescription(QString("Ball Grid Array, %1 balls, %2mm pitch").arg(pinCount).arg(pitch));
    fp.setCategory("IC");
    fp.setClassification("SMD");

    // Generate ball pads in a grid with JEDEC/IPC row labels (skipping I, O, Q, S, X, Z)
    int pinNum = 1;
    for (int r = 0; r < gridSize; ++r) {
        const QString rowLabel = bgaRowLabel(r);
        for (int c = 0; c < gridSize; ++c) {
            if (pinNum > pinCount) break;

            const double x = (c - (gridSize - 1) / 2.0) * pitch;
            const double y = (r - (gridSize - 1) / 2.0) * pitch;

            const QString padName = rowLabel + QString::number(c + 1);

            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                QPointF(x, y), padName, "Round", QSizeF(padW, padW));
            pad.layer = topCopper();
            pad.data["pad_type"] = "SMD";
            fp.addPrimitive(pad);

            pinNum++;
        }
    }

    // Body outline (fabrication + silkscreen)
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : ((gridSize - 1) * pitch + 1.0);
    const double bodyH = p.bodyHeight > 0 ? p.bodyHeight : bodyW;
    addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
    addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));

    // Pin 1 marker (A1 corner)
    const double a1X = -(gridSize - 1) * pitch / 2.0;
    const double a1Y = -(gridSize - 1) * pitch / 2.0;
    addPin1Marker(fp, QPointF(a1X - 0.5, a1Y - 0.5), 0.4);

    // Courtyard
    addCourtyard(fp, QRectF(-bodyW / 2 - cyExtra, -bodyH / 2 - cyExtra,
                             bodyW + cyExtra * 2, bodyH + cyExtra * 2));

    addReferenceText(fp, "U?", QPointF(0, bodyH / 2 + 1.5), 1.0);
    addValueText(fp, "Value", QPointF(0, -bodyH / 2 - 1.0), 1.0);

    return fp;
}

// ============================================================================
// SOT (Small Outline Transistor)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateSOT(const WizardParams& p) {
    QString name = p.packageType.contains("SOT", Qt::CaseInsensitive) ? p.packageType : "SOT-23";
    FootprintDefinition fp(name);
    fp.setDescription(QString("%1 transistor package").arg(name));
    fp.setCategory("Transistors");
    fp.setClassification("SMD");

    int pinCount = qMax(1, p.pinCount > 0 ? p.pinCount : 3);
    double bodyW = p.bodyWidth > 0 ? p.bodyWidth : 2.9;
    double bodyH = p.bodyHeight > 0 ? p.bodyHeight : 1.3;
    double cyExtra = qMax(0.0, p.courtyardExtra);

    if (name.compare("SOT-23", Qt::CaseInsensitive) == 0) {
        // 3 pads: left, right-top, right-bottom
        FootprintPrimitive pad1 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-1.5, 0), "1", "Rect", QSizeF(0.8, 0.7));
        pad1.layer = topCopper();
        fp.addPrimitive(pad1);

        FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(1.5, 0.95), "2", "Rect", QSizeF(0.8, 0.7));
        pad2.layer = topCopper();
        fp.addPrimitive(pad2);

        FootprintPrimitive pad3 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(1.5, -0.95), "3", "Rect", QSizeF(0.8, 0.7));
        pad3.layer = topCopper();
        fp.addPrimitive(pad3);

        addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        const double cyHalfW = qMax(bodyW / 2, 1.5 + 0.4) + cyExtra;
        const double cyHalfH = qMax(bodyH / 2, 0.95 + 0.35) + cyExtra;
        addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));
        addReferenceText(fp, "Q?", QPointF(0, cyHalfH + 1.0), 1.0);
    } else if (name.compare("SOT-223", Qt::CaseInsensitive) == 0) {
        // 4 pads: 3 signal + 1 thermal
        FootprintPrimitive pad1 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-1.5, 1.5), "1", "Rect", QSizeF(0.9, 1.2));
        pad1.layer = topCopper();
        fp.addPrimitive(pad1);

        FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-1.5, 0), "2", "Rect", QSizeF(0.9, 1.2));
        pad2.layer = topCopper();
        fp.addPrimitive(pad2);

        FootprintPrimitive pad3 = Flux::Model::FootprintPrimitive::createPad(
            QPointF(-1.5, -1.5), "3", "Rect", QSizeF(0.9, 1.2));
        pad3.layer = topCopper();
        fp.addPrimitive(pad3);

        // Thermal pad
        FootprintPrimitive thermal = Flux::Model::FootprintPrimitive::createPad(
            QPointF(1.8, 0), "4", "Rect", QSizeF(3.5, 6.5));
        thermal.layer = topCopper();
        fp.addPrimitive(thermal);

        addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        const double cyLeft = qMin(-bodyW / 2, -1.5 - 0.45) - cyExtra;
        const double cyRight = qMax(bodyW / 2, 1.8 + 1.75) + cyExtra;
        const double cyHalfH = qMax(bodyH / 2, 3.25) + cyExtra;
        addCourtyard(fp, QRectF(cyLeft, -cyHalfH, cyRight - cyLeft, cyHalfH * 2));
        addReferenceText(fp, "Q?", QPointF(0, cyHalfH + 1.0), 1.0);
    } else {
        // Generic: evenly spaced pads
        const double pitch = p.pitch > 0 ? p.pitch : 1.27;
        const double padW = p.padWidth > 0 ? p.padWidth : 0.8;
        const double padH = p.padHeight > 0 ? p.padHeight : 0.7;
        for (int i = 0; i < pinCount; ++i) {
            double y = (i - (pinCount - 1) / 2.0) * pitch;
            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                QPointF(p.rowSpan / 2, -y), QString::number(i + 1), "Rect",
                QSizeF(padW, padH));
            pad.layer = topCopper();
            fp.addPrimitive(pad);
        }
        addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        const double cyHalfW = qMax(bodyW / 2, qAbs(p.rowSpan) / 2 + padW / 2) + cyExtra;
        const double cyHalfH = qMax(bodyH / 2, (pinCount - 1) * pitch / 2.0 + padH / 2) + cyExtra;
        addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));
    }

    return fp;
}

// ============================================================================
// Passive SMD (0201, 0402, 0603, 0805, 1206, 1812, 2512)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generatePassiveSMD(const WizardParams& p) {
    QString name = p.packageType;
    if (!name.contains(QRegularExpression("^[0-9]"))) {
        name = "0603"; // Default
    }

    FootprintDefinition fp(name);
    fp.setDescription(QString("SMD passive %1").arg(name));
    fp.setCategory("Passives");
    fp.setClassification("SMD");

    // Standard dimensions for common packages
    double len = 1.6, wid = 0.8, padW = 0.8, padH = 0.9, gap = 0.6;

    if (name == "0201") { len = 0.6; wid = 0.3; padW = 0.3; padH = 0.35; gap = 0.2; }
    else if (name == "0402") { len = 1.0; wid = 0.5; padW = 0.6; padH = 0.6; gap = 0.4; }
    else if (name == "0603") { len = 1.6; wid = 0.8; padW = 0.8; padH = 0.9; gap = 0.6; }
    else if (name == "0805") { len = 2.0; wid = 1.25; padW = 1.0; padH = 1.2; gap = 0.8; }
    else if (name == "1206") { len = 3.2; wid = 1.6; padW = 1.3; padH = 1.5; gap = 1.0; }
    else if (name == "1812") { len = 4.5; wid = 3.2; padW = 1.5; padH = 2.5; gap = 1.5; }
    else if (name == "2512") { len = 6.3; wid = 3.2; padW = 1.8; padH = 2.5; gap = 2.0; }

    // Honor user-supplied dimensions when provided
    if (p.bodyWidth > 0) len = p.bodyWidth;
    if (p.bodyHeight > 0) wid = p.bodyHeight;
    if (p.padWidth > 0) padW = p.padWidth;
    if (p.padHeight > 0) padH = p.padHeight;

    // Two pads centered at ±(gap + padW) / 2.0
    const double padCenterX = (gap + padW) / 2.0;
    FootprintPrimitive pad1 = Flux::Model::FootprintPrimitive::createPad(
        QPointF(-padCenterX, 0), "1", "Rect", QSizeF(padW, padH));
    pad1.layer = topCopper();
    fp.addPrimitive(pad1);

    FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
        QPointF(padCenterX, 0), "2", "Rect", QSizeF(padW, padH));
    pad2.layer = topCopper();
    fp.addPrimitive(pad2);

    // Body outline (fabrication layer)
    addFabricationOutline(fp, QRectF(-len / 2, -wid / 2, len, wid), 0.1);

    // Courtyard (honoring p.courtyardExtra)
    const double cyExtra = qMax(0.0, p.courtyardExtra);
    const double cyHalfW = qMax(len / 2, padCenterX + padW / 2) + cyExtra;
    const double cyHalfH = qMax(wid / 2, padH / 2) + cyExtra;
    addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));

    addReferenceText(fp, "R?", QPointF(0, cyHalfH + 0.8), 1.0);
    addValueText(fp, "Value", QPointF(0, -cyHalfH - 0.8), 1.0);

    return fp;
}

// ============================================================================
// Passive THT (Axial, Radial)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generatePassiveTHT(const WizardParams& p) {
    QString name = p.packageType.isEmpty() ? "Axial" : p.packageType;
    FootprintDefinition fp(name);
    fp.setDescription(QString("Through-hole passive %1").arg(name));
    fp.setCategory("Passives");
    fp.setClassification("Through-Hole");

    double holeSpacing = p.rowSpan > 0 ? p.rowSpan : 10.16; // Standard 0.4" spacing
    double drill = p.drillSize > 0 ? p.drillSize : 0.8;
    double padDia = p.padWidth > 0 ? p.padWidth : 1.6;
    double cyExtra = qMax(0.0, p.courtyardExtra);

    // Two through-hole pads
    FootprintPrimitive pad1 = Flux::Model::FootprintPrimitive::createPad(
        QPointF(-holeSpacing / 2, 0), "1", "Round", QSizeF(padDia, padDia));
    pad1.layer = topCopper();
    pad1.data["drill_size"] = drill;
    pad1.data["pad_type"] = "Through-Hole";
    fp.addPrimitive(pad1);

    FootprintPrimitive pad2 = Flux::Model::FootprintPrimitive::createPad(
        QPointF(holeSpacing / 2, 0), "2", "Round", QSizeF(padDia, padDia));
    pad2.layer = topCopper();
    pad2.data["drill_size"] = drill;
    pad2.data["pad_type"] = "Through-Hole";
    fp.addPrimitive(pad2);

    // Fabrication body outline
    const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : qMax(2.0, holeSpacing * 0.6);
    const double bodyH = p.bodyHeight > 0 ? p.bodyHeight : 2.5;
    addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));

    // Courtyard
    const double cyHalfW = qMax(bodyW / 2, holeSpacing / 2 + padDia / 2) + cyExtra;
    const double cyHalfH = qMax(bodyH / 2, padDia / 2) + cyExtra;
    addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));

    addReferenceText(fp, name.compare("Axial", Qt::CaseInsensitive) == 0 ? "R?" : "C?", QPointF(0, cyHalfH + 1.0), 1.0);

    return fp;
}

// ============================================================================
// TO (TO-220, TO-92, TO-3)
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generateTO(const WizardParams& p) {
    QString name = p.packageType.contains("TO", Qt::CaseInsensitive) ? p.packageType : "TO-220";
    FootprintDefinition fp(name);
    fp.setDescription(QString("%1 transistor package").arg(name));
    fp.setCategory("Transistors");
    fp.setClassification("Through-Hole");
    const double cyExtra = qMax(0.0, p.courtyardExtra);

    if (name.compare("TO-220", Qt::CaseInsensitive) == 0) {
        // 3 pads with 2.54mm pitch
        const double pitch = p.pitch > 0 ? p.pitch : 2.54;
        const double drill = p.drillSize > 0 ? p.drillSize : 1.0;
        const double bodyW = p.bodyWidth > 0 ? p.bodyWidth : 10.0;
        const double bodyH = p.bodyHeight > 0 ? p.bodyHeight : 5.0;
        for (int i = 0; i < 3; ++i) {
            double x = (i - 1) * pitch;
            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                QPointF(x, 0), QString::number(i + 1), "Oblong", QSizeF(1.8, 1.2));
            pad.layer = topCopper();
            pad.data["drill_size"] = drill;
            pad.data["pad_type"] = "Through-Hole";
            fp.addPrimitive(pad);
        }

        // Body outline (fabrication + silkscreen)
        addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));

        // Courtyard (honoring p.courtyardExtra)
        const double cyHalfW = qMax(bodyW / 2, pitch + 0.9) + cyExtra;
        const double cyHalfH = qMax(bodyH / 2, 0.6) + cyExtra;
        addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2), 0.05);
        addReferenceText(fp, "Q?", QPointF(0, cyHalfH + 1.0), 1.0);

    } else if (name.compare("TO-92", Qt::CaseInsensitive) == 0) {
        // 3 pads: E-B-C with specific spacing
        double positions[] = {-1.27, 0, 1.27};
        for (int i = 0; i < 3; ++i) {
            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                QPointF(positions[i], 0), QString::number(i + 1), "Round",
                QSizeF(1.2, 1.2));
            pad.layer = topCopper();
            pad.data["drill_size"] = 0.7;
            pad.data["pad_type"] = "Through-Hole";
            fp.addPrimitive(pad);
        }

        // Body outline (fabrication + silkscreen semicircle approximation)
        addFabricationOutline(fp, QRectF(-2.5, -5.0, 5.0, 5.0));

        FootprintPrimitive line1 = Flux::Model::FootprintPrimitive::createLine(
            QPointF(-2.5, 0), QPointF(-2.5, -2.5), 0.15);
        line1.layer = topSilkscreen();
        fp.addPrimitive(line1);

        FootprintPrimitive line2 = Flux::Model::FootprintPrimitive::createLine(
            QPointF(2.5, 0), QPointF(2.5, -2.5), 0.15);
        line2.layer = topSilkscreen();
        fp.addPrimitive(line2);

        FootprintPrimitive arc = Flux::Model::FootprintPrimitive::createArc(
            QPointF(0, -2.5), 2.5, 0, 180, 0.15);
        arc.layer = topSilkscreen();
        fp.addPrimitive(arc);

        // Courtyard
        addCourtyard(fp, QRectF(-2.5 - cyExtra, -5.0 - cyExtra, 5.0 + cyExtra * 2, 5.6 + cyExtra * 2));
        addReferenceText(fp, "Q?", QPointF(0, -5.0 - cyExtra - 1.0), 1.0);

    } else {
        // Generic TO: pads in a row
        int pins = qMax(1, p.pinCount > 0 ? p.pinCount : 3);
        double pitch = p.pitch > 0 ? p.pitch : 2.54;
        double padW = p.padWidth > 0 ? p.padWidth : 1.8;
        double drill = p.drillSize > 0 ? p.drillSize : 1.0;
        double bodyW = p.bodyWidth > 0 ? p.bodyWidth : (pins * pitch + 2.0);
        double bodyH = p.bodyHeight > 0 ? p.bodyHeight : 5.0;
        for (int i = 0; i < pins; ++i) {
            double x = (i - (pins - 1) / 2.0) * pitch;
            FootprintPrimitive pad = Flux::Model::FootprintPrimitive::createPad(
                QPointF(x, 0), QString::number(i + 1), "Round",
                QSizeF(padW, padW));
            pad.layer = topCopper();
            pad.data["drill_size"] = drill;
            pad.data["pad_type"] = "Through-Hole";
            fp.addPrimitive(pad);
        }
        addFabricationOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        addSilkscreenOutline(fp, QRectF(-bodyW / 2, -bodyH / 2, bodyW, bodyH));
        const double cyHalfW = qMax(bodyW / 2, (pins - 1) * pitch / 2.0 + padW / 2) + cyExtra;
        const double cyHalfH = qMax(bodyH / 2, padW / 2) + cyExtra;
        addCourtyard(fp, QRectF(-cyHalfW, -cyHalfH, cyHalfW * 2, cyHalfH * 2));
    }

    return fp;
}

// ============================================================================
// Main generate dispatcher
// ============================================================================

Flux::Model::FootprintDefinition FootprintWizard::generate(const WizardParams& params) {
    QString type = params.packageType.toUpper();

    // Map package type to generator
    if (type.startsWith("DIP")) return generateDIP(params);
    if (type.startsWith("SOIC") || type.startsWith("SOP") || type.startsWith("TSSOP") ||
        type.startsWith("SSOP") || type.startsWith("MSOP")) return generateSOIC(params);
    if (type.startsWith("QFP") || type.startsWith("LQFP") || type.startsWith("TQFP") ||
        type.startsWith("PQFP")) return generateQFP(params);
    if (type.startsWith("QFN") || type.startsWith("DFN")) return generateQFN(params);
    if (type.startsWith("BGA") || type.startsWith("CSP")) return generateBGA(params);
    if (type.startsWith("SOT")) return generateSOT(params);
    if (type.startsWith("TO")) return generateTO(params);
    if (type == "AXIAL" || type == "RADIAL") return generatePassiveTHT(params);

    // Check for passive SMD package names
    if (type == "0201" || type == "0402" || type == "0603" || type == "0805" ||
        type == "1206" || type == "1812" || type == "2512") {
        return generatePassiveSMD(params);
    }

    // Default: try to infer from dimensions
    if (params.pinCount > 4 && params.classification == "Through-Hole") {
        return generateDIP(params);
    }
    if (params.pinCount > 4 && params.classification == "SMD") {
        return generateSOIC(params);
    }

    // Ultimate fallback
    FootprintDefinition fallback("Custom");
    fallback.setDescription("Custom footprint (wizard fallback)");
    fallback.setCategory(params.category.isEmpty() ? "Custom" : params.category);
    return fallback;
}

// ============================================================================
// Predefined package parameters
// ============================================================================

FootprintWizard::WizardParams FootprintWizard::getPredefined(const QString& packageName) {
    WizardParams p;
    const QString upper = packageName.trimmed().toUpper();
    p.packageType = upper;

    // DIP packages
    if (upper.startsWith("DIP")) {
        p.classification = "Through-Hole";
        p.category = "IC";
        const int pins = parseTrailingPinCount(upper, 8);
        p.pinCount = pins;
        p.pitch = 2.54;
        p.padWidth = 1.0;
        p.rowSpan = (pins <= 18) ? 7.62 : 15.24; // 300mil vs 600mil
        p.drillSize = 0.8;
        p.bodyWidth = (pins <= 18) ? 6.35 : 14.0;
        p.courtyardExtra = 0.5;
    }
    // SOIC / SOP / TSSOP packages
    else if (upper.startsWith("SOIC") || upper.startsWith("SOP") ||
             upper.startsWith("TSSOP") || upper.startsWith("SSOP") ||
             upper.startsWith("MSOP")) {
        p.classification = "SMD";
        p.category = "IC";
        const int pins = parseTrailingPinCount(upper, 8);
        p.pinCount = pins;
        p.pitch = upper.startsWith("TSSOP") ? 0.65 : 1.27;
        p.padWidth = 0.6;
        p.padHeight = 1.5;
        p.rowSpan = 5.3;
        p.bodyWidth = 3.9;
        p.bodyHeight = (pins / 2 - 1) * p.pitch + 1.0;
        p.courtyardExtra = 0.5;
    }
    // QFP packages
    else if (upper.startsWith("QFP") || upper.startsWith("LQFP") ||
             upper.startsWith("TQFP") || upper.startsWith("PQFP")) {
        p.classification = "SMD";
        p.category = "IC";
        const int pins = parseTrailingPinCount(upper, 44);
        p.pinCount = pins;
        const int pinsPerSide = qMax(1, pins / 4);
        p.pitch = (pins <= 64) ? 0.8 : 0.5;
        p.padWidth = 0.5;
        p.padHeight = 1.2;
        p.rowSpan = pinsPerSide * p.pitch + 3.0;
        p.bodyWidth = pinsPerSide * p.pitch + 1.0;
        p.bodyHeight = p.bodyWidth;
        p.courtyardExtra = 0.5;
    }
    // QFN / DFN packages
    else if (upper.startsWith("QFN") || upper.startsWith("DFN")) {
        p.classification = "SMD";
        p.category = "IC";
        const int pins = parseTrailingPinCount(upper, 16);
        p.pinCount = pins;
        const int pinsPerSide = qMax(1, pins / 4);
        p.pitch = 0.5;
        p.padWidth = 0.3;
        p.padHeight = 0.8;
        p.rowSpan = pinsPerSide * p.pitch + 1.5;
        p.bodyWidth = pinsPerSide * p.pitch + 1.0;
        p.bodyHeight = p.bodyWidth;
        p.courtyardExtra = 0.5;
    }
    // BGA / CSP packages
    else if (upper.startsWith("BGA") || upper.startsWith("CSP")) {
        p.classification = "SMD";
        p.category = "IC";
        const int pins = parseTrailingPinCount(upper, 256);
        p.pinCount = pins;
        p.pitch = 1.0;
        p.padWidth = 0.5;
        p.drillSize = 0.0;
        p.courtyardExtra = 0.5;
    }
    // SOT packages
    else if (upper.startsWith("SOT")) {
        p.classification = "SMD";
        p.category = "Transistors";
        if (upper.contains("23")) {
            p.pinCount = 3;
            p.bodyWidth = 2.9;
            p.bodyHeight = 1.3;
        } else if (upper.contains("223")) {
            p.pinCount = 4;
            p.bodyWidth = 6.5;
            p.bodyHeight = 3.5;
        } else if (upper.contains("89")) {
            p.pinCount = 3;
            p.bodyWidth = 4.5;
            p.bodyHeight = 2.5;
        } else {
            p.pinCount = 3;
            p.pitch = 1.27;
            p.rowSpan = 2.0;
            p.bodyWidth = 3.0;
            p.bodyHeight = 1.5;
        }
        p.padWidth = 0.8;
        p.padHeight = 0.7;
        p.courtyardExtra = 0.5;
    }
    // TO packages
    else if (upper.startsWith("TO")) {
        p.classification = "Through-Hole";
        p.category = "Transistors";
        p.drillSize = 1.0;
        p.padWidth = 1.8;
        p.pitch = 2.54;
        if (upper.contains("220")) {
            p.pinCount = 3;
            p.bodyWidth = 10.0;
            p.bodyHeight = 5.0;
        } else if (upper.contains("92")) {
            p.pinCount = 3;
            p.pitch = 1.27;
        } else {
            p.pinCount = 3;
        }
        p.courtyardExtra = 1.0;
    }
    // Passive SMD
    else if (upper == "0201" || upper == "0402" || upper == "0603" ||
             upper == "0805" || upper == "1206" || upper == "1812" ||
             upper == "2512") {
        p.classification = "SMD";
        p.category = "Passives";
        p.courtyardExtra = 0.3;
    }
    // Passive THT
    else if (upper == "AXIAL" || upper == "RADIAL") {
        p.classification = "Through-Hole";
        p.category = "Passives";
        p.drillSize = 0.8;
        p.rowSpan = 10.16;
        p.courtyardExtra = 0.5;
    }

    return p;
}

QStringList FootprintWizard::getSupportedPackages() {
    QStringList packages;

    // DIP
    for (int pins : {6, 8, 14, 16, 18, 20, 24, 28, 40})
        packages << QString("DIP-%1").arg(pins);

    // SOIC
    for (int pins : {8, 14, 16, 20, 24, 28})
        packages << QString("SOIC-%1").arg(pins);

    // TSSOP
    for (int pins : {8, 14, 16, 20, 24, 28})
        packages << QString("TSSOP-%1").arg(pins);

    // QFP
    for (int pins : {44, 52, 64, 80, 100, 128, 144, 176, 208})
        packages << QString("QFP-%1").arg(pins);

    // QFN
    for (int pins : {16, 20, 24, 28, 32, 40, 48, 56, 64})
        packages << QString("QFN-%1").arg(pins);

    // BGA
    for (int pins : {16, 25, 36, 49, 64, 100, 144, 256})
        packages << QString("BGA-%1").arg(pins);

    // SOT
    packages << "SOT-23" << "SOT-223" << "SOT-89";

    // TO
    packages << "TO-220" << "TO-92" << "TO-3";

    // Passive SMD
    packages << "0201" << "0402" << "0603" << "0805" << "1206" << "1812" << "2512";

    // Passive THT
    packages << "Axial" << "Radial";

    return packages;
}

QString FootprintWizard::getCategory(const QString& packageName) {
    const QString upper = packageName.trimmed().toUpper();
    if (upper.startsWith("DIP") || upper.startsWith("SOIC") || upper.startsWith("SOP") ||
        upper.startsWith("TSSOP") || upper.startsWith("SSOP") || upper.startsWith("MSOP") ||
        upper.startsWith("QFP") || upper.startsWith("LQFP") || upper.startsWith("TQFP") ||
        upper.startsWith("PQFP") || upper.startsWith("QFN") || upper.startsWith("DFN") ||
        upper.startsWith("BGA") || upper.startsWith("CSP"))
        return "IC";
    if (upper.startsWith("SOT") || upper.startsWith("TO"))
        return "Transistors";
    if (upper == "0201" || upper == "0402" || upper == "0603" ||
        upper == "0805" || upper == "1206" || upper == "1812" ||
        upper == "2512" || upper == "AXIAL" || upper == "RADIAL")
        return "Passives";
    return "Custom";
}
