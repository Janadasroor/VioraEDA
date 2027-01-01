// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Janada Sroor

#include "waveform_viewer.h"
#include "waveform_expression_dialog.h"
#include "waveform_expression_parser.h"
#include "waveform_math_processor.h"
#include "waveform_csv_helper.h"
#include "../core/visuals/theme_manager.h"
#include "../core/visuals/si_formatter.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFile>
#include <QTextStream>
#include <QHeaderView>
#include <QTableWidget>
#include <QFrame>
#include <QMessageBox>
#include <limits>
#include <QtCharts/QLineSeries>
#include <QtCharts/QValueAxis>
#include <QtCharts/QLogValueAxis>
#include <QtCharts/QCategoryAxis>
#include <QLabel>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QComboBox>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QDataStream>
#include <QRubberBand>
#include <QToolBar>
#include <QApplication>
#include <QToolButton>
#include <QMenu>
#include <QStatusBar>
#include <QFileDialog>
#include <QGraphicsLayout>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOffscreenSurface>
#include <QSurfaceFormat>
#include <QApplication>
#include <QToolButton>
#include <QRegularExpression>
#include <QDebug>
#include <QMenu>
#include <QClipboard>
#include <QColorDialog>
#include <QSvgGenerator>
#include <QPrinter>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <numeric>
#include <QGraphicsTextItem>
#include <QGraphicsSimpleTextItem>
#include "../core/visuals/theme_manager.h"

namespace {
constexpr double kDbFloor = 1e-15;

} // namespace

// One-time probe of the OpenGL renderer. Qt Charts' OpenGL series path calls
// GL through a QOpenGLFunctions vtable; on software GL (RDP/headless: GDI
// Generic, llvmpipe, Microsoft Basic Render, ...) some vtable entries resolve
// to NULL, which crashes with an access violation on the first waveform
// redraw (seen as a NULL `call *0x1f8(%rax)` in Qt6OpenGL.dll). When the
// renderer is software, series are rendered via QPainter raster instead.
bool isSoftwareOpenGlRenderer() {
    static const bool software = []() {
        QOpenGLContext ctx;
        QSurfaceFormat fmt;
        fmt.setVersion(2, 1);
        ctx.setFormat(fmt);
        if (!ctx.create()) return true;
        QOffscreenSurface surf;
        surf.setFormat(fmt);
        surf.create();
        if (!ctx.makeCurrent(&surf)) return true;
        bool sw = true;
        const GLubyte* raw = ctx.functions()->glGetString(GL_RENDERER);
        if (raw) {
            const QString renderer = QString::fromLatin1(reinterpret_cast<const char*>(raw)).toLower();
            sw = renderer.contains("gdi generic") || renderer.contains("llvmpipe") ||
                 renderer.contains("swiftshader") || renderer.contains("basic render") ||
                 renderer.contains("softpipe") || renderer.contains("virgl") ||
                 renderer.contains("software");
        }
        ctx.doneCurrent();
        return sw;
    }();
    return software;
}

namespace {

QStringList signalNameAliases(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) return {};

    QStringList aliases{trimmed};
    if (trimmed.startsWith("V(", Qt::CaseInsensitive) && trimmed.endsWith(')')) {
        aliases << trimmed.mid(2, trimmed.size() - 3).trimmed();
    } else if (!(trimmed.startsWith("I(", Qt::CaseInsensitive) && trimmed.endsWith(')'))
               && !(trimmed.startsWith("P(", Qt::CaseInsensitive) && trimmed.endsWith(')'))) {
        aliases << QString("V(%1)").arg(trimmed);
    }

    aliases.removeDuplicates();
    return aliases;
}

QString findSignalKeyByAlias(const QStringList& signalKeys, const QString& requestedName) {
    if (signalKeys.contains(requestedName)) {
        return requestedName;
    }

    const QStringList aliases = signalNameAliases(requestedName);
    for (const QString& key : signalKeys) {
        for (const QString& alias : aliases) {
            if (key.compare(alias, Qt::CaseInsensitive) == 0) {
                return key;
            }
        }
    }

    return QString();
}

double toDb(double value) {
    const double mag = std::max(std::abs(value), kDbFloor);
    return 20.0 * std::log10(mag);
}

QString formatDb(double value) {
    return QString::number(value, 'g', 4) + " dB";
}

bool parseSteppedSignalName(const QString& name, QString& baseName, QString& stepLabel) {
    const int open = name.lastIndexOf(" [");
    if (open > 0 && name.endsWith(']')) {
        const QString lbl = name.mid(open + 2, name.size() - open - 3).trimmed();
        if (!lbl.isEmpty()) {
            baseName = name.left(open).trimmed();
            stepLabel = lbl;
            return true;
        }
    }
    baseName = name;
    stepLabel.clear();
    return false;
}

bool parseStepParamValue(const QString& stepLabel, QString& paramName, double& paramValue) {
    const int eq = stepLabel.indexOf('=');
    if (eq <= 0) return false;
    paramName = stepLabel.left(eq).trimmed();
    QString raw = stepLabel.mid(eq + 1).trimmed();
    if (raw.isEmpty()) return false;

    // Strip trailing units like Ohm, Ω, V, A, Hz, F, H, s
    static const QRegularExpression numRe(R"(^([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)\s*([a-zA-Zµμ]*))");
    const auto m = numRe.match(raw);
    if (!m.hasMatch()) return false;
    bool ok = false;
    double val = m.captured(1).toDouble(&ok);
    if (!ok) return false;
    const QString suffix = m.captured(2);
    double mult = 1.0;
    if (suffix.startsWith("meg", Qt::CaseInsensitive)) mult = 1e6;
    else if (!suffix.isEmpty()) {
        const QChar c = suffix[0];
        if (c == 'G') mult = 1e9;
        else if (c == 'M') mult = 1e6;
        else if (c == 'k' || c == 'K') mult = 1e3;
        else if (c == 'm') mult = 1e-3;
        else if (c == 'u' || c == QChar(0x00B5) || c == QChar(0x03BC)) mult = 1e-6;
        else if (c == 'n') mult = 1e-9;
        else if (c == 'p') mult = 1e-12;
        else if (c == 'f') mult = 1e-15;
    }
    paramValue = val * mult;
    return true;
}

bool extractCrossProbeTarget(const QString& signalName, QString& targetType, QString& targetId) {
    QString baseName, stepLabel;
    parseSteppedSignalName(signalName.trimmed(), baseName, stepLabel);
    if (baseName.endsWith(" (Phase)", Qt::CaseInsensitive)) {
        baseName.chop(8);
        baseName = baseName.trimmed();
    }
    if (baseName.startsWith("RMS(", Qt::CaseInsensitive) && baseName.endsWith(')')) {
        baseName = baseName.mid(4, baseName.size() - 5).trimmed();
    }
    if (baseName.isEmpty()) return false;

    if (baseName.startsWith("V(", Qt::CaseInsensitive) && baseName.endsWith(')')) {
        targetType = QStringLiteral("net");
        targetId = baseName.mid(2, baseName.size() - 3).trimmed();
        return !targetId.isEmpty();
    }
    if ((baseName.startsWith("I(", Qt::CaseInsensitive) || baseName.startsWith("P(", Qt::CaseInsensitive))
        && baseName.endsWith(')')) {
        targetType = QStringLiteral("component");
        targetId = baseName.mid(2, baseName.size() - 3).trimmed();
        if (targetId.contains('#')) targetId = targetId.section('#', 0, 0).trimmed();
        return !targetId.isEmpty();
    }
    if (baseName.contains("#branch", Qt::CaseInsensitive)) {
        targetType = QStringLiteral("component");
        targetId = baseName.section('#', 0, 0).trimmed();
        return !targetId.isEmpty();
    }
    targetType = QStringLiteral("net");
    targetId = baseName;
    return true;
}

bool signalMatchesCrossProbeQuery(const QString& signalName, const QString& query) {
    const QString q = query.trimmed();
    if (q.isEmpty()) return false;
    if (signalName.compare(q, Qt::CaseInsensitive) == 0) return true;

    QString baseName, stepLabel;
    parseSteppedSignalName(signalName.trimmed(), baseName, stepLabel);
    if (baseName.endsWith(" (Phase)", Qt::CaseInsensitive)) {
        baseName.chop(8);
        baseName = baseName.trimmed();
    }
    if (baseName.compare(q, Qt::CaseInsensitive) == 0) return true;

    QString qType, qId;
    QString sType, sId;
    if (extractCrossProbeTarget(q, qType, qId) && extractCrossProbeTarget(baseName, sType, sId)) {
        if (sId.compare(qId, Qt::CaseInsensitive) == 0) {
            // Bare net query matches V(net); explicit I(X)/P(X) matches component signals
            if (q.contains('(') || q.contains('#')) return sType == qType;
            return true;
        }
    }
    return false;
}

QColor sweepStepColor(const QColor& baseColor, int stepIndex, int totalSteps) {
    if (totalSteps <= 1) return baseColor;
    float h = 0.0f, s = 0.0f, l = 0.0f, a = 1.0f;
    baseColor.getHslF(&h, &s, &l, &a);
    if (h < 0.0f) h = 0.58f;
    const float t = static_cast<float>(stepIndex) / static_cast<float>(std::max(1, totalSteps - 1));
    // Smoothly sweep hue by +/- 48 degrees and lightness across the family
    float nh = std::fmod(h + (t - 0.5f) * 0.28f + 1.0f, 1.0f);
    float ns = std::clamp(s * (0.95f + 0.12f * (0.5f - std::abs(t - 0.5f))), 0.45f, 1.0f);
    float nl = std::clamp(l + (t - 0.5f) * 0.22f, 0.34f, 0.78f);
    return QColor::fromHslF(nh, ns, nl, a);
}

QString extractDroppedSignalName(const QMimeData* mime) {
    if (!mime) return QString();
    if (mime->hasFormat("application/x-qabstractitemmodeldatalist")) {
        QByteArray encoded = mime->data("application/x-qabstractitemmodeldatalist");
        QDataStream stream(&encoded, QIODevice::ReadOnly);
        while (!stream.atEnd()) {
            int row = -1, col = -1;
            QMap<int, QVariant> roleDataMap;
            stream >> row >> col >> roleDataMap;
            if (roleDataMap.contains(Qt::DisplayRole)) {
                const QString text = roleDataMap.value(Qt::DisplayRole).toString().trimmed();
                if (!text.isEmpty()) return text;
            }
        }
    }
    if (mime->hasText()) {
        return mime->text().trimmed();
    }
    return QString();
}

void updateCategoryAxis(QValueAxis* axisVal, double minVal, double maxVal, const QString& unit) {
    auto* axis = qobject_cast<QCategoryAxis*>(axisVal);
    if (!axis) return;

    axis->blockSignals(true);
    const QStringList labels = axis->categoriesLabels();
    for (const QString& label : labels) {
        axis->remove(label);
    }

    if (!(maxVal > minVal)) {
        const double halfSpan = std::max(std::abs(minVal) * 0.1, 1e-6);
        minVal -= halfSpan;
        maxVal += halfSpan;
    }
    axis->setRange(minVal, maxVal);
    axis->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);

    // 1-2-2.5-5 engineering nice-step selection for clean, short axis ticks
    const double span = maxVal - minVal;
    const double rawStep = span / 5.0;
    const double mag = std::pow(10.0, std::floor(std::log10(std::max(rawStep, 1e-18))));
    const double norm = rawStep / mag;
    double niceNorm = 1.0;
    if (norm <= 1.2) niceNorm = 1.0;
    else if (norm <= 2.2) niceNorm = 2.0;
    else if (norm <= 3.5) niceNorm = 2.5;
    else if (norm <= 7.0) niceNorm = 5.0;
    else niceNorm = 10.0;
    const double step = niceNorm * mag;

    double firstTick = std::ceil(minVal / step - 1e-9) * step;
    int appended = 0;
    for (double v = firstTick; v <= maxVal + step * 1e-6 && appended < 12; v += step, ++appended) {
        const double cleanV = (std::abs(v) < step * 1e-9) ? 0.0 : v;
        QString label = SiFormatter::format(cleanV, unit);
        while (axis->categoriesLabels().contains(label)) {
            label += "\u200B";
        }
        axis->append(label, cleanV);
    }
    if (appended == 0) {
        axis->append(SiFormatter::format(minVal, unit), minVal);
        axis->append(SiFormatter::format(maxVal, unit), maxVal);
    }

    axis->blockSignals(false);
    // Notify QChart layout that category label widths changed (prevents "..." truncation)
    axis->setLabelsVisible(false);
    axis->setLabelsVisible(true);
}

void updateLogFreqAxis(QValueAxis* axisVal, double minLog, double maxLog) {
    auto* axis = qobject_cast<QCategoryAxis*>(axisVal);
    if (!axis) return;

    axis->blockSignals(true);
    const QStringList labels = axis->categoriesLabels();
    for (const QString& lbl : labels) axis->remove(lbl);

    if (!(maxLog > minLog)) {
        minLog = 0.0;
        maxLog = 6.0;
    }

    const double spanDecades = maxLog - minLog;
    const int dMin = static_cast<int>(std::floor(minLog));
    const int dMax = static_cast<int>(std::ceil(maxLog));
    const bool showSubDecades = (spanDecades < 2.2);
    const int decadeStep = (spanDecades > 8.0) ? 2 : 1;

    int appended = 0;
    for (int d = dMin; d <= dMax && appended < 14; d += decadeStep) {
        const double mults[3] = {1.0, 2.0, 5.0};
        const int nMult = showSubDecades ? 3 : 1;
        for (int m = 0; m < nMult && appended < 14; ++m) {
            const double logPos = static_cast<double>(d) + std::log10(mults[m]);
            if (logPos < minLog - 1e-6 || logPos > maxLog + 1e-6) continue;
            const double freq = std::pow(10.0, logPos);
            QString lbl = SiFormatter::format(freq, "Hz");
            while (axis->categoriesLabels().contains(lbl)) lbl += "\u200B";
            axis->append(lbl, logPos);
            ++appended;
        }
    }
    if (appended < 2) {
        axis->append(SiFormatter::format(std::pow(10.0, minLog), "Hz"), minLog);
        axis->append(SiFormatter::format(std::pow(10.0, maxLog), "Hz"), maxLog);
    }

    axis->blockSignals(false);
    axis->setLabelsVisible(false);
    axis->setLabelsVisible(true);
}

void updatePhaseAxis(QValueAxis* axisVal, double minDeg, double maxDeg) {
    auto* axis = qobject_cast<QCategoryAxis*>(axisVal);
    if (!axis) return;

    axis->blockSignals(true);
    const QStringList labels = axis->categoriesLabels();
    for (const QString& lbl : labels) axis->remove(lbl);

    if (!(maxDeg > minDeg)) {
        minDeg = -180.0;
        maxDeg = 90.0;
    }

    const double span = maxDeg - minDeg;
    const double step = (span <= 180.0) ? 45.0 : (span <= 360.0 ? 90.0 : 180.0);
    const double firstTick = std::ceil(minDeg / step - 1e-9) * step;
    int appended = 0;
    for (double v = firstTick; v <= maxDeg + step * 1e-6 && appended < 10; v += step, ++appended) {
        const double cleanV = (std::abs(v) < 1e-6) ? 0.0 : v;
        QString lbl = QString::number(cleanV, 'f', 0) + QString::fromUtf8("\xC2\xB0");
        while (axis->categoriesLabels().contains(lbl)) lbl += "\u200B";
        axis->append(lbl, cleanV);
    }

    axis->blockSignals(false);
    axis->setLabelsVisible(false);
    axis->setLabelsVisible(true);
}

struct BodeMetrics {
    double passbandDb = 0.0;
    bool hasF3dB = false;
    double f3dB = 0.0;
    double gainAtF3dB = 0.0;
    bool hasUgb = false;
    double fUgb = 0.0;
    bool hasPhaseMargin = false;
    double phaseMarginDeg = 0.0;
    bool hasF180 = false;
    double f180 = 0.0;
    double gainAtF180 = 0.0;
    bool hasGainMargin = false;
    double gainMarginDb = 0.0;
};

BodeMetrics computeBodeMetrics(const QVector<double>& freq,
                               const QVector<double>& mag,
                               const QVector<double>& phase) {
    BodeMetrics m;
    const int n = std::min(freq.size(), mag.size());
    if (n < 2) return m;

    const bool hasPhase = (phase.size() == n);
    auto dbAt = [&](int i) { return toDb(mag[i]); };
    auto logF = [&](int i) { return std::log10(std::max(freq[i], 1e-12)); };

    double peakDb = -1e9;
    int peakIdx = 0;
    for (int i = 0; i < n; ++i) {
        const double d = dbAt(i);
        if (d > peakDb) { peakDb = d; peakIdx = i; }
    }
    const double dcDb = dbAt(0);
    m.passbandDb = (peakDb - dcDb > 6.0) ? peakDb : dcDb;
    const int startSearch = (peakDb - dcDb > 6.0) ? peakIdx : 0;

    // 1. -3 dB cutoff frequency
    const double target3dB = m.passbandDb - 3.0;
    for (int i = startSearch; i < n - 1; ++i) {
        const double d0 = dbAt(i);
        const double d1 = dbAt(i + 1);
        if (d0 >= target3dB && d1 < target3dB && std::abs(d1 - d0) > 1e-12) {
            const double frac = (target3dB - d0) / (d1 - d0);
            const double lf = logF(i) + frac * (logF(i + 1) - logF(i));
            m.hasF3dB = true;
            m.f3dB = std::pow(10.0, lf);
            m.gainAtF3dB = target3dB;
            break;
        }
    }

    // 2. 0 dB unity-gain crossover & Phase Margin
    for (int i = 0; i < n - 1; ++i) {
        const double d0 = dbAt(i);
        const double d1 = dbAt(i + 1);
        if (d0 >= 0.0 && d1 < 0.0 && std::abs(d1 - d0) > 1e-12) {
            const double frac = (0.0 - d0) / (d1 - d0);
            const double lf = logF(i) + frac * (logF(i + 1) - logF(i));
            m.hasUgb = true;
            m.fUgb = std::pow(10.0, lf);
            if (hasPhase) {
                const double ph = phase[i] + frac * (phase[i + 1] - phase[i]);
                m.hasPhaseMargin = true;
                m.phaseMarginDeg = 180.0 + ph;
            }
            break;
        }
    }

    // 3. -180 deg phase crossover & Gain Margin
    if (hasPhase) {
        for (int i = 0; i < n - 1; ++i) {
            const double p0 = phase[i];
            const double p1 = phase[i + 1];
            if ((p0 >= -180.0 && p1 < -180.0) || (p0 <= -180.0 && p1 > -180.0)) {
                if (std::abs(p1 - p0) > 1e-12) {
                    const double frac = (-180.0 - p0) / (p1 - p0);
                    const double lf = logF(i) + frac * (logF(i + 1) - logF(i));
                    m.hasF180 = true;
                    m.f180 = std::pow(10.0, lf);
                    m.gainAtF180 = dbAt(i) + frac * (dbAt(i + 1) - dbAt(i));
                    m.hasGainMargin = true;
                    m.gainMarginDb = -m.gainAtF180;
                    break;
                }
            }
        }
    }
    return m;
}

// Time-based M4 (First, Min, Max, Last) pixel-column decimator.
// Unlike sample-index 2-point min/max bucketing (which merges sparse adaptive-timestep
// SPICE plateaus with dense edges and draws slanted diagonal ramps across pulse corners),
// binning by X-coordinate preserves each pixel column's exact entry, minimum, maximum,
// and exit samples in chronological order.
template <typename TimeVec, typename ValVec>
QList<QPointF> buildTimeBucketedM4(const TimeVec& time,
                                   const ValVec& values,
                                   int begin,
                                   int end,
                                   double minX,
                                   double maxX,
                                   int columnCount,
                                   bool acMode) {
    const int visibleCount = end - begin;
    QList<QPointF> points;
    if (visibleCount <= 0) return points;

    auto pointAt = [&](int idx) {
        const double y = acMode ? toDb(values[idx]) : values[idx];
        return QPointF(time[idx], y);
    };

    columnCount = std::max(64, columnCount);
    const double spanX = maxX - minX;
    if (visibleCount <= columnCount * 4 || !(spanX > 0.0)) {
        points.reserve(visibleCount);
        for (int i = begin; i < end; ++i) {
            points.append(pointAt(i));
        }
        return points;
    }

    const double invColWidth = static_cast<double>(columnCount) / spanX;
    points.reserve(columnCount * 4 + 4);

    int curCol = std::numeric_limits<int>::min();
    int firstIdx = -1;
    int lastIdx = -1;
    int minIdx = -1;
    int maxIdx = -1;
    double minVal = 0.0;
    double maxVal = 0.0;

    auto flushBucket = [&]() {
        if (firstIdx < 0) return;
        int idxs[4];
        int count = 0;
        idxs[count++] = firstIdx;
        if (minIdx < maxIdx) {
            if (minIdx != firstIdx && minIdx != lastIdx) idxs[count++] = minIdx;
            if (maxIdx != firstIdx && maxIdx != lastIdx && maxIdx != minIdx) idxs[count++] = maxIdx;
        } else {
            if (maxIdx != firstIdx && maxIdx != lastIdx) idxs[count++] = maxIdx;
            if (minIdx != firstIdx && minIdx != lastIdx && minIdx != maxIdx) idxs[count++] = minIdx;
        }
        if (lastIdx != firstIdx) idxs[count++] = lastIdx;

        for (int k = 0; k < count; ++k) {
            const QPointF pt = pointAt(idxs[k]);
            if (points.isEmpty() || points.back() != pt) {
                points.append(pt);
            }
        }
        firstIdx = lastIdx = minIdx = maxIdx = -1;
    };

    for (int i = begin; i < end; ++i) {
        const double t = time[i];
        int col;
        if (t < minX) {
            col = -1;
        } else if (t >= maxX) {
            col = columnCount;
        } else {
            col = static_cast<int>((t - minX) * invColWidth);
            if (col < 0) col = 0;
            if (col >= columnCount) col = columnCount - 1;
        }

        const double y = acMode ? toDb(values[i]) : values[i];
        if (col != curCol) {
            flushBucket();
            curCol = col;
            firstIdx = lastIdx = minIdx = maxIdx = i;
            minVal = maxVal = y;
        } else {
            lastIdx = i;
            if (y < minVal) {
                minVal = y;
                minIdx = i;
            }
            if (y > maxVal) {
                maxVal = y;
                maxIdx = i;
            }
        }
    }
    flushBucket();

    return points;
}

QList<QPointF> buildVisibleMinMaxSeries(const QVector<double>& time,
                                        const QVector<double>& values,
                                        double minX,
                                        double maxX,
                                        int maxColumns,
                                        bool acMode) {
    const int n = std::min(time.size(), values.size());
    if (n <= 0) return {};

    if (maxColumns < 16) maxColumns = 16;
    if (!(minX < maxX)) {
        minX = time.first();
        maxX = time.last();
    }

    auto lower = std::lower_bound(time.begin(), time.end(), minX);
    auto upper = std::upper_bound(time.begin(), time.end(), maxX);

    int begin = std::max(0, static_cast<int>(std::distance(time.begin(), lower)) - 1);
    int end = std::min(n, static_cast<int>(std::distance(time.begin(), upper)) + 1);
    if (begin >= end) {
        begin = 0;
        end = n;
    }

    // maxColumns is ~2*viewportWidth in Balanced mode; target ~1 pixel per M4 column
    const int columnCount = std::max(64, maxColumns / 2);
    return buildTimeBucketedM4(time, values, begin, end, minX, maxX, columnCount, acMode);
}

QList<QPointF> buildMinMaxSeries(const std::vector<double>& time,
                                 const std::vector<double>& values,
                                 int maxColumns,
                                 bool acMode) {
    const int n = static_cast<int>(std::min(time.size(), values.size()));
    if (n <= 0) return {};
    if (maxColumns < 16) maxColumns = 16;
    const double minX = time.front();
    const double maxX = time.back();
    const int columnCount = std::max(64, maxColumns / 2);
    return buildTimeBucketedM4(time, values, 0, n, minX, maxX, columnCount, acMode);
}
} // namespace


VioChartView::VioChartView(QChart *chart, QWidget *parent) : QChartView(chart, parent) {
    setMouseTracking(true);
    setAcceptDrops(true);
    m_rubberBand = new QRubberBand(QRubberBand::Rectangle, this);
}

void VioChartView::dragEnterEvent(QDragEnterEvent *event) {
    if (!extractDroppedSignalName(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        m_dropHighlight = true;
        viewport()->update();
        return;
    }
    QChartView::dragEnterEvent(event);
}

void VioChartView::dragMoveEvent(QDragMoveEvent *event) {
    if (!extractDroppedSignalName(event->mimeData()).isEmpty()) {
        event->acceptProposedAction();
        if (!m_dropHighlight) {
            m_dropHighlight = true;
            viewport()->update();
        }
        return;
    }
    QChartView::dragMoveEvent(event);
}

void VioChartView::dragLeaveEvent(QDragLeaveEvent *event) {
    if (m_dropHighlight) {
        m_dropHighlight = false;
        viewport()->update();
    }
    QChartView::dragLeaveEvent(event);
}

void VioChartView::dropEvent(QDropEvent *event) {
    m_dropHighlight = false;
    viewport()->update();
    const QString sigName = extractDroppedSignalName(event->mimeData());
    if (!sigName.isEmpty()) {
        event->acceptProposedAction();
        Q_EMIT signalDropped(sigName);
        return;
    }
    QChartView::dropEvent(event);
}

void VioChartView::setCursorPositions(double c1x, double c1y, double c2x, double c2y, QLineSeries *series) {
    m_c1x = c1x; m_c1y = c1y; m_c2x = c2x; m_c2y = c2y;
    m_activeSeries = series;
    viewport()->update();
}

double VioChartView::snapToSeries(double x, QLineSeries *series) {
    if (!series || series->points().isEmpty()) return x;
    auto points = series->points();
    
    // Binary search for nearest point
    auto it = std::lower_bound(points.begin(), points.end(), QPointF(x, 0), [](const QPointF& p1, const QPointF& p2){
        return p1.x() < p2.x();
    });
    
    if (it == points.end()) return points.last().x();
    if (it == points.begin()) return points.first().x();
    
    auto prev = std::prev(it);
    if (std::abs(x - prev->x()) < std::abs(x - it->x())) return prev->x();
    return it->x();
}

double VioChartView::snapToFeature(double x, QLineSeries *series, QString* snappedTag) {
    if (!series) return x;
    const auto points = series->points();
    if (points.size() < 3) return snapToSeries(x, series);

    double minY = points.first().y(), maxY = points.first().y();
    for (const auto& pt : points) {
        minY = std::min(minY, pt.y());
        maxY = std::max(maxY, pt.y());
    }
    const double midY = 0.5 * (minY + maxY);
    const double vpp = maxY - minY;
    const double spanX = std::max(1e-18, points.last().x() - points.first().x());
    const double searchRad = spanX * 0.04;

    double bestX = snapToSeries(x, series);
    double bestDist = searchRad + 1.0;
    QString bestTag;

    for (int i = 1; i < points.size() - 1; ++i) {
        const double px = points[i].x();
        if (std::abs(px - x) > searchRad) continue;

        // 1. 50% midpoint edge crossings (interpolated)
        if (vpp > 1e-6) {
            const double y0 = points[i - 1].y();
            const double y1 = points[i].y();
            if ((y0 < midY && y1 >= midY) || (y0 > midY && y1 <= midY)) {
                const double dy = y1 - y0;
                const double frac = (std::abs(dy) > 1e-18) ? (midY - y0) / dy : 0.0;
                const double crossX = points[i - 1].x() + frac * (px - points[i - 1].x());
                const double d = std::abs(crossX - x);
                if (d < bestDist) {
                    bestDist = d;
                    bestX = crossX;
                    bestTag = (y1 >= y0) ? QStringLiteral("RISE") : QStringLiteral("FALL");
                }
            }
        }

        // 2. Local peak / valley
        const double yl = points[i - 1].y();
        const double yc = points[i].y();
        const double yr = points[i + 1].y();
        if ((yc > yl && yc >= yr) || (yc < yl && yc <= yr)) {
            const double d = std::abs(px - x);
            if (d < bestDist) {
                bestDist = d;
                bestX = px;
                bestTag = (yc > yl) ? QStringLiteral("PEAK") : QStringLiteral("MIN");
            }
        }
    }
    if (snappedTag) *snappedTag = bestTag;
    return bestX;
}

void VioChartView::mouseMoveEvent(QMouseEvent *event) {
    m_mousePos = event->pos();

    if (m_panning) {
        auto *c = chart();
        auto axesX = c->axes(Qt::Horizontal);
        auto axesY = c->axes(Qt::Vertical);
        if (!axesX.isEmpty() && !axesY.isEmpty()) {
            auto *axX = qobject_cast<QValueAxis*>(axesX.first());
            auto *axY = qobject_cast<QValueAxis*>(axesY.first());
            if (axX && axY) {
                QPointF startVal = c->mapToValue(m_panStart.toPoint());
                QPointF curVal = c->mapToValue(event->position().toPoint());
                double dx = startVal.x() - curVal.x();
                double dy = startVal.y() - curVal.y();
                axX->setRange(axX->min() + dx, axX->max() + dx);
                axY->setRange(axY->min() + dy, axY->max() + dy);
                m_panStart = event->position();
            }
        }
        event->accept();
        return;
    }

    if (m_movingCursor > 0 && m_showCursors) {
        double x = chart()->mapToValue(event->pos()).x();
        if (m_activeSeries) {
            if (event->modifiers() & Qt::ShiftModifier) {
                x = snapToFeature(x, m_activeSeries);
            } else {
                x = snapToSeries(x, m_activeSeries);
            }
        }
        
        if (m_movingCursor == 1) m_c1x = x;
        else m_c2x = x;
        Q_EMIT cursorMoved(m_movingCursor, x);
        Q_EMIT cursorsMoved();
        viewport()->update();
    }
    if (m_crosshairEnabled) {
        viewport()->update();
    }

    if (m_zoomRectActive) {
        m_rubberBand->setGeometry(QRect(m_zoomRectStart, event->pos()).normalized());
    }

    QPointF value = chart()->mapToValue(event->pos());
    Q_EMIT mouseMoved(value);
    QChartView::mouseMoveEvent(event);
}

void VioChartView::mousePressEvent(QMouseEvent *event) {
    Q_EMIT clicked();
    if (event->button() == Qt::MiddleButton) {
        m_panning = true;
        m_panStart = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    // Handle Ctrl+left-click or right-click on legend
    bool isRightClick = (event->button() == Qt::RightButton);
    bool isCtrlLeftClick = (event->button() == Qt::LeftButton && (event->modifiers() & Qt::ControlModifier));
    if (isRightClick || isCtrlLeftClick) {
        if (auto* legend = chart()->legend(); legend && legend->isVisible()) {
            const QPointF scenePos = mapToScene(event->pos());
            if (legend->sceneBoundingRect().contains(scenePos) && scene()) {
                const auto items = scene()->items(scenePos);
                for (auto* item : items) {
                    QString text;
                    if (auto* t = dynamic_cast<QGraphicsTextItem*>(item)) {
                        text = t->toPlainText().trimmed();
                    } else if (auto* t = dynamic_cast<QGraphicsSimpleTextItem*>(item)) {
                        text = t->text().trimmed();
                    } else if (item->parentItem()) {
                        if (auto* t = dynamic_cast<QGraphicsTextItem*>(item->parentItem())) {
                            text = t->toPlainText().trimmed();
                        } else if (auto* t = dynamic_cast<QGraphicsSimpleTextItem*>(item->parentItem())) {
                            text = t->text().trimmed();
                        }
                    }

                    if (!text.isEmpty()) {
                        Q_EMIT legendCtrlClicked(text);
                        event->accept();
                        return;
                    }
                }
            }
        }
    }
    if (event->button() == Qt::RightButton) {
        Q_EMIT contextMenuRequested(mapToGlobal(event->pos()));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_showCursors) {
        double xPos = event->pos().x();
        auto xToPos = [&](double xv) { return chart()->mapToPosition(QPointF(xv, 0)).x(); };
        double tol = 10.0;

        if (std::abs(xPos - xToPos(m_c1x)) < tol) {
            m_movingCursor = 1;
        } else if (std::abs(xPos - xToPos(m_c2x)) < tol) {
            m_movingCursor = 2;
        }

        if (m_movingCursor > 0) {
            viewport()->update();
            return; 
        }
    }
    // Start zoom rectangle on plain left-click in plot area
    if (event->button() == Qt::LeftButton && !(event->modifiers() & Qt::ControlModifier)) {
        QRectF plotArea = chart()->plotArea();
        if (plotArea.contains(event->pos())) {
            m_zoomRectActive = true;
            m_zoomRectStart = event->pos();
            m_rubberBand->setGeometry(QRect(m_zoomRectStart, QSize()).normalized());
            m_rubberBand->show();
            event->accept();
            return;
        }
    }
    QChartView::mousePressEvent(event);
}

void VioChartView::mouseReleaseEvent(QMouseEvent *event) {
    if (m_zoomRectActive && event->button() == Qt::LeftButton) {
        m_zoomRectActive = false;
        m_rubberBand->hide();
        QRect pixelRect = QRect(m_zoomRectStart, event->pos()).normalized();
        if (pixelRect.width() > 5 && pixelRect.height() > 5) {
            QPointF topLeft = chart()->mapToValue(pixelRect.topLeft());
            QPointF bottomRight = chart()->mapToValue(pixelRect.bottomRight());
            double xMin = std::min(topLeft.x(), bottomRight.x());
            double xMax = std::max(topLeft.x(), bottomRight.x());
            double yMin = std::min(topLeft.y(), bottomRight.y());
            double yMax = std::max(topLeft.y(), bottomRight.y());
            Q_EMIT zoomRectCompleted(QRectF(QPointF(xMin, yMin), QPointF(xMax, yMax)));
        }
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        m_panning = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::RightButton) {
        event->accept();
        return;
    }
    m_movingCursor = 0;
    QChartView::mouseReleaseEvent(event);
}

void VioChartView::wheelEvent(QWheelEvent *event) {
    auto *c = chart();
    if (!c) { QChartView::wheelEvent(event); return; }

    auto axesX = c->axes(Qt::Horizontal);
    auto axesY = c->axes(Qt::Vertical);
    if (axesX.isEmpty() || axesY.isEmpty()) { QChartView::wheelEvent(event); return; }

    auto *axX = qobject_cast<QValueAxis*>(axesX.first());
    auto *axY = qobject_cast<QValueAxis*>(axesY.first());
    if (!axX || !axY) { QChartView::wheelEvent(event); return; }

    QPointF cursorVal = c->mapToValue(event->position().toPoint());

    const double factor = 1.15;
    double zoom = (event->angleDelta().y() > 0) ? 1.0 / factor : factor;

    double xMin = axX->min(), xMax = axX->max();
    double yMin = axY->min(), yMax = axY->max();
    if (xMax <= xMin || yMax <= yMin) {
        event->accept();
        return;
    }

    double newXRange = (xMax - xMin) * zoom;
    double newYRange = (yMax - yMin) * zoom;

    double xRatio = (cursorVal.x() - xMin) / (xMax - xMin);
    double yRatio = (cursorVal.y() - yMin) / (yMax - yMin);

    double nxMin = cursorVal.x() - xRatio * newXRange;
    double nxMax = nxMin + newXRange;
    double nyMin = cursorVal.y() - yRatio * newYRange;
    double nyMax = nyMin + newYRange;

    axX->setRange(nxMin, nxMax);
    axY->setRange(nyMin, nyMax);

    event->accept();
}

void VioChartView::drawForeground(QPainter *painter, const QRectF &rect) {
    QChartView::drawForeground(painter, rect);
    if (!m_crossProbeBadgeText.isEmpty() && chart()) {
        const QRectF pa = chart()->plotArea();
        if (pa.isValid()) {
            painter->save();
            QFont bf("Monospace");
            bf.setPixelSize(10);
            bf.setBold(true);
            painter->setFont(bf);
            const QFontMetrics bfm(bf);
            const qreal bw = std::min(pa.width() - 16.0, bfm.horizontalAdvance(m_crossProbeBadgeText) + 18.0);
            const qreal bh = 20.0;
            const QRectF br(pa.left() + 8.0, pa.top() + 8.0, bw, bh);
            painter->setPen(QPen(m_crossProbeBadgeColor, 1.2));
            painter->setBrush(QColor(12, 16, 23, 232));
            painter->drawRoundedRect(br, 4.0, 4.0);
            painter->setPen(m_crossProbeBadgeColor);
            painter->drawText(br.adjusted(7, 0, -7, 0), Qt::AlignVCenter | Qt::AlignLeft,
                              bfm.elidedText(m_crossProbeBadgeText, Qt::ElideRight, static_cast<int>(bw - 14)));
            painter->restore();
        }
    }
    if (m_dropHighlight && chart()) {
        const QRectF pa = chart()->plotArea();
        if (pa.isValid()) {
            painter->save();
            painter->setPen(QPen(QColor("#38bdf8"), 2.0, Qt::DashLine));
            painter->setBrush(QColor(56, 189, 248, 28));
            painter->drawRoundedRect(pa.adjusted(2, 2, -2, -2), 6.0, 6.0);
            QFont f("Inter", 10, QFont::Bold);
            painter->setFont(f);
            painter->setPen(QColor("#e0f2fe"));
            painter->drawText(pa, Qt::AlignCenter, "Drop signal onto this pane");
            painter->restore();
        }
    }
    
    QRectF plot = chart()->plotArea();
    
    // Draw Crosshair if enabled
    if (m_crosshairEnabled && plot.contains(m_mousePos)) {
        painter->setPen(QPen(QColor("#888888"), 1, Qt::DashLine));
        painter->drawLine(m_mousePos.x(), plot.top(), m_mousePos.x(), plot.bottom());
        painter->drawLine(plot.left(), m_mousePos.y(), plot.right(), m_mousePos.y());
    }

    // Draw Bode stability markers & top-right margin HUD (AC mode)
    if (!m_bodeMarkers.isEmpty() || !m_bodeHudText.isEmpty()) {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        QLineSeries* magSeries = nullptr;
        for (auto* s : chart()->series()) {
            if (!s->name().endsWith(" (Phase)")) {
                magSeries = qobject_cast<QLineSeries*>(s);
                if (magSeries) break;
            }
        }
        if (magSeries) {
            QFont tagFont = painter->font();
            tagFont.setPixelSize(9);
            tagFont.setBold(true);
            painter->setFont(tagFont);
            const QFontMetrics tfm(tagFont);
            for (const auto& bm : m_bodeMarkers) {
                const QPointF pt = chart()->mapToPosition(QPointF(bm.logFreq, bm.gainDb), magSeries);
                if (!plot.contains(pt.x(), plot.center().y())) continue;
                QColor lineCol = bm.color;
                lineCol.setAlpha(155);
                painter->setPen(QPen(lineCol, 1.1, Qt::DashLine));
                painter->drawLine(QPointF(pt.x(), plot.top()), QPointF(pt.x(), plot.bottom()));
                if (plot.contains(pt)) {
                    QColor glow = bm.color;
                    glow.setAlpha(70);
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(glow);
                    painter->drawEllipse(pt, 6.5, 6.5);
                    painter->setBrush(bm.color);
                    painter->setPen(QPen(QColor("#0b0d11"), 1.3));
                    painter->drawEllipse(pt, 3.4, 3.4);
                }
                const qreal tw = tfm.horizontalAdvance(bm.label) + 10.0;
                const qreal bx = std::clamp(pt.x() - tw * 0.5, plot.left() + 4.0, plot.right() - tw - 4.0);
                const QRectF badge(bx, plot.top() + 30.0, tw, 15.0);
                QColor bg = bm.color;
                bg.setAlpha(225);
                painter->setPen(Qt::NoPen);
                painter->setBrush(bg);
                painter->drawRoundedRect(badge, 3.0, 3.0);
                painter->setPen(QColor("#090b0f"));
                painter->drawText(badge, Qt::AlignCenter, bm.label);
            }
        }
        if (!m_bodeHudText.isEmpty()) {
            QFont hudFont("Monospace");
            hudFont.setPixelSize(10);
            hudFont.setBold(true);
            painter->setFont(hudFont);
            const QFontMetrics hfm(hudFont);
            const qreal pillW = std::min(plot.width() - 16.0, hfm.horizontalAdvance(m_bodeHudText) + 20.0);
            const qreal pillH = 22.0;
            const QRectF pillRect(plot.right() - pillW - 8.0, plot.top() + 4.0, pillW, pillH);
            PCBTheme* theme = ThemeManager::theme();
            const bool isDark = !theme || theme->type() != PCBTheme::Light;
            painter->setBrush(isDark ? QColor(12, 16, 24, 230) : QColor(255, 255, 255, 238));
            painter->setPen(QPen(isDark ? QColor(56, 189, 248, 160) : QColor(37, 99, 235, 160), 1.0));
            painter->drawRoundedRect(pillRect, 5.0, 5.0);
            painter->setPen(isDark ? QColor("#e2e8f0") : QColor("#0f172a"));
            painter->drawText(pillRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignCenter, m_bodeHudText);
        }
        painter->restore();
    }

    if (!m_showCursors) return;

    if (m_activeSeries) {
        bool stillValid = false;
        for (auto* s : chart()->series()) {
            if (s == m_activeSeries) { stillValid = true; break; }
        }
        if (!stillValid) m_activeSeries = nullptr;
    }

    painter->setRenderHint(QPainter::Antialiasing);
    const QPointF p1 = m_activeSeries ? chart()->mapToPosition(QPointF(m_c1x, m_c1y), m_activeSeries)
                                      : chart()->mapToPosition(QPointF(m_c1x, m_c1y));
    const QPointF p2 = m_activeSeries ? chart()->mapToPosition(QPointF(m_c2x, m_c2y), m_activeSeries)
                                      : chart()->mapToPosition(QPointF(m_c2x, m_c2y));

    const bool p1In = plot.contains(p1.x(), plot.center().y());
    const bool p2In = plot.contains(p2.x(), plot.center().y());

    // Shaded [C1, C2] measurement window band
    if (p1In && p2In) {
        const qreal xLo = std::min(p1.x(), p2.x());
        const qreal xHi = std::max(p1.x(), p2.x());
        painter->fillRect(QRectF(xLo, plot.top(), xHi - xLo, plot.height()), QColor(34, 211, 238, 22));
    }

    auto drawC = [&](const QPointF& pos, const QColor& color, const QString& tag) {
        if (!plot.contains(pos.x(), plot.center().y())) return;
        painter->setPen(QPen(color, 1.25, Qt::DashLine));
        painter->drawLine(QPointF(pos.x(), plot.top()), QPointF(pos.x(), plot.bottom()));

        if (plot.contains(pos)) {
            QColor hCol = color;
            hCol.setAlpha(70);
            painter->setPen(QPen(hCol, 1.0, Qt::DotLine));
            painter->drawLine(QPointF(plot.left(), pos.y()), QPointF(plot.right(), pos.y()));

            // Glowing intercept marker on the trace
            QColor glow = color;
            glow.setAlpha(65);
            painter->setPen(Qt::NoPen);
            painter->setBrush(glow);
            painter->drawEllipse(pos, 7.0, 7.0);
            painter->setBrush(color);
            painter->setPen(QPen(QColor("#0b0d11"), 1.5));
            painter->drawEllipse(pos, 3.8, 3.8);
        }

        // Top cursor pill badge (C1 / C2)
        QFont pillFont = painter->font();
        pillFont.setPixelSize(10);
        pillFont.setBold(true);
        painter->setFont(pillFont);
        const QRectF badgeRect(pos.x() - 12, plot.top() + 4, 24, 15);
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawRoundedRect(badgeRect, 3.0, 3.0);
        painter->setPen(QColor("#090b0f"));
        painter->drawText(badgeRect, Qt::AlignCenter, tag);
    };

    drawC(p1, QColor("#22d3ee"), "C1");
    drawC(p2, QColor("#fbbf24"), "C2");

    // Bottom-center glassmorphic gated-stats HUD pill
    if (p1In && p2In) {
        QString label = m_cursorHudText;
        if (label.isEmpty()) {
            const double dx = std::abs(m_c2x - m_c1x);
            const double dy = m_c2y - m_c1y;
            const QString dxStr = SiFormatter::format(dx, "s");
            const QString dyStr = SiFormatter::format(dy, "");
            const QString freqStr = dx > 1e-15 ? SiFormatter::format(1.0 / dx, "Hz") : "---";
            label = QString("ΔX %1  |  1/ΔX %2  |  ΔY %3").arg(dxStr, freqStr, dyStr);
        }

        QFont hudFont("Monospace");
        hudFont.setPixelSize(10);
        hudFont.setBold(true);
        painter->setFont(hudFont);
        const QFontMetrics fm(hudFont);
        const qreal textW = fm.horizontalAdvance(label);
        const qreal pillW = std::min(plot.width() - 16.0, textW + 20.0);
        const qreal pillH = 22.0;
        const QRectF pillRect(plot.center().x() - pillW * 0.5, plot.bottom() - pillH - 6.0, pillW, pillH);

        PCBTheme* theme = ThemeManager::theme();
        const bool isLight = theme && theme->type() == PCBTheme::Light;
        painter->setPen(QPen(isLight ? QColor("#cbd5e1") : QColor(34, 211, 238, 120), 1.0));
        painter->setBrush(isLight ? QColor(255, 255, 255, 235) : QColor(12, 16, 23, 228));
        painter->drawRoundedRect(pillRect, 5.0, 5.0);
        painter->setPen(isLight ? QColor("#0f172a") : QColor("#e2e8f0"));
        painter->drawText(pillRect.adjusted(8, 0, -8, 0), Qt::AlignCenter,
                          fm.elidedText(label, Qt::ElideRight, static_cast<int>(pillW - 16)));
    }
}

WaveformViewer::WaveformViewer(QWidget *parent) : QWidget(parent),
    m_measureDialog(nullptr), m_cursorsEnabled(false), m_cursor1X(0), m_cursor2X(0) {
    setObjectName("WaveformViewer");
    setupUi();
    setupStyle();
    applyPlotQualityToViews();
}

WaveformViewer::~WaveformViewer() {
    if (m_measureDialog) m_measureDialog->deleteLater();
    if (m_analysisDialog) m_analysisDialog->deleteLater();
    qDeleteAll(m_panes);
    m_panes.clear();
}

void WaveformViewer::keyPressEvent(QKeyEvent *event) {
    switch (event->key()) {
    case Qt::Key_F:
        pushZoomState();
        zoomFit();
        event->accept();
        return;
    case Qt::Key_R:
        pushZoomState();
        resetZoom();
        event->accept();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        zoomIn();
        event->accept();
        return;
    case Qt::Key_Minus:
        zoomOut();
        event->accept();
        return;
    case Qt::Key_1:
        toggleCursors();
        event->accept();
        return;
    case Qt::Key_2:
        toggleCrosshair();
        event->accept();
        return;
    case Qt::Key_Left:
    case Qt::Key_Right:
        if (m_cursorsEnabled && !m_panes.isEmpty()) {
            auto *ax = m_panes.first()->axisX;
            if (ax) {
                double step = (ax->max() - ax->min()) / 100.0;
                if (event->key() == Qt::Key_Left) step = -step;
                m_cursor1X += step;
                updateCursors();
            }
        }
        event->accept();
        return;
    case Qt::Key_Z:
        if (event->modifiers() & Qt::ControlModifier) {
            undoZoom();
            event->accept();
            return;
        }
        break;
    case Qt::Key_Y:
        if (event->modifiers() & Qt::ControlModifier) {
            redoZoom();
            event->accept();
            return;
        }
        break;
    case Qt::Key_C:
        if (event->modifiers() & Qt::ControlModifier) {
            QString text;
            if (buildValueAtCursor(text)) {
                QClipboard *cb = QApplication::clipboard();
                if (cb) cb->setText(text);
            }
            event->accept();
            return;
        }
        break;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void WaveformViewer::setupUi() {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *toolbar = new QToolBar("Waveform Controls", this);
    toolbar->setObjectName("waveformToolbar");
    toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    toolbar->setFixedHeight(32);

    toolbar->addAction("Z+", QKeySequence(), this, &WaveformViewer::zoomIn);
    toolbar->addAction("Z-", QKeySequence(), this, &WaveformViewer::zoomOut);
    toolbar->addAction("Fit", QKeySequence(), this, &WaveformViewer::zoomFit);
    toolbar->addSeparator();
    toolbar->addAction("Diff", QKeySequence(), this, &WaveformViewer::onSubtractRequested);
    toolbar->addAction("RMS", QKeySequence(), this, &WaveformViewer::onAddRmsTraceRequested);
    toolbar->addAction("FFT", QKeySequence(), this, &WaveformViewer::onFftRequested);
    m_measAction = toolbar->addAction(".meas", QKeySequence(), this, &WaveformViewer::onToggleMeasDock);
    m_measAction->setCheckable(true);
    m_measAction->setToolTip("Toggle interactive .meas auto-measurement table across .step runs");
    toolbar->addAction("Save", QKeySequence(), this, &WaveformViewer::exportImage);
    toolbar->addSeparator();
    auto *cursorAct = toolbar->addAction("Cursors", QKeySequence(), this, &WaveformViewer::toggleCursors);
    cursorAct->setCheckable(true);
    
    auto *crosshairAct = toolbar->addAction("Crosshair", QKeySequence(), this, &WaveformViewer::toggleCrosshair);
    crosshairAct->setCheckable(true);
    toolbar->addSeparator();
    auto *addPaneAct = toolbar->addAction("+Pane", QKeySequence(), this, &WaveformViewer::onAddPaneRequested);
    addPaneAct->setToolTip("Add a new stacked waveform pane");
    auto *stackAct = toolbar->addAction("Stack", QKeySequence(), this, &WaveformViewer::onStackCheckedSignals);
    stackAct->setToolTip("Stack checked signal groups into separate panes");

    m_stepFilterLabel = new QLabel(" Step:", this);
    m_stepFilterLabel->setObjectName("waveformStepLabel");
    m_stepFilterLabelAction = toolbar->addWidget(m_stepFilterLabel);
    m_stepFilterLabelAction->setVisible(false);

    m_stepFilterCombo = new QComboBox(this);
    m_stepFilterCombo->setObjectName("waveformStepCombo");
    m_stepFilterCombo->setMinimumWidth(118);
    m_stepFilterCombo->setMaximumWidth(190);
    m_stepFilterCombo->setToolTip("Filter parametric .step sweep runs");
    m_stepFilterCombo->addItem("All Steps", QString());
    connect(m_stepFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WaveformViewer::onStepFilterChanged);
    m_stepFilterComboAction = toolbar->addWidget(m_stepFilterCombo);
    m_stepFilterComboAction->setVisible(false);
    
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    m_sourceLabel = new QLabel("Source: None", this);
    m_sourceLabel->setObjectName("waveformSourceLabel");
    toolbar->addWidget(m_sourceLabel);

    layout->addWidget(toolbar);

    m_measSplitter = new QSplitter(Qt::Vertical, this);
    m_measSplitter->setObjectName("waveformMeasSplitter");
    m_measSplitter->setHandleWidth(4);
    m_measSplitter->setChildrenCollapsible(false);

    auto *plotSection = new QWidget(m_measSplitter);
    auto *plotSectionLayout = new QVBoxLayout(plotSection);
    plotSectionLayout->setContentsMargins(0, 0, 0, 0);
    plotSectionLayout->setSpacing(0);

    auto *mainArea = new QHBoxLayout();
    m_nodeList = new QListWidget(this);
    m_nodeList->setSelectionMode(QAbstractItemView::MultiSelection);
    m_nodeList->setFixedWidth(138);
    m_nodeList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_nodeList->setDragEnabled(true);
    m_nodeList->setDragDropMode(QAbstractItemView::DragOnly);

    connect(m_nodeList, &QListWidget::itemSelectionChanged, this, &WaveformViewer::onNodeSelected);
    connect(m_nodeList, &QListWidget::itemChanged, this, [this](QListWidgetItem* item){
        updateNodeItemStyle(item);
        // Auto-fit when the first signal is checked into an empty view.
        bool fit = false;
        if (item && item->checkState() == Qt::Checked) {
            fit = true;
            for (int i = 0; i < m_nodeList->count(); ++i) {
                const QListWidgetItem* other = m_nodeList->item(i);
                if (other != item && other->checkState() == Qt::Checked) { fit = false; break; }
            }
        }
        updatePlot(fit);
    });
    connect(m_nodeList, &QListWidget::itemClicked, this, &WaveformViewer::onNodeClicked);
    connect(m_nodeList, &QListWidget::customContextMenuRequested,
            this, &WaveformViewer::onNodeListContextMenuRequested);
    
    mainArea->addWidget(m_nodeList);

    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setHandleWidth(1);
    mainArea->addWidget(m_splitter, 1);

    plotSectionLayout->addLayout(mainArea, 1);
 
    // Wrap legend in a scroll area to prevent window growth
    QScrollArea* legendScroll = new QScrollArea(this);
    legendScroll->setWidgetResizable(true);
    legendScroll->setFrameShape(QFrame::NoFrame);
    legendScroll->setFixedHeight(32);
    legendScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    legendScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    legendScroll->setStyleSheet("background: transparent;");

    m_legendContainer = new QWidget(legendScroll);
    m_legendLayout = new QHBoxLayout(m_legendContainer);
    m_legendLayout->setContentsMargins(10, 0, 10, 0);
    m_legendLayout->setSpacing(15);

    m_xAxisTitleLabel = new QLabel("", this);
    m_xAxisTitleLabel->hide();
    m_legendLayout->addWidget(m_xAxisTitleLabel);
    m_legendLayout->addStretch();

    legendScroll->setWidget(m_legendContainer);
    plotSectionLayout->addWidget(legendScroll);
    m_measSplitter->addWidget(plotSection);

    // Collapsible SPICE .meas Auto-Measurement Table Dock
    m_measDock = new QFrame(m_measSplitter);
    m_measDock->setObjectName("waveformMeasDock");
    m_measDock->setFrameShape(QFrame::StyledPanel);
    m_measDock->setMinimumHeight(88);
    m_measDock->hide();
    auto *measLayout = new QVBoxLayout(m_measDock);
    measLayout->setContentsMargins(8, 5, 8, 5);
    measLayout->setSpacing(4);

    auto *measHeader = new QHBoxLayout();
    measHeader->setSpacing(6);
    auto *measTitle = new QLabel(".meas Table", m_measDock);
    measTitle->setObjectName("waveformMeasTitle");
    measHeader->addWidget(measTitle);

    m_measSummaryLabel = new QLabel("", m_measDock);
    m_measSummaryLabel->setObjectName("waveformMeasSummary");
    measHeader->addWidget(m_measSummaryLabel);
    measHeader->addStretch();

    measHeader->addWidget(new QLabel("Signal:", m_measDock));
    m_measSignalCombo = new QComboBox(m_measDock);
    m_measSignalCombo->setMinimumWidth(95);
    m_measSignalCombo->addItem("All Checked", QString());
    connect(m_measSignalCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WaveformViewer::refreshMeasurementsTable);
    measHeader->addWidget(m_measSignalCombo);

    measHeader->addWidget(new QLabel("Window:", m_measDock));
    m_measRangeCombo = new QComboBox(m_measDock);
    m_measRangeCombo->addItem("Full Trace", 0);
    m_measRangeCombo->addItem("Cursors [C1–C2]", 1);
    connect(m_measRangeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WaveformViewer::refreshMeasurementsTable);
    measHeader->addWidget(m_measRangeCombo);

    measHeader->addWidget(new QLabel("Pin:", m_measDock));
    m_measPinCombo = new QComboBox(m_measDock);
    m_measPinCombo->setMinimumWidth(78);
    m_measPinCombo->addItem("Auto", QString());
    connect(m_measPinCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WaveformViewer::refreshMeasurementsTable);
    measHeader->addWidget(m_measPinCombo);

    measHeader->addWidget(new QLabel("Pout:", m_measDock));
    m_measPoutCombo = new QComboBox(m_measDock);
    m_measPoutCombo->setMinimumWidth(78);
    m_measPoutCombo->addItem("Auto", QString());
    connect(m_measPoutCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &WaveformViewer::refreshMeasurementsTable);
    measHeader->addWidget(m_measPoutCombo);

    auto *plotCurveBtn = new QToolButton(m_measDock);
    plotCurveBtn->setObjectName("waveformMeasPlotCurveBtn");
    plotCurveBtn->setText("Plot Curve");
    plotCurveBtn->setToolTip("Plot Efficiency %, THD %, RMS, Rise/Fall, or Pk-Pk vs. .step parameter");
    connect(plotCurveBtn, &QToolButton::clicked, this, &WaveformViewer::onPlotMeasCurveRequested);
    measHeader->addWidget(plotCurveBtn);

    auto *copyTsvBtn = new QToolButton(m_measDock);
    copyTsvBtn->setText("Copy TSV");
    copyTsvBtn->setToolTip("Copy measurement table as tab-separated values");
    connect(copyTsvBtn, &QToolButton::clicked, this, &WaveformViewer::onCopyMeasTsvRequested);
    measHeader->addWidget(copyTsvBtn);

    auto *exportCsvBtn = new QToolButton(m_measDock);
    exportCsvBtn->setText("Export CSV");
    exportCsvBtn->setToolTip("Export .meas table to CSV file");
    connect(exportCsvBtn, &QToolButton::clicked, this, &WaveformViewer::onExportMeasCsvRequested);
    measHeader->addWidget(exportCsvBtn);

    m_measPopoutBtn = new QToolButton(m_measDock);
    m_measPopoutBtn->setObjectName("waveformMeasPopoutBtn");
    m_measPopoutBtn->setText("Pop Out");
    m_measPopoutBtn->setToolTip("Detach .meas table into a floating window to keep full waveform height");
    connect(m_measPopoutBtn, &QToolButton::clicked, this, &WaveformViewer::onToggleMeasPopOut);
    measHeader->addWidget(m_measPopoutBtn);

    measLayout->addLayout(measHeader);

    m_measTable = new QTableWidget(0, 13, m_measDock);
    m_measTable->setObjectName("waveformMeasTable");
    m_measTable->setHorizontalHeaderLabels({
        "Signal", "Step", "RMS", "Mean", "Min", "Max", "Pk-Pk",
        "Rise", "Fall", "Freq", "Duty %", "THD %", "Eff %"
    });
    m_measTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_measTable->horizontalHeader()->setStretchLastSection(true);
    m_measTable->verticalHeader()->setVisible(false);
    m_measTable->verticalHeader()->setDefaultSectionSize(22);
    m_measTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_measTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_measTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_measTable->setAlternatingRowColors(true);
    connect(m_measTable, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (!m_measTable) return;
        if (auto* it = m_measTable->item(row, 0)) {
            const QString fullKey = it->data(Qt::UserRole).toString();
            if (!fullKey.isEmpty() && m_signals.contains(fullKey)) {
                m_activeSeriesName = fullKey;
                setHighlightedSignal(fullKey);
                emitCrossProbeForSignal(fullKey);
                if (m_cursorsEnabled) updateCursors();
            }
        }
    });
    measLayout->addWidget(m_measTable, 1);
    m_measSplitter->addWidget(m_measDock);
    m_measSplitter->setStretchFactor(0, 4);
    m_measSplitter->setStretchFactor(1, 1);
    layout->addWidget(m_measSplitter, 1);
 
    auto *footer = new QHBoxLayout();
    m_coordLabel = new QLabel("Ready");
    m_statsLabel = new QLabel("");
    footer->addWidget(m_coordLabel);
    footer->addStretch();
    footer->addWidget(m_statsLabel);
    footer->setContentsMargins(10, 2, 10, 2);
    layout->addLayout(footer);
}

void WaveformViewer::setupStyle() {
    PCBTheme* theme = ThemeManager::theme();
    bool isDark = !theme || theme->type() != PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString windowBg = theme ? theme->windowBackground().name() : "#111111";
    const QString border = theme ? theme->panelBorder().name() : "#3f3f46";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString secondary = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString hover = isDark ? "#333333" : "#e5e7eb";

    if (m_measSplitter) {
        m_measSplitter->setStyleSheet(QString(
            "QSplitter#waveformMeasSplitter::handle { background: %1; }"
            "QSplitter#waveformMeasSplitter::handle:hover { background: %2; }"
        ).arg(border, accent));
    }
    if (m_measDock) {
        const QString altRow = isDark ? "#1a1d24" : "#f8fafc";
        const QString hdrBg = isDark ? "#1e222b" : "#e2e8f0";
        m_measDock->setStyleSheet(QString(
            "QFrame#waveformMeasDock { background: %1; border-top: 1px solid %3; }"
            "QLabel { color: %5; font-size: 10px; background: transparent; }"
            "QLabel#waveformMeasTitle { color: #38bdf8; font-weight: 700; font-size: 11px; }"
            "QLabel#waveformMeasSummary { color: %5; font-family: monospace; font-size: 10px; padding-left: 6px; }"
            "QComboBox { background: %2; color: %4; border: 1px solid %3; border-radius: 3px; padding: 1px 5px; font-size: 10px; }"
            "QToolButton { background: %2; color: %4; border: 1px solid %3; border-radius: 3px; padding: 2px 7px; font-size: 10px; font-weight: 600; }"
            "QToolButton:hover { background: %6; border-color: %7; }"
            "QTableWidget#waveformMeasTable { background: %2; alternate-background-color: %8; color: %4; gridline-color: %3; border: 1px solid %3; font-family: monospace; font-size: 10px; }"
            "QTableWidget#waveformMeasTable QHeaderView::section { background: %9; color: %5; border: none; border-bottom: 1px solid %3; border-right: 1px solid %3; padding: 3px 6px; font-weight: 700; font-size: 10px; }"
        ).arg(panelBg, windowBg, border, text, secondary, hover, accent, altRow, hdrBg));
    }
    if (m_stepFilterLabel) {
        m_stepFilterLabel->setStyleSheet(QString("color: %1; font-size: 10px; font-weight: 700; padding-left: 6px; padding-right: 3px; background: transparent;").arg(secondary));
    }
    if (m_stepFilterCombo) {
        m_stepFilterCombo->setStyleSheet(QString(
            "QComboBox { background: %1; color: %2; border: 1px solid %3; border-radius: 3px; padding: 1px 6px; font-size: 10px; }"
            "QComboBox QAbstractItemView { background: %1; color: %2; selection-background-color: %4; }"
        ).arg(windowBg, text, border, accent));
    }
    if (m_sourceLabel) {
        const QString srcCol = isDark ? "#7dd3fc" : "#0369a1";
        m_sourceLabel->setStyleSheet(QString("QLabel#waveformSourceLabel { color: %1; font-weight: 700; font-size: 10px; padding-right: 10px; background: transparent; }").arg(srcCol));
        QPalette pal = m_sourceLabel->palette();
        pal.setColor(QPalette::WindowText, QColor(srcCol));
        pal.setColor(QPalette::ButtonText, QColor(srcCol));
        pal.setColor(QPalette::Text, QColor(srcCol));
        m_sourceLabel->setPalette(pal);
    }
    if (auto* toolbar = findChild<QToolBar*>("waveformToolbar")) {
        toolbar->setStyleSheet(QString(
            "QToolBar { spacing: 2px; padding: 0px 2px; background: %1; border-bottom: 1px solid %2; }"
            "QToolButton { padding: 2px 6px; margin: 0px; font-size: 11px; min-height: 20px; color: %3; border-radius: 4px; }"
            "QToolButton:hover { background: %4; }"
            "QToolButton:checked { background: %5; color: white; }"
        ).arg(panelBg, border, text, hover, accent));
    }

    m_splitter->setStyleSheet(QString("QSplitter::handle { background: %1; }").arg(border));
    m_legendContainer->setStyleSheet(QString("background: %1;").arg(panelBg));
    if (auto* scroll = findChild<QScrollArea*>()) {
        scroll->setStyleSheet(QString("QScrollArea { background: %1; border-top: 1px solid %2; }").arg(panelBg, border));
    }
    m_xAxisTitleLabel->setStyleSheet(QString("color: %1; font-weight: bold; font-size: 10px; text-transform: uppercase;").arg(secondary));
    m_coordLabel->setStyleSheet(QString("font-family: monospace; color: %1;").arg(accent));
    m_statsLabel->setStyleSheet(QString("font-family: monospace; color: %1;").arg(isDark ? "#f59e0b" : "#b45309"));
    
    for (auto* p : m_panes) {
        if (isDark) {
            p->chart->setTheme(QChart::ChartThemeDark);
            p->chart->setBackgroundBrush(QBrush(QColor(24, 24, 27))); 
            p->chart->setPlotAreaBackgroundBrush(QBrush(QColor(15, 15, 18)));
            p->chart->setTitleBrush(QBrush(QColor("#f4f4f5")));
        } else {
            p->chart->setTheme(QChart::ChartThemeLight);
            p->chart->setBackgroundBrush(QBrush(Qt::white));
            p->chart->setPlotAreaBackgroundBrush(QBrush(Qt::white));
            p->chart->setTitleBrush(QBrush(QColor("#111827")));
        }
        
        QColor labelColor = isDark ? QColor("#a1a1aa") : QColor("#4b5563");
        QColor titleColor = isDark ? QColor("#e4e4e7") : QColor("#1f2937");
        QColor gridColor = isDark ? QColor(63, 63, 70, 80) : QColor(209, 213, 219, 120);

        if (p->axisX) {
            p->axisX->setLabelsColor(labelColor);
            p->axisX->setTitleBrush(QBrush(titleColor));
            p->axisX->setGridLineColor(gridColor);
        }
        if (p->axisY) {
            p->axisY->setLabelsColor(labelColor);
            p->axisY->setTitleBrush(QBrush(titleColor));
            p->axisY->setGridLineColor(gridColor);
        }
        if (p->axisY2) {
            QColor y2Col = isDark ? QColor("#34d399") : QColor("#059669");
            if (p->secondaryType == SignalType::CURRENT) y2Col = isDark ? QColor("#fbbf24") : QColor("#b45309");
            else if (p->secondaryType == SignalType::VOLTAGE) y2Col = isDark ? QColor("#38bdf8") : QColor("#0284c7");
            p->axisY2->setLabelsColor(y2Col);
            p->axisY2->setGridLineVisible(false);
        }
        if (p->axisPhaseY) {
            p->axisPhaseY->setLabelsColor(isDark ? QColor("#a78bfa") : QColor("#6d28d9"));
            p->axisPhaseY->setGridLineVisible(false);
        }
    }
    
    if (isDark) {
        m_nodeList->setStyleSheet(QString(
            "QListWidget { background: %1; color: %2; border: 1px solid %3; border-radius: 4px; outline: none; font-size: 11px; }"
            "QListWidget::item { padding: 5px 7px; border-bottom: 1px solid %4; }"
            "QListWidget::item:selected { background: rgba(59,130,246,45); color: %2; }"
            "QListWidget::indicator { width: 13px; height: 13px; border-radius: 3px; border: 1px solid %3; background: %4; }"
            "QListWidget::indicator:checked { background: %5; border-color: %5; image: url(:/icons/check.svg); }"
        ).arg(panelBg, text, border, windowBg, accent));
    } else {
        m_nodeList->setStyleSheet(QString(
            "QListWidget { background: %1; color: %2; border: 1px solid %3; border-radius: 4px; outline: none; font-size: 11px; }"
            "QListWidget::item { padding: 5px 7px; border-bottom: 1px solid #e2e8f0; }"
            "QListWidget::item:selected { background: #dbeafe; color: #1e40af; }"
            "QListWidget::indicator { width: 13px; height: 13px; border-radius: 3px; border: 1px solid %3; background: #ffffff; }"
            "QListWidget::indicator:checked { background: %4; border-color: %4; image: url(:/icons/check.svg); }"
        ).arg(windowBg, text, border, accent));
    }
}

void WaveformViewer::clear() {
    m_acMode = false; // Reset to default mode
    m_signals.clear();
    m_pointCounters.clear();
    m_nodeList->blockSignals(true);
    m_nodeList->clear();
    m_nodeList->blockSignals(false);
    
    for (auto* p : m_panes) {
        p->type = SignalType::OTHER;
        p->secondaryType = SignalType::OTHER;
        if (p->chart) {
            p->chart->removeAllSeries();
            if (p->axisY) {
                p->axisY->setTitleText("");
                p->axisY->setTitleVisible(false);
            }
            if (p->axisY2) {
                p->axisY2->setVisible(false);
            }
            if (p->axisPhaseY) {
                p->axisPhaseY->setVisible(false);
            }
            if (p->axisX) {
                p->axisX->setTitleText("");
                p->axisX->setTitleVisible(false);
            }
        }
        if (p->view) {
            p->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
            p->view->setCrossProbeBadge(QString());
            p->view->clearBodeOverlay();
        }
    }
    m_activeSeriesName.clear();
    m_highlightedNetOrSignal.clear();
    m_selectedStepFilter.clear();
    m_zoomUndo.clear();
    m_zoomRedo.clear();
    m_lastMeasRows.clear();
    if (m_measTable) m_measTable->setRowCount(0);
    if (m_measSummaryLabel) m_measSummaryLabel->setText("0 rows");
    refreshStepFilterOptions();
}

void WaveformViewer::clearPane(int index) {
    if (index == -1 && m_focusedPane) {
        index = m_panes.indexOf(m_focusedPane);
    }
    if (index < 0 || index >= m_panes.size()) return;

    // Remove all signals belonging to this pane
    QList<QString> toRemove;
    for (auto it = m_signals.begin(); it != m_signals.end(); ++it) {
        if (it.value().paneIndex == index) {
            toRemove.append(it.key());
        }
    }

    m_nodeList->blockSignals(true);
    for (const QString& name : toRemove) {
        m_signals.remove(name);
        m_pointCounters.remove(name);
        // Find and remove from m_nodeList
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (m_nodeList->item(i)->text() == name) {
                delete m_nodeList->takeItem(i);
                break;
            }
        }
    }
    m_nodeList->blockSignals(false);

    auto* p = m_panes[index];
    p->type = SignalType::OTHER;
    p->secondaryType = SignalType::OTHER;
    if (p->chart) {
        p->chart->removeAllSeries();
    }
    if (p->axisY2) p->axisY2->setVisible(false);
    if (p->axisPhaseY) p->axisPhaseY->setVisible(false);
    if (p->view) {
        p->view->setCrossProbeBadge(QString());
        p->view->clearBodeOverlay();
    }
    if (p->view) {
        p->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
    }
    
    if (m_activeSeriesName.isEmpty() || toRemove.contains(m_activeSeriesName)) {
        m_activeSeriesName.clear();
    }
}

void WaveformViewer::setPlotQuality(WaveformViewer::PlotQuality quality) {
    if (m_plotQuality == quality) return;
    m_plotQuality = quality;
    applyPlotQualityToViews();
    updatePlot(false);
}

void WaveformViewer::setSourceSchematicName(const QString& name) {
    if (m_sourceLabel) {
        m_sourceLabel->setText("Source: " + (name.isEmpty() ? "Active Tab" : name));
    }
}

void WaveformViewer::applyPlotQualityToViews() {
    const bool antialias = shouldUseAntialiasing();
    for (auto* pane : m_panes) {
        if (pane && pane->view) {
            pane->view->setRenderHint(QPainter::Antialiasing, antialias);
        }
    }
}

bool WaveformViewer::shouldUseOpenGL() const {
    if (isSoftwareOpenGlRenderer()) return false;
    return m_plotQuality != PlotQuality::HighQuality;
}

bool WaveformViewer::shouldUseAntialiasing() const {
    return m_plotQuality == PlotQuality::HighQuality;
}

int WaveformViewer::visiblePointBudget(int viewportWidth) const {
    const int width = std::max(64, viewportWidth);
    switch (m_plotQuality) {
    case PlotQuality::HighQuality:
        return width * 3;
    case PlotQuality::Fast:
        return width;
    case PlotQuality::Balanced:
    default:
        return width * 2;
    }
}

bool WaveformViewer::currentXRange(double& minX, double& maxX) const {
    if (m_panes.isEmpty()) return false;
    auto* axis = m_panes.first()->axisX;
    if (!axis) return false;
    minX = axis->min();
    maxX = axis->max();
    return true;
}

void WaveformViewer::preserveXRangeOnce(double minX, double maxX) {
    m_preserveXRangeOnce = true;
    m_preserveXMin = minX;
    m_preserveXMax = maxX;
    m_holdXRangeCount = 3;
    m_holdXMin = minX;
    m_holdXMax = maxX;
}

void WaveformViewer::addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values) {
    QVector<double> emptyPhase;
    addSignal(name, time, values, emptyPhase);
}

void WaveformViewer::addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values, const QColor &color) {
    QVector<double> emptyPhase;
    addSignal(name, time, values, emptyPhase);
    if (color.isValid() && m_signals.contains(name)) {
        m_signals[name].customColor = color;
    }
}

void WaveformViewer::addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values, const QVector<double>& phase) {
    // Always register the signal even with empty data, so callers (e.g. addProbe
    // during a paused simulation) can see it in m_signals and m_nodeList.
    if (time.isEmpty() || values.isEmpty()) {
        if (!m_signals.contains(name) && !name.isEmpty()) {
            SignalData data;
            data.name = name;
            m_signals[name] = data;
            m_nodeList->blockSignals(true);
            auto* item = new QListWidgetItem(name, m_nodeList);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
            item->setCheckState(Qt::Unchecked);
            updateNodeItemStyle(item);
            m_nodeList->blockSignals(false);
        }
        return;
    }

    SignalData data;
    data.name = name;
    QString lowerName = name.toLower();
    if (lowerName.contains("#branch") || lowerName.startsWith("i(") || lowerName == "i") data.type = SignalType::CURRENT;
    else if (lowerName.startsWith("p(") || lowerName == "p") data.type = SignalType::POWER;
    else data.type = SignalType::VOLTAGE; // Default to voltage
    
    if (m_focusedPane) {
        data.paneIndex = m_panes.indexOf(m_focusedPane);
    } else if (m_panes.size() == 1) {
        data.paneIndex = 0;
    } else {
        data.paneIndex = -1; // Default: automatic
    }
    
    data.time = time;
    data.values = values;
    if (!phase.isEmpty() && phase.size() == values.size()) {
        data.phase = phase;
        data.hasPhase = true;
    }
    m_signals[name] = data;
    
    // Check if already in list
    bool exists = false;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        if (m_nodeList->item(i)->text() == name) {
            exists = true;
            if (m_nodeList->item(i)->checkState() == Qt::Checked) {
                updatePlot(false);
            }
            break;
        }
    }

    if (!exists) {
        m_nodeList->blockSignals(true);
        auto* item = new QListWidgetItem(name, m_nodeList);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        item->setCheckState(Qt::Unchecked);
        updateNodeItemStyle(item);
        m_nodeList->blockSignals(false);
    }
    refreshStepFilterOptions();
}

void WaveformViewer::appendPoint(const QString& name, double x, double y) {
    if (!std::isfinite(x) || !std::isfinite(y)) return;

    if (!m_signals.contains(name)) {
        // addSignal stores this first sample; falling through to the append
        // below would store it twice (zero-dx segment distorting the start).
        addSignal(name, {x}, {y});
    } else {
        auto& sig = m_signals[name];
        sig.time.append(x);
        sig.values.append(y);
    }

    auto& sig = m_signals[name];

    if (m_windowTime > 0) {
        const double cutoff = x - m_windowTime;
        auto it = std::lower_bound(sig.time.begin(), sig.time.end(), cutoff);
        const int removeCount = static_cast<int>(std::distance(sig.time.begin(), it));
        if (removeCount > 0) {
            sig.time.remove(0, removeCount);
            sig.values.remove(0, std::min(removeCount, static_cast<int>(sig.values.size())));
            if (!sig.phase.isEmpty()) {
                sig.phase.remove(0, std::min(removeCount, static_cast<int>(sig.phase.size())));
            }
        }
    }

    if (sig.time.size() > m_maxDataSize) {
        const int removeCount = static_cast<int>(sig.time.size() - m_maxDataSize);
        sig.time.remove(0, removeCount);
        sig.values.remove(0, std::min(removeCount, static_cast<int>(sig.values.size())));
        if (!sig.phase.isEmpty()) {
            sig.phase.remove(0, std::min(removeCount, static_cast<int>(sig.phase.size())));
        }
    }
    
    if (m_blockUpdates) return;

    ChartPane* pane = (sig.paneIndex >= 0 && sig.paneIndex < m_panes.size())
                      ? m_panes[sig.paneIndex] : getPaneForType(sig.type);
    if (!pane || !pane->chart) return;
    QLineSeries* lineSeries = nullptr;
    for (auto* series : pane->chart->series()) {
        if (series->name() == name) {
            lineSeries = qobject_cast<QLineSeries*>(series);
            break;
        }
    }

    if (lineSeries) {
        lineSeries->append(x, m_acMode ? toDb(y) : y);
        
        // Throttled auto-scale
        int& count = m_pointCounters[name];
        if ((++count % 50) == 0 && pane->axisX && pane->axisY) {
            if (x > pane->axisX->max()) pane->axisX->setMax(x * 1.1);
            if (y > pane->axisY->max()) pane->axisY->setMax(y > 0 ? y * 1.2 : y * 0.8);
            if (y < pane->axisY->min()) pane->axisY->setMin(y < 0 ? y * 1.2 : y * 0.8);
        }
    }
}

void WaveformViewer::appendPoints(const QString& name, const std::vector<double>& times, const std::vector<double>& values) {
    if (times.empty() || times.size() != values.size()) return;

    // Filter non-finite samples so NaN/Inf never poison chart ranges
    std::vector<double> cleanTimes;
    std::vector<double> cleanValues;
    bool allFinite = true;
    for (size_t i = 0; i < times.size(); ++i) {
        if (!std::isfinite(times[i]) || !std::isfinite(values[i])) {
            allFinite = false;
            break;
        }
    }
    const std::vector<double>* tSrc = &times;
    const std::vector<double>* vSrc = &values;
    if (!allFinite) {
        cleanTimes.reserve(times.size());
        cleanValues.reserve(values.size());
        for (size_t i = 0; i < times.size(); ++i) {
            if (std::isfinite(times[i]) && std::isfinite(values[i])) {
                cleanTimes.push_back(times[i]);
                cleanValues.push_back(values[i]);
            }
        }
        if (cleanTimes.empty()) return;
        tSrc = &cleanTimes;
        vSrc = &cleanValues;
    }

    if (!m_signals.contains(name)) {
        QVector<double> tVec; tVec.reserve(static_cast<int>(tSrc->size()));
        QVector<double> vVec; vVec.reserve(static_cast<int>(vSrc->size()));
        for (double t : *tSrc) tVec.append(t);
        for (double v : *vSrc) vVec.append(v);
        addSignal(name, tVec, vVec);
    } else {
        auto& sig = m_signals[name];
        // Efficient append
        const int oldSize = sig.time.size();
        sig.time.resize(oldSize + static_cast<int>(tSrc->size()));
        sig.values.resize(oldSize + static_cast<int>(vSrc->size()));
        std::copy(tSrc->begin(), tSrc->end(), sig.time.begin() + oldSize);
        std::copy(vSrc->begin(), vSrc->end(), sig.values.begin() + oldSize);

        if (m_windowTime > 0) {
            const double cutoff = tSrc->back() - m_windowTime;
            auto it = std::lower_bound(sig.time.begin(), sig.time.end(), cutoff);
            int removeCount = static_cast<int>(std::distance(sig.time.begin(), it));
            if (removeCount > 0) {
                sig.time.remove(0, removeCount);
                sig.values.remove(0, std::min(removeCount, static_cast<int>(sig.values.size())));
                if (!sig.phase.isEmpty()) {
                    sig.phase.remove(0, std::min(removeCount, static_cast<int>(sig.phase.size())));
                }
            }
        }

        if (sig.time.size() > m_maxDataSize) {
            const int removeCount = static_cast<int>(sig.time.size() - m_maxDataSize);
            sig.time.remove(0, removeCount);
            sig.values.remove(0, std::min(removeCount, static_cast<int>(sig.values.size())));
            if (!sig.phase.isEmpty()) {
                sig.phase.remove(0, std::min(removeCount, static_cast<int>(sig.phase.size())));
            }
        }
    }
    
    if (m_blockUpdates) return;

    // Find the correct pane (honoring custom paneIndex) and series
    const auto& sigMeta = m_signals[name];
    ChartPane* pane = nullptr;
    if (sigMeta.paneIndex >= 0 && sigMeta.paneIndex < m_panes.size()) {
        pane = m_panes[sigMeta.paneIndex];
    }
    if (!pane) {
        pane = getPaneForType(sigMeta.type);
    }
    if (!pane || !pane->chart) return;
    QLineSeries* lineSeries = nullptr;
    for (auto* s : pane->chart->series()) {
        if (s->name() == name) {
            lineSeries = qobject_cast<QLineSeries*>(s);
            break;
        }
    }

    if (lineSeries) {
        const int batchSize = static_cast<int>(tSrc->size());
        const int maxBucketsInChart = 5000;
        double minVisibleY = 0.0;
        double maxVisibleY = 0.0;
        bool haveVisibleY = false;
        
        if (batchSize > 200) {
            // Use min/max buckets instead of stride sampling; simple strides can alias
            // PWM or clocked signals into a fake flat trace.
            const QList<QPointF> decimatedPoints = buildMinMaxSeries(*tSrc, *vSrc, 400, m_acMode);
            for (const QPointF& point : decimatedPoints) {
                const double y = point.y();
                if (!std::isfinite(y)) continue;
                if (!haveVisibleY) {
                    minVisibleY = maxVisibleY = y;
                    haveVisibleY = true;
                } else {
                    minVisibleY = std::min(minVisibleY, y);
                    maxVisibleY = std::max(maxVisibleY, y);
                }
            }
            lineSeries->append(decimatedPoints);
        } else {
            // Batch into a single append() call to avoid O(N) QtCharts repaint signals per batch.
            QList<QPointF> batchPoints;
            batchPoints.reserve(batchSize);
            for (size_t i = 0; i < tSrc->size(); ++i) {
                const double y = m_acMode ? toDb((*vSrc)[i]) : (*vSrc)[i];
                if (!std::isfinite(y)) continue;
                batchPoints.append(QPointF((*tSrc)[i], y));
                if (!haveVisibleY) {
                    minVisibleY = maxVisibleY = y;
                    haveVisibleY = true;
                } else {
                    minVisibleY = std::min(minVisibleY, y);
                    maxVisibleY = std::max(maxVisibleY, y);
                }
            }
            if (!batchPoints.isEmpty()) lineSeries->append(batchPoints);
        }

        if (lineSeries->count() > maxBucketsInChart * 1.5) {
            QMetaObject::invokeMethod(this, "updatePlot", Qt::QueuedConnection, Q_ARG(bool, false));
        } else {
            const double tLast = tSrc->back();
            if (pane->axisX) {
                if (m_windowTime > 0.0 && tLast > m_windowTime) {
                    pane->axisX->setRange(tLast - m_windowTime, tLast * 1.02);
                } else if (tLast > pane->axisX->max()) {
                    pane->axisX->setMax(tLast * 1.05);
                }
            }
            if (haveVisibleY) {
                QValueAxis* targetAxisY = (pane->axisY2 && pane->axisY2->isVisible() &&
                                           lineSeries->attachedAxes().contains(pane->axisY2))
                                          ? pane->axisY2 : pane->axisY;
                if (targetAxisY) {
                    if (maxVisibleY > targetAxisY->max()) {
                        targetAxisY->setMax(maxVisibleY > 0.0 ? maxVisibleY * 1.2 : maxVisibleY * 0.8);
                    }
                    if (minVisibleY < targetAxisY->min()) {
                        targetAxisY->setMin(minVisibleY < 0.0 ? minVisibleY * 1.2 : minVisibleY * 0.8);
                    }
                    if (std::abs(targetAxisY->max() - targetAxisY->min()) < 1e-12) {
                        const double center = maxVisibleY;
                        targetAxisY->setRange(center - 0.5, center + 0.5);
                    }
                }
            }
        }
        return;
    }

    // Fallback: trigger updatePlot if not yet in chart or complex state
    int& count = m_pointCounters[name];
    count += times.size();
    if ((count % 2000) < times.size() || count < 100) { 
        QMetaObject::invokeMethod(this, "updatePlot", Qt::QueuedConnection, Q_ARG(bool, false));
    }
}

bool WaveformViewer::openExpressionDialogForSignal(const QString& name) {
    if (name.isEmpty() || !m_signals.contains(name)) return false;

    QStringList signalNames;
    for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
        signalNames << it.key();
    }

    const QColor existingColor = m_signals[name].customColor;
    WaveformExpressionDialog dlg(name, signalNames, existingColor, name, this);
    if (dlg.exec() != QDialog::Accepted) return false;

    onExpressionSubmitted(dlg.expression(), dlg.signalColor(), name);
    return true;
}

bool WaveformViewer::renameSignal(const QString& oldName, const QString& newName) {
    if (oldName.isEmpty() || newName.isEmpty() || oldName == newName) return false;
    if (!m_signals.contains(oldName) || m_signals.contains(newName)) return false;

    SignalData data = m_signals.take(oldName);
    data.name = newName;
    m_signals.insert(newName, data);

    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item && item->text() == oldName) {
            item->setText(newName);
            break;
        }
    }

    if (m_activeSeriesName == oldName) {
        m_activeSeriesName = newName;
    }
    if (m_activeCursorSeries == oldName) {
        m_activeCursorSeries = newName;
    }

    updatePlot(false);
    return true;
}

bool WaveformViewer::setSignalColor(const QString& name, const QColor& color) {
    if (name.isEmpty() || !m_signals.contains(name) || !color.isValid()) return false;
    m_signals[name].customColor = color;
    updatePlot(false);
    return true;
}

void WaveformViewer::setSignalChecked(const QString& name, bool checked) {
    const QString resolvedName = findSignalKeyByAlias(m_signals.keys(), name);
    const QString targetName = resolvedName.isEmpty() ? name : resolvedName;
    const Qt::CheckState targetState = checked ? Qt::Checked : Qt::Unchecked;
    // Same first-check auto-fit rule as the itemChanged path above.
    auto isFirstCheck = [&]() {
        if (!checked) return false;
        for (int i = 0; i < m_nodeList->count(); ++i) {
            const QListWidgetItem* other = m_nodeList->item(i);
            if (other->text().compare(targetName, Qt::CaseInsensitive) != 0
                && other->text().compare(name, Qt::CaseInsensitive) != 0
                && other->checkState() == Qt::Checked) return false;
        }
        return true;
    };
    const bool fit = isFirstCheck();
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item->text().compare(targetName, Qt::CaseInsensitive) == 0 ||
            item->text().compare(name, Qt::CaseInsensitive) == 0) {
            if (item->checkState() == targetState) {
                return;
            }
            m_nodeList->blockSignals(true);
            item->setCheckState(targetState);
            updateNodeItemStyle(item);
            m_nodeList->blockSignals(false);
            if (!m_blockUpdates) updatePlot(fit);
            return;
        }
    }

    m_nodeList->blockSignals(true);
    auto* item = new QListWidgetItem(targetName, m_nodeList);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    item->setCheckState(targetState);
    updateNodeItemStyle(item);
    m_nodeList->blockSignals(false);
    if (checked && !m_blockUpdates) updatePlot(fit);
}

void WaveformViewer::removeSignal(const QString& name) {
    const QString resolvedName = findSignalKeyByAlias(m_signals.keys(), name);
    const QString targetName = resolvedName.isEmpty() ? name : resolvedName;
    m_signals.remove(targetName);
    for (int i = 0; i < m_nodeList->count(); ++i) {
        if (m_nodeList->item(i)->text().compare(targetName, Qt::CaseInsensitive) == 0 ||
            m_nodeList->item(i)->text().compare(name, Qt::CaseInsensitive) == 0) {
            delete m_nodeList->takeItem(i);
            break;
        }
    }
    updatePlot(false);
}

void WaveformViewer::onMouseMoved(const QPointF &value) {
    if (m_signals.empty()) {
        m_coordLabel->setText("Ready");
        return;
    }

    m_lastMouseValue = value;
    m_hasLastMouseValue = true;

    if (m_acMode) {
        const double freqHz = std::pow(10.0, value.x());
        const QString coordStr = QString("Freq: %1 | Mag: %2")
                                     .arg(SiFormatter::format(freqHz, "Hz"))
                                     .arg(formatDb(value.y()));
        m_coordLabel->setText(coordStr);
        return;
    }

    QString coordStr = QString("X: %1").arg(SiFormatter::format(value.x() / m_timeMultiplier, "s"));
    
    // Check what types of signals are currently loaded
    bool hasV = false, hasI = false, hasP = false;
    for (const auto& sig : m_signals) {
        bool isChecked = false;
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (m_nodeList->item(i)->text() == sig.name && m_nodeList->item(i)->checkState() == Qt::Checked) {
                isChecked = true;
                break;
            }
        }
        if (!isChecked) continue;
        
        if (sig.type == SignalType::VOLTAGE) hasV = true;
        else if (sig.type == SignalType::CURRENT) hasI = true;
        else if (sig.type == SignalType::POWER) hasP = true;
    }
    
    auto unitForType = [](SignalType t) -> QString {
        switch (t) {
        case SignalType::VOLTAGE: return "V";
        case SignalType::CURRENT: return "A";
        case SignalType::POWER:   return "W";
        case SignalType::OTHER:
        default:                  return "";
        }
    };

    // Find nearest plotted trace in the hovered pane (supporting both left axisY and right axisY2)
    auto* hoveredView = qobject_cast<VioChartView*>(sender());
    ChartPane* hoveredPane = nullptr;
    QString nearestName;
    double nearestVal = value.y();
    double bestDist = std::numeric_limits<double>::max();
    double ySpan = 1.0;
    double y1Min = 0.0, y1Max = 1.0;
    bool hasDualY = false;
    double y2Min = 0.0, y2Max = 1.0, y2Span = 1.0, y2MouseVal = 0.0;

    if (hoveredView && hoveredView->chart()) {
        for (auto* p : m_panes) {
            if (p && p->view == hoveredView && p->axisY) {
                hoveredPane = p;
                y1Min = p->axisY->min();
                y1Max = p->axisY->max();
                ySpan = std::max(1e-9, y1Max - y1Min);
                if (p->axisY2 && p->axisY2->isVisible() && p->secondaryType != SignalType::OTHER) {
                    hasDualY = true;
                    y2Min = p->axisY2->min();
                    y2Max = p->axisY2->max();
                    y2Span = std::max(1e-9, y2Max - y2Min);
                    const double yFrac = (value.y() - y1Min) / ySpan;
                    y2MouseVal = y2Min + yFrac * y2Span;
                }
                break;
            }
        }
        for (auto* absSeries : hoveredView->chart()->series()) {
            auto* ls = qobject_cast<QLineSeries*>(absSeries);
            if (!ls || ls->count() < 2) continue;
            const auto pts = ls->points();
            auto it = std::lower_bound(pts.begin(), pts.end(), QPointF(value.x(), 0.0),
                                       [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
            double yAtX = 0.0;
            if (it == pts.begin()) {
                yAtX = pts.first().y();
            } else if (it == pts.end()) {
                yAtX = pts.last().y();
            } else {
                const QPointF& p1 = *it;
                const QPointF& p0 = *std::prev(it);
                const double dx = p1.x() - p0.x();
                const double t = (dx > 1e-18) ? (value.x() - p0.x()) / dx : 0.0;
                yAtX = p0.y() + t * (p1.y() - p0.y());
            }
            const bool onAxisY2 = hasDualY && hoveredPane && ls->attachedAxes().contains(hoveredPane->axisY2);
            const double dist = onAxisY2
                ? (std::abs(yAtX - y2MouseVal) / y2Span)
                : (std::abs(yAtX - value.y()) / ySpan);
            if (dist < bestDist) {
                bestDist = dist;
                nearestName = ls->name();
                nearestVal = yAtX;
            }
        }
    }

    const QString y1Unit = hoveredPane ? unitForType(hoveredPane->type) : QString();
    coordStr += QString(" | Y: %1").arg(SiFormatter::format(value.y(), y1Unit));
    if (hasDualY && hoveredPane) {
        coordStr += QString(" | Y2: %1").arg(SiFormatter::format(y2MouseVal, unitForType(hoveredPane->secondaryType)));
    }
    if (!nearestName.isEmpty() && bestDist < 0.14) {
        QString baseName, stepLabel;
        const QString unit = nearestName.startsWith("I(", Qt::CaseInsensitive) ? "A"
                           : (nearestName.startsWith("P(", Qt::CaseInsensitive) ? "W" : "V");
        if (parseSteppedSignalName(nearestName, baseName, stepLabel)) {
            coordStr += QString(" | Step [%1] %2 = %3")
                .arg(stepLabel, baseName, SiFormatter::format(nearestVal, unit));
        } else {
            coordStr += QString(" | %1 = %2")
                .arg(nearestName, SiFormatter::format(nearestVal, unit));
        }
    }

    m_coordLabel->setText(coordStr);
}

void WaveformViewer::toggleCursors() {
    const bool hasPlottedSeries = std::any_of(m_panes.begin(), m_panes.end(), [](const ChartPane* pane) {
        return pane && pane->chart && !pane->chart->series().isEmpty();
    });

    if (!m_cursorsEnabled && !hasPlottedSeries) {
        if (m_measureDialog) m_measureDialog->hide();
        return;
    }

    m_cursorsEnabled = !m_cursorsEnabled;
    for (auto* p : m_panes) p->view->setCursorsEnabled(m_cursorsEnabled);
    if (m_cursorsEnabled) {
        if (!m_measureDialog) m_measureDialog = new MeasurementDialog(this);
        m_measureDialog->setAcMode(m_acMode);
        m_measureDialog->show();

        if (!m_panes.isEmpty() && m_panes.first() && m_panes.first()->axisX) {
            // Keep cursors inside the current viewport so they are visible
            // when zoomed in; cursors already in view are left alone.
            const double xMin = m_panes.first()->axisX->min();
            const double xMax = m_panes.first()->axisX->max();
            const bool inView = (m_cursor1X > xMin && m_cursor1X < xMax)
                             && (m_cursor2X > xMin && m_cursor2X < xMax)
                             && (m_cursor1X != m_cursor2X);
            if (!inView && xMax > xMin) {
                m_cursor1X = xMin + (xMax - xMin) * 0.25;
                m_cursor2X = xMin + (xMax - xMin) * 0.75;
                for (auto* p : m_panes) {
                    if (p && p->view) p->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
                }
            }
        }
        updateCursors();
    } else {
        if (m_measureDialog) m_measureDialog->hide();
    }
}

void WaveformViewer::toggleCrosshair() {
    if (m_panes.isEmpty()) return;
    bool enabled = !m_panes.first()->view->isCrosshairEnabled();
    for (auto* p : m_panes) p->view->setCrosshairEnabled(enabled);
}

void WaveformViewer::updateCursors() {
    if (!m_cursorsEnabled || m_panes.isEmpty()) return;

    const bool hasPlottedSeries = std::any_of(m_panes.begin(), m_panes.end(), [](const ChartPane* pane) {
        return pane && pane->chart && !pane->chart->series().isEmpty();
    });

    if (!hasPlottedSeries) {
        if (m_measureDialog) m_measureDialog->hide();
        return;
    }

    if (auto* srcView = qobject_cast<VioChartView*>(sender())) {
        m_cursor1X = srcView->cursor1X();
        m_cursor2X = srcView->cursor2X();
    } else {
        m_cursor1X = m_panes.first()->view->cursor1X();
        m_cursor2X = m_panes.first()->view->cursor2X();
    }

    auto sampleSignalAt = [&](const QString& name, QLineSeries* fallbackSeries, double xAxis) -> double {
        const double x = m_acMode ? std::pow(10.0, xAxis) : xAxis;
        if (m_signals.contains(name)) {
            const auto& sig = m_signals[name];
            const int n = std::min(sig.time.size(), sig.values.size());
            if (n > 0) {
                auto valAt = [&](int idx) { return m_acMode ? toDb(sig.values[idx]) : sig.values[idx]; };
                if (n == 1 || x <= sig.time.first()) return valAt(0);
                if (x >= sig.time[n - 1]) return valAt(n - 1);
                auto it = std::lower_bound(sig.time.begin(), sig.time.begin() + n, x);
                const int i1 = static_cast<int>(std::distance(sig.time.begin(), it));
                const int i0 = std::max(0, i1 - 1);
                const double x0 = sig.time[i0], x1 = sig.time[i1];
                const double y0 = valAt(i0), y1 = valAt(i1);
                if (std::abs(x1 - x0) < 1e-18) return y0;
                return y0 + (x - x0) / (x1 - x0) * (y1 - y0);
            }
        }
        if (!fallbackSeries) return 0.0;
        const auto pts = fallbackSeries->points();
        if (pts.isEmpty()) return 0.0;
        if (x <= pts.first().x()) return pts.first().y();
        if (x >= pts.last().x()) return pts.last().y();
        for (int i = 0; i < pts.size() - 1; ++i) {
            if (x >= pts[i].x() && x <= pts[i + 1].x()) {
                const double denom = pts[i + 1].x() - pts[i].x();
                const double t = (denom > 1e-18) ? (x - pts[i].x()) / denom : 0.0;
                return pts[i].y() + t * (pts[i + 1].y() - pts[i].y());
            }
        }
        return pts.last().y();
    };

    auto unitForSignal = [&](const QString& name) -> QString {
        if (m_acMode) return "dB";
        if (name.startsWith("I(", Qt::CaseInsensitive)) return "A";
        if (name.startsWith("P(", Qt::CaseInsensitive)) return "W";
        return "V";
    };

    for (auto* p : m_panes) {
        QLineSeries* primarySeries = nullptr;
        for (auto* s : p->chart->series()) {
            if (s->name() == m_activeSeriesName) {
                primarySeries = qobject_cast<QLineSeries*>(s);
                break;
            }
        }
        if (!primarySeries && !p->chart->series().isEmpty()) {
            primarySeries = qobject_cast<QLineSeries*>(p->chart->series().first());
        }

        if (primarySeries) {
            const QString sName = primarySeries->name();
            const QString unit = unitForSignal(sName);
            const double v1 = sampleSignalAt(sName, primarySeries, m_cursor1X);
            const double v2 = sampleSignalAt(sName, primarySeries, m_cursor2X);
            p->view->setCursorPositions(m_cursor1X, v1, m_cursor2X, v2, primarySeries);

            // Compute exact trapezoidal gated stats over [xLo, xHi]
            const double xLo = std::min(m_cursor1X, m_cursor2X);
            const double xHi = std::max(m_cursor1X, m_cursor2X);
            const double dx = xHi - xLo;
            const double dv = v2 - v1;

            double minV = std::min(v1, v2);
            double maxV = std::max(v1, v2);
            double meanV = 0.5 * (v1 + v2);
            double rmsV = std::sqrt((v1 * v1 + v1 * v2 + v2 * v2) / 3.0);

            if (m_signals.contains(sName) && dx > 1e-18) {
                const auto& sig = m_signals[sName];
                const int n = std::min(sig.time.size(), sig.values.size());
                if (n >= 2) {
                    auto valAt = [&](int idx) { return m_acMode ? toDb(sig.values[idx]) : sig.values[idx]; };
                    double prevX = xLo;
                    double prevY = sampleSignalAt(sName, primarySeries, xLo);
                    minV = maxV = prevY;
                    double area = 0.0, areaSq = 0.0, totalDt = 0.0;

                    auto it = std::upper_bound(sig.time.begin(), sig.time.begin() + n, xLo);
                    int idx = static_cast<int>(std::distance(sig.time.begin(), it));
                    for (; idx < n && sig.time[idx] < xHi; ++idx) {
                        const double cx = sig.time[idx];
                        const double cy = valAt(idx);
                        const double dt = cx - prevX;
                        if (dt > 0.0) {
                            area += 0.5 * (prevY + cy) * dt;
                            areaSq += ((prevY * prevY + prevY * cy + cy * cy) / 3.0) * dt;
                            totalDt += dt;
                        }
                        minV = std::min(minV, cy);
                        maxV = std::max(maxV, cy);
                        prevX = cx;
                        prevY = cy;
                    }
                    const double endY = sampleSignalAt(sName, primarySeries, xHi);
                    const double lastDt = xHi - prevX;
                    if (lastDt > 0.0) {
                        area += 0.5 * (prevY + endY) * lastDt;
                        areaSq += ((prevY * prevY + prevY * endY + endY * endY) / 3.0) * lastDt;
                        totalDt += lastDt;
                    }
                    minV = std::min(minV, endY);
                    maxV = std::max(maxV, endY);
                    if (totalDt > 0.0) {
                        meanV = area / totalDt;
                        rmsV = std::sqrt(std::max(0.0, areaSq / totalDt));
                    }
                }
            }

            // Gated integral + pulse metrics (Duty Cycle, Freq, 10%-90% Rise/Fall)
            const double integralVal = meanV * dx;
            const QString intUnit = (unit == "W") ? "J" : (unit == "A" ? "C" : (unit.isEmpty() ? "s" : (unit + "·s")));
            bool hasDuty = false;
            double dutyPct = 0.0;
            bool hasRise = false, hasFall = false;
            double riseTime = 0.0, fallTime = 0.0;
            double gatedPulseFreq = 0.0;

            if (!m_acMode && m_signals.contains(sName) && dx > 1e-15 && (maxV - minV) > 1e-6) {
                const auto& sig = m_signals[sName];
                const int n = std::min(sig.time.size(), sig.values.size());
                const double midV = 0.5 * (minV + maxV);
                const double v10 = minV + 0.1 * (maxV - minV);
                const double v90 = minV + 0.9 * (maxV - minV);
                double highDt = 0.0, totalWinDt = 0.0;
                QVector<double> riseMidTimes;
                double t10Up = -1.0, t90Down = -1.0;

                auto it0 = std::lower_bound(sig.time.begin(), sig.time.begin() + n, xLo);
                int iStart = std::max(1, static_cast<int>(std::distance(sig.time.begin(), it0)));
                for (int idx = iStart; idx < n && sig.time[idx - 1] < xHi; ++idx) {
                    const double t0 = std::max(sig.time[idx - 1], xLo);
                    const double t1 = std::min(sig.time[idx], xHi);
                    const double segDt = t1 - t0;
                    if (segDt <= 0.0) continue;
                    const double y0 = sig.values[idx - 1];
                    const double y1 = sig.values[idx];
                    totalWinDt += segDt;
                    if (0.5 * (y0 + y1) >= midV) highDt += segDt;

                    // 50% rising crossings for period/frequency
                    if (y0 < midV && y1 >= midV && std::abs(y1 - y0) > 1e-18) {
                        const double tc = sig.time[idx - 1] + (midV - y0) / (y1 - y0) * (sig.time[idx] - sig.time[idx - 1]);
                        if (tc >= xLo && tc <= xHi) riseMidTimes.append(tc);
                    }
                    // 10% -> 90% rise time
                    if (!hasRise) {
                        if (y0 < v10 && y1 >= v10 && std::abs(y1 - y0) > 1e-18) {
                            t10Up = sig.time[idx - 1] + (v10 - y0) / (y1 - y0) * (sig.time[idx] - sig.time[idx - 1]);
                        }
                        if (t10Up >= 0.0 && y0 < v90 && y1 >= v90 && std::abs(y1 - y0) > 1e-18) {
                            const double t90 = sig.time[idx - 1] + (v90 - y0) / (y1 - y0) * (sig.time[idx] - sig.time[idx - 1]);
                            if (t90 > t10Up) { riseTime = t90 - t10Up; hasRise = true; }
                        }
                    }
                    // 90% -> 10% fall time
                    if (!hasFall) {
                        if (y0 > v90 && y1 <= v90 && std::abs(y1 - y0) > 1e-18) {
                            t90Down = sig.time[idx - 1] + (v90 - y0) / (y1 - y0) * (sig.time[idx] - sig.time[idx - 1]);
                        }
                        if (t90Down >= 0.0 && y0 > v10 && y1 <= v10 && std::abs(y1 - y0) > 1e-18) {
                            const double t10 = sig.time[idx - 1] + (v10 - y0) / (y1 - y0) * (sig.time[idx] - sig.time[idx - 1]);
                            if (t10 > t90Down) { fallTime = t10 - t90Down; hasFall = true; }
                        }
                    }
                }
                if (totalWinDt > 0.0) {
                    hasDuty = true;
                    dutyPct = 100.0 * highDt / totalWinDt;
                }
                if (riseMidTimes.size() >= 2) {
                    const double avgPeriod = (riseMidTimes.last() - riseMidTimes.first()) / (riseMidTimes.size() - 1);
                    if (avgPeriod > 1e-15) gatedPulseFreq = 1.0 / avgPeriod;
                }
            }

            const QString xUnit = m_acMode ? "Hz" : "s";
            const double x1Real = m_acMode ? std::pow(10.0, m_cursor1X) : m_cursor1X;
            const double x2Real = m_acMode ? std::pow(10.0, m_cursor2X) : m_cursor2X;
            const double dxReal = std::abs(x2Real - x1Real);
            const QString dxStr = SiFormatter::format(dxReal, xUnit);
            const QString freqStr = (!m_acMode && dxReal > 1e-15) ? SiFormatter::format(1.0 / dxReal, "Hz") : "---";
            QString hud;
            if (m_acMode) {
                const double decades = std::abs(m_cursor2X - m_cursor1X);
                hud = QString("%1  |  C1 %2 (%3)  |  C2 %4 (%5)  |  Δf %6 (%7 dec)  |  ΔMag %8")
                    .arg(sName,
                         SiFormatter::format(x1Real, "Hz"), formatDb(v1),
                         SiFormatter::format(x2Real, "Hz"), formatDb(v2),
                         dxStr, QString::number(decades, 'f', 2), formatDb(dv));
            } else {
                hud = QString("%1  |  ΔX %2  |  RMS %3  |  Mean %4  |  ∫ %5")
                    .arg(sName, dxStr,
                         SiFormatter::format(rmsV, unit),
                         SiFormatter::format(meanV, unit),
                         SiFormatter::format(integralVal, intUnit));
                if (hasDuty) hud += QString("  |  Duty %1%").arg(dutyPct, 0, 'f', 1);
                if (hasRise) hud += QString("  |  tr %1").arg(SiFormatter::format(riseTime, "s"));
            }
            p->view->setCursorHudText(hud);

            if (m_activeSeriesName.isEmpty() || sName == m_activeSeriesName) {
                if (m_statsLabel) {
                    QString st = QString("%1 [C1–C2]  RMS: %2  Mean: %3  ∫: %4  Vpp: %5")
                        .arg(sName,
                             SiFormatter::format(rmsV, unit),
                             SiFormatter::format(meanV, unit),
                             SiFormatter::format(integralVal, intUnit),
                             SiFormatter::format(maxV - minV, unit));
                    if (gatedPulseFreq > 0.0) st += QString("  f: %1").arg(SiFormatter::format(gatedPulseFreq, "Hz"));
                    if (hasDuty) st += QString("  Duty: %1%").arg(dutyPct, 0, 'f', 1);
                    if (hasRise || hasFall) {
                        st += QString("  tr/tf: %1/%2")
                            .arg(hasRise ? SiFormatter::format(riseTime, "s") : "--",
                                 hasFall ? SiFormatter::format(fallTime, "s") : "--");
                    }
                    m_statsLabel->setText(st);
                }
                if (m_measureDialog && m_measureDialog->isVisible()) {
                    const double dtSigned = x2Real - x1Real;
                    const QString slopeStr = (std::abs(dtSigned) > 1e-30)
                        ? SiFormatter::format(dv / dtSigned, unit + "/" + xUnit) : "---";
                    m_measureDialog->updateValues(sName,
                        SiFormatter::format(x1Real, xUnit), SiFormatter::format(v1, unit),
                        SiFormatter::format(x2Real, xUnit), SiFormatter::format(v2, unit),
                        SiFormatter::format(dtSigned, xUnit), SiFormatter::format(dv, unit),
                        freqStr, slopeStr
                    );
                }
            }
        } else {
            p->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
            p->view->setCursorHudText(QString());
        }
    }
    if (m_measDock && m_measDock->isVisible() && m_measRangeCombo && m_measRangeCombo->currentData().toInt() == 1) {
        refreshMeasurementsTable();
    }
}

void WaveformViewer::updatePlot(bool autoScale) {
    if (m_blockUpdates) return;
    
    for (auto* pane : m_panes) {
        if (!pane || !pane->chart) continue;
        pane->chart->removeAllSeries();
        if (pane->view) pane->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
    }
    
    if (m_signals.isEmpty()) return;

    struct PaneStats {
        double minY = 1e30, maxY = -1e30;
        QMap<SignalType, QPair<double, double>> typeMinMax;
        double minPhase = 1e30, maxPhase = -1e30;
        bool hasData = false;
        bool hasPhase = false;
    };
    QMap<ChartPane*, PaneStats> paneStats;
    QMap<ChartPane*, QSet<SignalType>> paneSignalTypes;
    double globalMinX = 1e30, globalMaxX = -1e30;
    bool hasAnyData = false;

    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item->checkState() == Qt::Checked) {
            QString name = item->text();
            // Resolve case-insensitively like every other lookup: the list
            // text can drift in case from the registered key (e.g. "v(out)"
            // vs "V(OUT)"), which would otherwise check fine but render
            // nothing.
            const QString key = findSignalKeyByAlias(m_signals.keys(), name);
            if (!key.isEmpty()) {
                QString baseName, stepLabel;
                const bool isStepped = parseSteppedSignalName(key, baseName, stepLabel);
                if (!m_selectedStepFilter.isEmpty() && isStepped && stepLabel != m_selectedStepFilter) {
                    continue;
                }
                auto& sig = m_signals[key];
                if (sig.time.isEmpty() || sig.values.isEmpty()) continue;
                
                ChartPane* pane = nullptr;
                if (sig.paneIndex >= 0) {
                    ensurePaneCount(sig.paneIndex + 1);
                    if (sig.paneIndex < m_panes.size()) {
                        pane = m_panes[sig.paneIndex];
                    }
                }
                if (!pane) {
                    pane = getPaneForType(sig.type);
                }
                if (!pane) continue;
                auto& stats = paneStats[pane];
                paneSignalTypes[pane].insert(sig.type);
                
                double sMinX = 1e30, sMaxX = -1e30;
                bool hasFiniteX = false;
                for (double t : sig.time) {
                    if (!std::isfinite(t)) continue;
                    if (!hasFiniteX) {
                        sMinX = sMaxX = t;
                        hasFiniteX = true;
                    } else {
                        sMinX = std::min(sMinX, t);
                        sMaxX = std::max(sMaxX, t);
                    }
                }
                if (!hasFiniteX) continue;
                if (m_acMode) {
                    sMinX = std::log10(std::max(sMinX, 1e-12));
                    sMaxX = std::log10(std::max(sMaxX, 1e-12));
                }
                globalMinX = std::min(globalMinX, sMinX);
                globalMaxX = std::max(globalMaxX, sMaxX);
                
                if (!stats.typeMinMax.contains(sig.type)) {
                    stats.typeMinMax.insert(sig.type, {1e30, -1e30});
                }
                auto& tRange = stats.typeMinMax[sig.type];
                for (double v : sig.values) {
                    if (!std::isfinite(v)) continue;
                    double tv = m_acMode ? toDb(v) : v;
                    if (!std::isfinite(tv)) continue;
                    stats.minY = std::min(stats.minY, tv);
                    stats.maxY = std::max(stats.maxY, tv);
                    tRange.first = std::min(tRange.first, tv);
                    tRange.second = std::max(tRange.second, tv);
                }
                if (m_acMode && !sig.phase.isEmpty() && sig.phase.size() == sig.time.size()) {
                    for (double ph : sig.phase) {
                        if (!std::isfinite(ph)) continue;
                        stats.minPhase = std::min(stats.minPhase, ph);
                        stats.maxPhase = std::max(stats.maxPhase, ph);
                    }
                    stats.hasPhase = true;
                }
                stats.hasData = true;
                hasAnyData = true;
            }
        }
    }

    if (!hasAnyData) {
        globalMinX = 0; globalMaxX = 1;
    }

    auto unitForType = [](SignalType t) -> QString {
        switch (t) {
        case SignalType::VOLTAGE: return "V";
        case SignalType::CURRENT: return "A";
        case SignalType::POWER:   return "W";
        case SignalType::OTHER:
        default:                  return "";
        }
    };

    const bool isDarkTheme = (ThemeManager::theme() && ThemeManager::theme()->type() != PCBTheme::Light);

    for (auto* pane : m_panes) {
        pane->secondaryType = SignalType::OTHER;
        if (paneSignalTypes.contains(pane)) {
            const QSet<SignalType>& types = paneSignalTypes[pane];
            if (types.size() == 1) {
                pane->type = *types.constBegin();
            } else if (!m_acMode && types.size() == 2 && !types.contains(SignalType::OTHER)) {
                // Dual-unit pane: assign primary unit (V > A > W) to Left Y-axis and secondary unit to Right Y-axis
                static const SignalType kOrder[] = {SignalType::VOLTAGE, SignalType::CURRENT, SignalType::POWER};
                QList<SignalType> ordered;
                for (SignalType t : kOrder) {
                    if (types.contains(t)) ordered.append(t);
                }
                if (ordered.size() == 2) {
                    pane->type = ordered[0];
                    pane->secondaryType = ordered[1];
                } else {
                    pane->type = SignalType::OTHER;
                }
            } else {
                pane->type = SignalType::OTHER;
            }
        }

        if (autoScale) {
            if (m_preserveXRangeOnce) {
                pane->axisX->setRange(m_preserveXMin, m_preserveXMax);
            } else {
                pane->axisX->setRange(globalMinX, globalMaxX);
            }
        }
        pane->axisX->setTitleVisible(false);
        pane->axisY->setTitleVisible(false);

        const bool useDualY = !m_acMode && pane->axisY2 && pane->secondaryType != SignalType::OTHER;
        if (autoScale && paneStats.contains(pane)) {
            auto& stats = paneStats[pane];
            double yMin = stats.minY;
            double yMax = stats.maxY;
            if (useDualY && stats.typeMinMax.contains(pane->type)) {
                yMin = stats.typeMinMax[pane->type].first;
                yMax = stats.typeMinMax[pane->type].second;
            }
            double pad = (yMax - yMin) * 0.1;
            if (pad == 0) pad = 0.5;
            pane->axisY->setRange(yMin - pad, yMax + pad);

            if (useDualY && stats.typeMinMax.contains(pane->secondaryType)) {
                const double y2Min = stats.typeMinMax[pane->secondaryType].first;
                const double y2Max = stats.typeMinMax[pane->secondaryType].second;
                double pad2 = (y2Max - y2Min) * 0.1;
                if (pad2 == 0) pad2 = 0.5;
                pane->axisY2->setRange(y2Min - pad2, y2Max + pad2);
            }
        }

        const QString yUnit = m_acMode ? "dB" : unitForType(pane->type);
        if (m_acMode) {
            updateLogFreqAxis(pane->axisX, pane->axisX->min(), pane->axisX->max());
        } else {
            updateCategoryAxis(pane->axisX, pane->axisX->min(), pane->axisX->max(), "s");
        }
        updateCategoryAxis(pane->axisY, pane->axisY->min(), pane->axisY->max(), yUnit);

        if (pane->axisY2) {
            pane->axisY2->setVisible(useDualY);
            if (useDualY) {
                QColor y2Col = isDarkTheme ? QColor("#34d399") : QColor("#059669");
                if (pane->secondaryType == SignalType::CURRENT) y2Col = isDarkTheme ? QColor("#fbbf24") : QColor("#b45309");
                else if (pane->secondaryType == SignalType::VOLTAGE) y2Col = isDarkTheme ? QColor("#38bdf8") : QColor("#0284c7");
                pane->axisY2->setLabelsBrush(QBrush(y2Col));
                updateCategoryAxis(pane->axisY2, pane->axisY2->min(), pane->axisY2->max(), unitForType(pane->secondaryType));
            }
        }

        if (pane->axisPhaseY) {
            const bool showPhase = m_acMode && paneStats.contains(pane) && paneStats[pane].hasPhase;
            pane->axisPhaseY->setVisible(showPhase);
            if (showPhase) {
                const auto& st = paneStats[pane];
                double pLo = std::floor(std::min(st.minPhase, -180.0) / 45.0) * 45.0;
                double pHi = std::ceil(std::max(st.maxPhase, 0.0) / 45.0) * 45.0;
                if (pHi - pLo < 90.0) { pLo -= 45.0; pHi += 45.0; }
                pane->axisPhaseY->setRange(pLo, pHi);
                updatePhaseAxis(pane->axisPhaseY, pLo, pHi);
            }
        }
        if (!m_acMode && pane->view) {
            pane->view->clearBodeOverlay();
        }
    }

    m_preserveXRangeOnce = false;

    updateLegend();

    // Build ordered list of unique .step labels for color-graded sweep families
    QStringList allStepLabels;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QString bName, sLbl;
        if (parseSteppedSignalName(m_nodeList->item(i)->text(), bName, sLbl) && !allStepLabels.contains(sLbl)) {
            allStepLabels.append(sLbl);
        }
    }

    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item->checkState() == Qt::Checked) {
            QString name = item->text();
            const QString key = findSignalKeyByAlias(m_signals.keys(), name);
            if (!key.isEmpty()) {
                QString baseName, stepLabel;
                const bool isStepped = parseSteppedSignalName(key, baseName, stepLabel);
                if (!m_selectedStepFilter.isEmpty() && isStepped && stepLabel != m_selectedStepFilter) {
                    continue;
                }
                const auto& data = m_signals[key];
                ChartPane* pane = nullptr;
                if (data.paneIndex >= 0 && data.paneIndex < m_panes.size()) {
                    pane = m_panes[data.paneIndex];
                } else {
                    pane = getPaneForType(data.type);
                }
                
                auto* series = new QLineSeries();
                series->setUseOpenGL(shouldUseOpenGL());
                series->setName(name);
                QColor traceColor = data.customColor.isValid() ? data.customColor : item->foreground().color();
                if (!data.customColor.isValid() && isStepped && allStepLabels.size() > 1) {
                    const int stepIdx = allStepLabels.indexOf(stepLabel);
                    traceColor = sweepStepColor(stableSignalColor(baseName), std::max(0, stepIdx), allStepLabels.size());
                    if (item->foreground().color() != traceColor) {
                        const bool prevBlocked = m_nodeList->blockSignals(true);
                        item->setForeground(traceColor);
                        m_nodeList->blockSignals(prevBlocked);
                    }
                }
                series->setPen(QPen(traceColor, data.lineWidth, data.penStyle));

                const double minX = pane->axisX->min();
                const double maxX = pane->axisX->max();
                const int viewportWidth = pane->view ? std::max(64, pane->view->viewport()->width()) : 1200;
                if (m_acMode) {
                    const int nPts = std::min(data.time.size(), data.values.size());
                    QVector<double> logTime(nPts);
                    for (int k = 0; k < nPts; ++k) {
                        logTime[k] = std::log10(std::max(data.time[k], 1e-12));
                    }
                    const QList<QPointF> visiblePoints = buildVisibleMinMaxSeries(
                        logTime, data.values, minX, maxX, visiblePointBudget(viewportWidth), true);
                    series->append(visiblePoints);

                    pane->chart->addSeries(series);
                    series->attachAxis(pane->axisX);
                    series->attachAxis(pane->axisY);

                    if (pane->axisPhaseY && !data.phase.isEmpty() && data.phase.size() == nPts) {
                        auto* phaseSeries = new QLineSeries();
                        phaseSeries->setUseOpenGL(shouldUseOpenGL());
                        phaseSeries->setName(name + " (Phase)");
                        QColor pCol = data.customColor.isValid() ? data.customColor : item->foreground().color();
                        pCol.setAlpha(195);
                        phaseSeries->setPen(QPen(pCol, std::max(1.2, data.lineWidth * 0.8), Qt::DashLine));
                        const QList<QPointF> phasePts = buildVisibleMinMaxSeries(
                            logTime, data.phase, minX, maxX, visiblePointBudget(viewportWidth), false);
                        phaseSeries->append(phasePts);
                        pane->chart->addSeries(phaseSeries);
                        phaseSeries->attachAxis(pane->axisX);
                        phaseSeries->attachAxis(pane->axisPhaseY);
                    }
                } else {
                    const QList<QPointF> visiblePoints = buildVisibleMinMaxSeries(
                        data.time, data.values, minX, maxX, visiblePointBudget(viewportWidth), false);
                    series->append(visiblePoints);

                    pane->chart->addSeries(series);
                    series->attachAxis(pane->axisX);
                    if (pane->axisY2 && pane->secondaryType != SignalType::OTHER && data.type == pane->secondaryType) {
                        series->attachAxis(pane->axisY2);
                    } else {
                        series->attachAxis(pane->axisY);
                    }
                }
            }
        }
    }

    if (m_acMode && !m_panes.isEmpty()) {
        QString targetKey = findSignalKeyByAlias(m_signals.keys(), m_activeSeriesName);
        if (targetKey.isEmpty()) {
            for (int i = 0; i < m_nodeList->count(); ++i) {
                if (m_nodeList->item(i)->checkState() == Qt::Checked) {
                    targetKey = findSignalKeyByAlias(m_signals.keys(), m_nodeList->item(i)->text());
                    if (!targetKey.isEmpty()) break;
                }
            }
        }
        if (!targetKey.isEmpty() && m_signals.contains(targetKey)) {
            const auto& sig = m_signals[targetKey];
            const BodeMetrics bm = computeBodeMetrics(sig.time, sig.values, sig.phase);
            QStringList hudParts;
            QVector<VioChartView::BodeMarker> markers;
            if (bm.hasF3dB) {
                hudParts << QString("f-3dB %1").arg(SiFormatter::format(bm.f3dB, "Hz"));
                markers.append({std::log10(std::max(bm.f3dB, 1e-12)), bm.gainAtF3dB,
                                QString("-3dB %1").arg(SiFormatter::format(bm.f3dB, "Hz")), QColor("#38bdf8")});
            }
            if (bm.hasUgb) {
                hudParts << QString("f0dB %1").arg(SiFormatter::format(bm.fUgb, "Hz"));
                QString lbl = bm.hasPhaseMargin
                    ? QString("PM %1°").arg(bm.phaseMarginDeg, 0, 'f', 1)
                    : QString("0dB %1").arg(SiFormatter::format(bm.fUgb, "Hz"));
                markers.append({std::log10(std::max(bm.fUgb, 1e-12)), 0.0, lbl,
                                (bm.hasPhaseMargin && bm.phaseMarginDeg < 30.0) ? QColor("#f43f5e") : QColor("#34d399")});
            }
            if (bm.hasPhaseMargin) {
                hudParts << QString("PM %1°").arg(bm.phaseMarginDeg, 0, 'f', 1);
            }
            if (bm.hasGainMargin) {
                hudParts << QString("GM %1 dB").arg(bm.gainMarginDb, 0, 'f', 1);
                markers.append({std::log10(std::max(bm.f180, 1e-12)), bm.gainAtF180,
                                QString("GM %1dB").arg(bm.gainMarginDb, 0, 'f', 1), QColor("#fbbf24")});
            }
            const QString hudStr = hudParts.join("  |  ");
            m_panes.first()->view->setBodeOverlay(hudStr, markers);
            if (!m_cursorsEnabled && m_statsLabel && !hudStr.isEmpty()) {
                m_statsLabel->setText(QString("%1  Bode: %2").arg(targetKey, hudStr));
            }
        }
    }

    if (m_measDock && m_measDock->isVisible()) {
        refreshMeasSelectors();
        refreshMeasurementsTable();
    }
}

void WaveformViewer::zoomIn() { for (auto* p : m_panes) p->chart->zoomIn(); }
void WaveformViewer::zoomOut() { for (auto* p : m_panes) p->chart->zoomOut(); }
void WaveformViewer::exportImage() {
    if (m_panes.isEmpty()) return;
    QPixmap pixmap = m_splitter->grab();
    QString fileName = QFileDialog::getSaveFileName(this, "Export Waveform", "", "Images (*.png *.jpg)");
    if (!fileName.isEmpty()) {
        pixmap.save(fileName);
    }
}

void WaveformViewer::resetZoom() {
    for (auto* p : m_panes) p->chart->zoomReset();
    scheduleVisibleRangeRefresh();
}

void WaveformViewer::pushZoomState() {
    if (m_panes.isEmpty()) return;
    ZoomState s;
    s.xMin = m_panes.first()->axisX->min();
    s.xMax = m_panes.first()->axisX->max();
    for (auto* p : m_panes) {
        s.yRanges.append({p->axisY->min(), p->axisY->max()});
        s.y2Ranges.append(p->axisY2 ? QPair<double,double>{p->axisY2->min(), p->axisY2->max()} : QPair<double,double>{0.0, 1.0});
    }

    if (!m_zoomUndo.isEmpty()) {
        const auto &top = m_zoomUndo.top();
        if (qFuzzyCompare(top.xMin, s.xMin) && qFuzzyCompare(top.xMax, s.xMax)
            && top.yRanges == s.yRanges && top.y2Ranges == s.y2Ranges)
            return;
    }
    m_zoomUndo.push(s);
    m_zoomRedo.clear();
}

void WaveformViewer::applyZoomState(const ZoomState &s) {
    if (m_panes.isEmpty()) return;
    
    m_blockUpdates = true;
    for (int i = 0; i < m_panes.size(); ++i) {
        m_panes[i]->axisX->setRange(s.xMin, s.xMax);
        if (i < s.yRanges.size()) {
            m_panes[i]->axisY->setRange(s.yRanges[i].first, s.yRanges[i].second);
        }
        if (m_panes[i]->axisY2 && i < s.y2Ranges.size()) {
            m_panes[i]->axisY2->setRange(s.y2Ranges[i].first, s.y2Ranges[i].second);
        }
    }
    m_blockUpdates = false;
    scheduleVisibleRangeRefresh();
}

void WaveformViewer::onZoomRectCompleted(const QRectF &valueRect) {
    VioChartView* view = qobject_cast<VioChartView*>(sender());
    ChartPane* sourcePane = nullptr;
    for (auto* p : m_panes) {
        if (p->view == view) {
            sourcePane = p;
            break;
        }
    }

    pushZoomState();
    if (m_panes.isEmpty()) return;
    
    m_blockUpdates = true;
    for (auto* p : m_panes) {
        p->axisX->setRange(valueRect.left(), valueRect.right());
    }
    
    if (sourcePane) {
        const double oldY1Min = sourcePane->axisY->min();
        const double oldY1Max = sourcePane->axisY->max();
        const double oldY1Span = oldY1Max - oldY1Min;
        if (sourcePane->axisY2 && sourcePane->axisY2->isVisible() && std::abs(oldY1Span) > 1e-18) {
            const double f0 = (valueRect.top() - oldY1Min) / oldY1Span;
            const double f1 = (valueRect.bottom() - oldY1Min) / oldY1Span;
            const double oldY2Min = sourcePane->axisY2->min();
            const double oldY2Span = sourcePane->axisY2->max() - oldY2Min;
            const double newY2Lo = oldY2Min + std::min(f0, f1) * oldY2Span;
            const double newY2Hi = oldY2Min + std::max(f0, f1) * oldY2Span;
            if (newY2Hi > newY2Lo) {
                sourcePane->axisY2->setRange(newY2Lo, newY2Hi);
            }
        }
        sourcePane->axisY->setRange(valueRect.top(), valueRect.bottom());
    }
    m_blockUpdates = false;
    scheduleVisibleRangeRefresh();
}

void WaveformViewer::undoZoom() {
    if (m_zoomUndo.isEmpty() || m_panes.isEmpty()) return;
    ZoomState current;
    current.xMin = m_panes.first()->axisX->min();
    current.xMax = m_panes.first()->axisX->max();
    for (auto* p : m_panes) {
        current.yRanges.append({p->axisY->min(), p->axisY->max()});
        current.y2Ranges.append(p->axisY2 ? QPair<double,double>{p->axisY2->min(), p->axisY2->max()} : QPair<double,double>{0.0, 1.0});
    }
    m_zoomRedo.push(current);
    applyZoomState(m_zoomUndo.pop());
}

void WaveformViewer::redoZoom() {
    if (m_zoomRedo.isEmpty() || m_panes.isEmpty()) return;
    ZoomState current;
    current.xMin = m_panes.first()->axisX->min();
    current.xMax = m_panes.first()->axisX->max();
    for (auto* p : m_panes) {
        current.yRanges.append({p->axisY->min(), p->axisY->max()});
        current.y2Ranges.append(p->axisY2 ? QPair<double,double>{p->axisY2->min(), p->axisY2->max()} : QPair<double,double>{0.0, 1.0});
    }
    m_zoomUndo.push(current);
    applyZoomState(m_zoomRedo.pop());
}

void WaveformViewer::zoomFit() {
    updatePlot(true);
}

void WaveformViewer::zoomFitYOnly() {
    for (int pIdx = 0; pIdx < m_panes.size(); ++pIdx) {
        auto* p = m_panes[pIdx];
        double minY = 1e30, maxY = -1e30;
        double minY2 = 1e30, maxY2 = -1e30;
        bool found = false, found2 = false;
        const bool dualY = !m_acMode && p->axisY2 && p->secondaryType != SignalType::OTHER;

        for (int i = 0; i < m_nodeList->count(); ++i) {
            QListWidgetItem* item = m_nodeList->item(i);
            if (item->checkState() == Qt::Checked) {
                const QString key = findSignalKeyByAlias(m_signals.keys(), item->text());
                if (key.isEmpty() || !m_signals.contains(key)) continue;
                const auto& data = m_signals[key];
                ChartPane* targetPane = (data.paneIndex >= 0 && data.paneIndex < m_panes.size())
                                            ? m_panes[data.paneIndex]
                                            : getPaneForType(data.type);
                if (targetPane != p) continue;
                const bool onY2 = dualY && data.type == p->secondaryType;
                for (double v : data.values) {
                    const double y = m_acMode ? toDb(v) : v;
                    if (onY2) {
                        minY2 = std::min(minY2, y);
                        maxY2 = std::max(maxY2, y);
                        found2 = true;
                    } else {
                        minY = std::min(minY, y);
                        maxY = std::max(maxY, y);
                        found = true;
                    }
                }
            }
        }
        if (found) {
            double dy = (std::abs(maxY - minY) < 1e-15) ? 1.0 : (maxY - minY) * 0.1;
            p->axisY->setRange(minY - dy, maxY + dy);
        }
        if (found2 && p->axisY2) {
            double dy2 = (std::abs(maxY2 - minY2) < 1e-15) ? 1.0 : (maxY2 - minY2) * 0.1;
            p->axisY2->setRange(minY2 - dy2, maxY2 + dy2);
        }
    }
}

void WaveformViewer::setAcMode(bool enabled) {
    if (m_acMode == enabled) return;
    m_acMode = enabled;
    if (m_measureDialog) {
        m_measureDialog->setAcMode(m_acMode);
    }
    updatePlot(true);
}

WaveformViewer::ChartPane* WaveformViewer::createPane(WaveformViewer::SignalType type) {
    auto* pane = new ChartPane();
    pane->type = type;
    pane->chart = new QChart();
    PCBTheme* theme = ThemeManager::theme();
    const bool isDark = !theme || theme->type() != PCBTheme::Light;
    pane->chart->setTheme(isDark ? QChart::ChartThemeDark : QChart::ChartThemeLight);
    pane->chart->setBackgroundBrush(QBrush(isDark ? QColor(20, 22, 27) : QColor("#ffffff")));
    pane->chart->setPlotAreaBackgroundBrush(QBrush(isDark ? QColor(12, 14, 18) : QColor("#f8fafc")));
    pane->chart->setPlotAreaBackgroundVisible(true);
    pane->chart->setMargins(QMargins(10, 6, 12, 4));
    pane->chart->layout()->setContentsMargins(0, 0, 0, 0);
    pane->chart->legend()->hide();

    pane->view = new VioChartView(pane->chart);
    pane->view->setContentsMargins(0, 0, 0, 0);
    pane->view->setRenderHint(QPainter::Antialiasing, shouldUseAntialiasing());
    pane->view->setRubberBand(QChartView::RectangleRubberBand);
    pane->view->setInteractive(true);
    pane->view->setCursorsEnabled(m_cursorsEnabled);

    QFont axisFont = font();
    axisFont.setPixelSize(10);
    const QColor labelCol = isDark ? QColor("#94a3b8") : QColor("#475569");
    const QColor gridCol = isDark ? QColor(63, 71, 86, 100) : QColor(203, 213, 225, 160);

    auto* catX = new QCategoryAxis();
    catX->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    pane->axisX = catX;
    pane->axisX->setLabelsFont(axisFont);
    pane->axisX->setLabelsBrush(QBrush(labelCol));
    pane->axisX->setTitleBrush(QBrush(labelCol));
    pane->axisX->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
    pane->axisX->setTitleVisible(false);

    auto* catY = new QCategoryAxis();
    catY->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    pane->axisY = catY;
    pane->axisY->setLabelsFont(axisFont);
    pane->axisY->setLabelsBrush(QBrush(labelCol));
    pane->axisY->setTitleBrush(QBrush(labelCol));
    pane->axisY->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
    pane->axisY->setTitleVisible(false);

    auto* catY2 = new QCategoryAxis();
    catY2->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    pane->axisY2 = catY2;
    pane->axisY2->setLabelsFont(axisFont);
    pane->axisY2->setLabelsBrush(QBrush(isDark ? QColor("#34d399") : QColor("#059669")));
    pane->axisY2->setGridLineVisible(false);
    pane->axisY2->setTitleVisible(false);
    pane->axisY2->setVisible(false);

    auto* catPhaseY = new QCategoryAxis();
    catPhaseY->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
    pane->axisPhaseY = catPhaseY;
    pane->axisPhaseY->setLabelsFont(axisFont);
    pane->axisPhaseY->setLabelsBrush(QBrush(isDark ? QColor("#a78bfa") : QColor("#6d28d9")));
    pane->axisPhaseY->setGridLineVisible(false);
    pane->axisPhaseY->setTitleVisible(false);
    pane->axisPhaseY->setVisible(false);

    pane->chart->addAxis(pane->axisX, Qt::AlignBottom);
    pane->chart->addAxis(pane->axisY, Qt::AlignLeft);
    pane->chart->addAxis(pane->axisY2, Qt::AlignRight);
    pane->chart->addAxis(pane->axisPhaseY, Qt::AlignRight);

    m_panes.append(pane);
    m_splitter->addWidget(pane->view);

    connect(pane->axisX, &QValueAxis::rangeChanged, this, [this, pane](qreal min, qreal max){
        if (m_acMode) {
            updateLogFreqAxis(pane->axisX, min, max);
        } else {
            updateCategoryAxis(pane->axisX, min, max, "s");
        }
        syncAxesX(pane->axisX);
    });

    connect(pane->axisY, &QValueAxis::rangeChanged, this, [this, pane](qreal min, qreal max){
        const QString unit = m_acMode ? "dB" :
            (pane->type == SignalType::VOLTAGE ? "V" :
             pane->type == SignalType::CURRENT ? "A" :
             pane->type == SignalType::POWER ? "W" : "");
        updateCategoryAxis(pane->axisY, min, max, unit);
    });

    connect(pane->axisY2, &QValueAxis::rangeChanged, this, [this, pane](qreal min, qreal max){
        const QString unit = (pane->secondaryType == SignalType::VOLTAGE ? "V" :
                              pane->secondaryType == SignalType::CURRENT ? "A" :
                              pane->secondaryType == SignalType::POWER ? "W" : "");
        updateCategoryAxis(pane->axisY2, min, max, unit);
    });
    
    connect(pane->view, &VioChartView::mouseMoved, this, &WaveformViewer::onMouseMoved);
    connect(pane->view, &VioChartView::cursorsMoved, this, &WaveformViewer::updateCursors);
    connect(pane->view, &VioChartView::contextMenuRequested, this, &WaveformViewer::onContextMenuRequested);
    connect(pane->view, &VioChartView::clicked, this, &WaveformViewer::onPaneClicked);
    connect(pane->view, &VioChartView::zoomRectCompleted, this, &WaveformViewer::onZoomRectCompleted);
    connect(pane->view, &VioChartView::signalDropped, this, [this, pane](const QString& droppedName) {
        const QString key = findSignalKeyByAlias(m_signals.keys(), droppedName);
        if (key.isEmpty()) return;
        const int targetIdx = m_panes.indexOf(pane);
        if (targetIdx < 0) return;
        m_signals[key].paneIndex = targetIdx;
        m_focusedPane = pane;
        for (int i = 0; i < m_nodeList->count(); ++i) {
            QListWidgetItem* it = m_nodeList->item(i);
            if (it && it->text().compare(key, Qt::CaseInsensitive) == 0) {
                if (it->checkState() != Qt::Checked) {
                    m_nodeList->blockSignals(true);
                    it->setCheckState(Qt::Checked);
                    updateNodeItemStyle(it);
                    m_nodeList->blockSignals(false);
                }
                break;
            }
        }
        updatePlot(true);
    });
    
    return pane;
}

void WaveformViewer::removePane(int index) {
    if (index < 0 || index >= m_panes.size() || m_panes.size() <= 1) return;
    
    auto* p = m_panes.takeAt(index);
    if (p == m_focusedPane) m_focusedPane = nullptr;

    for (auto it = m_signals.begin(); it != m_signals.end(); ++it) {
        if (it.value().paneIndex == index) {
            it.value().paneIndex = -1;
        } else if (it.value().paneIndex > index) {
            it.value().paneIndex -= 1;
        }
    }

    if (p->view) {
        p->view->disconnect(this);
        p->view->hide();
        p->view->deleteLater();
    }
    // Chart and Axes are children of the QChartView/QChart and will be deleted.
    delete p;
    updatePlot(true);
}

void WaveformViewer::syncAxesX(QValueAxis* source) {
    if (m_blockUpdates || !source) return;
    m_blockUpdates = true;
    double min = source->min();
    double max = source->max();
    for (auto* p : m_panes) {
        if (p->axisX != source) {
            p->axisX->setRange(min, max);
        }
    }
    m_blockUpdates = false;
    scheduleVisibleRangeRefresh();
}

void WaveformViewer::scheduleVisibleRangeRefresh() {
    if (m_blockUpdates || m_rebuildQueued) return;
    m_rebuildQueued = true;
    QMetaObject::invokeMethod(this, [this]() {
        m_rebuildQueued = false;
        if (!m_blockUpdates) {
            updatePlot(false);
        }
    }, Qt::QueuedConnection);
}

void WaveformViewer::onPaneClicked() {
    auto* view = qobject_cast<VioChartView*>(sender());
    if (!view) return;

    for (auto* pane : m_panes) {
        if (pane->view == view) {
            m_focusedPane = pane;
            // Use border highlight with zero padding/margin to save space
            pane->view->setStyleSheet("VioChartView { border: 2px solid #55aaff; background: transparent; padding: 0px; margin: 0px; }");
        } else {
            pane->view->setStyleSheet("VioChartView { border: none; background: transparent; padding: 0px; margin: 0px; }");
        }
    }
}

WaveformViewer::ChartPane* WaveformViewer::getPaneForType(WaveformViewer::SignalType type) {
    if (m_panes.size() == 1) {
        return m_panes.first();
    }
    for (auto* p : m_panes) {
        if (p->type == type) return p;
    }
    // If not found, create one
    return createPane(type);
}

void WaveformViewer::onNodeSelected() {
    auto items = m_nodeList->selectedItems();
    if (!items.isEmpty()) m_activeSeriesName = items.last()->text();
    updateZoomAnalysis();
}

void WaveformViewer::onNodeClicked(QListWidgetItem *item) {
    if (!item) return;
    if (QApplication::keyboardModifiers() & Qt::ControlModifier) {
        showAnalysisForSeries(item->text());
        return;
    }
    item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
}

void WaveformViewer::onContextMenuRequested(const QPoint &globalPos) {
    QMenu menu(this);

    QAction* fitAct = menu.addAction("Fit");
    QAction* fitYAct = menu.addAction("Fit Y Only");
    QAction* resetAct = menu.addAction("Reset Zoom");
    menu.addSeparator();

    QAction* cursorsAct = menu.addAction("Toggle Cursors");
    cursorsAct->setCheckable(true);
    cursorsAct->setChecked(m_cursorsEnabled);

    QAction* crosshairAct = menu.addAction("Toggle Crosshair");
    crosshairAct->setCheckable(true);
    crosshairAct->setChecked(!m_panes.isEmpty() && m_panes.first()->view->isCrosshairEnabled());

    menu.addSeparator();
    QAction* addPaneAct = menu.addAction("Add Plan");
    QAction* remPaneAct = menu.addAction("Remove Current Plan");
    if (m_panes.size() <= 1) remPaneAct->setEnabled(false);

    menu.addSeparator();

    QAction* copyAct = menu.addAction("Copy Value at Cursor");
    QString copyText;
    if (!buildValueAtCursor(copyText)) {
        copyAct->setEnabled(false);
    }

    QAction* importAct = menu.addAction("Import CSV...");
    QAction* exportAct = menu.addAction("Export CSV (Current Signals)");

    menu.addSeparator();
    QAction* exportImgAct = menu.addAction("Export Image...");

    ChartPane* targetPane = nullptr;
    for (auto* p : m_panes) {
        if (p->view->rect().contains(p->view->mapFromGlobal(globalPos))) {
            targetPane = p;
            break;
        }
    }

    QAction* chosen = menu.exec(globalPos);
    if (!chosen) return;

    if (chosen == fitAct) zoomFit();
    else if (chosen == fitYAct) { zoomFitYOnly(); }
    else if (chosen == resetAct) resetZoom();
    else if (chosen == cursorsAct) toggleCursors();
    else if (chosen == crosshairAct) toggleCrosshair();
    else if (chosen == addPaneAct) {
        createPane(SignalType::OTHER);
        updatePlot(true);
    } else if (chosen == remPaneAct && targetPane) {
        int idx = m_panes.indexOf(targetPane);
        if (idx >= 0) removePane(idx);
    } else if (chosen == copyAct) {
        QClipboard* cb = QApplication::clipboard();
        if (cb) cb->setText(copyText);
    } else if (chosen == importAct) {
        loadCsv(QString());
    } else if (chosen == exportAct) {
        exportSignalsCsv();
    } else if (chosen == exportImgAct) {
        exportImage();
    }
}

bool WaveformViewer::buildValueAtCursor(QString &outText) const {
    if (!m_hasLastMouseValue) return false;
    if (m_activeSeriesName.isEmpty()) return false;
    if (!m_signals.contains(m_activeSeriesName)) return false;

    const auto& data = m_signals[m_activeSeriesName];
    if (data.time.isEmpty() || data.values.isEmpty()) return false;

    // Find nearest time index to current mouse X
    const double targetX = m_lastMouseValue.x();
    int bestIdx = 0;
    double bestDist = std::abs(data.time[0] - targetX);
    for (int i = 1; i < data.time.size(); ++i) {
        const double d = std::abs(data.time[i] - targetX);
        if (d < bestDist) { bestDist = d; bestIdx = i; }
    }

    double y = data.values[bestIdx];
    if (m_acMode) {
        outText = QString("%1 @ %2 : %3")
                      .arg(m_activeSeriesName)
                      .arg(SiFormatter::format(data.time[bestIdx], "Hz"))
                      .arg(formatDb(y));
        return true;
    }

    QString unit;
    double scale = 1.0;
    switch (data.type) {
    case SignalType::VOLTAGE: unit = m_vUnit; scale = m_vMultiplier; break;
    case SignalType::CURRENT: unit = m_iUnit; scale = m_iMultiplier; break;
    case SignalType::POWER: unit = m_pUnit; scale = m_pMultiplier; break;
    case SignalType::OTHER: unit = ""; scale = 1.0; break;
    }

    outText = QString("%1 @ %2 : %3")
                  .arg(m_activeSeriesName)
                  .arg(SiFormatter::format(data.time[bestIdx] / m_timeMultiplier, "s"))
                  .arg(SiFormatter::format(y / scale, unit));
    return true;
}

void WaveformViewer::exportSignalsCsv() {
    QString path = QFileDialog::getSaveFileName(this, "Export Signals CSV", QString(), "CSV Files (*.csv)");
    if (path.isEmpty()) return;

    QStringList names;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item->checkState() == Qt::Checked) names << item->text();
    }
    if (names.isEmpty()) {
        for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
            names << it.key();
        }
    }
    if (names.isEmpty()) return;

    QList<CsvSignal> exportList;
    const QStringList availableKeys = m_signals.keys();
    for (const auto& n : names) {
        const QString key = findSignalKeyByAlias(availableKeys, n);
        if (key.isEmpty()) continue;
        auto it = m_signals.constFind(key);
        if (it == m_signals.constEnd()) continue;
        CsvSignal csvSig;
        csvSig.name = key;
        csvSig.time = it.value().time;
        csvSig.values = it.value().values;
        exportList.append(csvSig);
    }

    if (!WaveformCsvHelper::exportCsv(path, exportList)) {
        QMessageBox::warning(this, "Export CSV", "Failed to write CSV file.");
    }
}

void WaveformViewer::updateNodeItemStyle(QListWidgetItem* item) {
    if (!item) return;
    PCBTheme* theme = ThemeManager::theme();
    bool isDark = theme && theme->type() != PCBTheme::Light;

    if (item->checkState() == Qt::Checked) {
        item->setForeground(stableSignalColor(item->text()));
        item->setFont(QFont("Inter", 9, QFont::Bold));
    } else {
        item->setForeground(isDark ? QColor("#71717a") : QColor("#9ca3af"));
        item->setFont(QFont("Inter", 9, QFont::Normal));
    }
}

QColor WaveformViewer::stableSignalColor(const QString& name) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isDark = theme && theme->type() != PCBTheme::Light;
    // Keyed by name hash (not list row) so order changes can't recolor.
    static const QStringList darkPalette = { "#60a5fa", "#34d399", "#fbbf24", "#f87171", "#a78bfa", "#f472b6", "#2dd4bf", "#fb923c" };
    static const QStringList lightPalette = { "#1d4ed8", "#047857", "#b45309", "#b91c1c", "#6d28d9", "#be185d", "#0f766e", "#c2410c" };
    const QStringList& palette = isDark ? darkPalette : lightPalette;
    quint64 h = 1469598103934665603ull;
    for (const QChar c : name.toLower()) {
        h ^= static_cast<quint64>(c.unicode());
        h *= 1099511628211ull;
    }
    return QColor(palette.at(static_cast<int>(h % static_cast<quint64>(palette.size()))));
}

void WaveformViewer::updateLegend() {
    if (!m_legendLayout || !m_nodeList) return;
    
    m_xAxisTitleLabel->hide();

    // Clear everything except the title and the stretch
    while (m_legendLayout->count() > 2) {
        QLayoutItem* item = m_legendLayout->takeAt(1);
        if (QWidget* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    
    int insertIdx = 1;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* listItem = m_nodeList->item(i);
        if (listItem->checkState() == Qt::Checked) {
            QString name = listItem->text();
            QString bName, sLbl;
            if (!m_selectedStepFilter.isEmpty() && parseSteppedSignalName(name, bName, sLbl) && sLbl != m_selectedStepFilter) {
                continue;
            }
            QColor color = listItem->foreground().color();
            
            auto* tag = new QToolButton(m_legendContainer);
            tag->setText(name);
            tag->setCursor(Qt::PointingHandCursor);
            tag->setAutoRaise(true);
            tag->setStyleSheet(QString(
                "QToolButton {"
                "  color: %1;"
                "  font-weight: bold;"
                "  border: 1px solid %1;"
                "  padding: 1px 8px;"
                "  border-radius: 4px;"
                "  font-size: 10px;"
                "  background: rgba(%2, %3, %4, 15);"
                "}"
                "QToolButton:hover {"
                "  background: rgba(%2, %3, %4, 40);"
                "}"
            ).arg(color.name()).arg(color.red()).arg(color.green()).arg(color.blue()));

            connect(tag, &QToolButton::clicked, this, [this, name]() {
                if (QApplication::keyboardModifiers() & Qt::ControlModifier) {
                    showAnalysisForSeries(name);
                } else {
                    // Normal click focus in the list
                    for (int i = 0; i < m_nodeList->count(); ++i) {
                        if (m_nodeList->item(i)->text() == name) {
                            m_nodeList->setCurrentRow(i);
                            break;
                        }
                    }
                    setHighlightedSignal(name);
                    emitCrossProbeForSignal(name);
                }
            });

            m_legendLayout->insertWidget(insertIdx++, tag);
        }
    }
}

void WaveformViewer::updateZoomAnalysis() {
    if (m_cursorsEnabled || m_acMode) return; // Cursors / Bode HUD own m_statsLabel
    if (m_activeSeriesName.isEmpty() || !m_signals.contains(m_activeSeriesName)) return;
    const auto& data = m_signals[m_activeSeriesName];
    const int n = std::min(data.time.size(), data.values.size());
    if (n <= 0) return;

    double minX = data.time.first();
    double maxX = data.time[n - 1];
    currentXRange(minX, maxX);

    double minV = 1e300, maxV = -1e300;
    double area = 0.0, areaSq = 0.0, totalDt = 0.0;
    double sum = 0.0, sumSq = 0.0;
    int count = 0;
    int prevIdx = -1;
    for (int i = 0; i < n; ++i) {
        const double tx = data.time[i];
        if (tx < minX || tx > maxX) continue;
        const double vy = data.values[i];
        minV = std::min(minV, vy);
        maxV = std::max(maxV, vy);
        sum += vy;
        sumSq += vy * vy;
        ++count;
        if (prevIdx >= 0) {
            const double dt = tx - data.time[prevIdx];
            if (dt > 0.0) {
                const double y0 = data.values[prevIdx];
                area += 0.5 * (y0 + vy) * dt;
                areaSq += ((y0 * y0 + y0 * vy + vy * vy) / 3.0) * dt;
                totalDt += dt;
            }
        }
        prevIdx = i;
    }
    if (count == 0) return;
    const double meanV = (totalDt > 0.0) ? (area / totalDt) : (sum / count);
    const double rmsV = (totalDt > 0.0) ? std::sqrt(std::max(0.0, areaSq / totalDt)) : std::sqrt(sumSq / count);
    QString unit = "V";
    if (m_activeSeriesName.startsWith("I(", Qt::CaseInsensitive)) unit = "A";
    else if (m_activeSeriesName.startsWith("P(", Qt::CaseInsensitive)) unit = "W";
    else if (m_acMode) unit = "dB";

    m_statsLabel->setText(QString("%1  RMS: %2  Mean: %3  Vpp: %4  [%5 .. %6]")
        .arg(m_activeSeriesName,
             SiFormatter::format(rmsV, unit),
             SiFormatter::format(meanV, unit),
             SiFormatter::format(maxV - minV, unit),
             SiFormatter::format(minV, unit),
             SiFormatter::format(maxV, unit)));
}

void WaveformViewer::onSubtractRequested() {
    QString nameA, nameB;
    const auto selected = m_nodeList ? m_nodeList->selectedItems() : QList<QListWidgetItem*>();
    if (selected.size() >= 2) {
        nameA = selected[0]->text();
        nameB = selected[1]->text();
    } else if (m_nodeList) {
        // Fallback: first two checked signals (works even when m_nodeList is hidden in full-panel mode)
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (auto* it = m_nodeList->item(i); it && it->checkState() == Qt::Checked) {
                if (nameA.isEmpty()) nameA = it->text();
                else if (nameB.isEmpty()) { nameB = it->text(); break; }
            }
        }
    }
    if (nameA.isEmpty() || nameB.isEmpty() || !m_signals.contains(nameA) || !m_signals.contains(nameB)) {
        if (m_coordLabel) m_coordLabel->setText("Select or check 2 traces to compute Diff (A - B)");
        return;
    }

    const auto& sigA = m_signals[nameA];
    const auto& sigB = m_signals[nameB];
    const int nA = std::min(sigA.time.size(), sigA.values.size());
    const int nB = std::min(sigB.time.size(), sigB.values.size());
    if (nA == 0 || nB == 0) return;

    QVector<double> diffVals;
    diffVals.reserve(nA);
    for (int i = 0; i < nA; ++i) {
        const double t = sigA.time[i];
        double yB = sigB.values[0];
        if (t >= sigB.time[nB - 1]) {
            yB = sigB.values[nB - 1];
        } else if (t > sigB.time[0]) {
            auto it = std::lower_bound(sigB.time.begin(), sigB.time.begin() + nB, t);
            const int i1 = static_cast<int>(std::distance(sigB.time.begin(), it));
            const int i0 = std::max(0, i1 - 1);
            const double dt = sigB.time[i1] - sigB.time[i0];
            const double frac = (dt > 1e-18) ? (t - sigB.time[i0]) / dt : 0.0;
            yB = sigB.values[i0] + frac * (sigB.values[i1] - sigB.values[i0]);
        }
        diffVals.append(sigA.values[i] - yB);
    }

    const QString diffName = nameA + " - " + nameB;
    addSignal(diffName, sigA.time.mid(0, nA), diffVals);
    setSignalChecked(diffName, true);
    setCurrentSignal(diffName);
    updatePlot(true);
}

namespace {

class FftSpectrumView : public QChartView {
public:
    struct Marker {
        double x = 0.0;      // Hz (linear) or log10(Hz) (log mode)
        double yDb = -120.0;
        QString label;
        QColor color;
        bool isFundamental = false;
    };

    explicit FftSpectrumView(QChart* chart, QWidget* parent = nullptr)
        : QChartView(chart, parent) {
        setRenderHint(QPainter::Antialiasing, true);
    }

    void setHarmonicOverlay(const QVector<Marker>& markers, const QString& hudText) {
        m_markers = markers;
        m_hudText = hudText;
        viewport()->update();
    }

protected:
    void drawForeground(QPainter* painter, const QRectF& rect) override {
        QChartView::drawForeground(painter, rect);
        if (!chart() || chart()->series().isEmpty()) return;
        const QRectF pa = chart()->plotArea();
        if (!pa.isValid()) return;

        painter->save();
        painter->setClipRect(pa);
        QFont tagFont("Monospace");
        tagFont.setPixelSize(10);
        tagFont.setBold(true);
        painter->setFont(tagFont);
        const QFontMetrics fm(tagFont);

        QAbstractSeries* refSeries = chart()->series().first();
        QVector<QRectF> placedLabels;
        for (const auto& m : m_markers) {
            const QPointF pt = chart()->mapToPosition(QPointF(m.x, m.yDb), refSeries);
            if (pt.x() < pa.left() + 2.0 || pt.x() > pa.right() - 2.0) continue;
            const qreal py = std::clamp(pt.y(), pa.top() + 6.0, pa.bottom() - 2.0);

            // Subtle vertical harmonic drop-line
            QColor stemCol = m.color;
            stemCol.setAlpha(m.isFundamental ? 150 : 95);
            painter->setPen(QPen(stemCol, m.isFundamental ? 1.5 : 1.0, Qt::DashLine));
            painter->drawLine(QPointF(pt.x(), py), QPointF(pt.x(), pa.bottom()));

            // Glowing peak dot
            painter->setPen(QPen(QColor("#090b0f"), 1.2));
            painter->setBrush(m.color);
            const qreal r = m.isFundamental ? 4.5 : 3.5;
            painter->drawEllipse(QPointF(pt.x(), py), r, r);

            // Non-overlapping callout badge above peak
            const qreal tw = fm.horizontalAdvance(m.label) + 10.0;
            const qreal th = 16.0;
            qreal lx = std::clamp(pt.x() - tw * 0.5, pa.left() + 4.0, pa.right() - tw - 4.0);
            qreal ly = std::max(pa.top() + 4.0, py - th - 6.0);
            QRectF badge(lx, ly, tw, th);
            for (const QRectF& prev : placedLabels) {
                if (badge.intersects(prev.adjusted(-2, -2, 2, 2))) {
                    badge.moveTop(std::max(pa.top() + 4.0, prev.top() - th - 3.0));
                }
            }
            placedLabels.append(badge);

            painter->setPen(QPen(m.color, 1.0));
            painter->setBrush(QColor(12, 16, 23, 225));
            painter->drawRoundedRect(badge, 3.0, 3.0);
            painter->setPen(m.color);
            painter->drawText(badge, Qt::AlignCenter, m.label);
        }

        // Top-right glassmorphic summary HUD pill
        if (!m_hudText.isEmpty()) {
            const qreal hw = std::min(pa.width() - 16.0, fm.horizontalAdvance(m_hudText) + 20.0);
            const qreal hh = 22.0;
            const QRectF hudRect(pa.right() - hw - 8.0, pa.top() + 8.0, hw, hh);
            painter->setPen(QPen(QColor(52, 211, 153, 140), 1.0));
            painter->setBrush(QColor(12, 16, 23, 232));
            painter->drawRoundedRect(hudRect, 5.0, 5.0);
            painter->setPen(QColor("#e2e8f0"));
            painter->drawText(hudRect.adjusted(8, 0, -8, 0), Qt::AlignCenter,
                              fm.elidedText(m_hudText, Qt::ElideRight, static_cast<int>(hw - 16)));
        }
        painter->restore();
    }

private:
    QVector<Marker> m_markers;
    QString m_hudText;
};

} // namespace

void WaveformViewer::onFftRequested() {
    QString targetName = m_activeSeriesName;
    if ((targetName.isEmpty() || !m_signals.contains(targetName)) && m_nodeList) {
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (auto* it = m_nodeList->item(i); it && it->checkState() == Qt::Checked && m_signals.contains(it->text())) {
                targetName = it->text();
                break;
            }
        }
    }
    if (targetName.isEmpty() || !m_signals.contains(targetName)) return;

    const auto& sig = m_signals[targetName];
    const QVector<double> fullTime = sig.time;
    const QVector<double> fullVals = sig.values;
    if (fullTime.size() < 4 || fullVals.size() < 4) return;

    const QString sigUnit = targetName.startsWith("I(", Qt::CaseInsensitive) ? "A"
                          : (targetName.startsWith("P(", Qt::CaseInsensitive) ? "W" : "V");
    const QString dbUnit = "dB" + sigUnit;
    const bool hasCursorGate = m_cursorsEnabled && std::abs(m_cursor2X - m_cursor1X) > 1e-15;
    const double gateLo = std::min(m_cursor1X, m_cursor2X);
    const double gateHi = std::max(m_cursor1X, m_cursor2X);

    auto* dlg = new QDialog(this);
    dlg->setObjectName("fftSpectrumDialog");
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle("Harmonic FFT & THD Analyzer — " + targetName);
    PCBTheme* theme = ThemeManager::theme();
    const bool isDark = !theme || theme->type() != PCBTheme::Light;
    const QString bgPanel = isDark ? "#14161b" : "#ffffff";
    const QString bgCard = isDark ? "#1b1f27" : "#f1f5f9";
    const QString borderCol = isDark ? "#2d3340" : "#cbd5e1";
    const QString textMain = isDark ? "#f1f5f9" : "#0f172a";
    const QString textMuted = isDark ? "#94a3b8" : "#475569";

    dlg->setStyleSheet(QString(
        "QDialog { background: %1; color: %2; }"
        "QLabel { color: %2; background: transparent; }"
        "QComboBox { background: %3; color: %2; border: 1px solid %4; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
        "QTableWidget { background: %1; color: %2; gridline-color: %4; border: 1px solid %4; font-family: monospace; font-size: 11px; }"
        "QHeaderView::section { background: %3; color: %5; border: none; border-bottom: 1px solid %4; padding: 4px 6px; font-weight: 700; font-size: 10px; }"
    ).arg(bgPanel, textMain, bgCard, borderCol, textMuted));

    auto* rootLayout = new QVBoxLayout(dlg);
    rootLayout->setContentsMargins(10, 10, 10, 10);
    rootLayout->setSpacing(8);

    // Top control bar
    auto* ctrlRow = new QHBoxLayout();
    ctrlRow->setSpacing(8);
    auto* titleLbl = new QLabel(QString("<b>%1</b>").arg(targetName), dlg);
    titleLbl->setStyleSheet(QString("font-size: 12px; color: %1;").arg(stableSignalColor(targetName).name()));
    ctrlRow->addWidget(titleLbl);
    ctrlRow->addStretch();

    ctrlRow->addWidget(new QLabel("Window:", dlg));
    auto* winCombo = new QComboBox(dlg);
    winCombo->addItem("Blackman-Harris", static_cast<int>(viospice::FftWindow::BlackmanHarris));
    winCombo->addItem("Hann", static_cast<int>(viospice::FftWindow::Hann));
    winCombo->addItem("Rectangular", static_cast<int>(viospice::FftWindow::Rectangular));
    ctrlRow->addWidget(winCombo);

    ctrlRow->addWidget(new QLabel("Span:", dlg));
    auto* spanCombo = new QComboBox(dlg);
    spanCombo->addItem("Harmonics (12×f1)", 0);
    spanCombo->addItem("Log Frequency", 1);
    spanCombo->addItem("Full Nyquist", 2);
    ctrlRow->addWidget(spanCombo);

    auto* rangeCombo = new QComboBox(dlg);
    rangeCombo->addItem("Full Trace", 0);
    if (hasCursorGate) {
        rangeCombo->addItem("Cursors [C1–C2]", 1);
        rangeCombo->setCurrentIndex(1);
    }
    ctrlRow->addWidget(rangeCombo);
    rootLayout->addLayout(ctrlRow);

    // KPI metric cards row
    auto* kpiRow = new QHBoxLayout();
    kpiRow->setSpacing(8);
    auto makeKpiCard = [&](const QString& caption, QLabel*& valOut) {
        auto* card = new QFrame(dlg);
        card->setStyleSheet(QString("QFrame { background: %1; border: 1px solid %2; border-radius: 5px; }").arg(bgCard, borderCol));
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(10, 5, 10, 5);
        cl->setSpacing(1);
        auto* cap = new QLabel(caption, card);
        cap->setStyleSheet(QString("font-size: 9px; font-weight: 700; color: %1; border: none;").arg(textMuted));
        valOut = new QLabel("---", card);
        valOut->setStyleSheet(QString("font-family: monospace; font-size: 12px; font-weight: 700; color: %1; border: none;").arg(textMain));
        cl->addWidget(cap);
        cl->addWidget(valOut);
        kpiRow->addWidget(card, 1);
    };
    QLabel *kpiFund = nullptr, *kpiThd = nullptr, *kpiSfdr = nullptr, *kpiDc = nullptr;
    makeKpiCard("FUNDAMENTAL (H1)", kpiFund);
    makeKpiCard("TOTAL HARMONIC DISTORTION (THD)", kpiThd);
    makeKpiCard("SFDR", kpiSfdr);
    makeKpiCard("DC OFFSET / FFT", kpiDc);
    rootLayout->addLayout(kpiRow);

    // Spectrum chart
    auto* chart = new QChart();
    chart->setTheme(isDark ? QChart::ChartThemeDark : QChart::ChartThemeLight);
    chart->setBackgroundBrush(QBrush(QColor(bgPanel)));
    chart->setPlotAreaBackgroundBrush(QBrush(isDark ? QColor("#0c0e12") : QColor("#f8fafc")));
    chart->setPlotAreaBackgroundVisible(true);
    chart->setMargins(QMargins(4, 4, 8, 4));
    chart->legend()->hide();

    auto* spectrumView = new FftSpectrumView(chart, dlg);
    spectrumView->setMinimumHeight(310);
    rootLayout->addWidget(spectrumView, 3);

    // Compact dominant harmonics table
    auto* harmTable = new QTableWidget(0, 6, dlg);
    harmTable->setHorizontalHeaderLabels({"Harmonic", "Frequency", "Peak Amp", "Level (" + dbUnit + ")", "Rel. (dBc)", "Phase"});
    harmTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    harmTable->verticalHeader()->setVisible(false);
    harmTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    harmTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    harmTable->setFixedHeight(168);
    rootLayout->addWidget(harmTable, 1);

    const QColor traceCol = stableSignalColor(targetName);
    const QColor axisText = isDark ? QColor("#cbd5e1") : QColor("#334155");
    const QColor gridCol = isDark ? QColor("#1f2430") : QColor("#e2e8f0");

    auto rebuildSpectrum = [=]() {
        // Slice time/values if [C1-C2] cursor gate is selected
        std::vector<double> tVec, vVec;
        const int nAll = std::min(fullTime.size(), fullVals.size());
        const bool useGate = (rangeCombo->currentData().toInt() == 1) && hasCursorGate;
        tVec.reserve(static_cast<size_t>(nAll));
        vVec.reserve(static_cast<size_t>(nAll));
        for (int i = 0; i < nAll; ++i) {
            if (useGate && (fullTime[i] < gateLo || fullTime[i] > gateHi)) continue;
            tVec.push_back(fullTime[i]);
            vVec.push_back(fullVals[i]);
        }
        if (tVec.size() < 4) {
            tVec.assign(fullTime.begin(), fullTime.begin() + nAll);
            vVec.assign(fullVals.begin(), fullVals.begin() + nAll);
        }

        const auto winType = static_cast<viospice::FftWindow>(winCombo->currentData().toInt());
        const int spanMode = spanCombo->currentData().toInt();
        const bool logFreq = (spanMode == 1);

        const auto res = viospice::FftAnalyzer::compute(tVec, vVec, winType, 12);
        const auto& ha = res.analysis;

        // Clear old series & axes
        chart->removeAllSeries();
        for (QAbstractAxis* oldAx : chart->axes()) {
            chart->removeAxis(oldAx);
            delete oldAx;
        }

        if (res.frequencies.size() < 2) return;

        const double nyquist = res.frequencies.back();
        double xMin = 0.0, xMax = nyquist;
        if (spanMode == 0 && ha.valid && ha.fundamentalFreqHz > 0.0) {
            xMax = std::min(nyquist, ha.fundamentalFreqHz * 12.5);
        } else if (logFreq) {
            const double fStart = std::max(res.frequencies[1], ha.valid ? ha.fundamentalFreqHz * 0.2 : res.frequencies[1]);
            xMin = std::log10(std::max(fStart, 1e-3));
            xMax = std::log10(std::max(nyquist, fStart * 10.0));
        }

        double yMax = ha.valid ? (ha.fundamentalDb + 12.0) : 10.0;
        double yMin = ha.valid ? std::max(-140.0, ha.fundamentalDb - 105.0) : -120.0;

        auto* series = new QLineSeries();
        series->setPen(QPen(traceCol, 1.5));
        const size_t nBins = res.frequencies.size();
        for (size_t i = 1; i < nBins; ++i) {
            const double f = res.frequencies[i];
            if (f <= 0.0) continue;
            const double xv = logFreq ? std::log10(f) : f;
            if (xv < xMin || xv > xMax) continue;
            const double yv = std::clamp(res.magnitudes[i], yMin, yMax);
            series->append(xv, yv);
        }
        chart->addSeries(series);

        auto* ax = new QCategoryAxis();
        ax->setLabelsColor(axisText);
        ax->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
        ax->setRange(xMin, xMax);
        chart->addAxis(ax, Qt::AlignBottom);
        series->attachAxis(ax);
        if (logFreq) {
            updateLogFreqAxis(ax, xMin, xMax);
        } else {
            updateCategoryAxis(ax, xMin, xMax, "Hz");
        }

        auto* ay = new QCategoryAxis();
        ay->setLabelsColor(axisText);
        ay->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
        ay->setRange(yMin, yMax);
        chart->addAxis(ay, Qt::AlignLeft);
        series->attachAxis(ay);
        updateCategoryAxis(ay, yMin, yMax, "dB");

        // Update KPI cards, harmonic overlay markers & table
        QVector<FftSpectrumView::Marker> markers;
        harmTable->setRowCount(0);
        if (ha.valid) {
            kpiFund->setText(QString("%1  (%2)")
                .arg(SiFormatter::format(ha.fundamentalFreqHz, "Hz"),
                     SiFormatter::format(ha.fundamentalMag, sigUnit + "pk")));
            kpiFund->setStyleSheet("font-family: monospace; font-size: 12px; font-weight: 700; color: #34d399; border: none;");

            const QString thdColor = (ha.thdPercent > 8.0) ? "#f43f5e"
                                   : ((ha.thdPercent > 3.0) ? "#fbbf24" : "#34d399");
            kpiThd->setText(QString("%1%  (%2 dB)")
                .arg(ha.thdPercent, 0, 'f', 2)
                .arg(ha.thdDb, 0, 'f', 1));
            kpiThd->setStyleSheet(QString("font-family: monospace; font-size: 12px; font-weight: 700; color: %1; border: none;").arg(thdColor));

            kpiSfdr->setText(QString("%1 dB").arg(ha.sfdrDb, 0, 'f', 1));
            kpiDc->setText(QString("%1  |  %2 pts")
                .arg(SiFormatter::format(ha.dcComponent, sigUnit))
                .arg(ha.fftSize));

            // Populate markers (H1 + dominant harmonics above -70 dBc)
            int shownMarkers = 0;
            for (const auto& pk : ha.harmonics) {
                const bool isFund = (pk.order == 1);
                if (isFund || (pk.relDb >= -65.0 && shownMarkers < 7)) {
                    const double mx = logFreq ? std::log10(std::max(pk.freqHz, 1e-3)) : pk.freqHz;
                    if (mx >= xMin && mx <= xMax) {
                        QColor mc = isFund ? QColor("#34d399")
                                           : (pk.relDb > -25.0 ? QColor("#f43f5e") : QColor("#fbbf24"));
                        QString lbl = isFund
                            ? QString("H1 %1").arg(SiFormatter::format(pk.freqHz, "Hz"))
                            : QString("H%1 %2dBc").arg(pk.order).arg(pk.relDb, 0, 'f', 1);
                        markers.append({mx, std::clamp(pk.magDb, yMin, yMax), lbl, mc, isFund});
                        if (!isFund) ++shownMarkers;
                    }
                }

                const int row = harmTable->rowCount();
                harmTable->insertRow(row);
                auto setCell = [&](int col, const QString& txt, const QColor& fg = QColor()) {
                    auto* it = new QTableWidgetItem(txt);
                    it->setTextAlignment(col == 0 ? (Qt::AlignLeft | Qt::AlignVCenter) : (Qt::AlignRight | Qt::AlignVCenter));
                    if (fg.isValid()) it->setForeground(fg);
                    harmTable->setItem(row, col, it);
                };
                setCell(0, isFund ? "H1 (Fund)" : QString("H%1").arg(pk.order),
                        isFund ? QColor("#34d399") : QColor());
                setCell(1, SiFormatter::format(pk.freqHz, "Hz"));
                setCell(2, SiFormatter::format(pk.magLinear, sigUnit + "pk"));
                setCell(3, QString::number(pk.magDb, 'f', 2));
                setCell(4, isFund ? "0.00" : QString::number(pk.relDb, 'f', 2),
                        (!isFund && pk.relDb > -25.0) ? QColor("#fbbf24") : QColor());
                setCell(5, QString("%1°").arg(pk.phaseDeg, 0, 'f', 1));
            }

            const QString hud = QString("f1 %1  |  THD %2% (%3 dB)  |  SFDR %4 dB")
                .arg(SiFormatter::format(ha.fundamentalFreqHz, "Hz"))
                .arg(ha.thdPercent, 0, 'f', 2)
                .arg(ha.thdDb, 0, 'f', 1)
                .arg(ha.sfdrDb, 0, 'f', 1);
            spectrumView->setHarmonicOverlay(markers, hud);
        } else {
            kpiFund->setText("No tone detected");
            kpiThd->setText("---");
            kpiSfdr->setText("---");
            kpiDc->setText(SiFormatter::format(ha.dcComponent, sigUnit));
            spectrumView->setHarmonicOverlay({}, QString());
        }
    };

    connect(winCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildSpectrum);
    connect(spanCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildSpectrum);
    connect(rangeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildSpectrum);

    rebuildSpectrum();
    dlg->resize(880, 620);
    dlg->show();
}

void WaveformViewer::onExpressionSubmitted(const QString &expression, const QColor &color, const QString &targetName) {
    qDebug() << "onExpressionSubmitted called with:" << expression << "color:" << color << "color.isValid:" << color.isValid();
    qDebug() << "Available signals:" << m_signals.keys();
    
    QString newSignalName = expression;
    if (newSignalName.isEmpty()) {
        newSignalName = targetName.isEmpty() ? "result" : targetName;
    }
    
    qDebug() << "New signal name:" << newSignalName;
    
    QStringList signalNames;
    QString error;
    QRegularExpression exprRe("(V|I|P)\\([^)]+\\)|(derivative|integral)\\([^)]+\\)", QRegularExpression::CaseInsensitiveOption);
    bool hasExpression = expression.contains(exprRe);
    
    auto isBaseProbeName = [](const QString &name) -> bool {
        QRegularExpression baseProbeRe("^[VIP]\\([^)]+\\)$", QRegularExpression::CaseInsensitiveOption);
        return baseProbeRe.match(name).hasMatch();
    };

    if (hasExpression) {
        if (!WaveformExpressionParser::parseExpression(expression, m_signals.keys(), signalNames, error)) {
            qDebug() << "parseExpression failed:" << error;
            return;
        }
        
        qDebug() << "parseExpression succeeded, signalNames:" << signalNames;
        
        QMap<QString, WaveformExpressionParser::SignalData> parserSignals;
        for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
            WaveformExpressionParser::SignalData psd;
            psd.time = it.value().time;
            psd.values = it.value().values;
            parserSignals.insert(it.key(), psd);
        }

        QVector<double> time, values;
        if (!WaveformExpressionParser::evaluateExpression(expression, signalNames, parserSignals, time, values)) {
            qDebug() << "evaluateExpression failed";
            return;
        }
        
        qDebug() << "evaluateExpression succeeded, time size:" << time.size() << "values size:" << values.size();
        
        if (!targetName.isEmpty() && targetName != newSignalName && m_signals.contains(targetName)) {
            const bool preserveSourceSignal = isBaseProbeName(targetName);

            SignalData data = m_signals[targetName];
            data.name = newSignalName;
            data.time = time;
            data.values = values;
            m_signals[newSignalName] = data;

            if (!preserveSourceSignal) {
                m_signals.remove(targetName);
            }

            for (int i = 0; i < m_nodeList->count(); ++i) {
                if (m_nodeList->item(i)->text() == targetName) {
                    m_nodeList->item(i)->setText(newSignalName);
                    break;
                }
            }
        } else if (m_signals.contains(newSignalName)) {
            m_signals[newSignalName].name = newSignalName;
            m_signals[newSignalName].time = time;
            m_signals[newSignalName].values = values;
        } else {
            SignalData data;
            data.time = time;
            data.values = values;
            data.name = expression;
            data.type = SignalType::VOLTAGE;
            m_signals[newSignalName] = data;
            
            auto* item = new QListWidgetItem(newSignalName, m_nodeList);
            item->setCheckState(Qt::Checked);
        }
    } else {
        qDebug() << "No expression with V() found, keeping existing signal data";
    }
    
    qDebug() << "Signal updated:" << newSignalName;
    
    if (color.isValid()) {
        qDebug() << "Storing custom color:" << color << "for signal:" << newSignalName;
        if (m_signals.contains(newSignalName)) {
            m_signals[newSignalName].customColor = color;
        }
    } else {
        qDebug() << "Color is not valid, skipping color storage";
    }
    
    updatePlot(true);
}





void WaveformViewer::loadCsv(const QString& filePath) {
    QString path = filePath;
    if (path.isEmpty())
        path = QFileDialog::getOpenFileName(this, "Import CSV", QString(), "CSV Files (*.csv)");
    if (path.isEmpty()) return;

    QList<CsvSignal> importedSignals;
    QString error;
    if (!WaveformCsvHelper::loadCsv(path, importedSignals, error)) {
        QMessageBox::warning(this, "Import CSV", error);
        return;
    }

    if (importedSignals.isEmpty()) {
        QMessageBox::information(this, "Import CSV", "No valid data found in CSV file.");
        return;
    }

    for (const auto& sig : importedSignals) {
        addSignal(sig.name, sig.time, sig.values);
    }

    updatePlot(true);
    QMessageBox::information(this, "Import CSV",
        QString("Imported %1 signal(s) with %2 points from CSV.")
            .arg(importedSignals.size())
            .arg(importedSignals[0].time.size()));
}

void WaveformViewer::onLegendCtrlClicked(const QString &seriesName) {
    if (seriesName.isEmpty()) return;

    QString actualName = seriesName;
    if (!m_signals.contains(seriesName)) {
        for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
            if (it.key().compare(seriesName, Qt::CaseInsensitive) == 0) {
                actualName = it.key();
                break;
            }
        }
    }

    if (!m_signals.contains(actualName)) return;

    if (QApplication::keyboardModifiers() & Qt::ControlModifier) {
        showAnalysisForSeries(actualName);
        return;
    }

    showSignalContextMenu(actualName, QCursor::pos());
}

void WaveformViewer::onNodeListContextMenuRequested(const QPoint &pos) {
    if (!m_nodeList) return;
    QListWidgetItem* item = m_nodeList->itemAt(pos);
    if (!item) return;

    m_nodeList->setCurrentItem(item);
    showSignalContextMenu(item->text(), m_nodeList->viewport()->mapToGlobal(pos));
}

void WaveformViewer::showSignalContextMenu(const QString& seriesName, const QPoint& globalPos) {
    QString actualName = seriesName;
    if (!m_signals.contains(actualName)) {
        for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
            if (it.key().compare(seriesName, Qt::CaseInsensitive) == 0) {
                actualName = it.key();
                break;
            }
        }
    }

    if (!m_signals.contains(actualName)) return;

    auto &sig = m_signals[actualName];

    QMenu menu;

    // Color submenu
    QMenu *colorMenu = menu.addMenu("Color");
    colorMenu->addAction("Pick Color...");
    colorMenu->addSeparator();
    const QList<QPair<QString, QColor>> presetColors = {
        {"Green", QColor(0, 204, 0)}, {"Blue", QColor(0, 0, 255)},
        {"Red", QColor(255, 0, 0)}, {"Cyan", QColor(0, 255, 255)},
        {"Magenta", QColor(255, 0, 255)}, {"Yellow", QColor(255, 255, 0)},
        {"White", QColor(255, 255, 255)}, {"Orange", QColor(255, 165, 0)}
    };
    for (auto &pc : presetColors)
        colorMenu->addAction(pc.first);

    // Width submenu
    QMenu *widthMenu = menu.addMenu("Line Width");
    for (double w : {1.0, 1.5, 2.0, 3.0, 4.0}) {
        QAction *a = widthMenu->addAction(QString::number(w));
        a->setCheckable(true);
        if (qFuzzyCompare(sig.lineWidth, w)) a->setChecked(true);
    }

    // Style submenu
    QMenu *styleMenu = menu.addMenu("Line Style");
    struct StyleOpt { QString name; Qt::PenStyle style; };
    QList<StyleOpt> styles = {{"Solid", Qt::SolidLine}, {"Dash", Qt::DashLine},
                              {"Dot", Qt::DotLine}, {"DashDot", Qt::DashDotLine}};
    for (auto &s : styles) {
        QAction *a = styleMenu->addAction(s.name);
        a->setCheckable(true);
        if (sig.penStyle == s.style) a->setChecked(true);
    }

    menu.addSeparator();
    QMenu *paneMenu = menu.addMenu("Move to Pane");
    QList<QAction*> paneActs;
    for (int pi = 0; pi < m_panes.size(); ++pi) {
        QAction* pa = paneMenu->addAction(QString("Pane %1").arg(pi + 1));
        pa->setCheckable(true);
        if (sig.paneIndex == pi) pa->setChecked(true);
        paneActs.append(pa);
    }
    paneMenu->addSeparator();
    QAction *newPaneAct = paneMenu->addAction("New Pane");

    menu.addSeparator();
    QAction *locateAct = menu.addAction("Locate on Schematic");
    QAction *rmsAct = menu.addAction("Add Rolling RMS Trace");
    QAction *exprAct = menu.addAction("Math Equation...");

    QAction *chosen = menu.exec(globalPos);
    if (!chosen) return;

    if (chosen == newPaneAct) {
        ChartPane* np = createPane(sig.type);
        const int newIdx = m_panes.indexOf(np);
        sig.paneIndex = newIdx;
        m_focusedPane = np;
        updatePlot(true);
        return;
    }
    const int movedIdx = paneActs.indexOf(chosen);
    if (movedIdx >= 0) {
        sig.paneIndex = movedIdx;
        if (movedIdx < m_panes.size()) m_focusedPane = m_panes[movedIdx];
        updatePlot(true);
        return;
    }

    if (chosen == locateAct) {
        setHighlightedSignal(actualName);
        emitCrossProbeForSignal(actualName);
        return;
    }
    if (chosen == rmsAct) {
        addRollingRmsTrace(actualName);
        return;
    }

    // Handle color
    if (chosen->text() == "Pick Color...") {
        QColor c = QColorDialog::getColor(sig.customColor.isValid() ? sig.customColor : Qt::white, this, "Signal Color");
        if (c.isValid()) { sig.customColor = c; updatePlot(); }
    } else {
        for (auto &pc : presetColors) {
            if (chosen->text() == pc.first) {
                sig.customColor = pc.second;
                updatePlot();
                return;
            }
        }
    }

    // Handle width
    bool isWidth = false;
    double w = chosen->text().toDouble(&isWidth);
    if (isWidth) { sig.lineWidth = w; updatePlot(); return; }

    // Handle style
    for (auto &s : styles) {
        if (chosen->text() == s.name) {
            sig.penStyle = s.style;
            updatePlot();
            return;
        }
    }

    // Expression
    if (chosen == exprAct) {
        openExpressionDialogForSignal(actualName);
    }
}

void WaveformViewer::showAnalysisForSeries(const QString &seriesName) {
    if (seriesName.isEmpty() || !m_signals.contains(seriesName)) return;
    const auto& data = m_signals[seriesName];
    if (data.time.size() < 2 || data.values.size() < 2) return;

    if (m_acMode) {
        double fStart = data.time.front();
        double fEnd = data.time.back();
        if (currentXRange(fStart, fEnd)) {
            if (fEnd < fStart) std::swap(fStart, fEnd);
        } else {
            fStart = data.time.front();
            fEnd = data.time.back();
        }

        // Build magnitude in dB
        QVector<double> mags;
        mags.reserve(data.values.size());
        for (double v : data.values) mags.push_back(toDb(v));

        // Reference at start frequency (nearest point)
        double refDb = mags.front();
        {
            // find nearest index to fStart
            int idx = 0;
            double best = std::abs(data.time[0] - fStart);
            for (int i = 1; i < data.time.size(); ++i) {
                double d = std::abs(data.time[i] - fStart);
                if (d < best) { best = d; idx = i; }
            }
            refDb = mags[idx];
        }

        const double target = refDb - 3.0;
        QString bwStr = "---";
        for (int i = 0; i < data.time.size(); ++i) {
            if (data.time[i] < fStart || data.time[i] > fEnd) continue;
            if (mags[i] <= target) {
                bwStr = SiFormatter::format(data.time[i], "Hz");
                break;
            }
        }

        if (!m_analysisDialog) m_analysisDialog = new AnalysisDialog(this);
        m_analysisDialog->setAcValues(seriesName,
                                      SiFormatter::format(fStart, "Hz"),
                                      SiFormatter::format(fEnd, "Hz"),
                                      QString("%1 @ %2").arg(formatDb(refDb), SiFormatter::format(fStart, "Hz")),
                                      bwStr,
                                      bwStr);
        m_analysisDialog->show();
        m_analysisDialog->raise();
        m_analysisDialog->activateWindow();
        return;
    }

    double tStart = data.time.front();
    double tEnd = data.time.back();
    double minX = 0.0, maxX = 0.0;
    if (currentXRange(minX, maxX)) {
        tStart = std::max(tStart, minX);
        tEnd = std::min(tEnd, maxX);
    }
    if (tEnd <= tStart) return;

    double area = 0.0;
    double areaSq = 0.0;
    for (int i = 0; i < data.time.size() - 1; ++i) {
        double x0 = data.time[i];
        double x1 = data.time[i + 1];
        double y0 = data.values[i];
        double y1 = data.values[i + 1];
        if (x1 <= tStart || x0 >= tEnd) continue;

        const double segStart = std::max(x0, tStart);
        const double segEnd = std::min(x1, tEnd);
        const double span = x1 - x0;
        if (span <= 0.0) continue;
        const double u0 = (segStart - x0) / span;
        const double u1 = (segEnd - x0) / span;
        const double yStart = y0 + (y1 - y0) * u0;
        const double yEnd = y0 + (y1 - y0) * u1;
        const double dt = segEnd - segStart;

        area += 0.5 * (yStart + yEnd) * dt;
        areaSq += dt * (yStart * yStart + yStart * yEnd + yEnd * yEnd) / 3.0;
    }

    const double interval = tEnd - tStart;
    const double avg = area / interval;
    const double rms = std::sqrt(std::max(0.0, areaSq / interval));

    QString unit = "";
    QString rmsOrIntegralLabel;
    bool isPower = (data.type == SignalType::POWER);
    if (data.type == SignalType::VOLTAGE) unit = "V";
    else if (data.type == SignalType::CURRENT) unit = "A";
    else if (data.type == SignalType::POWER) unit = "W";

    const QString avgStr = SiFormatter::format(avg, unit);
    if (isPower) {
        rmsOrIntegralLabel = SiFormatter::format(area, "J");
    } else {
        rmsOrIntegralLabel = SiFormatter::format(rms, unit);
    }

    if (!m_analysisDialog) m_analysisDialog = new AnalysisDialog(this);
    m_analysisDialog->setValues(seriesName,
                                SiFormatter::format(tStart, "s"),
                                SiFormatter::format(tEnd, "s"),
                                avgStr,
                                rmsOrIntegralLabel,
                                isPower);

    // Compute rise/fall times (only for non-AC, non-power signals with enough data)
    if (!m_acMode && data.type != SignalType::POWER && data.time.size() >= 3) {
        auto edges = WaveformMathProcessor::computeEdgeTimes(data.time, data.values);
        auto fmtTime = [](double t) -> QString {
            return SiFormatter::format(t, "s");
        };
        m_analysisDialog->setEdgeTimes(
            edges.riseCount,
            edges.riseCount > 0 ? fmtTime(edges.riseMin) : "---",
            edges.riseCount > 0 ? fmtTime(edges.riseAvg) : "---",
            edges.riseCount > 0 ? fmtTime(edges.riseMax) : "---",
            edges.fallCount,
            edges.fallCount > 0 ? fmtTime(edges.fallMin) : "---",
            edges.fallCount > 0 ? fmtTime(edges.fallAvg) : "---",
            edges.fallCount > 0 ? fmtTime(edges.fallMax) : "---"
        );

        // Signal properties: vpp, period, frequency, duty cycle, pulse width, overshoot, undershoot
        double minVal = *std::min_element(data.values.begin(), data.values.end());
        double maxVal = *std::max_element(data.values.begin(), data.values.end());
        double vpp = maxVal - minVal;
        double mid = (maxVal + minVal) / 2.0;

        // Find rising edge crossings at midpoint to measure period
        QVector<double> periods, highTimes;
        double lastRiseTime = -1;
        bool aboveMid = false;
        auto interp = [&](int idx, double thresh) -> double {
            double y0 = data.values[idx], y1 = data.values[idx + 1];
            if (std::abs(y1 - y0) < 1e-15) return data.time[idx];
            double t = (thresh - y0) / (y1 - y0);
            return data.time[idx] + t * (data.time[idx + 1] - data.time[idx]);
        };

        for (int i = 0; i < data.values.size() - 1; ++i) {
            if (!aboveMid && data.values[i] <= mid && data.values[i + 1] > mid) {
                double riseT = interp(i, mid);
                if (lastRiseTime > 0)
                    periods.append(riseT - lastRiseTime);
                lastRiseTime = riseT;
                aboveMid = true;
            } else if (aboveMid && data.values[i] >= mid && data.values[i + 1] < mid) {
                double fallT = interp(i, mid);
                if (lastRiseTime > 0)
                    highTimes.append(fallT - lastRiseTime);
                aboveMid = false;
            }
        }

        QString vppStr = SiFormatter::format(vpp, unit);
        QString periodStr = "---", freqStr = "---", dutyStr = "---", pulseStr = "---";
        if (!periods.isEmpty()) {
            double avgPeriod = std::accumulate(periods.begin(), periods.end(), 0.0) / periods.size();
            periodStr = SiFormatter::format(avgPeriod, "s");
            freqStr = SiFormatter::format(1.0 / avgPeriod, "Hz");
            if (!highTimes.isEmpty()) {
                double avgHigh = std::accumulate(highTimes.begin(), highTimes.end(), 0.0) / highTimes.size();
                double duty = avgHigh / avgPeriod * 100.0;
                dutyStr = QString::number(duty, 'f', 1) + " %";
                pulseStr = SiFormatter::format(avgHigh, "s");
            }
        }

        // Overshoot / undershoot: compare max/min to steady-state levels
        // Steady-state = median of values in upper/lower half
        QVector<double> sorted = data.values;
        std::sort(sorted.begin(), sorted.end());
        double median = sorted[sorted.size() / 2];
        double highLevel = 0, lowLevel = 0;
        int highCnt = 0, lowCnt = 0;
        for (double v : data.values) {
            if (v >= median) { highLevel += v; highCnt++; }
            else { lowLevel += v; lowCnt++; }
        }
        if (highCnt > 0) highLevel /= highCnt;
        if (lowCnt > 0) lowLevel /= lowCnt;

        QString overshootStr = "---", undershootStr = "---";
        double swing = highLevel - lowLevel;
        if (swing > 1e-15) {
            double os = (maxVal - highLevel) / swing * 100.0;
            double us = (lowLevel - minVal) / swing * 100.0;
            if (os > 0.01) overshootStr = QString::number(os, 'f', 2) + " %";
            else overshootStr = "0.00 %";
            if (us > 0.01) undershootStr = QString::number(us, 'f', 2) + " %";
            else undershootStr = "0.00 %";
        }

        m_analysisDialog->setSignalProperties(vppStr, periodStr, freqStr, dutyStr, pulseStr, overshootStr, undershootStr);
    }

    m_analysisDialog->show();
    m_analysisDialog->raise();
    m_analysisDialog->activateWindow();
}

QList<WaveformViewer::SignalExport> WaveformViewer::exportSignals() const {
    QList<SignalExport> result;
    QString currentName;
    if (m_nodeList && m_nodeList->currentItem()) {
        currentName = m_nodeList->currentItem()->text();
    }
    QMap<int, int> paneIndexMap;
    int compactPaneIndex = 0;
    for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
        const int paneIndex = it->paneIndex;
        if (paneIndex >= 0 && !paneIndexMap.contains(paneIndex)) {
            paneIndexMap.insert(paneIndex, compactPaneIndex++);
        }
    }
    for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
        SignalExport exp;
        exp.name = it->name;
        exp.time = it->time;
        exp.values = it->values;
        exp.phase = it->phase;
        exp.hasPhase = it->hasPhase;
        exp.customColor = it->customColor;
        exp.lineWidth = it->lineWidth;
        exp.penStyle = it->penStyle;
        exp.paneIndex = paneIndexMap.value(it->paneIndex, -1);
        exp.checked = false;
        exp.selected = currentName.compare(it->name, Qt::CaseInsensitive) == 0;
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (m_nodeList->item(i)->text() == it->name) {
                exp.checked = (m_nodeList->item(i)->checkState() == Qt::Checked);
                break;
            }
        }
        result.append(exp);
    }
    return result;
}

void WaveformViewer::importSignals(const QList<SignalExport>& signalExports) {
    int requiredPaneCount = m_panes.size();
    QString selectedSignalName;
    for (const auto& sig : signalExports) {
        if (sig.paneIndex >= 0) {
            requiredPaneCount = std::max(requiredPaneCount, sig.paneIndex + 1);
        }
        if (selectedSignalName.isEmpty() && sig.selected) {
            selectedSignalName = sig.name;
        }
    }

    ensurePaneCount(requiredPaneCount);

    for (const auto& sig : signalExports) {
        if (sig.hasPhase) {
            addSignal(sig.name, sig.time, sig.values, sig.phase);
        } else {
            addSignal(sig.name, sig.time, sig.values);
        }
        if (m_signals.contains(sig.name)) {
            auto &sd = m_signals[sig.name];
            sd.customColor = sig.customColor;
            sd.lineWidth = sig.lineWidth;
            sd.penStyle = sig.penStyle;
            sd.paneIndex = sig.paneIndex;
        }
        setSignalChecked(sig.name, sig.checked);
    }
    if (!selectedSignalName.isEmpty()) {
        setCurrentSignal(selectedSignalName);
    }
    updatePlot(true);
}

bool WaveformViewer::getSignalData(const QString& name, QVector<double>& time, QVector<double>& values) {
    const QString resolvedName = findSignalKeyByAlias(m_signals.keys(), name);
    if (resolvedName.isEmpty()) {
        return false;
    }
    const auto& data = m_signals[resolvedName];
    time = data.time;
    values = data.values;
    return true;
}

QStringList WaveformViewer::getSignalNames() const {
    return m_signals.keys();
}

int WaveformViewer::focusedPaneIndex() const {
    if (!m_focusedPane) return -1;
    return m_panes.indexOf(m_focusedPane);
}

QString WaveformViewer::currentSignalName() const {
    if (!m_nodeList || !m_nodeList->currentItem()) return QString();
    return m_nodeList->currentItem()->text();
}

void WaveformViewer::ensurePaneCount(int count) {
    if (count < 0) return;
    while (m_panes.size() < count) {
        createPane(SignalType::OTHER);
    }
}

void WaveformViewer::setFocusedPaneIndex(int index) {
    if (index < 0 || index >= m_panes.size()) return;

    m_focusedPane = m_panes[index];
    for (int i = 0; i < m_panes.size(); ++i) {
        auto* pane = m_panes[i];
        if (!pane || !pane->view) continue;
        if (i == index) {
            pane->view->setStyleSheet("VioChartView { border: 2px solid #55aaff; background: transparent; padding: 0px; margin: 0px; }");
        } else {
            pane->view->setStyleSheet("VioChartView { border: none; background: transparent; padding: 0px; margin: 0px; }");
        }
    }
}

void WaveformViewer::setSignalPaneIndex(const QString& name, int paneIndex) {
    if (!m_signals.contains(name)) return;
    if (paneIndex < 0) {
        m_signals[name].paneIndex = -1;
        return;
    }

    ensurePaneCount(paneIndex + 1);
    m_signals[name].paneIndex = paneIndex;
}

void WaveformViewer::setCurrentSignal(const QString& name) {
    if (!m_nodeList) return;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (item && item->text().compare(name, Qt::CaseInsensitive) == 0) {
            m_nodeList->setCurrentRow(i);
            m_activeSeriesName = item->text();
            if (m_signals.contains(item->text())) {
                setFocusedPaneIndex(m_signals[item->text()].paneIndex);
            }
            return;
        }
    }
}

QStringList WaveformViewer::getSignalsInPane(int index) const {
    QStringList result;
    if (index < 0 || index >= m_panes.size()) return result;
    for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
        if (it.value().paneIndex == index) {
            result.append(it.key());
        }
    }
    return result;
}

void WaveformViewer::onAddRmsTraceRequested() {
    QString target = m_activeSeriesName;
    if (target.isEmpty() || !m_signals.contains(target)) {
        for (int i = 0; i < m_nodeList->count(); ++i) {
            if (m_nodeList->item(i)->checkState() == Qt::Checked) {
                const QString key = findSignalKeyByAlias(m_signals.keys(), m_nodeList->item(i)->text());
                if (!key.isEmpty()) { target = key; break; }
            }
        }
    }
    if (!target.isEmpty()) {
        addRollingRmsTrace(target);
    }
}

void WaveformViewer::addRollingRmsTrace(const QString& sourceName) {
    const QString key = findSignalKeyByAlias(m_signals.keys(), sourceName);
    if (key.isEmpty() || !m_signals.contains(key)) return;
    const auto& src = m_signals[key];
    const int n = std::min(src.time.size(), src.values.size());
    if (n < 2) return;

    // Estimate fundamental period from 50% rising crossings, else 10% of total span
    double minV = src.values[0], maxV = src.values[0];
    for (int i = 1; i < n; ++i) {
        minV = std::min(minV, src.values[i]);
        maxV = std::max(maxV, src.values[i]);
    }
    const double midV = 0.5 * (minV + maxV);
    QVector<double> crossings;
    if (maxV - minV > 1e-6) {
        for (int i = 1; i < n; ++i) {
            if (src.values[i - 1] < midV && src.values[i] >= midV) {
                const double dy = src.values[i] - src.values[i - 1];
                const double tc = src.time[i - 1] + (midV - src.values[i - 1]) / dy * (src.time[i] - src.time[i - 1]);
                crossings.append(tc);
            }
        }
    }
    const double totalSpan = std::max(1e-15, src.time[n - 1] - src.time[0]);
    double windowT = totalSpan * 0.1;
    if (crossings.size() >= 2) {
        const double estPeriod = (crossings.last() - crossings.first()) / (crossings.size() - 1);
        if (estPeriod > totalSpan * 1e-4 && estPeriod < totalSpan * 0.8) {
            windowT = estPeriod;
        }
    }

    // Exact O(N log N) time-weighted sliding-window RMS via trapezoidal prefix sum of y^2
    QVector<double> prefixSq(n, 0.0);
    for (int i = 1; i < n; ++i) {
        const double dt = src.time[i] - src.time[i - 1];
        const double y0 = src.values[i - 1];
        const double y1 = src.values[i];
        const double seg = (dt > 0.0) ? ((y0 * y0 + y0 * y1 + y1 * y1) / 3.0) * dt : 0.0;
        prefixSq[i] = prefixSq[i - 1] + seg;
    }

    QVector<double> rmsVals(n, 0.0);
    rmsVals[0] = std::abs(src.values[0]);
    for (int i = 1; i < n; ++i) {
        const double tCur = src.time[i];
        const double tStart = std::max(src.time[0], tCur - windowT);
        const double dtWin = tCur - tStart;
        if (dtWin <= 1e-18) {
            rmsVals[i] = std::abs(src.values[i]);
            continue;
        }
        double sqAtStart = 0.0;
        if (tStart > src.time[0]) {
            auto it = std::lower_bound(src.time.begin(), src.time.begin() + i + 1, tStart);
            const int j1 = std::max(1, static_cast<int>(std::distance(src.time.begin(), it)));
            const int j0 = j1 - 1;
            const double segDt = src.time[j1] - src.time[j0];
            const double frac = (segDt > 1e-18) ? std::clamp((tStart - src.time[j0]) / segDt, 0.0, 1.0) : 0.0;
            sqAtStart = prefixSq[j0] + frac * (prefixSq[j1] - prefixSq[j0]);
        }
        const double meanSq = std::max(0.0, (prefixSq[i] - sqAtStart) / dtWin);
        rmsVals[i] = std::sqrt(meanSq);
    }

    const QString rmsName = QString("RMS(%1)").arg(key);
    const int srcPane = src.paneIndex;
    addSignal(rmsName, src.time, rmsVals, QColor("#f59e0b"));
    if (m_signals.contains(rmsName)) {
        m_signals[rmsName].lineWidth = 2.2;
        m_signals[rmsName].penStyle = Qt::DashLine;
        m_signals[rmsName].paneIndex = srcPane;
    }
    setSignalChecked(rmsName, true);
    updatePlot(false);
}


void WaveformViewer::onAddPaneRequested() {
    ChartPane* pane = createPane(SignalType::OTHER);
    if (!pane) return;
    m_focusedPane = pane;
    if (m_panes.size() > 1 && m_panes.first() && m_panes.first()->axisX && pane->axisX) {
        pane->axisX->setRange(m_panes.first()->axisX->min(), m_panes.first()->axisX->max());
    }
    if (m_cursorsEnabled && pane->view) {
        pane->view->setCursorsEnabled(true);
        pane->view->setCursorPositions(m_cursor1X, 0, m_cursor2X, 0, nullptr);
    }
    for (auto* p : m_panes) {
        if (!p || !p->view) continue;
        if (p == pane) {
            p->view->setStyleSheet("VioChartView { border: 2px solid #55aaff; background: transparent; padding: 0px; margin: 0px; }");
        } else {
            p->view->setStyleSheet("VioChartView { border: none; background: transparent; padding: 0px; margin: 0px; }");
        }
    }
}

void WaveformViewer::onStackCheckedSignals() {
    if (!m_nodeList) return;
    // Group checked signals by base signal name (so .step runs of V(OUT) stay together on one pane)
    QStringList groupOrder;
    QMap<QString, QStringList> groups;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (!item || item->checkState() != Qt::Checked) continue;
        const QString key = findSignalKeyByAlias(m_signals.keys(), item->text());
        if (key.isEmpty()) continue;
        QString baseName, stepLabel;
        parseSteppedSignalName(key, baseName, stepLabel);
        if (!groups.contains(baseName)) {
            groupOrder.append(baseName);
        }
        groups[baseName].append(key);
    }
    if (groupOrder.isEmpty()) return;

    ensurePaneCount(groupOrder.size());
    for (int gi = 0; gi < groupOrder.size(); ++gi) {
        for (const QString& key : groups[groupOrder[gi]]) {
            if (m_signals.contains(key)) {
                m_signals[key].paneIndex = gi;
            }
        }
    }
    if (!m_panes.isEmpty()) {
        m_focusedPane = m_panes.first();
    }
    updatePlot(true);
    if (m_cursorsEnabled) {
        updateCursors();
    }
}

void WaveformViewer::refreshStepFilterOptions() {
    if (!m_stepFilterCombo || !m_stepFilterLabel) return;
    QStringList steps;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QString baseName, stepLabel;
        if (parseSteppedSignalName(m_nodeList->item(i)->text(), baseName, stepLabel)) {
            if (!steps.contains(stepLabel)) {
                steps.append(stepLabel);
            }
        }
    }

    const bool hasSteps = !steps.isEmpty();
    if (m_stepFilterLabelAction) m_stepFilterLabelAction->setVisible(hasSteps);
    if (m_stepFilterComboAction) m_stepFilterComboAction->setVisible(hasSteps);

    m_stepFilterCombo->blockSignals(true);
    m_stepFilterCombo->clear();
    m_stepFilterCombo->addItem("All Steps", QString());
    for (const QString& s : steps) {
        m_stepFilterCombo->addItem(s, s);
    }
    int restoreIdx = 0;
    if (!m_selectedStepFilter.isEmpty()) {
        const int idx = m_stepFilterCombo->findData(m_selectedStepFilter);
        if (idx >= 0) restoreIdx = idx;
        else m_selectedStepFilter.clear();
    }
    m_stepFilterCombo->setCurrentIndex(restoreIdx);
    m_stepFilterCombo->blockSignals(false);
}

void WaveformViewer::onStepFilterChanged(int index) {
    if (!m_stepFilterCombo) return;
    m_selectedStepFilter = m_stepFilterCombo->itemData(index).toString();
    updatePlot(false);
    if (m_cursorsEnabled) {
        updateCursors();
    }
}


void WaveformViewer::onToggleMeasDock(bool checked) {
    if (!m_measDock) return;
    if (m_measPoppedOut && m_measPopoutDialog) {
        m_measPopoutDialog->setVisible(checked);
        m_measDock->setVisible(checked);
        if (checked) {
            m_measPopoutDialog->raise();
            refreshMeasSelectors();
            refreshMeasurementsTable();
        }
        return;
    }

    m_measDock->setVisible(checked);
    if (checked) {
        if (m_measSplitter) {
            const int totalH = std::max(320, m_measSplitter->height() > 0 ? m_measSplitter->height() : height() - 64);
            const int dockH = std::clamp(138, 96, totalH / 3);
            m_measSplitter->setSizes({std::max(180, totalH - dockH), dockH});
        }
        refreshMeasSelectors();
        refreshMeasurementsTable();
    }
}

void WaveformViewer::onToggleMeasPopOut() {
    if (!m_measDock || !m_measSplitter) return;

    if (!m_measPoppedOut) {
        // Detach m_measDock into a floating non-modal tool dialog so the waveform keeps 100% height
        if (!m_measPopoutDialog) {
            m_measPopoutDialog = new QDialog(this, Qt::Window);
            m_measPopoutDialog->setObjectName("waveformMeasPopoutDialog");
            m_measPopoutDialog->setWindowTitle("SPICE .meas Auto-Measurement Table");
            auto *dl = new QVBoxLayout(m_measPopoutDialog);
            dl->setContentsMargins(0, 0, 0, 0);
            dl->setSpacing(0);
            connect(m_measPopoutDialog, &QDialog::finished, this, [this](int) {
                if (m_measPoppedOut) {
                    // Re-dock cleanly when floating dialog is closed and uncheck toolbar toggle
                    m_measPoppedOut = false;
                    m_measDock->setParent(m_measSplitter);
                    m_measSplitter->addWidget(m_measDock);
                    m_measDock->hide();
                    if (m_measPopoutBtn) {
                        m_measPopoutBtn->setText("Pop Out");
                        m_measPopoutBtn->setToolTip("Detach .meas table into a floating window to keep full waveform height");
                    }
                    if (m_measAction) {
                        m_measAction->blockSignals(true);
                        m_measAction->setChecked(false);
                        m_measAction->blockSignals(false);
                    }
                }
            });
        }
        m_measPoppedOut = true;
        m_measDock->setParent(m_measPopoutDialog);
        if (auto *dl = m_measPopoutDialog->layout()) {
            dl->addWidget(m_measDock);
        }
        m_measDock->show();
        if (m_measPopoutBtn) {
            m_measPopoutBtn->setText("Dock");
            m_measPopoutBtn->setToolTip("Re-dock .meas table below the waveform");
        }
        m_measPopoutDialog->resize(1040, 260);
        m_measPopoutDialog->show();
        m_measPopoutDialog->raise();
    } else {
        // Re-dock into m_measSplitter
        m_measPoppedOut = false;
        if (m_measPopoutDialog) {
            m_measPopoutDialog->hide();
        }
        m_measDock->setParent(m_measSplitter);
        m_measSplitter->addWidget(m_measDock);
        m_measDock->show();
        if (m_measPopoutBtn) {
            m_measPopoutBtn->setText("Pop Out");
            m_measPopoutBtn->setToolTip("Detach .meas table into a floating window to keep full waveform height");
        }
        const int totalH = std::max(320, m_measSplitter->height() > 0 ? m_measSplitter->height() : height() - 64);
        const int dockH = std::clamp(138, 96, totalH / 3);
        m_measSplitter->setSizes({std::max(180, totalH - dockH), dockH});
    }
}

void WaveformViewer::refreshMeasSelectors() {
    if (!m_measSignalCombo || !m_measPinCombo || !m_measPoutCombo) return;

    QStringList baseSignals;
    QStringList powerBaseSignals;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        const QString txt = m_nodeList->item(i)->text();
        QString bName, sLbl;
        parseSteppedSignalName(txt, bName, sLbl);
        if (!baseSignals.contains(bName)) baseSignals.append(bName);
        if (bName.startsWith("P(", Qt::CaseInsensitive) && !powerBaseSignals.contains(bName)) {
            powerBaseSignals.append(bName);
        }
    }

    auto refillCombo = [](QComboBox* cb, const QString& defaultText, const QStringList& items) {
        const QString prev = cb->currentData().toString();
        cb->blockSignals(true);
        cb->clear();
        cb->addItem(defaultText, QString());
        for (const QString& s : items) cb->addItem(s, s);
        const int idx = prev.isEmpty() ? 0 : cb->findData(prev);
        cb->setCurrentIndex(idx >= 0 ? idx : 0);
        cb->blockSignals(false);
    };

    refillCombo(m_measSignalCombo, "All Checked", baseSignals);
    refillCombo(m_measPinCombo, "Auto", powerBaseSignals);
    refillCombo(m_measPoutCombo, "Auto", powerBaseSignals);
}

void WaveformViewer::refreshMeasurementsTable() {
    if (!m_measTable || !m_nodeList) return;

    const QString filterBase = m_measSignalCombo ? m_measSignalCombo->currentData().toString() : QString();
    const bool useCursorGate = m_measRangeCombo && m_measRangeCombo->currentData().toInt() == 1
                               && m_cursorsEnabled && std::abs(m_cursor2X - m_cursor1X) > 1e-15;
    const double gateLo = std::min(m_cursor1X, m_cursor2X);
    const double gateHi = std::max(m_cursor1X, m_cursor2X);

    // Helper: compute trapezoidal mean over active window for any signal key
    auto computeMeanForKey = [&](const QString& key, bool& ok) -> double {
        ok = false;
        if (!m_signals.contains(key)) return 0.0;
        const auto& sig = m_signals[key];
        const int n = std::min(sig.time.size(), sig.values.size());
        if (n < 2) return 0.0;
        const double xLo = useCursorGate ? std::max(gateLo, sig.time.first()) : sig.time.first();
        const double xHi = useCursorGate ? std::min(gateHi, sig.time[n - 1]) : sig.time[n - 1];
        if (xHi <= xLo) return 0.0;
        double area = 0.0, totalDt = 0.0;
        for (int i = 1; i < n; ++i) {
            const double t0 = std::max(sig.time[i - 1], xLo);
            const double t1 = std::min(sig.time[i], xHi);
            const double dt = t1 - t0;
            if (dt <= 0.0) continue;
            const double segDt = sig.time[i] - sig.time[i - 1];
            const double f0 = (segDt > 1e-18) ? (t0 - sig.time[i - 1]) / segDt : 0.0;
            const double f1 = (segDt > 1e-18) ? (t1 - sig.time[i - 1]) / segDt : 1.0;
            const double y0 = sig.values[i - 1] + f0 * (sig.values[i] - sig.values[i - 1]);
            const double y1 = sig.values[i - 1] + f1 * (sig.values[i] - sig.values[i - 1]);
            area += 0.5 * (y0 + y1) * dt;
            totalDt += dt;
        }
        if (totalDt <= 0.0) return 0.0;
        ok = true;
        return area / totalDt;
    };

    // Resolve Pin/Pout base names (either user-selected or auto-detected P(IN)/P(VIN) vs P(OUT)/P(LOAD)/P(RLOAD))
    QString pinBase = m_measPinCombo ? m_measPinCombo->currentData().toString() : QString();
    QString poutBase = m_measPoutCombo ? m_measPoutCombo->currentData().toString() : QString();
    if (pinBase.isEmpty() || poutBase.isEmpty()) {
        for (auto it = m_signals.constBegin(); it != m_signals.constEnd(); ++it) {
            QString bName, sLbl;
            parseSteppedSignalName(it.key(), bName, sLbl);
            const QString low = bName.toLower();
            if (!low.startsWith("p(")) continue;
            if (pinBase.isEmpty() && (low.contains("in") || low.contains("src") || low.contains("v1"))) {
                pinBase = bName;
            } else if (poutBase.isEmpty() && (low.contains("out") || low.contains("load") || low.contains("rl"))) {
                poutBase = bName;
            }
        }
    }

    auto efficiencyForStep = [&](const QString& stepLabel, bool& hasEff) -> double {
        hasEff = false;
        if (pinBase.isEmpty() || poutBase.isEmpty() || pinBase == poutBase) return 0.0;
        const QString pinKey = stepLabel.isEmpty() ? pinBase : QString("%1 [%2]").arg(pinBase, stepLabel);
        const QString poutKey = stepLabel.isEmpty() ? poutBase : QString("%1 [%2]").arg(poutBase, stepLabel);
        bool okIn = false, okOut = false;
        const double pIn = std::abs(computeMeanForKey(pinKey, okIn));
        const double pOut = std::abs(computeMeanForKey(poutKey, okOut));
        if (!okIn || !okOut || pIn <= 1e-12) return 0.0;
        hasEff = true;
        return std::clamp(100.0 * pOut / pIn, 0.0, 100.0);
    };

    m_measTable->setRowCount(0);
    m_lastMeasRows.clear();
    int evaluatedRows = 0;
    QSet<QString> distinctSteps;

    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* item = m_nodeList->item(i);
        if (!item) continue;
        const QString key = findSignalKeyByAlias(m_signals.keys(), item->text());
        if (key.isEmpty()) continue;

        QString baseName, stepLabel;
        const bool isStepped = parseSteppedSignalName(key, baseName, stepLabel);
        if (!m_selectedStepFilter.isEmpty() && isStepped && stepLabel != m_selectedStepFilter) continue;
        if (!filterBase.isEmpty()) {
            if (baseName.compare(filterBase, Qt::CaseInsensitive) != 0) continue;
        } else if (item->checkState() != Qt::Checked) {
            continue;
        }

        const auto& sig = m_signals[key];
        const int n = std::min(sig.time.size(), sig.values.size());
        if (n < 2) continue;

        const double xLo = useCursorGate ? std::max(gateLo, sig.time.first()) : sig.time.first();
        const double xHi = useCursorGate ? std::min(gateHi, sig.time[n - 1]) : sig.time[n - 1];
        if (xHi <= xLo) continue;

        // Gather windowed samples + exact trapezoidal RMS/Mean/Min/Max
        double minV = 1e30, maxV = -1e30;
        double area = 0.0, areaSq = 0.0, totalDt = 0.0;
        std::vector<double> tWin, vWin;
        tWin.reserve(static_cast<size_t>(n));
        vWin.reserve(static_cast<size_t>(n));

        for (int k = 0; k < n; ++k) {
            if (sig.time[k] >= xLo && sig.time[k] <= xHi) {
                tWin.push_back(sig.time[k]);
                vWin.push_back(sig.values[k]);
                minV = std::min(minV, sig.values[k]);
                maxV = std::max(maxV, sig.values[k]);
            }
            if (k > 0) {
                const double t0 = std::max(sig.time[k - 1], xLo);
                const double t1 = std::min(sig.time[k], xHi);
                const double dt = t1 - t0;
                if (dt <= 0.0) continue;
                const double segDt = sig.time[k] - sig.time[k - 1];
                const double f0 = (segDt > 1e-18) ? (t0 - sig.time[k - 1]) / segDt : 0.0;
                const double f1 = (segDt > 1e-18) ? (t1 - sig.time[k - 1]) / segDt : 1.0;
                const double y0 = sig.values[k - 1] + f0 * (sig.values[k] - sig.values[k - 1]);
                const double y1 = sig.values[k - 1] + f1 * (sig.values[k] - sig.values[k - 1]);
                area += 0.5 * (y0 + y1) * dt;
                areaSq += ((y0 * y0 + y0 * y1 + y1 * y1) / 3.0) * dt;
                totalDt += dt;
            }
        }
        if (totalDt <= 0.0 || tWin.size() < 2) continue;

        const double meanV = area / totalDt;
        const double rmsV = std::sqrt(std::max(0.0, areaSq / totalDt));
        const double vpp = maxV - minV;

        // 10%-90% Rise/Fall, 50% Duty & Frequency
        bool hasRise = false, hasFall = false, hasDuty = false;
        double riseT = 0.0, fallT = 0.0, dutyPct = 0.0, freqHz = 0.0;
        if (!m_acMode && vpp > 1e-6) {
            const double midV = 0.5 * (minV + maxV);
            const double v10 = minV + 0.1 * vpp;
            const double v90 = minV + 0.9 * vpp;
            double highDt = 0.0, winDt = 0.0;
            QVector<double> riseMids;
            double t10Up = -1.0, t90Down = -1.0;
            for (size_t k = 1; k < tWin.size(); ++k) {
                const double dt = tWin[k] - tWin[k - 1];
                if (dt <= 0.0) continue;
                const double y0 = vWin[k - 1], y1 = vWin[k];
                winDt += dt;
                if (0.5 * (y0 + y1) >= midV) highDt += dt;
                if (y0 < midV && y1 >= midV && std::abs(y1 - y0) > 1e-18) {
                    riseMids.append(tWin[k - 1] + (midV - y0) / (y1 - y0) * dt);
                }
                if (!hasRise) {
                    if (y0 < v10 && y1 >= v10 && std::abs(y1 - y0) > 1e-18) {
                        t10Up = tWin[k - 1] + (v10 - y0) / (y1 - y0) * dt;
                    }
                    if (t10Up >= 0.0 && y0 < v90 && y1 >= v90 && std::abs(y1 - y0) > 1e-18) {
                        const double t90 = tWin[k - 1] + (v90 - y0) / (y1 - y0) * dt;
                        if (t90 > t10Up) { riseT = t90 - t10Up; hasRise = true; }
                    }
                }
                if (!hasFall) {
                    if (y0 > v90 && y1 <= v90 && std::abs(y1 - y0) > 1e-18) {
                        t90Down = tWin[k - 1] + (v90 - y0) / (y1 - y0) * dt;
                    }
                    if (t90Down >= 0.0 && y0 > v10 && y1 <= v10 && std::abs(y1 - y0) > 1e-18) {
                        const double t10 = tWin[k - 1] + (v10 - y0) / (y1 - y0) * dt;
                        if (t10 > t90Down) { fallT = t10 - t90Down; hasFall = true; }
                    }
                }
            }
            if (winDt > 0.0) { hasDuty = true; dutyPct = 100.0 * highDt / winDt; }
            if (riseMids.size() >= 2) {
                const double avgP = (riseMids.last() - riseMids.first()) / (riseMids.size() - 1);
                if (avgP > 1e-15) freqHz = 1.0 / avgP;
            }
        }

        // Harmonic THD% via FftAnalyzer
        bool hasThd = false;
        double thdPct = 0.0;
        if (!m_acMode && tWin.size() >= 32 && vpp > 1e-6) {
            const auto fftRes = viospice::FftAnalyzer::compute(tWin, vWin, viospice::FftWindow::BlackmanHarris, 10);
            if (fftRes.analysis.valid) {
                hasThd = true;
                thdPct = fftRes.analysis.thdPercent;
                if (freqHz <= 0.0) freqHz = fftRes.analysis.fundamentalFreqHz;
            }
        }

        bool hasEff = false;
        const double effPct = efficiencyForStep(stepLabel, hasEff);
        distinctSteps.insert(stepLabel.isEmpty() ? "Nominal" : stepLabel);

        const QString unit = m_acMode ? "dB"
            : (baseName.startsWith("I(", Qt::CaseInsensitive) ? "A"
               : (baseName.startsWith("P(", Qt::CaseInsensitive) ? "W" : "V"));

        const int row = m_measTable->rowCount();
        m_measTable->insertRow(row);
        auto setCell = [&](int col, const QString& text, const QColor& fg = QColor(), bool leftAlign = false) {
            auto* ci = new QTableWidgetItem(text);
            ci->setTextAlignment((leftAlign ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter);
            if (fg.isValid()) ci->setForeground(fg);
            if (col == 0) ci->setData(Qt::UserRole, key);
            m_measTable->setItem(row, col, ci);
        };

        const QColor sigCol = item->foreground().color().isValid() ? item->foreground().color() : stableSignalColor(baseName);
        setCell(0, baseName, sigCol, true);
        setCell(1, stepLabel.isEmpty() ? "Nominal" : stepLabel, QColor("#94a3b8"), true);
        setCell(2, SiFormatter::format(rmsV, unit));
        setCell(3, SiFormatter::format(meanV, unit));
        setCell(4, SiFormatter::format(minV, unit));
        setCell(5, SiFormatter::format(maxV, unit));
        setCell(6, SiFormatter::format(vpp, unit));
        setCell(7, hasRise ? SiFormatter::format(riseT, "s") : "--");
        setCell(8, hasFall ? SiFormatter::format(fallT, "s") : "--");
        setCell(9, freqHz > 0.0 ? SiFormatter::format(freqHz, "Hz") : "--");
        setCell(10, hasDuty ? QString("%1%").arg(dutyPct, 0, 'f', 1) : "--");
        setCell(11, hasThd ? QString("%1%").arg(thdPct, 0, 'f', 2) : "--",
                hasThd ? (thdPct > 8.0 ? QColor("#f43f5e") : (thdPct < 3.0 ? QColor("#34d399") : QColor("#fbbf24"))) : QColor());
        setCell(12, hasEff ? QString("%1%").arg(effPct, 0, 'f', 2) : "--",
                hasEff ? (effPct >= 85.0 ? QColor("#34d399") : (effPct < 70.0 ? QColor("#f43f5e") : QColor("#fbbf24"))) : QColor());
        MeasRow mr;
        mr.signalKey = key;
        mr.baseName = baseName;
        mr.stepLabel = stepLabel;
        mr.unit = unit;
        mr.hasParamValue = parseStepParamValue(stepLabel, mr.paramName, mr.paramValue);
        mr.rms = rmsV;
        mr.mean = meanV;
        mr.minV = minV;
        mr.maxV = maxV;
        mr.vpp = vpp;
        mr.riseT = riseT;
        mr.fallT = fallT;
        mr.freqHz = freqHz;
        mr.dutyPct = dutyPct;
        mr.thdPct = thdPct;
        mr.effPct = effPct;
        mr.hasRise = hasRise;
        mr.hasFall = hasFall;
        mr.hasDuty = hasDuty;
        mr.hasThd = hasThd;
        mr.hasEff = hasEff;
        m_lastMeasRows.append(mr);
        ++evaluatedRows;
    }

    if (m_measSummaryLabel) {
        QString sum = QString("%1 rows  |  %2 %3")
            .arg(evaluatedRows)
            .arg(distinctSteps.size())
            .arg(distinctSteps.size() == 1 ? "run" : ".step runs");
        if (useCursorGate) sum += "  |  [C1–C2]";
        if (!pinBase.isEmpty() && !poutBase.isEmpty()) sum += QString("  |  η = %1/%2").arg(poutBase, pinBase);
        m_measSummaryLabel->setText(sum);
    }
}

bool WaveformViewer::exportMeasurementsCsv(const QString& filePath) {
    if (!m_measTable) return false;
    if (m_measTable->rowCount() == 0) {
        refreshMeasSelectors();
        refreshMeasurementsTable();
    }
    QString outPath = filePath;
    if (outPath.isEmpty()) {
        outPath = QFileDialog::getSaveFileName(this, "Export .meas Table to CSV",
                                               "vioraeda_measurements.csv", "CSV Files (*.csv)");
    }
    if (outPath.isEmpty()) return false;

    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) return false;
    QTextStream ts(&f);

    auto csvEsc = [](const QString& s) -> QString {
        if (s.contains(',') || s.contains('"') || s.contains('\n')) {
            QString q = s;
            q.replace('"', QStringLiteral("\"\""));
            return QStringLiteral("\"") + q + QStringLiteral("\"");
        }
        return s;
    };

    const int cols = m_measTable->columnCount();
    QStringList hdrs;
    for (int c = 0; c < cols; ++c) {
        auto* hi = m_measTable->horizontalHeaderItem(c);
        hdrs << csvEsc(hi ? hi->text() : QString("Col%1").arg(c));
    }
    ts << hdrs.join(',') << "\n";

    for (int r = 0; r < m_measTable->rowCount(); ++r) {
        QStringList cells;
        for (int c = 0; c < cols; ++c) {
            auto* ci = m_measTable->item(r, c);
            cells << csvEsc(ci ? ci->text() : QString());
        }
        ts << cells.join(',') << "\n";
    }
    return true;
}

void WaveformViewer::onExportMeasCsvRequested() {
    exportMeasurementsCsv(QString());
}

void WaveformViewer::onCopyMeasTsvRequested() {
    if (!m_measTable) return;
    const int cols = m_measTable->columnCount();
    QStringList lines;
    QStringList hdrs;
    for (int c = 0; c < cols; ++c) {
        auto* hi = m_measTable->horizontalHeaderItem(c);
        hdrs << (hi ? hi->text() : QString());
    }
    lines << hdrs.join('\t');
    for (int r = 0; r < m_measTable->rowCount(); ++r) {
        QStringList cells;
        for (int c = 0; c < cols; ++c) {
            auto* ci = m_measTable->item(r, c);
            cells << (ci ? ci->text() : QString());
        }
        lines << cells.join('\t');
    }
    if (auto* cb = QApplication::clipboard()) {
        cb->setText(lines.join('\n'));
    }
}


void WaveformViewer::emitCrossProbeForSignal(const QString& signalName) {
    QString targetType, targetId;
    if (extractCrossProbeTarget(signalName, targetType, targetId)) {
        Q_EMIT signalCrossProbeRequested(targetType, targetId);
    }
}

void WaveformViewer::setHighlightedSignal(const QString& netOrSignalName) {
    const QString query = netOrSignalName.trimmed();
    if (m_highlightedNetOrSignal.compare(query, Qt::CaseInsensitive) == 0 && !query.isEmpty()) {
        return;
    }
    m_highlightedNetOrSignal = query;

    // First pass: check if any plotted series matches query
    bool anyMatch = false;
    if (!query.isEmpty()) {
        for (auto* pane : m_panes) {
            if (!pane || !pane->chart) continue;
            for (auto* absSeries : pane->chart->series()) {
                if (signalMatchesCrossProbeQuery(absSeries->name(), query)) {
                    anyMatch = true;
                    break;
                }
            }
            if (anyMatch) break;
        }
    }

    for (auto* pane : m_panes) {
        if (!pane || !pane->chart) continue;
        QString matchedLabel;
        QColor matchedColor("#38bdf8");

        for (auto* absSeries : pane->chart->series()) {
            auto* ls = qobject_cast<QLineSeries*>(absSeries);
            if (!ls) continue;
            const QString sName = ls->name();
            const QString key = findSignalKeyByAlias(m_signals.keys(), sName);
            const double baseWidth = (!key.isEmpty() && m_signals.contains(key)) ? m_signals[key].lineWidth : 1.5;
            const Qt::PenStyle baseStyle = (!key.isEmpty() && m_signals.contains(key)) ? m_signals[key].penStyle : ls->pen().style();
            const bool isPhase = sName.endsWith(" (Phase)", Qt::CaseInsensitive);

            QPen pen = ls->pen();
            QColor col = pen.color();
            if (!anyMatch) {
                col.setAlpha(isPhase ? 195 : 255);
                pen.setColor(col);
                pen.setWidthF(isPhase ? std::max(1.2, baseWidth * 0.8) : baseWidth);
                pen.setStyle(isPhase ? Qt::DashLine : baseStyle);
            } else if (signalMatchesCrossProbeQuery(sName, query)) {
                col.setAlpha(255);
                pen.setColor(col);
                pen.setWidthF(std::max(3.0, baseWidth + 1.4));
                if (matchedLabel.isEmpty() && !isPhase) {
                    matchedLabel = sName;
                    matchedColor = col;
                }
            } else {
                col.setAlpha(isPhase ? 45 : 75);
                pen.setColor(col);
                pen.setWidthF(std::max(1.0, baseWidth * 0.85));
            }
            ls->setPen(pen);
        }

        if (pane->view) {
            if (!matchedLabel.isEmpty()) {
                pane->view->setCrossProbeBadge(QString("Cross-Probe: %1").arg(matchedLabel), matchedColor);
            } else {
                pane->view->setCrossProbeBadge(QString());
            }
        }
    }
}

bool WaveformViewer::focusSignalByNet(const QString& netOrSignalName) {
    const QString query = netOrSignalName.trimmed();
    if (query.isEmpty() || !m_nodeList) return false;

    QString matchedKey;
    QListWidgetItem* matchedItem = nullptr;
    for (int i = 0; i < m_nodeList->count(); ++i) {
        QListWidgetItem* it = m_nodeList->item(i);
        if (!it) continue;
        if (signalMatchesCrossProbeQuery(it->text(), query)) {
            matchedKey = findSignalKeyByAlias(m_signals.keys(), it->text());
            matchedItem = it;
            break;
        }
    }
    if (matchedKey.isEmpty() || !matchedItem) return false;

    bool needsPlot = false;
    if (matchedItem->checkState() != Qt::Checked) {
        m_nodeList->blockSignals(true);
        matchedItem->setCheckState(Qt::Checked);
        updateNodeItemStyle(matchedItem);
        m_nodeList->blockSignals(false);
        needsPlot = true;
    }

    m_nodeList->setCurrentItem(matchedItem);
    m_activeSeriesName = matchedKey;

    if (m_signals.contains(matchedKey)) {
        const int pi = m_signals[matchedKey].paneIndex;
        if (pi >= 0 && pi < m_panes.size()) {
            setFocusedPaneIndex(pi);
        }
    }

    if (needsPlot) {
        updatePlot(false);
    }
    setHighlightedSignal(matchedKey);
    if (m_cursorsEnabled) {
        updateCursors();
    } else {
        updateZoomAnalysis();
    }
    return true;
}


namespace {

class MeasCurveView : public QChartView {
public:
    struct PointMarker {
        double x = 0.0;
        double y = 0.0;
        QString label;
        QColor color;
        QAbstractSeries* series = nullptr;
        bool isOptimal = false;
    };

    explicit MeasCurveView(QChart* chart, QWidget* parent = nullptr)
        : QChartView(chart, parent) {
        setRenderHint(QPainter::Antialiasing, true);
    }

    void setOverlay(const QVector<PointMarker>& markers, const QString& hudText) {
        m_markers = markers;
        m_hudText = hudText;
        viewport()->update();
    }

protected:
    void drawForeground(QPainter* painter, const QRectF& rect) override {
        QChartView::drawForeground(painter, rect);
        if (!chart() || chart()->series().isEmpty()) return;
        const QRectF pa = chart()->plotArea();
        if (!pa.isValid()) return;

        painter->save();
        painter->setClipRect(pa);
        QFont f("Monospace");
        f.setPixelSize(10);
        f.setBold(true);
        painter->setFont(f);
        const QFontMetrics fm(f);

        QVector<QRectF> placedBadges;
        for (const auto& m : m_markers) {
            QAbstractSeries* ser = m.series ? m.series : chart()->series().first();
            const QPointF pt = chart()->mapToPosition(QPointF(m.x, m.y), ser);
            if (!pa.adjusted(-4, -4, 4, 4).contains(pt)) continue;

            if (m.isOptimal) {
                QColor stem = m.color;
                stem.setAlpha(140);
                painter->setPen(QPen(stem, 1.3, Qt::DashLine));
                painter->drawLine(QPointF(pt.x(), pt.y()), QPointF(pt.x(), pa.bottom()));
            }

            // Data point node
            painter->setPen(QPen(QColor("#090b0f"), 1.3));
            painter->setBrush(m.color);
            const qreal r = m.isOptimal ? 5.0 : 3.4;
            painter->drawEllipse(pt, r, r);

            if (m.isOptimal && !m.label.isEmpty()) {
                const qreal tw = fm.horizontalAdvance(m.label) + 12.0;
                const qreal th = 18.0;
                qreal lx = std::clamp(pt.x() - tw * 0.5, pa.left() + 6.0, pa.right() - tw - 6.0);
                qreal ly = (pt.y() - th - 10.0 >= pa.top() + 4.0) ? (pt.y() - th - 10.0) : (pt.y() + 10.0);
                QRectF badge(lx, ly, tw, th);
                for (const QRectF& prev : placedBadges) {
                    if (badge.intersects(prev.adjusted(-2, -2, 2, 2))) {
                        badge.moveTop(std::min(pa.bottom() - th - 4.0, prev.bottom() + 4.0));
                    }
                }
                placedBadges.append(badge);

                painter->setPen(QPen(m.color, 1.1));
                painter->setBrush(QColor(12, 16, 23, 232));
                painter->drawRoundedRect(badge, 4.0, 4.0);
                painter->setPen(m.color);
                painter->drawText(badge, Qt::AlignCenter, m.label);
            }
        }

        if (!m_hudText.isEmpty()) {
            const qreal hw = std::min(pa.width() - 16.0, fm.horizontalAdvance(m_hudText) + 20.0);
            const qreal hh = 22.0;
            const QRectF hud(pa.right() - hw - 8.0, pa.top() + 8.0, hw, hh);
            painter->setPen(QPen(QColor(52, 211, 153, 140), 1.0));
            painter->setBrush(QColor(12, 16, 23, 232));
            painter->drawRoundedRect(hud, 5.0, 5.0);
            painter->setPen(QColor("#e2e8f0"));
            painter->drawText(hud.adjusted(8, 0, -8, 0), Qt::AlignCenter,
                              fm.elidedText(m_hudText, Qt::ElideRight, static_cast<int>(hw - 16)));
        }
        painter->restore();
    }

private:
    QVector<PointMarker> m_markers;
    QString m_hudText;
};

} // namespace

void WaveformViewer::onPlotMeasCurveRequested() {
    if (m_lastMeasRows.isEmpty()) {
        refreshMeasSelectors();
        refreshMeasurementsTable();
    }
    if (m_lastMeasRows.isEmpty()) return;

    const QVector<MeasRow> rowsSnapshot = m_lastMeasRows;
    QStringList baseSignals;
    bool anyEff = false, anyThd = false;
    for (const auto& r : rowsSnapshot) {
        if (!baseSignals.contains(r.baseName)) baseSignals.append(r.baseName);
        if (r.hasEff) anyEff = true;
        if (r.hasThd) anyThd = true;
    }

    auto* dlg = new QDialog(this);
    dlg->setObjectName("measCurveDialog");
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle("Parametric .meas vs. .step Curve");

    PCBTheme* theme = ThemeManager::theme();
    const bool isDark = !theme || theme->type() != PCBTheme::Light;
    const QString bgPanel = isDark ? "#14161b" : "#ffffff";
    const QString bgCard = isDark ? "#1b1f27" : "#f1f5f9";
    const QString borderCol = isDark ? "#2d3340" : "#cbd5e1";
    const QString textMain = isDark ? "#f1f5f9" : "#0f172a";
    const QString textMuted = isDark ? "#94a3b8" : "#475569";

    dlg->setStyleSheet(QString(
        "QDialog { background: %1; color: %2; }"
        "QLabel { color: %2; background: transparent; }"
        "QComboBox { background: %3; color: %2; border: 1px solid %4; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
    ).arg(bgPanel, textMain, bgCard, borderCol));

    auto* root = new QVBoxLayout(dlg);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    // Top control bar
    auto* ctrl = new QHBoxLayout();
    ctrl->setSpacing(8);
    auto* titleLbl = new QLabel("<b>.meas vs. .step Parametric Curve</b>", dlg);
    titleLbl->setStyleSheet("font-size: 12px; color: #38bdf8;");
    ctrl->addWidget(titleLbl);
    ctrl->addStretch();

    ctrl->addWidget(new QLabel("Signal:", dlg));
    auto* sigCombo = new QComboBox(dlg);
    for (const QString& b : baseSignals) sigCombo->addItem(b, b);
    ctrl->addWidget(sigCombo);

    enum MetricId { M_NONE = 0, M_EFF, M_THD, M_RMS, M_MEAN, M_VPP, M_RISE, M_FALL, M_FREQ, M_DUTY };
    auto populateMetricCombo = [](QComboBox* cb, bool includeNone) {
        if (includeNone) cb->addItem("None", M_NONE);
        cb->addItem("Efficiency %", M_EFF);
        cb->addItem("THD %", M_THD);
        cb->addItem("RMS", M_RMS);
        cb->addItem("Mean", M_MEAN);
        cb->addItem("Pk-Pk", M_VPP);
        cb->addItem("Rise (10–90%)", M_RISE);
        cb->addItem("Fall (90–10%)", M_FALL);
        cb->addItem("Frequency", M_FREQ);
        cb->addItem("Duty %", M_DUTY);
    };

    ctrl->addWidget(new QLabel("Y1:", dlg));
    auto* y1Combo = new QComboBox(dlg);
    populateMetricCombo(y1Combo, false);
    if (anyEff) y1Combo->setCurrentIndex(y1Combo->findData(M_EFF));
    else if (anyThd) y1Combo->setCurrentIndex(y1Combo->findData(M_THD));
    else y1Combo->setCurrentIndex(y1Combo->findData(M_RMS));
    ctrl->addWidget(y1Combo);

    ctrl->addWidget(new QLabel("Y2 Overlay:", dlg));
    auto* y2Combo = new QComboBox(dlg);
    populateMetricCombo(y2Combo, true);
    if (anyEff && anyThd) y2Combo->setCurrentIndex(y2Combo->findData(M_THD));
    else y2Combo->setCurrentIndex(0);
    ctrl->addWidget(y2Combo);
    root->addLayout(ctrl);

    // KPI summary cards
    auto* kpiRow = new QHBoxLayout();
    kpiRow->setSpacing(8);
    auto makeCard = [&](const QString& cap, QLabel*& valOut) {
        auto* c = new QFrame(dlg);
        c->setStyleSheet(QString("QFrame { background: %1; border: 1px solid %2; border-radius: 5px; }").arg(bgCard, borderCol));
        auto* cl = new QVBoxLayout(c);
        cl->setContentsMargins(10, 5, 10, 5);
        cl->setSpacing(1);
        auto* clbl = new QLabel(cap, c);
        clbl->setStyleSheet(QString("font-size: 9px; font-weight: 700; color: %1; border: none;").arg(textMuted));
        valOut = new QLabel("---", c);
        valOut->setStyleSheet(QString("font-family: monospace; font-size: 12px; font-weight: 700; color: %1; border: none;").arg(textMain));
        cl->addWidget(clbl);
        cl->addWidget(valOut);
        kpiRow->addWidget(c, 1);
    };
    QLabel *kpiOpt1 = nullptr, *kpiWorst1 = nullptr, *kpiOpt2 = nullptr;
    makeCard("OPTIMAL OPERATING POINT (Y1)", kpiOpt1);
    makeCard("EXTREME / WORST (Y1)", kpiWorst1);
    makeCard("OVERLAY OPTIMAL (Y2)", kpiOpt2);
    root->addLayout(kpiRow);

    auto* chart = new QChart();
    chart->setTheme(isDark ? QChart::ChartThemeDark : QChart::ChartThemeLight);
    chart->setBackgroundBrush(QBrush(QColor(bgPanel)));
    chart->setPlotAreaBackgroundBrush(QBrush(isDark ? QColor("#0c0e12") : QColor("#f8fafc")));
    chart->setPlotAreaBackgroundVisible(true);
    chart->setMargins(QMargins(6, 6, 10, 6));
    chart->legend()->setVisible(true);
    chart->legend()->setAlignment(Qt::AlignBottom);
    chart->legend()->setLabelColor(QColor(textMain));

    auto* curveView = new MeasCurveView(chart, dlg);
    curveView->setMinimumHeight(340);
    root->addWidget(curveView, 1);

    const QColor axisText = isDark ? QColor("#cbd5e1") : QColor("#334155");
    const QColor gridCol = isDark ? QColor("#1f2430") : QColor("#e2e8f0");

    auto extractMetric = [](const MeasRow& r, int mId, double& val, QString& unit, bool& lowerIsBetter) -> bool {
        lowerIsBetter = false;
        switch (mId) {
        case M_EFF:  val = r.effPct;  unit = "%";      return r.hasEff;
        case M_THD:  val = r.thdPct;  unit = "%";      lowerIsBetter = true; return r.hasThd;
        case M_RMS:  val = r.rms;     unit = r.unit;   return true;
        case M_MEAN: val = r.mean;    unit = r.unit;   return true;
        case M_VPP:  val = r.vpp;     unit = r.unit;   return true;
        case M_RISE: val = r.riseT;   unit = "s";      lowerIsBetter = true; return r.hasRise;
        case M_FALL: val = r.fallT;   unit = "s";      lowerIsBetter = true; return r.hasFall;
        case M_FREQ: val = r.freqHz;  unit = "Hz";     return r.freqHz > 0.0;
        case M_DUTY: val = r.dutyPct; unit = "%";      return r.hasDuty;
        default: return false;
        }
    };

    auto fmtMetric = [](double val, const QString& unit) -> QString {
        if (unit == "%") return QString("%1%").arg(val, 0, 'f', 2);
        return SiFormatter::format(val, unit);
    };

    auto rebuildCurve = [=]() {
        const QString selBase = sigCombo->currentData().toString();
        const int m1 = y1Combo->currentData().toInt();
        const int m2 = y2Combo->currentData().toInt();

        QVector<MeasRow> filtered;
        QString paramName = "Step Index";
        for (const auto& r : rowsSnapshot) {
            if (r.baseName.compare(selBase, Qt::CaseInsensitive) == 0) {
                filtered.append(r);
                if (r.hasParamValue && !r.paramName.isEmpty()) paramName = r.paramName;
            }
        }
        // Sort ascending by numeric step parameter when available
        std::sort(filtered.begin(), filtered.end(), [](const MeasRow& a, const MeasRow& b) {
            if (a.hasParamValue && b.hasParamValue) return a.paramValue < b.paramValue;
            return a.stepLabel < b.stepLabel;
        });

        chart->removeAllSeries();
        for (QAbstractAxis* ax : chart->axes()) {
            chart->removeAxis(ax);
            delete ax;
        }

        struct Pt { double x; double y; QString stepLbl; };
        QVector<Pt> pts1, pts2;
        QString u1, u2;
        bool low1 = false, low2 = false;
        for (int i = 0; i < filtered.size(); ++i) {
            const auto& r = filtered[i];
            const double xv = r.hasParamValue ? r.paramValue : static_cast<double>(i + 1);
            const QString sLbl = r.stepLabel.isEmpty() ? QString("#%1").arg(i + 1) : r.stepLabel;
            double v1 = 0.0, v2 = 0.0;
            if (extractMetric(r, m1, v1, u1, low1)) pts1.append({xv, v1, sLbl});
            if (m2 != M_NONE && m2 != m1 && extractMetric(r, m2, v2, u2, low2)) pts2.append({xv, v2, sLbl});
        }
        if (pts1.isEmpty()) {
            kpiOpt1->setText("No valid points");
            kpiWorst1->setText("---");
            kpiOpt2->setText("---");
            curveView->setOverlay({}, QString());
            return;
        }

        double xMin = pts1.first().x, xMax = pts1.last().x;
        if (xMax <= xMin) { xMin -= 1.0; xMax += 1.0; }
        const double xPad = (xMax - xMin) * 0.08;

        auto* ax = new QCategoryAxis();
        ax->setTitleText(paramName);
        ax->setTitleBrush(QBrush(axisText));
        ax->setLabelsColor(axisText);
        ax->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
        ax->setRange(xMin - xPad, xMax + xPad);
        chart->addAxis(ax, Qt::AlignBottom);
        updateCategoryAxis(ax, xMin - xPad, xMax + xPad, "");

        auto addCurveSeries = [&](const QVector<Pt>& pts, const QString& title, const QString& unit,
                                  const QColor& col, Qt::PenStyle penStyle, Qt::Alignment yAlign) -> QLineSeries* {
            auto* ser = new QLineSeries();
            ser->setName(title);
            ser->setPen(QPen(col, 2.2, penStyle));
            double yMin = 1e30, yMax = -1e30;
            for (const auto& p : pts) {
                ser->append(p.x, p.y);
                yMin = std::min(yMin, p.y);
                yMax = std::max(yMax, p.y);
            }
            const double ySpan = std::max(1e-6, yMax - yMin);
            const double yPad = ySpan * 0.16;
            chart->addSeries(ser);
            ser->attachAxis(ax);

            auto* ay = new QCategoryAxis();
            ay->setTitleText(title);
            ay->setTitleBrush(QBrush(col));
            ay->setLabelsColor(col);
            ay->setGridLinePen(QPen(gridCol, 1, Qt::DotLine));
            ay->setGridLineVisible(yAlign == Qt::AlignLeft);
            ay->setRange(yMin - yPad, yMax + yPad);
            chart->addAxis(ay, yAlign);
            ser->attachAxis(ay);
            updateCategoryAxis(ay, yMin - yPad, yMax + yPad, unit);
            return ser;
        };

        const QColor col1("#34d399");
        const QColor col2("#fbbf24");
        QLineSeries* ser1 = addCurveSeries(pts1, y1Combo->currentText(), u1, col1, Qt::SolidLine, Qt::AlignLeft);
        QLineSeries* ser2 = pts2.isEmpty() ? nullptr
            : addCurveSeries(pts2, y2Combo->currentText(), u2, col2, Qt::DashLine, Qt::AlignRight);

        // Find optimal & extreme points for Y1 (and Y2)
        int opt1Idx = 0, worst1Idx = 0;
        for (int i = 1; i < pts1.size(); ++i) {
            if (low1 ? (pts1[i].y < pts1[opt1Idx].y) : (pts1[i].y > pts1[opt1Idx].y)) opt1Idx = i;
            if (low1 ? (pts1[i].y > pts1[worst1Idx].y) : (pts1[i].y < pts1[worst1Idx].y)) worst1Idx = i;
        }
        const QString opt1Verb = low1 ? "Min" : "Peak";
        const QString worst1Verb = low1 ? "Max" : "Min";
        kpiOpt1->setText(QString("%1 %2  @ %3").arg(opt1Verb, fmtMetric(pts1[opt1Idx].y, u1), pts1[opt1Idx].stepLbl));
        kpiOpt1->setStyleSheet("font-family: monospace; font-size: 12px; font-weight: 700; color: #34d399; border: none;");
        kpiWorst1->setText(QString("%1 %2  @ %3").arg(worst1Verb, fmtMetric(pts1[worst1Idx].y, u1), pts1[worst1Idx].stepLbl));

        QVector<MeasCurveView::PointMarker> markers;
        for (int i = 0; i < pts1.size(); ++i) {
            const bool isOpt = (i == opt1Idx);
            const QString lbl = isOpt
                ? QString("%1 %2 @ %3").arg(opt1Verb, fmtMetric(pts1[i].y, u1), pts1[i].stepLbl)
                : QString();
            markers.append({pts1[i].x, pts1[i].y, lbl, col1, ser1, isOpt});
        }

        QString hud = QString("%1: %2 %3 @ %4").arg(selBase, opt1Verb, fmtMetric(pts1[opt1Idx].y, u1), pts1[opt1Idx].stepLbl);
        if (!pts2.isEmpty() && ser2) {
            int opt2Idx = 0;
            for (int i = 1; i < pts2.size(); ++i) {
                if (low2 ? (pts2[i].y < pts2[opt2Idx].y) : (pts2[i].y > pts2[opt2Idx].y)) opt2Idx = i;
            }
            const QString opt2Verb = low2 ? "Min" : "Peak";
            kpiOpt2->setText(QString("%1 %2  @ %3").arg(opt2Verb, fmtMetric(pts2[opt2Idx].y, u2), pts2[opt2Idx].stepLbl));
            kpiOpt2->setStyleSheet("font-family: monospace; font-size: 12px; font-weight: 700; color: #fbbf24; border: none;");
            hud += QString("  |  %1 %2 @ %3").arg(y2Combo->currentText(), fmtMetric(pts2[opt2Idx].y, u2), pts2[opt2Idx].stepLbl);

            for (int i = 0; i < pts2.size(); ++i) {
                const bool isOpt = (i == opt2Idx);
                const QString lbl = isOpt
                    ? QString("%1 %2 @ %3").arg(opt2Verb, fmtMetric(pts2[i].y, u2), pts2[i].stepLbl)
                    : QString();
                markers.append({pts2[i].x, pts2[i].y, lbl, col2, ser2, isOpt});
            }
        } else {
            kpiOpt2->setText("None selected");
            kpiOpt2->setStyleSheet(QString("font-family: monospace; font-size: 12px; font-weight: 700; color: %1; border: none;").arg(textMuted));
        }

        curveView->setOverlay(markers, hud);
    };

    connect(sigCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildCurve);
    connect(y1Combo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildCurve);
    connect(y2Combo, QOverload<int>::of(&QComboBox::currentIndexChanged), dlg, rebuildCurve);

    rebuildCurve();
    dlg->resize(860, 520);
    dlg->show();
}
