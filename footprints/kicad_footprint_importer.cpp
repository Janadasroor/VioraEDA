/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "kicad_footprint_importer.h"

#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <QLineF>
#include <QSet>
#include <QtMath>
#include <cmath>

using Flux::Model::FootprintDefinition;
using Flux::Model::FootprintPrimitive;
using Flux::Model::Footprint3DModel;

namespace {

bool isBoundary(QChar c) {
    return c.isSpace() || c == '(' || c == ')' || c == '"' || c == ';';
}

int findSExprStart(const QString& content, const QString& key, int from = 0) {
    const QString needle = "(" + key;
    bool inString = false;
    bool escaped = false;
    bool inComment = false;

    for (int i = qMax(0, from); i < content.size(); ++i) {
        const QChar ch = content[i];
        if (inComment) {
            if (ch == '\n' || ch == '\r') inComment = false;
            continue;
        }
        if (inString) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (ch == '\\') {
                escaped = true;
                continue;
            }
            if (ch == '"') inString = false;
            continue;
        }
        if (ch == ';') {
            inComment = true;
            continue;
        }
        if (ch == '"') {
            inString = true;
            continue;
        }
        if (ch == '(' && i + needle.size() <= content.size() && content.mid(i, needle.size()) == needle) {
            const int after = i + needle.size();
            if (after >= content.size() || isBoundary(content[after])) return i;
        }
    }
    return -1;
}

QString extractBalancedSExpr(const QString& content, int start, int* endOut = nullptr) {
    if (start < 0 || start >= content.size() || content[start] != '(') return QString();
    bool inString = false;
    bool escaped = false;
    bool inComment = false;
    int depth = 0;
    for (int i = start; i < content.size(); ++i) {
        const QChar ch = content[i];
        if (inComment) {
            if (ch == '\n' || ch == '\r') inComment = false;
            continue;
        }
        if (inString) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (ch == '\\') {
                escaped = true;
                continue;
            }
            if (ch == '"') inString = false;
            continue;
        }
        if (ch == ';') {
            inComment = true;
            continue;
        }
        if (ch == '"') {
            inString = true;
            continue;
        }
        if (ch == '(') ++depth;
        else if (ch == ')') --depth;
        if (depth == 0) {
            if (endOut) *endOut = i;
            return content.mid(start, i - start + 1);
        }
    }
    return QString();
}

QString stripQuotes(QString token) {
    token = token.trimmed();
    if (token.size() >= 2 && token.startsWith('"') && token.endsWith('"')) {
        token = token.mid(1, token.size() - 2);
    }
    return token;
}

#define KICAD_NUM "[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?"

int findNextFootprintStart(const QString& content, int from) {
    const int fpPos = findSExprStart(content, "footprint", from);
    const int modPos = findSExprStart(content, "module", from);
    if (fpPos < 0) return modPos;
    if (modPos < 0) return fpPos;
    return qMin(fpPos, modPos);
}

QString decodeEscapes(const QString& s) {
    QString out;
    out.reserve(s.size());
    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s[i];
        if (ch == '\\' && i + 1 < s.size()) {
            const QChar next = s[++i];
            if (next == 'n') out.append('\n');
            else if (next == 'r') out.append('\r');
            else if (next == 't') out.append('\t');
            else if (next == '"') out.append('"');
            else if (next == '\\') out.append('\\');
            else out.append(next);
        } else {
            out.append(ch);
        }
    }
    return out;
}

QString parseFootprintName(const QString& sexpr) {
    static const QRegularExpression re("^\\((?:footprint|module)\\s+(?:\"([^\"]+)\"|([^\\s\\)]+))");
    QRegularExpressionMatch m = re.match(sexpr);
    if (!m.hasMatch()) return QString();
    return stripQuotes(m.captured(1).isEmpty() ? m.captured(2) : m.captured(1));
}

FootprintPrimitive::Layer mapLayer(const QString& kicadLayer, FootprintPrimitive::Layer fallback) {
    const QString l = kicadLayer.trimmed();
    if (l == "F.Cu") return FootprintPrimitive::Top_Copper;
    if (l == "B.Cu") return FootprintPrimitive::Bottom_Copper;
    if (l == "F.SilkS") return FootprintPrimitive::Top_Silkscreen;
    if (l == "B.SilkS") return FootprintPrimitive::Bottom_Silkscreen;
    if (l == "F.CrtYd") return FootprintPrimitive::Top_Courtyard;
    if (l == "B.CrtYd") return FootprintPrimitive::Bottom_Courtyard;
    if (l == "F.Fab") return FootprintPrimitive::Top_Fabrication;
    if (l == "B.Fab") return FootprintPrimitive::Bottom_Fabrication;
    return fallback;
}

FootprintPrimitive::Layer extractLayer(const QString& expr, FootprintPrimitive::Layer fallback = FootprintPrimitive::Top_Silkscreen) {
    static const QRegularExpression re("\\(layer\\s+(?:\"([^\"]+)\"|([^\\s\\)]+))\\)");
    QRegularExpressionMatch m = re.match(expr);
    if (!m.hasMatch()) return fallback;
    QString layerName = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
    return mapLayer(layerName, fallback);
}

bool parseFilled(const QString& expr, bool fallback = false) {
    static const QRegularExpression fillRe("\\(fill\\s+(?:\\(type\\s+)?([a-zA-Z_]+)\\)?");
    const QRegularExpressionMatch m = fillRe.match(expr);
    if (!m.hasMatch()) return fallback;
    const QString val = m.captured(1).trimmed().toLower();
    if (val == "solid" || val == "yes" || val == "true") return true;
    if (val == "none" || val == "no" || val == "false") return false;
    return fallback;
}

qreal parseStrokeWidth(const QString& expr, qreal fallback = 0.12) {
    static const QRegularExpression strokeRe("\\(stroke[\\s\\S]*?\\(width\\s+(" KICAD_NUM ")\\)");
    QRegularExpressionMatch m = strokeRe.match(expr);
    if (m.hasMatch()) {
        return m.captured(1).toDouble();
    }
    static const QRegularExpression widthRe("\\(width\\s+(" KICAD_NUM ")\\)");
    m = widthRe.match(expr);
    return m.hasMatch() ? m.captured(1).toDouble() : fallback;
}

qreal kx(const QString& s) { return s.toDouble(); }
qreal ky(const QString& s) { return -s.toDouble(); } // KiCad -> scene convention

bool arcFrom3Points(
    const QPointF& p1, const QPointF& p2, const QPointF& p3,
    QPointF& center, qreal& radius, qreal& startDeg, qreal& spanDeg) {
    const qreal x1 = p1.x(), y1 = p1.y();
    const qreal x2 = p2.x(), y2 = p2.y();
    const qreal x3 = p3.x(), y3 = p3.y();
    const qreal D = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2));
    if (qAbs(D) < 1e-9) return false;

    const qreal cx = ((x1 * x1 + y1 * y1) * (y2 - y3) + (x2 * x2 + y2 * y2) * (y3 - y1) + (x3 * x3 + y3 * y3) * (y1 - y2)) / D;
    const qreal cy = ((x1 * x1 + y1 * y1) * (x3 - x2) + (x2 * x2 + y2 * y2) * (x1 - x3) + (x3 * x3 + y3 * y3) * (x2 - x1)) / D;

    center = QPointF(cx, cy);
    radius = QLineF(center, p1).length();

    auto norm360 = [](qreal a) {
        qreal v = std::fmod(a, 360.0);
        if (v < 0.0) v += 360.0;
        return v;
    };
    auto ccwDelta = [&](qreal from, qreal to) {
        qreal d = norm360(to) - norm360(from);
        if (d < 0.0) d += 360.0;
        return d;
    };

    const qreal aStart = norm360(qRadiansToDegrees(std::atan2(-(p1.y() - cy), (p1.x() - cx))));
    const qreal aMid = norm360(qRadiansToDegrees(std::atan2(-(p2.y() - cy), (p2.x() - cx))));
    const qreal aEnd = norm360(qRadiansToDegrees(std::atan2(-(p3.y() - cy), (p3.x() - cx))));
    const qreal ccwSE = ccwDelta(aStart, aEnd);
    const qreal ccwSM = ccwDelta(aStart, aMid);

    startDeg = aStart;
    spanDeg = (ccwSM <= ccwSE + 1e-6) ? ccwSE : -(360.0 - ccwSE);
    return true;
}

KicadFootprintImporter::ImportReport parseFootprintExpr(const QString& fpExpr) {
    const QString fpName = parseFootprintName(fpExpr);
    KicadFootprintImporter::ImportReport report;
    report.footprint = FootprintDefinition(fpName);
    FootprintDefinition& def = report.footprint;
    if (fpName.isEmpty()) return report;

    static const QRegularExpression descrRe("\\(descr\\s+\"([^\"]*)\"\\)");
    QRegularExpressionMatch mDescr = descrRe.match(fpExpr);
    if (mDescr.hasMatch()) def.setDescription(decodeEscapes(mDescr.captured(1)));

    // Graphics: fp_line
    int cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_line", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        QRegularExpressionMatch m = re.match(e);
        if (m.hasMatch()) {
            FootprintPrimitive p = FootprintPrimitive::createLine(
                QPointF(kx(m.captured(1)), ky(m.captured(2))),
                QPointF(kx(m.captured(3)), ky(m.captured(4))),
                parseStrokeWidth(e, 0.12));
            p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
            def.addPrimitive(p);
            ++report.lineCount;
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_rect
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_rect", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        QRegularExpressionMatch m = re.match(e);
        if (m.hasMatch()) {
            QRectF r(QPointF(kx(m.captured(1)), ky(m.captured(2))), QPointF(kx(m.captured(3)), ky(m.captured(4))));
            FootprintPrimitive p = FootprintPrimitive::createRect(r.normalized(), parseFilled(e, false), parseStrokeWidth(e, 0.12));
            p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
            def.addPrimitive(p);
            ++report.rectCount;
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_circle
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_circle", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression re("\\(center\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        QRegularExpressionMatch m = re.match(e);
        if (m.hasMatch()) {
            QPointF c(kx(m.captured(1)), ky(m.captured(2)));
            QPointF pe(kx(m.captured(3)), ky(m.captured(4)));
            FootprintPrimitive p = FootprintPrimitive::createCircle(c, QLineF(c, pe).length(), parseFilled(e, false), parseStrokeWidth(e, 0.12));
            p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
            def.addPrimitive(p);
            ++report.circleCount;
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_arc
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_arc", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(mid\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        QRegularExpressionMatch m = re.match(e);
        if (m.hasMatch()) {
            QPointF p1(kx(m.captured(1)), ky(m.captured(2)));
            QPointF p2(kx(m.captured(3)), ky(m.captured(4)));
            QPointF p3(kx(m.captured(5)), ky(m.captured(6)));
            QPointF c;
            qreal r = 0.0;
            qreal startDeg = 0.0;
            qreal spanDeg = 0.0;
            if (arcFrom3Points(p1, p2, p3, c, r, startDeg, spanDeg)) {
                FootprintPrimitive p = FootprintPrimitive::createArc(c, r, startDeg, spanDeg, parseStrokeWidth(e, 0.12));
                p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
                def.addPrimitive(p);
                ++report.arcCount;
            }
        } else {
            // Check for legacy center/angle format
            static const QRegularExpression startRe("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
            static const QRegularExpression endRe("\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
            static const QRegularExpression angleRe("\\(angle\\s+(" KICAD_NUM ")\\)");
            
            QRegularExpressionMatch mStart = startRe.match(e);
            QRegularExpressionMatch mEnd = endRe.match(e);
            QRegularExpressionMatch mAngle = angleRe.match(e);
            
            if (mStart.hasMatch() && mEnd.hasMatch() && mAngle.hasMatch()) {
                QPointF c(kx(mStart.captured(1)), ky(mStart.captured(2)));
                QPointF s(kx(mEnd.captured(1)), ky(mEnd.captured(2)));
                qreal angleVal = mAngle.captured(1).toDouble();
                
                qreal dx = s.x() - c.x();
                qreal dy = s.y() - c.y();
                qreal r = std::sqrt(dx*dx + dy*dy);
                qreal startDeg = std::atan2(-dy, dx) * 180.0 / M_PI;
                qreal spanDeg = -angleVal;
                
                FootprintPrimitive p = FootprintPrimitive::createArc(c, r, startDeg, spanDeg, parseStrokeWidth(e, 0.12));
                p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
                def.addPrimitive(p);
                ++report.arcCount;
            }
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_curve
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_curve", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;

        int ptsPos = findSExprStart(e, "pts", 0);
        if (ptsPos >= 0) {
            QString ptsExpr = extractBalancedSExpr(e, ptsPos);
            QList<QPointF> ctrlPts;
            static const QRegularExpression xyRe("\\(xy\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
            QRegularExpressionMatchIterator it = xyRe.globalMatch(ptsExpr);
            while (it.hasNext()) {
                QRegularExpressionMatch m = it.next();
                ctrlPts.append(QPointF(kx(m.captured(1)), ky(m.captured(2))));
            }

            if (ctrlPts.size() == 4) {
                QJsonArray pointsArray;
                const int steps = 16;
                for (int i = 0; i <= steps; ++i) {
                    qreal t = (qreal)i / steps;
                    qreal omt = 1.0 - t;
                    qreal omt2 = omt * omt;
                    qreal omt3 = omt2 * omt;
                    qreal t2 = t * t;
                    qreal t3 = t2 * t;
                    
                    QPointF pt = omt3 * ctrlPts[0] +
                                 3.0 * omt2 * t * ctrlPts[1] +
                                 3.0 * omt * t2 * ctrlPts[2] +
                                 t3 * ctrlPts[3];
                    
                    QJsonObject ptObj;
                    ptObj["x"] = pt.x();
                    ptObj["y"] = pt.y();
                    pointsArray.append(ptObj);
                }

                FootprintPrimitive p;
                p.type = FootprintPrimitive::Polygon;
                p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
                
                QJsonObject data;
                data["points"] = pointsArray;
                data["lineWidth"] = parseStrokeWidth(e, 0.15);
                data["filled"] = false;
                p.data = data;
                
                def.addPrimitive(p);
            }
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_text (legacy)
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_text", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression headRe("^\\(fp_text\\s+([^\\s\\)]+)\\s+\"([^\"]*)\"");
        static const QRegularExpression atRe("\\(at\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s*(" KICAD_NUM "?)\\)");
        static const QRegularExpression sizeRe("\\(size\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        QRegularExpressionMatch mh = headRe.match(e);
        QRegularExpressionMatch ma = atRe.match(e);
        if (mh.hasMatch() && ma.hasMatch()) {
            const QString text = decodeEscapes(mh.captured(2));
            FootprintPrimitive p = FootprintPrimitive::createText(
                text,
                QPointF(kx(ma.captured(1)), ky(ma.captured(2))),
                1.0);
            QRegularExpressionMatch ms = sizeRe.match(e);
            if (ms.hasMatch()) p.data["height"] = ms.captured(2).toDouble();
            if (!ma.captured(3).isEmpty()) p.data["rotation"] = -ma.captured(3).toDouble();
            p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
            def.addPrimitive(p);
            ++report.textCount;
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // property (KiCad 8/9: Reference, Value, Datasheet, Description)
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "property", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;
        static const QRegularExpression propRe("^\\(property\\s+\"((?:\\\\.|[^\"])*)\"\\s+\"((?:\\\\.|[^\"])*)\"");
        static const QRegularExpression atRe("\\(at\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s*(" KICAD_NUM "?)\\)");
        static const QRegularExpression sizeRe("\\(size\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        const QRegularExpressionMatch mp = propRe.match(e);
        if (mp.hasMatch()) {
            const QString key = decodeEscapes(mp.captured(1)).trimmed();
            const QString val = decodeEscapes(mp.captured(2));
            if (key.compare("Description", Qt::CaseInsensitive) == 0 && !val.isEmpty() && def.description().isEmpty()) {
                def.setDescription(val);
            } else if (key.compare("Reference", Qt::CaseInsensitive) == 0 ||
                       key.compare("Value", Qt::CaseInsensitive) == 0 ||
                       key.compare("Datasheet", Qt::CaseInsensitive) == 0 ||
                       key.compare("Description", Qt::CaseInsensitive) == 0) {
                const QRegularExpressionMatch ma = atRe.match(e);
                if (ma.hasMatch() && !val.isEmpty()) {
                    FootprintPrimitive p = FootprintPrimitive::createText(
                        val,
                        QPointF(kx(ma.captured(1)), ky(ma.captured(2))),
                        1.0);
                    const QRegularExpressionMatch ms = sizeRe.match(e);
                    if (ms.hasMatch()) p.data["height"] = ms.captured(2).toDouble();
                    if (!ma.captured(3).isEmpty()) p.data["rotation"] = -ma.captured(3).toDouble();
                    p.data["property"] = key;
                    p.layer = extractLayer(e, key.compare("Reference", Qt::CaseInsensitive) == 0
                        ? FootprintPrimitive::Top_Silkscreen
                        : FootprintPrimitive::Top_Fabrication);
                    def.addPrimitive(p);
                    ++report.textCount;
                }
            }
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // fp_poly
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "fp_poly", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;

        int ptsPos = findSExprStart(e, "pts", 0);
        if (ptsPos >= 0) {
            QString ptsExpr = extractBalancedSExpr(e, ptsPos);
            QJsonArray pointsArray;
            static const QRegularExpression xyRe("\\(xy\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
            QRegularExpressionMatchIterator it = xyRe.globalMatch(ptsExpr);
            while (it.hasNext()) {
                QRegularExpressionMatch m = it.next();
                QJsonObject pt;
                pt["x"] = kx(m.captured(1));
                pt["y"] = ky(m.captured(2));
                pointsArray.append(pt);
            }

            if (!pointsArray.isEmpty()) {
                FootprintPrimitive p;
                p.type = FootprintPrimitive::Polygon;
                p.layer = extractLayer(e, FootprintPrimitive::Top_Silkscreen);
                
                QJsonObject data;
                data["points"] = pointsArray;
                data["lineWidth"] = parseStrokeWidth(e, 0.15);
                data["filled"] = parseFilled(e, true);
                p.data = data;
                
                def.addPrimitive(p);
            }
        }
        cursor = qMax(pos + 1, end + 1);
    }

    // pad
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "pad", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;

        static const QRegularExpression headRe("^\\(pad\\s+(\"[^\"]*\"|[^\\s\\)]+)\\s+([^\\s\\)]+)\\s+([^\\s\\)]+)");
        static const QRegularExpression atRe("\\(at\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s*(" KICAD_NUM "?)\\)");
        static const QRegularExpression sizeRe("\\(size\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression drillRe("\\(drill\\s+(?:oval\\s+)?(" KICAD_NUM ")(?:\\s+(" KICAD_NUM "))?\\)");
        static const QRegularExpression layersRe("\\(layers\\s+([^\\)]*)\\)");
        static const QRegularExpression rrRe("\\(roundrect_rratio\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression chamferRatioRe("\\(chamfer_ratio\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression zoneConnectRe("\\(zone_connect\\s+([0-9]+)\\)");
        static const QRegularExpression maskMarginRe("\\(solder_mask_margin\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression pasteMarginRe("\\(solder_paste_margin\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression clearanceRe("\\(clearance\\s+(" KICAD_NUM ")\\)");
        static const QRegularExpression offsetRe("\\(offset\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");

        QRegularExpressionMatch mh = headRe.match(e);
        QRegularExpressionMatch ma = atRe.match(e);
        QRegularExpressionMatch ms = sizeRe.match(e);
        if (!mh.hasMatch() || !ma.hasMatch() || !ms.hasMatch()) {
            cursor = qMax(pos + 1, end + 1);
            continue;
        }

        const QString number = stripQuotes(mh.captured(1));
        const QString padType = mh.captured(2).trimmed().toLower();
        const QString padShapeKicad = mh.captured(3).trimmed().toLower();

        QString shape = "Rect";
        if (padShapeKicad == "circle") shape = "Round";
        else if (padShapeKicad == "oval") shape = "Oblong";
        else if (padShapeKicad == "roundrect") shape = "RoundedRect";
        else if (padShapeKicad == "custom") shape = "Custom";

        const qreal w = ms.captured(1).toDouble();
        const qreal h = ms.captured(2).toDouble();
        FootprintPrimitive p = FootprintPrimitive::createPad(
            QPointF(kx(ma.captured(1)), ky(ma.captured(2))),
            number,
            shape,
            QSizeF(w, h));

        if (!ma.captured(3).isEmpty()) p.data["rotation"] = -ma.captured(3).toDouble();

        QRegularExpressionMatch md = drillRe.match(e);
        if (md.hasMatch()) {
            p.data["drill_size"] = md.captured(1).toDouble();
            if (!md.captured(2).isEmpty()) {
                p.data["drill_size_y"] = md.captured(2).toDouble();
                p.data["drill_shape"] = "oval";
            }
        }

        QRegularExpressionMatch mOffset = offsetRe.match(e);
        if (mOffset.hasMatch()) {
            p.data["drill_offset_x"] = kx(mOffset.captured(1));
            p.data["drill_offset_y"] = ky(mOffset.captured(2));
        }

        QRegularExpressionMatch ml = layersRe.match(e);
        if (ml.hasMatch()) {
            const QString layers = ml.captured(1);
            const bool hasB = layers.contains("B.Cu");
            const bool hasF = layers.contains("F.Cu");
            if (hasB && !hasF) p.layer = FootprintPrimitive::Bottom_Copper;
            else p.layer = FootprintPrimitive::Top_Copper;
        } else {
            p.layer = FootprintPrimitive::Top_Copper;
        }

        if (padType == "np_thru_hole") {
            p.data["plated"] = false;
            p.data["pad_type"] = "NPTH";
        } else if (padType == "thru_hole") {
            p.data["plated"] = true;
            p.data["pad_type"] = "Through-Hole";
        } else if (padType == "connect") {
            p.data["plated"] = true;
            p.data["pad_type"] = "Connect";
        } else {
            p.data["plated"] = true;
            p.data["pad_type"] = "SMD";
        }

        QRegularExpressionMatch mrr = rrRe.match(e);
        if (mrr.hasMatch() && shape == "RoundedRect") {
            const qreal rr = mrr.captured(1).toDouble();
            p.data["corner_radius"] = rr * qMin(w, h) * 0.5;
        }

        QRegularExpressionMatch mChamfer = chamferRatioRe.match(e);
        if (mChamfer.hasMatch()) p.data["chamfer_ratio"] = mChamfer.captured(1).toDouble();

        QRegularExpressionMatch mZoneConn = zoneConnectRe.match(e);
        if (mZoneConn.hasMatch()) p.data["zone_connect"] = mZoneConn.captured(1).toInt();

        QRegularExpressionMatch mMask = maskMarginRe.match(e);
        if (mMask.hasMatch()) p.data["solder_mask_expansion"] = mMask.captured(1).toDouble();
        
        QRegularExpressionMatch mPaste = pasteMarginRe.match(e);
        if (mPaste.hasMatch()) p.data["paste_mask_expansion"] = mPaste.captured(1).toDouble();
        
        QRegularExpressionMatch mClearance = clearanceRe.match(e);
        if (mClearance.hasMatch()) {
            p.data["net_clearance"] = mClearance.captured(1).toDouble();
            p.data["net_clearance_override_enabled"] = true;
        }

        if (shape == "Custom") {
            int primsPos = findSExprStart(e, "primitives", 0);
            if (primsPos >= 0) {
                QString primsExpr = extractBalancedSExpr(e, primsPos);
                QJsonArray customPrims;
                
                // 1. gr_poly
                int cursorG = 0;
                while (true) {
                    int gpPos = findSExprStart(primsExpr, "gr_poly", cursorG);
                    if (gpPos < 0) break;
                    int gpEnd = -1;
                    QString gpExpr = extractBalancedSExpr(primsExpr, gpPos, &gpEnd);
                    if (gpExpr.isEmpty()) break;
                    
                    int ptsPos = findSExprStart(gpExpr, "pts", 0);
                    if (ptsPos >= 0) {
                        QString ptsExpr = extractBalancedSExpr(gpExpr, ptsPos);
                        QJsonArray pointsArray;
                        static const QRegularExpression xyRe("\\(xy\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                        QRegularExpressionMatchIterator it = xyRe.globalMatch(ptsExpr);
                        while (it.hasNext()) {
                            QRegularExpressionMatch m = it.next();
                            QJsonObject pt;
                            pt["x"] = kx(m.captured(1));
                            pt["y"] = ky(m.captured(2));
                            pointsArray.append(pt);
                        }
                        if (!pointsArray.isEmpty()) {
                            FootprintPrimitive subP;
                            subP.type = FootprintPrimitive::Polygon;
                            subP.layer = p.layer;
                            QJsonObject sData;
                            sData["points"] = pointsArray;
                            sData["lineWidth"] = parseStrokeWidth(gpExpr, 0.1);
                            sData["filled"] = true;
                            subP.data = sData;
                            customPrims.append(subP.toJson());
                        }
                    }
                    cursorG = qMax(gpPos + 1, gpEnd + 1);
                }
                
                // 2. gr_line
                int glCursor = 0;
                while (true) {
                    int gpPos = findSExprStart(primsExpr, "gr_line", glCursor);
                    if (gpPos < 0) break;
                    int gpEnd = -1;
                    QString gpExpr = extractBalancedSExpr(primsExpr, gpPos, &gpEnd);
                    if (gpExpr.isEmpty()) break;
                    static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                    QRegularExpressionMatch m = re.match(gpExpr);
                    if (m.hasMatch()) {
                        QPointF p1(kx(m.captured(1)), ky(m.captured(2)));
                        QPointF p2(kx(m.captured(3)), ky(m.captured(4)));
                        FootprintPrimitive subP = FootprintPrimitive::createLine(p1, p2, parseStrokeWidth(gpExpr, 0.1));
                        subP.layer = p.layer;
                        customPrims.append(subP.toJson());
                    }
                    glCursor = qMax(gpPos + 1, gpEnd + 1);
                }
                
                // 3. gr_circle
                int gcCursor = 0;
                while (true) {
                    int gpPos = findSExprStart(primsExpr, "gr_circle", gcCursor);
                    if (gpPos < 0) break;
                    int gpEnd = -1;
                    QString gpExpr = extractBalancedSExpr(primsExpr, gpPos, &gpEnd);
                    if (gpExpr.isEmpty()) break;
                    static const QRegularExpression re("\\(center\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                    QRegularExpressionMatch m = re.match(gpExpr);
                    if (m.hasMatch()) {
                        QPointF c(kx(m.captured(1)), ky(m.captured(2)));
                        QPointF pe(kx(m.captured(3)), ky(m.captured(4)));
                        FootprintPrimitive subP = FootprintPrimitive::createCircle(c, QLineF(c, pe).length(), false, parseStrokeWidth(gpExpr, 0.1));
                        subP.layer = p.layer;
                        customPrims.append(subP.toJson());
                    }
                    gcCursor = qMax(gpPos + 1, gpEnd + 1);
                }
                
                // 4. gr_arc
                int gaCursor = 0;
                while (true) {
                    int gpPos = findSExprStart(primsExpr, "gr_arc", gaCursor);
                    if (gpPos < 0) break;
                    int gpEnd = -1;
                    QString gpExpr = extractBalancedSExpr(primsExpr, gpPos, &gpEnd);
                    if (gpExpr.isEmpty()) break;
                    static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(mid\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                    QRegularExpressionMatch m = re.match(gpExpr);
                    if (m.hasMatch()) {
                        QPointF p1(kx(m.captured(1)), ky(m.captured(2)));
                        QPointF p2(kx(m.captured(3)), ky(m.captured(4)));
                        QPointF p3(kx(m.captured(5)), ky(m.captured(6)));
                        QPointF c;
                        qreal r = 0.0;
                        qreal startDeg = 0.0;
                        qreal spanDeg = 0.0;
                        if (arcFrom3Points(p1, p2, p3, c, r, startDeg, spanDeg)) {
                            FootprintPrimitive subP = FootprintPrimitive::createArc(c, r, startDeg, spanDeg, parseStrokeWidth(gpExpr, 0.1));
                            subP.layer = p.layer;
                            customPrims.append(subP.toJson());
                        }
                    } else {
                        static const QRegularExpression startRe("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                        static const QRegularExpression endRe("\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                        static const QRegularExpression angleRe("\\(angle\\s+(" KICAD_NUM ")\\)");
                        QRegularExpressionMatch mStart = startRe.match(gpExpr);
                        QRegularExpressionMatch mEnd = endRe.match(gpExpr);
                        QRegularExpressionMatch mAngle = angleRe.match(gpExpr);
                        if (mStart.hasMatch() && mEnd.hasMatch() && mAngle.hasMatch()) {
                            QPointF c(kx(mStart.captured(1)), ky(mStart.captured(2)));
                            QPointF s(kx(mEnd.captured(1)), ky(mEnd.captured(2)));
                            qreal angleVal = mAngle.captured(1).toDouble();
                            qreal dx = s.x() - c.x();
                            qreal dy = s.y() - c.y();
                            qreal r = std::sqrt(dx*dx + dy*dy);
                            qreal startDeg = std::atan2(-dy, dx) * 180.0 / M_PI;
                            qreal spanDeg = -angleVal;
                            FootprintPrimitive subP = FootprintPrimitive::createArc(c, r, startDeg, spanDeg, parseStrokeWidth(gpExpr, 0.1));
                            subP.layer = p.layer;
                            customPrims.append(subP.toJson());
                        }
                    }
                    gaCursor = qMax(gpPos + 1, gpEnd + 1);
                }
                
                // 5. gr_rect
                int grCursor = 0;
                while (true) {
                    int gpPos = findSExprStart(primsExpr, "gr_rect", grCursor);
                    if (gpPos < 0) break;
                    int gpEnd = -1;
                    QString gpExpr = extractBalancedSExpr(primsExpr, gpPos, &gpEnd);
                    if (gpExpr.isEmpty()) break;
                    static const QRegularExpression re("\\(start\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)[\\s\\S]*?\\(end\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)");
                    QRegularExpressionMatch m = re.match(gpExpr);
                    if (m.hasMatch()) {
                        QRectF r(QPointF(kx(m.captured(1)), ky(m.captured(2))), QPointF(kx(m.captured(3)), ky(m.captured(4))));
                        FootprintPrimitive subP = FootprintPrimitive::createRect(r.normalized(), false, parseStrokeWidth(gpExpr, 0.1));
                        subP.layer = p.layer;
                        customPrims.append(subP.toJson());
                    }
                    grCursor = qMax(gpPos + 1, gpEnd + 1);
                }
                
                p.data["custom_primitives"] = customPrims;
            }
        }

        def.addPrimitive(p);
        ++report.padCount;
        cursor = qMax(pos + 1, end + 1);
    }

    // model
    cursor = 0;
    while (true) {
        int pos = findSExprStart(fpExpr, "model", cursor);
        if (pos < 0) break;
        int end = -1;
        QString e = extractBalancedSExpr(fpExpr, pos, &end);
        if (e.isEmpty()) break;

        Footprint3DModel model;
        static const QRegularExpression fileRe("^\\(model\\s+\"([^\"]+)\"");
        static const QRegularExpression offRe("\\(offset\\s*\\(xyz\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)\\)");
        static const QRegularExpression atModelRe("\\(at\\s*\\(xyz\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)\\)");
        static const QRegularExpression sclRe("\\(scale\\s*\\(xyz\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)\\)");
        static const QRegularExpression rotRe("\\(rotate\\s*\\(xyz\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\s+(" KICAD_NUM ")\\)\\)");

        QRegularExpressionMatch mf = fileRe.match(e);
        if (mf.hasMatch()) model.filename = decodeEscapes(mf.captured(1));
        QRegularExpressionMatch mo = offRe.match(e);
        if (mo.hasMatch()) {
            model.offset = QVector3D(mo.captured(1).toDouble(), mo.captured(2).toDouble(), mo.captured(3).toDouble());
        } else {
            // Legacy KiCad (at (xyz ...)) model offsets are specified in inches.
            QRegularExpressionMatch ma = atModelRe.match(e);
            if (ma.hasMatch()) {
                constexpr qreal kInchToMm = 25.4;
                model.offset = QVector3D(
                    ma.captured(1).toDouble() * kInchToMm,
                    ma.captured(2).toDouble() * kInchToMm,
                    ma.captured(3).toDouble() * kInchToMm);
            }
        }
        QRegularExpressionMatch ms = sclRe.match(e);
        if (ms.hasMatch()) model.scale = QVector3D(ms.captured(1).toDouble(), ms.captured(2).toDouble(), ms.captured(3).toDouble());
        QRegularExpressionMatch mr = rotRe.match(e);
        if (mr.hasMatch()) model.rotation = QVector3D(mr.captured(1).toDouble(), mr.captured(2).toDouble(), mr.captured(3).toDouble());

        def.addModel3D(model);
        cursor = qMax(pos + 1, end + 1);
    }

    if (def.category().isEmpty()) def.setCategory("Imported KiCad");

    // Collect unsupported graphic primitives for visibility.
    static const QSet<QString> handled = {
        "fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_text", "fp_poly", "fp_curve", "property", "zone", "pad", "model"
    };
    QMap<QString, int> unknownKinds;
    static const QRegularExpression anyPrimRe("\\((fp_[a-z_]+|property|pad|model|zone)\\b");
    QRegularExpressionMatchIterator it = anyPrimRe.globalMatch(fpExpr);
    while (it.hasNext()) {
        const QString kind = it.next().captured(1);
        if (!handled.contains(kind)) unknownKinds[kind] += 1;
    }
    for (auto i = unknownKinds.begin(); i != unknownKinds.end(); ++i) {
        report.unsupportedKinds.append(QString("%1 (%2)").arg(i.key()).arg(i.value()));
        report.unsupportedCount += i.value();
    }

    return report;
}

QString readTextFile(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();
    QTextStream in(&f);
    return in.readAll();
}

} // namespace

QStringList KicadFootprintImporter::getFootprintNames(const QString& filePath) {
    QStringList names;
    const QString content = readTextFile(filePath);
    if (content.isEmpty()) return names;

    int cursor = 0;
    while (true) {
        int pos = findNextFootprintStart(content, cursor);
        if (pos < 0) break;
        int end = -1;
        const QString expr = extractBalancedSExpr(content, pos, &end);
        if (expr.isEmpty()) break;
        const QString name = parseFootprintName(expr);
        if (!name.isEmpty()) names << name;
        cursor = qMax(pos + 1, end + 1);
    }

    names.removeDuplicates();
    return names;
}

FootprintDefinition KicadFootprintImporter::importFootprint(const QString& filePath, const QString& footprintName) {
    return importFootprintDetailed(filePath, footprintName).footprint;
}

KicadFootprintImporter::ImportReport KicadFootprintImporter::importFootprintDetailed(
    const QString& filePath, const QString& footprintName) {
    const QString content = readTextFile(filePath);
    if (content.isEmpty()) return ImportReport();

    int cursor = 0;
    QString firstFoundExpr;
    while (true) {
        int pos = findNextFootprintStart(content, cursor);
        if (pos < 0) break;
        int end = -1;
        const QString expr = extractBalancedSExpr(content, pos, &end);
        if (expr.isEmpty()) break;
        const QString name = parseFootprintName(expr);

        if (firstFoundExpr.isEmpty()) firstFoundExpr = expr;
        if (!footprintName.isEmpty() && name == footprintName) {
            return parseFootprintExpr(expr);
        }
        cursor = qMax(pos + 1, end + 1);
    }

    if (footprintName.isEmpty() && !firstFoundExpr.isEmpty()) {
        return parseFootprintExpr(firstFoundExpr);
    }
    return ImportReport();
}
