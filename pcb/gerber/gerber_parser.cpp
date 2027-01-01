/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gerber_parser.h"
#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <QDebug>
#include <cmath>

GerberLayer* GerberParser::parse(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "GerberParser: Could not open" << filePath;
        return nullptr;
    }

    GerberParser parser;
    GerberLayer* layer = new GerberLayer(filePath);
    
    QTextStream in(&file);
    parser.parseContent(in.readAll(), layer);

    qDebug() << "GerberParser: Parsed" << layer->primitives().size() << "primitives from" << filePath;
    return layer;
}

void GerberParser::parseContent(const QString& content, GerberLayer* layer) {
    // Detect Excellon even when preceded by leading comments or whitespace
    bool isExcellonFile = false;
    const QStringList allLines = content.split('\n');
    for (const QString& rawLine : allLines) {
        const QString trimmed = rawLine.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(';')) continue;
        isExcellonFile = (trimmed == "M48");
        break;
    }

    if (isExcellonFile) {
        m_state.isExcellon = true;
        // Default Excellon format: 2.4 INCH leading-zero suppression until header specifies otherwise
        m_state.unitFactor = 25.4;
        m_state.formatInt = 2;
        m_state.formatDec = 4;
        m_state.suppressTrailingZeros = false;

        for (const QString& line : allLines) {
            parseLine(line.trimmed(), layer);
        }
        return;
    }

    // Standard Gerber processing
    QString buffer;
    for (int i = 0; i < content.length(); ++i) {
        QChar c = content[i];
        if (c == '*') {
            parseLine(buffer.trimmed(), layer);
            buffer.clear();
        } else if (c == '%') {
            // Handle extended commands
            QString extended;
            i++;
            while (i < content.length() && content[i] != '%') {
                extended += content[i];
                i++;
            }
            
            if (extended.startsWith("MOIN")) m_state.unitFactor = 25.4;
            else if (extended.startsWith("MOMM")) m_state.unitFactor = 1.0;
            else if (extended.startsWith("LP")) {
                if (extended.mid(2, 1) == "C") m_state.currentPolarity = GerberPrimitive::Clear;
                else m_state.currentPolarity = GerberPrimitive::Dark;
            } else if (extended.startsWith("FSLAX") || extended.startsWith("FSTAX")) {
                m_state.suppressTrailingZeros = extended.startsWith("FSTAX");
                static const QRegularExpression fsRe("^FS[LT]AX(\\d)(\\d)Y(\\d)(\\d)");
                const QRegularExpressionMatch fsMatch = fsRe.match(extended);
                if (fsMatch.hasMatch()) {
                    m_state.formatInt = fsMatch.captured(1).toInt();
                    m_state.formatDec = fsMatch.captured(2).toInt();
                } else {
                    m_state.formatInt = extended.mid(5, 1).toInt();
                    m_state.formatDec = extended.mid(6, 1).toInt();
                }
            } else if (extended.startsWith("AD")) {
                static const QRegularExpression re("ADD(\\d+)([A-Za-z_][A-Za-z0-9_]*)(?:,([\\d\\.X+-]+))?");
                QRegularExpressionMatch match = re.match(extended);
                if (match.hasMatch()) {
                    int id = match.captured(1).toInt();
                    QString type = match.captured(2);
                    GerberAperture ap;
                    if (type == "C") ap.type = GerberAperture::Circle;
                    else if (type == "R") ap.type = GerberAperture::Rectangle;
                    else if (type == "O") ap.type = GerberAperture::Obround;
                    else if (type == "P") ap.type = GerberAperture::Polygon;
                    else ap.type = GerberAperture::Macro;

                    const QString paramStr = match.captured(3);
                    if (!paramStr.isEmpty()) {
                        const QStringList parts = paramStr.split('X', Qt::SkipEmptyParts);
                        for (int pi = 0; pi < parts.size(); ++pi) {
                            bool ok = false;
                            double val = parts[pi].toDouble(&ok);
                            if (!ok) continue;
                            // For Polygon (P): param 0 = outer dia (scaled), 1 = vertices (unscaled),
                            // 2 = rotation deg (unscaled), 3 = hole dia (scaled)
                            const bool scaleParam = !(ap.type == GerberAperture::Polygon && (pi == 1 || pi == 2));
                            ap.params << (scaleParam ? val * m_state.unitFactor : val);
                        }
                    }
                    layer->setAperture(id, ap);
                }
            }
        } else {
            buffer += c;
        }
    }
}

void GerberParser::parseLine(const QString& line, GerberLayer* layer) {
    if (line.isEmpty()) return;

    if (m_state.isExcellon) {
        // Excellon Parsing
        if (line.startsWith(";")) {
            static const QRegularExpression fmtRe("FORMAT=\\{(\\d+):(\\d+)");
            const QRegularExpressionMatch fmtMatch = fmtRe.match(line);
            if (fmtMatch.hasMatch()) {
                m_state.formatInt = fmtMatch.captured(1).toInt();
                m_state.formatDec = fmtMatch.captured(2).toInt();
            }
            return;
        }
        if (line.startsWith("METRIC")) {
            m_state.unitFactor = 1.0;
            if (m_state.formatInt == 2 && m_state.formatDec == 4) {
                m_state.formatInt = 3;
                m_state.formatDec = 3;
            }
            if (line.contains("TZ")) m_state.suppressTrailingZeros = true;
            else if (line.contains("LZ")) m_state.suppressTrailingZeros = false;
            return;
        }
        if (line.startsWith("INCH")) {
            m_state.unitFactor = 25.4;
            if (line.contains("TZ")) m_state.suppressTrailingZeros = true;
            else if (line.contains("LZ")) m_state.suppressTrailingZeros = false;
            return;
        }

        // Tool Definition: T1C0.0276
        if (line.startsWith("T") && line.contains("C")) {
            static const QRegularExpression re("T(\\d+)C([\\d\\.]+)");
            QRegularExpressionMatch match = re.match(line);
            if (match.hasMatch()) {
                int toolId = match.captured(1).toInt();
                double size = match.captured(2).toDouble();
                int apId = 100 + toolId;
                m_state.toolSizes[toolId] = size;

                GerberAperture ap;
                ap.type = GerberAperture::Circle;
                ap.params << size * m_state.unitFactor;
                layer->setAperture(apId, ap);
            }
            return;
        }

        // Tool Change: T1
        if (line.startsWith("T") && !line.contains("C")) {
            int toolId = line.mid(1).toInt();
            m_state.currentAperture = 100 + toolId;
            return;
        }

        // Coordinates: X...Y... (supports explicit decimal, integer LZ/TZ, and modal single-axis hits)
        if (line.startsWith("X") || line.startsWith("Y")) {
            static const QRegularExpression re("^(?:X([+-]?[\\d\\.]+))?(?:Y([+-]?[\\d\\.]+))?$");
            QRegularExpressionMatch match = re.match(line);
            if (match.hasMatch() && (!match.captured(1).isEmpty() || !match.captured(2).isEmpty())) {
                auto parseExcellonCoord = [&](const QString& tok) -> double {
                    if (tok.contains('.')) return tok.toDouble() * m_state.unitFactor;
                    return parseCoordinate(tok) * m_state.unitFactor;
                };
                double x = match.captured(1).isEmpty() ? m_state.currentPos.x() : parseExcellonCoord(match.captured(1));
                double y = match.captured(2).isEmpty() ? m_state.currentPos.y() : parseExcellonCoord(match.captured(2));
                m_state.currentPos = QPointF(x, y);

                GerberPrimitive prim;
                prim.type = GerberPrimitive::Flash;
                prim.polarity = GerberPrimitive::Dark;
                prim.apertureId = m_state.currentAperture;
                prim.center = QPointF(x, y);
                layer->addPrimitive(prim);
            }
        }
        return;
    }

    // Standard Gerber Parsing (D-codes etc)
    if (line.startsWith("G04")) return;
    if (line == "G36") {
        m_state.inRegion = true;
        m_state.regionPath = QPainterPath();
        return;
    }

    if (line == "G37") {
        if (m_state.inRegion && !m_state.regionPath.isEmpty()) {
            m_state.regionPath.closeSubpath();
            GerberPrimitive prim;
            prim.type = GerberPrimitive::Region;
            prim.polarity = m_state.currentPolarity;
            prim.apertureId = m_state.currentAperture;
            prim.path = m_state.regionPath;
            layer->addPrimitive(prim);
        }
        m_state.inRegion = false;
        m_state.regionPath = QPainterPath();
        return;
    }

    if (line.startsWith("D") && line.length() >= 2) {
        int d = line.mid(1).toInt();
        if (d >= 10) {
            m_state.currentAperture = d;
            return;
        } else if (d == 1 || d == 2 || d == 3) {
            m_state.lastDCode = d;
            if (d == 3) {
                GerberPrimitive prim;
                prim.type = GerberPrimitive::Flash;
                prim.polarity = m_state.currentPolarity;
                prim.apertureId = m_state.currentAperture;
                prim.center = m_state.currentPos;
                layer->addPrimitive(prim);
            }
            return;
        }
    }

    if (line == "G74") { m_state.multiQuadrant = false; return; }
    if (line == "G75") { m_state.multiQuadrant = true; return; }

    QString workLine = line;
    if (workLine.startsWith("G01")) { m_state.interpMode = LinearMode; workLine = workLine.mid(3); }
    else if (workLine.startsWith("G02")) { m_state.interpMode = ClockwiseArc; workLine = workLine.mid(3); }
    else if (workLine.startsWith("G03")) { m_state.interpMode = CounterClockwiseArc; workLine = workLine.mid(3); }
    if (workLine.isEmpty()) return;

    static const QRegularExpression re("(?:X([+-]?\\d+))?(?:Y([+-]?\\d+))?(?:I([+-]?\\d+))?(?:J([+-]?\\d+))?(D0[123]|D\\d+)?");
    QRegularExpressionMatch match = re.match(workLine);

    if (match.hasMatch() && !match.captured(0).isEmpty()) {
        double newX = m_state.currentPos.x();
        double newY = m_state.currentPos.y();
        double iOff = 0.0;
        double jOff = 0.0;

        QString xVal = match.captured(1);
        QString yVal = match.captured(2);
        QString iVal = match.captured(3);
        QString jVal = match.captured(4);
        QString dCode = match.captured(5);

        if (!xVal.isEmpty()) newX = parseCoordinate(xVal) * m_state.unitFactor;
        if (!yVal.isEmpty()) newY = parseCoordinate(yVal) * m_state.unitFactor;
        const bool hasIJ = !iVal.isEmpty() || !jVal.isEmpty();
        if (!iVal.isEmpty()) iOff = parseCoordinate(iVal) * m_state.unitFactor;
        if (!jVal.isEmpty()) jOff = parseCoordinate(jVal) * m_state.unitFactor;

        int dNum = 0;
        if (dCode.startsWith("D0")) {
            dNum = dCode.mid(2, 1).toInt();
            m_state.lastDCode = dNum;
        } else if (dCode.startsWith("D")) {
            m_state.currentAperture = dCode.mid(1).toInt();
            dNum = m_state.lastDCode;
        } else {
            dNum = m_state.lastDCode;
        }

        QPointF nextPoint(newX, newY);

        auto appendSegment = [&](QPainterPath& targetPath, const QPointF& startPt, const QPointF& endPt) {
            if (m_state.interpMode == LinearMode || !hasIJ) {
                targetPath.lineTo(endPt);
                return;
            }
            const bool ccw = (m_state.interpMode == CounterClockwiseArc);
            QPointF center = startPt + QPointF(iOff, jOff);

            if (!m_state.multiQuadrant) {
                // Single-quadrant (G74): I, J are unsigned magnitudes; choose center matching radius & <= 90 deg sweep
                const double ai = std::abs(iOff);
                const double aj = std::abs(jOff);
                const double signs[4][2] = {{1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
                double bestErr = 1e18;
                for (const auto& sg : signs) {
                    QPointF c(startPt.x() + sg[0] * ai, startPt.y() + sg[1] * aj);
                    double r0 = std::hypot(startPt.x() - c.x(), startPt.y() - c.y());
                    double r1 = std::hypot(endPt.x() - c.x(), endPt.y() - c.y());
                    if (r0 < 1e-9) continue;
                    double a0 = std::atan2(startPt.y() - c.y(), startPt.x() - c.x());
                    double a1 = std::atan2(endPt.y() - c.y(), endPt.x() - c.x());
                    double sweep = a1 - a0;
                    if (ccw) {
                        while (sweep < 0.0) sweep += 2.0 * M_PI;
                        if (sweep > M_PI_2 + 1e-4) continue;
                    } else {
                        while (sweep > 0.0) sweep -= 2.0 * M_PI;
                        if (-sweep > M_PI_2 + 1e-4) continue;
                    }
                    double err = std::abs(r1 - r0);
                    if (err < bestErr) {
                        bestErr = err;
                        center = c;
                    }
                }
            }

            const double r = std::hypot(startPt.x() - center.x(), startPt.y() - center.y());
            if (r < 1e-9) {
                targetPath.lineTo(endPt);
                return;
            }
            const double a0 = std::atan2(startPt.y() - center.y(), startPt.x() - center.x());
            const double a1 = std::atan2(endPt.y() - center.y(), endPt.x() - center.x());
            double sweep = a1 - a0;
            const bool fullCircle = m_state.multiQuadrant && (std::hypot(endPt.x() - startPt.x(), endPt.y() - startPt.y()) < 1e-6);
            if (ccw) {
                if (fullCircle) sweep = 2.0 * M_PI;
                else if (sweep <= 0.0) sweep += 2.0 * M_PI;
            } else {
                if (fullCircle) sweep = -2.0 * M_PI;
                else if (sweep >= 0.0) sweep -= 2.0 * M_PI;
            }
            const int steps = std::max(12, static_cast<int>(std::ceil(std::abs(sweep) / (M_PI / 36.0))));
            for (int s = 1; s <= steps; ++s) {
                double ang = a0 + sweep * (static_cast<double>(s) / steps);
                targetPath.lineTo(center.x() + r * std::cos(ang), center.y() + r * std::sin(ang));
            }
        };

        if (m_state.inRegion) {
            if (dNum == 2) {
                if (!m_state.regionPath.isEmpty()) {
                    m_state.regionPath.closeSubpath();
                }
                m_state.regionPath.moveTo(nextPoint);
            } else if (dNum == 1) {
                if (m_state.regionPath.isEmpty()) {
                    m_state.regionPath.moveTo(m_state.currentPos);
                }
                appendSegment(m_state.regionPath, m_state.currentPos, nextPoint);
            }
            m_state.currentPos = nextPoint;
            return;
        }

        if (dNum == 1) { // Line or Arc
            GerberPrimitive prim;
            prim.type = GerberPrimitive::Line;
            prim.polarity = m_state.currentPolarity;
            prim.apertureId = m_state.currentAperture;
            QPainterPath path;
            path.moveTo(m_state.currentPos);
            appendSegment(path, m_state.currentPos, nextPoint);
            prim.path = path;
            layer->addPrimitive(prim);
        } else if (dNum == 3) { // Flash
            GerberPrimitive prim;
            prim.type = GerberPrimitive::Flash;
            prim.polarity = m_state.currentPolarity;
            prim.apertureId = m_state.currentAperture;
            prim.center = nextPoint;
            layer->addPrimitive(prim);
        }
        
        m_state.currentPos = nextPoint;
    }
}

double GerberParser::parseCoordinate(const QString& val) {
    if (val.isEmpty()) return 0;
    QString s = val;
    if (m_state.suppressTrailingZeros && !s.contains('.')) {
        QString sign;
        if (s.startsWith('-') || s.startsWith('+')) {
            sign = s.left(1);
            s = s.mid(1);
        }
        const int totalDigits = m_state.formatInt + m_state.formatDec;
        while (s.length() < totalDigits) s.append('0');
        s.prepend(sign);
    }
    bool ok = false;
    double raw = s.toDouble(&ok);
    if (!ok) return 0;
    return raw / std::pow(10, m_state.formatDec);
}
