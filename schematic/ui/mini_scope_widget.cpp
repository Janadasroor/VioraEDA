/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mini_scope_widget.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QFileDialog>
#include <QFile>
#include <QTextStream>
#include <QApplication>
#include <QClipboard>
#include <QRubberBand>
#include <algorithm>
#include <cmath>
#include <QRegularExpression>

namespace {
constexpr int kTopBarH = 26;
constexpr int kSidebarW = 152;

QString formatValueSI(double val, const QString& unit) {
    const double absVal = std::abs(val);
    if (absVal < 1e-18) return "0" + unit;

    static const struct { double mult; const char* sym; } suffixes[] = {
        {1e12, "T"}, {1e9, "G"}, {1e6, "M"}, {1e3, "k"},
        {1.0, ""},
        {1e-3, "m"}, {1e-6, "µ"}, {1e-9, "n"}, {1e-12, "p"}, {1e-15, "f"}
    };

    for (const auto& s : suffixes) {
        if (absVal >= s.mult * 0.999) {
            QString num = QString::number(val / s.mult, 'f', 2).remove(QRegularExpression("\\.?0+$"));
            return num + QString::fromUtf8(s.sym) + unit;
        }
    }
    return QString::number(val, 'g', 4) + unit;
}

QString unitForTrace(const QString& name) {
    const QString n = name.trimmed();
    if (n.startsWith("I(", Qt::CaseInsensitive)) return "A";
    if (n.startsWith("V(", Qt::CaseInsensitive)) return "V";
    if (n.startsWith("I", Qt::CaseInsensitive) && n.contains("(")) return "A";
    if (n.startsWith("V", Qt::CaseInsensitive) && n.contains("(")) return "V";
    return "V";
}

void drawPillBadge(QPainter& painter, const QRectF& rect, const QColor& bg, const QColor& border, const QColor& textColor, const QString& text, const QFont& font) {
    painter.save();
    painter.setBrush(bg);
    painter.setPen(QPen(border, 1.0));
    painter.drawRoundedRect(rect, 4.0, 4.0);
    painter.setPen(textColor);
    painter.setFont(font);
    painter.drawText(rect, Qt::AlignCenter, text);
    painter.restore();
}

double interpolateY(const QVector<QPointF>& pts, double t) {
    if (pts.isEmpty()) return 0.0;
    if (t <= pts.first().x()) return pts.first().y();
    if (t >= pts.last().x()) return pts.last().y();

    auto it = std::lower_bound(pts.begin(), pts.end(), t,
                               [](const QPointF& p, double val) { return p.x() < val; });
    if (it == pts.begin()) return it->y();
    if (it == pts.end()) return pts.last().y();
    const QPointF& p1 = *(it - 1);
    const QPointF& p2 = *it;
    const double dx = p2.x() - p1.x();
    if (dx <= 1e-18) return p2.y();
    const double alpha = (t - p1.x()) / dx;
    return p1.y() + alpha * (p2.y() - p1.y());
}
} // namespace

MiniScopeWidget::MiniScopeWidget(QWidget* parent) : QWidget(parent) {
    setObjectName("MiniScopeWidget");
    setBackgroundRole(QPalette::Base);
    setAutoFillBackground(true);
    setMinimumSize(460, 300);
    setMouseTracking(true);
    setStyleSheet("background-color: #070a10; border: 1px solid #1e293b; border-radius: 6px;");

    m_rubberBand = new QRubberBand(QRubberBand::Rectangle, this);
    m_rubberBand->setStyleSheet("border: 1px dashed #22d3ee; background-color: rgba(34, 211, 238, 42);");
}

QRect MiniScopeWidget::plotRectForSize(const QSize& sz) const {
    const int w = sz.width();
    const int h = sz.height();
    const int graphW = std::max(100, w - kSidebarW);
    const int graphH = std::max(80, h - kTopBarH);
    return QRect(0, kTopBarH, graphW, graphH);
}

void MiniScopeWidget::setChannelScaleOffset(const QString& channel, double voltsPerDiv, double offsetDiv) {
    m_channelTransforms[channel] = {std::max(1e-9, voltsPerDiv), offsetDiv};
    if (m_traces.contains(channel)) {
        calculateMeasurements(channel, m_traces[channel].points);
    }
    emitCursorUpdates();
    update();
}

double MiniScopeWidget::divToUnit(const QString& channel, double yDiv) const {
    const auto it = m_channelTransforms.constFind(channel);
    if (it == m_channelTransforms.constEnd()) return yDiv;
    return (yDiv - it->offsetDiv) * it->voltsPerDiv;
}

double MiniScopeWidget::unitToDiv(const QString& channel, double val) const {
    const auto it = m_channelTransforms.constFind(channel);
    if (it == m_channelTransforms.constEnd()) return val;
    return (val / std::max(1e-9, it->voltsPerDiv)) + it->offsetDiv;
}

QString MiniScopeWidget::resolveCursorChannel() const {
    if (!m_cursorChannel.isEmpty() && m_traces.contains(m_cursorChannel) && !m_traces[m_cursorChannel].points.isEmpty()) {
        return m_cursorChannel;
    }
    for (auto it = m_traces.constBegin(); it != m_traces.constEnd(); ++it) {
        if (!it.value().points.isEmpty()) return it.key();
    }
    return m_cursorChannel.isEmpty() ? QStringLiteral("CH1") : m_cursorChannel;
}

void MiniScopeWidget::setCursorChannel(const QString& channel) {
    if (m_cursorChannel == channel) return;
    m_cursorChannel = channel;
    emitCursorUpdates();
    update();
}

MiniScopeWidget::CursorMeasurements MiniScopeWidget::computeCursorMeasurements() const {
    CursorMeasurements m;
    const QString ch = resolveCursorChannel();
    m.channel = ch;

    const double t1 = std::min(m_timeCursorA, m_timeCursorB);
    const double t2 = std::max(m_timeCursorA, m_timeCursorB);
    m.dt = std::abs(m_timeCursorB - m_timeCursorA);
    m.freq = (m.dt > 1e-15) ? (1.0 / m.dt) : 0.0;

    const double vYA = divToUnit(ch, m_voltCursorA);
    const double vYB = divToUnit(ch, m_voltCursorB);
    m.dvCursors = std::abs(vYA - vYB);

    if (!m_traces.contains(ch) || m_traces[ch].points.isEmpty()) {
        return m;
    }

    const auto& pts = m_traces[ch].points;
    const double yDivX1 = interpolateY(pts, m_timeCursorA);
    const double yDivX2 = interpolateY(pts, m_timeCursorB);
    m.valAtX1 = divToUnit(ch, yDivX1);
    m.valAtX2 = divToUnit(ch, yDivX2);
    m.deltaAtX = m.valAtX2 - m.valAtX1;

    // Build exact windowed polyline [t1, t2] with interpolated endpoints for trapezoidal integration
    const double wStart = std::max(t1, pts.first().x());
    const double wEnd   = std::min(t2, pts.last().x());
    if (wEnd <= wStart + 1e-18) {
        m.minVal = m.maxVal = m.mean = m.valAtX1;
        m.rms = std::abs(m.valAtX1);
        m.vpp = 0.0;
        m.hasWindowStats = true;
        return m;
    }

    QVector<QPointF> seg;
    seg.reserve(256);
    seg.append(QPointF(wStart, divToUnit(ch, interpolateY(pts, wStart))));

    auto it = std::upper_bound(pts.begin(), pts.end(), wStart,
                               [](double val, const QPointF& p) { return val < p.x(); });
    for (; it != pts.end() && it->x() < wEnd; ++it) {
        seg.append(QPointF(it->x(), divToUnit(ch, it->y())));
    }
    seg.append(QPointF(wEnd, divToUnit(ch, interpolateY(pts, wEnd))));

    double minV = seg.first().y();
    double maxV = seg.first().y();
    double integralMean = 0.0;
    double integralSq = 0.0;
    double totalT = 0.0;

    for (int i = 1; i < seg.size(); ++i) {
        const double dtSeg = seg[i].x() - seg[i - 1].x();
        const double v0 = seg[i - 1].y();
        const double v1 = seg[i].y();
        minV = std::min(minV, v1);
        maxV = std::max(maxV, v1);
        if (dtSeg > 0.0) {
            // Exact linear-segment integral for mean and RMS
            integralMean += 0.5 * (v0 + v1) * dtSeg;
            integralSq   += ((v0 * v0 + v0 * v1 + v1 * v1) / 3.0) * dtSeg;
            totalT += dtSeg;
        }
    }

    m.minVal = minV;
    m.maxVal = maxV;
    m.vpp = maxV - minV;
    if (totalT > 1e-18) {
        m.mean = integralMean / totalT;
        m.rms = std::sqrt(std::max(0.0, integralSq / totalT));
    } else {
        m.mean = seg.first().y();
        m.rms = std::abs(seg.first().y());
    }
    m.hasWindowStats = true;
    return m;
}

void MiniScopeWidget::emitCursorUpdates() {
    const CursorMeasurements m = computeCursorMeasurements();
    Q_EMIT cursorsChanged(m.dt, m.freq, m.dvCursors);
    Q_EMIT cursorMeasurementsChanged(m);
}

void MiniScopeWidget::ensureCursorsInView() {
    if (m_cursorMode == CursorNone) return;

    double timeSpan = std::max(1e-9, m_maxX - m_minX);
    bool changed = false;

    if (!m_cursorsInitialized || m_timeCursorA < m_minX || m_timeCursorA > m_maxX) {
        m_timeCursorA = m_minX + 0.25 * timeSpan;
        changed = true;
    }
    if (!m_cursorsInitialized || m_timeCursorB < m_minX || m_timeCursorB > m_maxX) {
        m_timeCursorB = m_minX + 0.75 * timeSpan;
        changed = true;
    }

    if (!m_cursorsInitialized || m_voltCursorA < -3.8 || m_voltCursorA > 3.8) {
        m_voltCursorA = 1.5;
        changed = true;
    }
    if (!m_cursorsInitialized || m_voltCursorB < -3.8 || m_voltCursorB > 3.8) {
        m_voltCursorB = -1.5;
        changed = true;
    }

    m_cursorsInitialized = true;

    if (changed) {
        emitCursorUpdates();
    }
}

void MiniScopeWidget::setCursorMode(CursorMode mode) {
    m_cursorMode = mode;
    if (m_cursorMode != CursorNone) {
        ensureCursorsInView();
    }
    emitCursorUpdates();
    Q_EMIT cursorModeChanged(m_cursorMode);
    update();
}

void MiniScopeWidget::setTimebase(double t) {
    if (t > 1e-12) {
        m_timebase = t;
        m_useTimebaseWindow = true;

        double minXData = 0.0;
        bool hasX = false;
        for (const auto& tr : m_traces) {
            if (!tr.points.isEmpty()) {
                if (!hasX) {
                    minXData = tr.points.first().x();
                    hasX = true;
                } else {
                    minXData = std::min(minXData, tr.points.first().x());
                }
            }
        }

        if (hasX) {
            double windowSpan = m_timebase * 10.0;
            m_minX = minXData;
            m_maxX = minXData + windowSpan;
        }
        ensureCursorsInView();
        emitCursorUpdates();
        update();
    }
}

static const QColor s_scopeDefaultColors[8] = {
    QColor("#facc15"), QColor("#22d3ee"), QColor("#e879f9"), QColor("#34d399"),
    QColor("#fb923c"), QColor("#a78bfa"), QColor("#f472b6"), QColor("#38bdf8")
};

MiniScopeWidget::TraceStats MiniScopeWidget::getTraceStats(const QString& channelName) const {
    TraceStats stats;
    if (m_traces.contains(channelName)) {
        const auto& tr = m_traces[channelName];
        if (!tr.points.isEmpty()) {
            stats.minV = tr.minV;
            stats.maxV = tr.maxV;
            stats.meanV = tr.mean;
            stats.rmsV = tr.rms;
            stats.minT = tr.points.first().x();
            stats.maxT = tr.points.last().x();
            stats.hasData = true;
        }
    }
    return stats;
}

MiniScopeWidget::TraceStats MiniScopeWidget::getOverallTraceStats() const {
    TraceStats stats;
    bool first = true;
    for (const auto& tr : m_traces) {
        if (tr.points.isEmpty()) continue;
        if (first) {
            stats.minV = tr.minV;
            stats.maxV = tr.maxV;
            stats.minT = tr.points.first().x();
            stats.maxT = tr.points.last().x();
            stats.hasData = true;
            first = false;
        } else {
            stats.minV = std::min(stats.minV, tr.minV);
            stats.maxV = std::max(stats.maxV, tr.maxV);
            stats.minT = std::min(stats.minT, tr.points.first().x());
            stats.maxT = std::max(stats.maxT, tr.points.last().x());
        }
    }
    return stats;
}

void MiniScopeWidget::appendMultiTraceData(const QMap<QString, QVector<QPointF>>& traces, const QMap<QString, QColor>& colors) {
    for (auto it = traces.begin(); it != traces.end(); ++it) {
        if (it.value().isEmpty()) continue;

        if (!m_traces.contains(it.key())) {
            TraceData data;
            if (colors.contains(it.key())) {
                data.color = colors[it.key()];
            } else {
                int chNum = 1;
                if (it.key().startsWith("CH", Qt::CaseInsensitive)) {
                    chNum = it.key().mid(2).toInt();
                    if (chNum < 1) chNum = 1;
                }
                data.color = s_scopeDefaultColors[(chNum - 1) % 8];
            }
            m_traces[it.key()] = data;
        } else if (colors.contains(it.key())) {
            m_traces[it.key()].color = colors[it.key()];
        }

        auto& target = m_traces[it.key()];
        const auto& newPts = it.value();

        if (!target.points.isEmpty() && !newPts.isEmpty()) {
            if (newPts.first().x() < 1e-12 && target.points.last().x() > 1e-9) {
                target.points.clear();
            } else {
                while (!target.points.isEmpty() && target.points.last().x() >= newPts.first().x()) {
                    target.points.removeLast();
                }
            }
        }

        for (const auto& pt : newPts) {
            if (target.points.isEmpty() || pt.x() >= target.points.last().x()) {
                target.points.append(pt);
            }
        }

        const int maxMiniPoints = 25000;
        if (target.points.size() > maxMiniPoints) {
            target.points.remove(0, target.points.size() - 15000);
        }

        calculateMeasurements(it.key(), target.points);
    }

    double latestTime = 0.0;
    double earliestTime = 1e30;
    bool hasPoints = false;
    for (const auto& trace : m_traces) {
        if (!trace.points.isEmpty()) {
            latestTime = std::max(latestTime, trace.points.last().x());
            earliestTime = std::min(earliestTime, trace.points.first().x());
            hasPoints = true;
        }
    }

    if (hasPoints) {
        double windowSpan = m_timebase * 10.0;
        if (windowSpan < 1e-9) windowSpan = 1e-3;
        
        if (latestTime <= earliestTime + windowSpan) {
            m_minX = earliestTime;
            m_maxX = earliestTime + windowSpan;
        } else {
            m_maxX = latestTime;
            m_minX = std::max(earliestTime, latestTime - windowSpan);
        }
    }

    emitCursorUpdates();
    update();
}

void MiniScopeWidget::setMultiTraceData(const QMap<QString, QVector<QPointF>>& traces, const QMap<QString, QColor>& colors) {
    m_traces.clear();

    m_globalMinY = 0;
    m_globalMaxY = 0;
    bool first = true;

    for (const auto& mem : m_memories) {
        for (const auto& data : mem) {
            if (data.points.isEmpty()) continue;
            if (first) {
                m_globalMinY = data.minV;
                m_globalMaxY = data.maxV;
                m_minX = data.points.first().x();
                m_maxX = data.points.last().x();
                first = false;
            } else {
                m_globalMinY = std::min(m_globalMinY, data.minV);
                m_globalMaxY = std::max(m_globalMaxY, data.maxV);
                m_minX = std::min(m_minX, data.points.first().x());
                m_maxX = std::max(m_maxX, data.points.last().x());
            }
        }
    }

    double minXData = 0.0;
    bool hasX = false;

    for (auto it = traces.begin(); it != traces.end(); ++it) {
        if (it.value().isEmpty()) continue;

        TraceData data;
        data.points = it.value();
        
        if (!hasX) {
            minXData = data.points.first().x();
            hasX = true;
        } else {
            minXData = std::min(minXData, data.points.first().x());
        }

        if (colors.contains(it.key())) {
            data.color = colors[it.key()];
        } else {
            int chNum = 1;
            if (it.key().startsWith("CH", Qt::CaseInsensitive)) {
                chNum = it.key().mid(2).toInt();
                if (chNum < 1) chNum = 1;
            }
            data.color = s_scopeDefaultColors[(chNum - 1) % 8];
        }

        m_traces[it.key()] = data;
        calculateMeasurements(it.key(), m_traces[it.key()].points);
        const auto& stored = m_traces[it.key()];

        if (first) {
            m_globalMinY = stored.minV;
            m_globalMaxY = stored.maxV;
            m_minX = stored.points.first().x();
            m_maxX = stored.points.last().x();
            first = false;
        } else {
            m_globalMinY = std::min(m_globalMinY, stored.minV);
            m_globalMaxY = std::max(m_globalMaxY, stored.maxV);
            m_minX = std::min(m_minX, stored.points.first().x());
            m_maxX = std::max(m_maxX, stored.points.last().x());
        }
    }

    if (hasX) {
        double windowSpan = m_timebase * 10.0;
        if (windowSpan < 1e-9) windowSpan = 1e-3;
        m_minX = minXData;
        m_maxX = minXData + windowSpan;

        if (!m_cursorsInitialized) {
            double timeSpan = std::max(1e-9, m_maxX - m_minX);
            m_timeCursorA = m_minX + 0.25 * timeSpan;
            m_timeCursorB = m_minX + 0.75 * timeSpan;
            m_voltCursorA = 1.5;
            m_voltCursorB = -1.5;
            m_cursorsInitialized = true;
        }
    }

    emitCursorUpdates();
    update();
}

void MiniScopeWidget::setData(const QVector<QPointF>& points) {
    QMap<QString, QVector<QPointF>> traces;
    traces["CH1"] = points;
    setMultiTraceData(traces);
}

void MiniScopeWidget::calculateMeasurements(const QString& name, const QVector<QPointF>& points) {
    if (points.isEmpty()) return;

    double minV = divToUnit(name, points[0].y());
    double maxV = minV;
    double integralMean = 0.0;
    double integralSq = 0.0;
    double totalT = 0.0;

    for (int i = 1; i < points.size(); ++i) {
        const double v0 = divToUnit(name, points[i - 1].y());
        const double v1 = divToUnit(name, points[i].y());
        const double dt = points[i].x() - points[i - 1].x();
        minV = std::min(minV, v1);
        maxV = std::max(maxV, v1);
        if (dt > 0.0) {
            integralMean += 0.5 * (v0 + v1) * dt;
            integralSq   += ((v0 * v0 + v0 * v1 + v1 * v1) / 3.0) * dt;
            totalT += dt;
        }
    }

    m_traces[name].minV = minV;
    m_traces[name].maxV = maxV;
    if (totalT > 1e-18) {
        m_traces[name].mean = integralMean / totalT;
        m_traces[name].rms = std::sqrt(std::max(0.0, integralSq / totalT));
    } else {
        m_traces[name].mean = minV;
        m_traces[name].rms = std::abs(minV);
    }

    int crossings = 0;
    const double avg = (maxV + minV) / 2.0;
    for (int i = 1; i < points.size(); ++i) {
        const double vPrev = divToUnit(name, points[i - 1].y());
        const double vCur  = divToUnit(name, points[i].y());
        if ((vPrev < avg && vCur >= avg) || (vPrev > avg && vCur <= avg)) {
            crossings++;
        }
    }
    const double duration = points.last().x() - points.first().x();
    if (duration > 0 && crossings > 1) {
        m_traces[name].freq = (crossings / 2.0) / duration;
    } else {
        m_traces[name].freq = 0;
    }
}

void MiniScopeWidget::freezeCurrentTraces() {
    if (m_traces.isEmpty()) return;
    
    m_memories.append(m_traces);
    while (m_memories.size() > 5) {
        m_memories.removeFirst();
    }
    
    update();
}

void MiniScopeWidget::clearMemories() {
    m_memories.clear();
    update();
}

void MiniScopeWidget::clear() {
    m_traces.clear();
    emitCursorUpdates();
    update();
}

void MiniScopeWidget::exportToCsv(const QString& filePath) const {
    if (filePath.isEmpty() || m_traces.isEmpty()) return;

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;

    QTextStream out(&file);
    QStringList header;
    header << "Time (s)";
    for (auto it = m_traces.begin(); it != m_traces.end(); ++it) {
        header << it.key();
    }
    out << header.join(",") << "\n";

    if (!m_traces.isEmpty()) {
        const auto& firstPts = m_traces.begin().value().points;
        for (int i = 0; i < firstPts.size(); ++i) {
            QStringList row;
            row << QString::number(firstPts[i].x(), 'g', 10);
            for (auto it = m_traces.begin(); it != m_traces.end(); ++it) {
                if (i < it.value().points.size()) {
                    row << QString::number(divToUnit(it.key(), it.value().points[i].y()), 'g', 8);
                } else {
                    row << "0";
                }
            }
            out << row.join(",") << "\n";
        }
    }
}

void MiniScopeWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    renderToPainter(painter, size());
}

QImage MiniScopeWidget::renderToImage(const QSize& size) {
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor("#070a10"));
    QPainter painter(&image);
    renderToPainter(painter, size);
    return image;
}

void MiniScopeWidget::renderToPainter(QPainter& painter, const QSize& targetSize) {
    painter.setRenderHint(QPainter::Antialiasing, true);

    const int w = targetSize.width();
    const int h = targetSize.height();
    const QRect plot = plotRectForSize(targetSize);
    const int graphW = plot.width();
    const int graphH = plot.height();
    const int plotTop = plot.top();
    const int plotBot = plot.bottom();

    // 1. Deep Studio OLED Background + Sidebar + Top Bezel Bar
    painter.fillRect(0, 0, w, h, QColor("#070a10"));
    painter.fillRect(0, 0, w, kTopBarH, QColor("#0d121c"));
    painter.fillRect(graphW, kTopBarH, w - graphW, h - kTopBarH, QColor("#0b1019"));

    painter.setPen(QPen(QColor("#1e293b"), 1));
    painter.drawLine(0, kTopBarH, w, kTopBarH);
    painter.drawLine(graphW, kTopBarH, graphW, h);

    // 2. Top Bezel Status Strip
    QFont barFont(QStringLiteral("Inter"), 8, QFont::DemiBold);
    QFont barMono(QStringLiteral("Monospace"), 8, QFont::Bold);

    const bool hasSignal = !m_traces.isEmpty();
    const QColor statusColor = hasSignal ? QColor("#10b981") : QColor("#64748b");
    painter.setPen(Qt::NoPen);
    painter.setBrush(statusColor);
    painter.drawEllipse(QPointF(14, kTopBarH / 2.0), 3.2, 3.2);
    painter.setPen(statusColor);
    painter.setFont(barFont);
    QString acqText = hasSignal ? QStringLiteral("TRIG'D") : QStringLiteral("ARMED");
    QColor acqCol = hasSignal ? QColor("#34d399") : QColor("#fbbf24");
    if (m_acqState == AcqArmed) {
        acqText = QStringLiteral("ARMED");
        acqCol = QColor("#fbbf24");
    } else if (m_acqState == AcqTriggered) {
        acqText = QStringLiteral("SINGLE");
        acqCol = QColor("#38bdf8");
    }
    painter.setPen(acqCol);
    painter.drawText(QRect(22, 0, 56, kTopBarH), Qt::AlignVCenter | Qt::AlignLeft, acqText);

    QColor trigColor = QColor("#facc15");
    if (m_traces.contains(m_triggerSource)) trigColor = m_traces[m_triggerSource].color;
    painter.setPen(QColor("#94a3b8"));
    painter.setFont(barFont);
    painter.drawText(QRect(82, 0, 42, kTopBarH), Qt::AlignVCenter | Qt::AlignRight, QStringLiteral("TRIG"));
    painter.setPen(trigColor);
    painter.setFont(barMono);
    const QString slopeGlyph = (m_triggerSlope == TriggerFalling) ? QStringLiteral("↘") : QStringLiteral("↗");
    painter.drawText(QRect(129, 0, 145, kTopBarH), Qt::AlignVCenter | Qt::AlignLeft,
                     QString("%1  %2 %3 div").arg(m_triggerSource, slopeGlyph).arg(m_triggerLevel, 0, 'f', 2));

    const double tbSpan = m_timebase * 10.0;
    painter.setPen(m_xyMode ? QColor("#22d3ee") : QColor("#e2e8f0"));
    painter.setFont(barMono);
    const QString tbSummary = m_xyMode
        ? QStringLiteral("X–Y MODE   •   X: CH1   •   Y: CH2")
        : QString("H: %1/div   •   Span: %2").arg(formatValueSI(m_timebase, "s"), formatValueSI(tbSpan, "s"));
    painter.drawText(QRect(265, 0, std::max(120, graphW - 345), kTopBarH), Qt::AlignCenter, tbSummary);

    if (!m_memories.isEmpty()) {
        drawPillBadge(painter, QRectF(graphW - 76, 4, 68, 18),
                      QColor(56, 189, 248, 28), QColor("#38bdf8"), QColor("#7dd3fc"),
                      QString("MEM: %1").arg(m_memories.size()), QFont("Inter", 7, QFont::Bold));
    }

    painter.setPen(QColor("#94a3b8"));
    painter.setFont(QFont("Inter", 7, QFont::Bold));
    painter.drawText(QRect(graphW + 10, 0, kSidebarW - 20, kTopBarH), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("MEASUREMENTS"));

    // 3. Hardware-Realistic 10x8 Graticule with Sub-Division Ticks
    const qreal divW = static_cast<qreal>(graphW) / 10.0;
    const qreal divH = static_cast<qreal>(graphH) / 8.0;
    const qreal centerX = graphW / 2.0;
    const qreal centerY = plotTop + graphH / 2.0;

    painter.setPen(QPen(QColor("#162133"), 1.0));
    for (int i = 1; i < 10; ++i) {
        const qreal x = i * divW;
        painter.drawLine(QPointF(x, plotTop), QPointF(x, plotBot));
    }
    for (int i = 1; i < 8; ++i) {
        const qreal y = plotTop + i * divH;
        painter.drawLine(QPointF(0, y), QPointF(graphW, y));
    }

    painter.setPen(QPen(QColor("#273a54"), 1.1));
    painter.drawLine(QPointF(0, centerY), QPointF(graphW, centerY));
    painter.drawLine(QPointF(centerX, plotTop), QPointF(centerX, plotBot));

    painter.setPen(QPen(QColor("#334b6b"), 1.0));
    for (int i = 1; i < 50; ++i) {
        if (i % 5 == 0) continue;
        const qreal x = (i / 50.0) * graphW;
        painter.drawLine(QPointF(x, centerY - 3.0), QPointF(x, centerY + 3.0));
    }
    for (int i = 1; i < 40; ++i) {
        if (i % 5 == 0) continue;
        const qreal y = plotTop + (i / 40.0) * graphH;
        painter.drawLine(QPointF(centerX - 3.0, y), QPointF(centerX + 3.0, y));
    }

    painter.setPen(QColor("#4b6280"));
    QFont divFont(QStringLiteral("Monospace"), 7);
    painter.setFont(divFont);
    painter.drawText(6, plotTop + 12, QStringLiteral("+4"));
    painter.drawText(6, static_cast<int>(plotTop + 2 * divH) + 4, QStringLiteral("+2"));
    painter.drawText(6, static_cast<int>(centerY) - 3, QStringLiteral(" 0"));
    painter.drawText(6, static_cast<int>(plotTop + 6 * divH) + 4, QStringLiteral("-2"));
    painter.drawText(6, plotBot - 5, QStringLiteral("-4"));

    auto mapX = [&](double x) {
        double range = std::max(1e-9, m_maxX - m_minX);
        return (x - m_minX) / range * graphW;
    };

    auto mapY = [&](double divY) {
        return centerY - (divY * divH);
    };

    // 4. Trigger Level Reference Line & Right-Edge Arrow Marker
    const double trigY = std::clamp(mapY(m_triggerLevel), static_cast<double>(plotTop + 8), static_cast<double>(plotBot - 8));
    QColor trigDash = trigColor;
    trigDash.setAlpha(72);
    painter.setPen(QPen(trigDash, 1.0, Qt::DotLine));
    painter.drawLine(QPointF(0, trigY), QPointF(graphW - 16, trigY));

    QPainterPath trigFlag;
    trigFlag.moveTo(graphW - 16, trigY);
    trigFlag.lineTo(graphW - 10, trigY - 6);
    trigFlag.lineTo(graphW - 1, trigY - 6);
    trigFlag.lineTo(graphW - 1, trigY + 6);
    trigFlag.lineTo(graphW - 10, trigY + 6);
    trigFlag.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(trigColor);
    painter.drawPath(trigFlag);
    painter.setPen(QColor("#070a10"));
    painter.setFont(QFont("Inter", 6, QFont::Bold));
    painter.drawText(QRectF(graphW - 11, trigY - 6, 10, 12), Qt::AlignCenter, QStringLiteral("T"));

    if (m_traces.isEmpty()) {
        painter.setPen(QColor("#64748b"));
        painter.setFont(QFont("Inter", 10, QFont::Medium));
        painter.drawText(plot, Qt::AlignCenter, QStringLiteral("No Signal Connected  —  Run Simulation or Connect Probes"));
        return;
    }

    // 5. Clipped Waveform Graticule Region
    painter.save();
    painter.setClipRect(plot);

    // Shaded [X1, X2] gated measurement window band
    if (m_cursorMode == CursorTime || m_cursorMode == CursorBoth) {
        const double pxA = mapX(m_timeCursorA);
        const double pxB = mapX(m_timeCursorB);
        const double leftX = std::min(pxA, pxB);
        const double bandW = std::abs(pxB - pxA);
        if (bandW > 1.0) {
            painter.fillRect(QRectF(leftX, plotTop, bandW, graphH), QColor(56, 189, 248, 16));
        }
    }

    painter.setBrush(Qt::NoBrush);

    // Ghost memory traces
    for (const auto& mem : m_memories) {
        for (const auto& data : mem) {
            if (data.points.isEmpty()) continue;
            QPainterPath path;
            bool started = false;
            double lastX = -1e30;
            for (int i = 0; i < data.points.size(); ++i) {
                const QPointF& pt = data.points[i];
                if (!started || pt.x() < lastX) {
                    path.moveTo(mapX(pt.x()), mapY(pt.y()));
                    started = true;
                } else {
                    path.lineTo(mapX(pt.x()), mapY(pt.y()));
                }
                lastX = pt.x();
            }
            
            QColor ghostColor = data.color;
            ghostColor.setAlpha(95);
            painter.setPen(QPen(ghostColor, 1.1, Qt::DashLine));
            painter.drawPath(path);
        }
    }

    // X-Y Lissajous Mode (CH1 on X axis vs CH2 on Y axis)
    if (m_xyMode) {
        const auto itX = m_traces.find(QStringLiteral("CH1"));
        const auto itY = m_traces.find(QStringLiteral("CH2"));
        if (itX != m_traces.end() && itY != m_traces.end() &&
            !itX->points.isEmpty() && !itY->points.isEmpty()) {
            const auto& ptsX = itX->points;
            const auto& ptsY = itY->points;
            auto sampleYAt = [&](double t) -> double {
                if (t <= ptsY.first().x()) return ptsY.first().y();
                if (t >= ptsY.last().x()) return ptsY.last().y();
                auto it = std::lower_bound(ptsY.begin(), ptsY.end(), t,
                                           [](const QPointF& p, double v) { return p.x() < v; });
                const int i1 = static_cast<int>(std::distance(ptsY.begin(), it));
                const int i0 = std::max(0, i1 - 1);
                const double dx = ptsY[i1].x() - ptsY[i0].x();
                if (std::abs(dx) < 1e-18) return ptsY[i0].y();
                return ptsY[i0].y() + (t - ptsY[i0].x()) / dx * (ptsY[i1].y() - ptsY[i0].y());
            };

            const qreal xyDiv = std::min(divW, divH);
            auto mapXyX = [&](double xDiv) { return centerX + xDiv * xyDiv; };
            auto mapXyY = [&](double yDiv) { return centerY - yDiv * xyDiv; };

            QPainterPath xyPath;
            for (int i = 0; i < ptsX.size(); ++i) {
                const double xDiv = ptsX[i].y();
                const double yDiv = sampleYAt(ptsX[i].x());
                const QPointF sp(mapXyX(xDiv), mapXyY(yDiv));
                if (i == 0) xyPath.moveTo(sp);
                else xyPath.lineTo(sp);
            }
            QColor xyGlow("#22d3ee");
            xyGlow.setAlpha(48);
            painter.setPen(QPen(xyGlow, 4.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(xyPath);
            painter.setPen(QPen(QColor("#38bdf8"), 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(xyPath);

            // Axis labels for X-Y mode
            painter.setPen(QColor("#94a3b8"));
            painter.setFont(QFont("Monospace", 7, QFont::Bold));
            painter.drawText(QRectF(centerX - 60, plotBot - 16, 120, 14), Qt::AlignCenter, QStringLiteral("X: CH1 (div)"));
            painter.drawText(QRectF(8, plotTop + 20, 80, 14), Qt::AlignLeft, QStringLiteral("Y: CH2 (div)"));
        } else {
            painter.setPen(QColor("#94a3b8"));
            painter.setFont(QFont("Inter", 9, QFont::Medium));
            painter.drawText(plot, Qt::AlignCenter, QStringLiteral("X–Y Mode requires both CH1 and CH2 active"));
        }
    } else
    // Live phosphor traces
    for (auto it = m_traces.begin(); it != m_traces.end(); ++it) {
        const auto& data = it.value();
        if (data.points.isEmpty()) continue;

        QPainterPath path;
        bool started = false;
        double lastX = -1e30;
        for (int i = 0; i < data.points.size(); ++i) {
            const QPointF& pt = data.points[i];
            if (!started || pt.x() < lastX) {
                path.moveTo(mapX(pt.x()), mapY(pt.y()));
                started = true;
            } else {
                path.lineTo(mapX(pt.x()), mapY(pt.y()));
            }
            lastX = pt.x();
        }

        QColor glowColor = data.color;
        glowColor.setAlpha(44);
        painter.setPen(QPen(glowColor, 4.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        
        painter.setPen(QPen(data.color, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }

    // 6. Interactive Precision Cursors + Target Trace Intercept Dots
    QFont cursorTagFont(QStringLiteral("Monospace"), 7, QFont::Bold);
    const CursorMeasurements cm = computeCursorMeasurements();
    const QString curUnit = unitForTrace(cm.channel);

    if (m_cursorMode == CursorTime || m_cursorMode == CursorBoth) {
        const double pxA = mapX(m_timeCursorA);
        const double pxB = mapX(m_timeCursorB);

        painter.setPen(QPen(QColor("#22d3ee"), 1.25, Qt::DashLine));
        painter.drawLine(QPointF(pxA, plotTop), QPointF(pxA, plotBot));
        drawPillBadge(painter, QRectF(pxA + 4, plotTop + 6, 22, 15),
                      QColor(8, 22, 34, 220), QColor("#22d3ee"), QColor("#67e8f9"), QStringLiteral("X1"), cursorTagFont);

        painter.setPen(QPen(QColor("#facc15"), 1.25, Qt::DashLine));
        painter.drawLine(QPointF(pxB, plotTop), QPointF(pxB, plotBot));
        drawPillBadge(painter, QRectF(pxB + 4, plotTop + 6, 22, 15),
                      QColor(34, 26, 8, 220), QColor("#facc15"), QColor("#fde047"), QStringLiteral("X2"), cursorTagFont);

        // Glowing intersection markers on the measured cursor channel
        if (cm.hasWindowStats && m_traces.contains(cm.channel)) {
            const QColor chCol = m_traces[cm.channel].color;
            const double py1 = mapY(unitToDiv(cm.channel, cm.valAtX1));
            const double py2 = mapY(unitToDiv(cm.channel, cm.valAtX2));
            auto drawIntercept = [&](double ix, double iy, const QColor& ringCol) {
                painter.setPen(QPen(ringCol, 1.5));
                painter.setBrush(QColor("#070a10"));
                painter.drawEllipse(QPointF(ix, iy), 4.5, 4.5);
                painter.setPen(Qt::NoPen);
                painter.setBrush(chCol);
                painter.drawEllipse(QPointF(ix, iy), 2.2, 2.2);
            };
            drawIntercept(pxA, py1, QColor("#22d3ee"));
            drawIntercept(pxB, py2, QColor("#facc15"));
        }
    }

    if (m_cursorMode == CursorVoltage || m_cursorMode == CursorBoth) {
        const double pyA = mapY(m_voltCursorA);
        const double pyB = mapY(m_voltCursorB);
        const double vYA = divToUnit(cm.channel, m_voltCursorA);
        const double vYB = divToUnit(cm.channel, m_voltCursorB);

        painter.setPen(QPen(QColor("#e879f9"), 1.25, Qt::DashDotLine));
        painter.drawLine(QPointF(0, pyA), QPointF(graphW, pyA));
        const QString y1Text = QString("Y1 %1").arg(formatValueSI(vYA, curUnit));
        drawPillBadge(painter, QRectF(26, pyA - 18, 66, 15),
                      QColor(32, 12, 38, 220), QColor("#e879f9"), QColor("#f5d0fe"), y1Text, cursorTagFont);

        painter.setPen(QPen(QColor("#34d399"), 1.25, Qt::DashDotLine));
        painter.drawLine(QPointF(0, pyB), QPointF(graphW, pyB));
        const QString y2Text = QString("Y2 %1").arg(formatValueSI(vYB, curUnit));
        drawPillBadge(painter, QRectF(26, pyB - 18, 66, 15),
                      QColor(8, 32, 24, 220), QColor("#34d399"), QColor("#a7f3d0"), y2Text, cursorTagFont);
    }

    // Unified non-overlapping bottom-center cursor HUD (includes gated RMS & Mean when X cursors active)
    if (m_cursorMode != CursorNone) {
        QStringList parts;
        if (m_cursorMode == CursorTime || m_cursorMode == CursorBoth) {
            parts << QString("%1").arg(cm.channel.toUpper());
            parts << QString("ΔX %1").arg(formatValueSI(cm.dt, "s"));
            parts << QString("1/ΔX %1").arg(formatValueSI(cm.freq, "Hz"));
            if (cm.hasWindowStats) {
                parts << QString("RMS %1").arg(formatValueSI(cm.rms, curUnit));
                parts << QString("Mean %1").arg(formatValueSI(cm.mean, curUnit));
            }
        }
        if (m_cursorMode == CursorVoltage || m_cursorMode == CursorBoth) {
            parts << QString("ΔY %1").arg(formatValueSI(cm.dvCursors, curUnit));
        }
        const QString hudText = parts.join(QStringLiteral("  |  "));
        QFont hudFont(QStringLiteral("Monospace"), 8, QFont::Bold);
        QFontMetrics fm(hudFont);
        const int hudW = std::min(graphW - 16, fm.horizontalAdvance(hudText) + 22);
        const QRectF hudRect((graphW - hudW) / 2.0, plotBot - 28, hudW, 22);
        drawPillBadge(painter, hudRect, QColor(11, 16, 26, 236), QColor("#334155"), QColor("#38bdf8"), hudText, hudFont);
    }

    painter.restore();

    // 7. Right Measurement Telemetry Bay (Color-Accented Cards with Vpp, RMS, Mean, Freq)
    int cardY = kTopBarH + 10;
    const int cardX = graphW + 8;
    const int cardW = w - graphW - 16;

    for (auto it = m_traces.begin(); it != m_traces.end(); ++it) {
        const auto& data = it.value();
        if (data.points.isEmpty()) continue;

        const bool hasFreq = data.freq > 0.0;
        const int cardH = hasFreq ? 88 : 74;
        const QRectF cardRect(cardX, cardY, cardW, cardH);

        painter.setBrush(QColor("#111724"));
        painter.setPen(QPen(QColor("#1f2b3f"), 1.0));
        painter.drawRoundedRect(cardRect, 5.0, 5.0);

        painter.setPen(Qt::NoPen);
        painter.setBrush(data.color);
        painter.drawRoundedRect(QRectF(cardRect.left() + 1, cardRect.top() + 5, 3.0, cardRect.height() - 10), 1.5, 1.5);

        painter.setPen(data.color);
        QFont chFont(QStringLiteral("Inter"), 8, QFont::Bold);
        painter.setFont(chFont);
        painter.drawText(QRectF(cardRect.left() + 10, cardRect.top() + 4, cardRect.width() - 16, 16),
                         Qt::AlignLeft | Qt::AlignVCenter, it.key().toUpper());

        const QString unit = unitForTrace(it.key());
        QFont lblFont(QStringLiteral("Inter"), 7);
        QFont valFont(QStringLiteral("Monospace"), 7, QFont::Bold);

        auto drawMetricRow = [&](int rowIdx, const QString& label, const QString& val) {
            const qreal ry = cardRect.top() + 21 + rowIdx * 15;
            painter.setFont(lblFont);
            painter.setPen(QColor("#64748b"));
            painter.drawText(QRectF(cardRect.left() + 10, ry, 40, 14), Qt::AlignLeft | Qt::AlignVCenter, label);
            painter.setFont(valFont);
            painter.setPen(QColor("#e2e8f0"));
            painter.drawText(QRectF(cardRect.left() + 46, ry, cardRect.width() - 54, 14), Qt::AlignRight | Qt::AlignVCenter, val);
        };

        drawMetricRow(0, QStringLiteral("Vpp"),  formatValueSI(data.maxV - data.minV, unit));
        drawMetricRow(1, QStringLiteral("RMS"),  formatValueSI(data.rms, unit));
        drawMetricRow(2, QStringLiteral("Mean"), formatValueSI(data.mean, unit));
        if (hasFreq) {
            drawMetricRow(3, QStringLiteral("Freq"), formatValueSI(data.freq, "Hz"));
        }

        cardY += cardH + 8;
        if (cardY > h - 20) break;
    }
}

void MiniScopeWidget::mousePressEvent(QMouseEvent* event) {
    const QRect plot = plotRectForSize(size());
    if (plot.width() <= 0 || plot.height() <= 0) {
        QWidget::mousePressEvent(event);
        return;
    }

    auto mapX = [&](double x) {
        double range = std::max(1e-9, m_maxX - m_minX);
        return plot.left() + (x - m_minX) / range * plot.width();
    };
    auto mapY = [&](double divY) {
        double divHeight = static_cast<double>(plot.height()) / 8.0;
        return (plot.top() + plot.height() / 2.0) - (divY * divHeight);
    };

    const double tol = 8.0;
    const double mouseX = event->pos().x();
    const double mouseY = event->pos().y();

    if (event->button() == Qt::LeftButton && m_cursorMode != CursorNone && plot.contains(event->pos())) {
        if (m_cursorMode == CursorTime || m_cursorMode == CursorBoth) {
            if (std::abs(mouseX - mapX(m_timeCursorA)) <= tol) {
                m_activeDrag = DragTimeA;
                return;
            }
            if (std::abs(mouseX - mapX(m_timeCursorB)) <= tol) {
                m_activeDrag = DragTimeB;
                return;
            }
        }

        if (m_cursorMode == CursorVoltage || m_cursorMode == CursorBoth) {
            if (std::abs(mouseY - mapY(m_voltCursorA)) <= tol) {
                m_activeDrag = DragVoltA;
                return;
            }
            if (std::abs(mouseY - mapY(m_voltCursorB)) <= tol) {
                m_activeDrag = DragVoltB;
                return;
            }
        }
    }

    if (event->button() == Qt::LeftButton && plot.contains(event->pos())) {
        m_rubberBandActive = true;
        m_rubberBandOrigin = event->pos();
        if (m_rubberBand) {
            m_rubberBand->setGeometry(QRect(m_rubberBandOrigin, QSize()));
            m_rubberBand->show();
        }
        return;
    }

    QWidget::mousePressEvent(event);
}

void MiniScopeWidget::mouseMoveEvent(QMouseEvent* event) {
    const QRect plot = plotRectForSize(size());
    if (plot.width() <= 0 || plot.height() <= 0) {
        QWidget::mouseMoveEvent(event);
        return;
    }

    auto unmapX = [&](double px) {
        double range = std::max(1e-9, m_maxX - m_minX);
        return m_minX + ((px - plot.left()) / plot.width()) * range;
    };
    auto unmapY = [&](double py) {
        double divHeight = static_cast<double>(plot.height()) / 8.0;
        return ((plot.top() + plot.height() / 2.0) - py) / divHeight;
    };

    if (m_rubberBandActive && m_rubberBand) {
        QRect rect = QRect(m_rubberBandOrigin, event->pos()).normalized();
        rect = rect.intersected(plot);
        m_rubberBand->setGeometry(rect);
        return;
    }

    if (m_activeDrag != DragNone) {
        if (m_activeDrag == DragTimeA) {
            m_timeCursorA = std::clamp(unmapX(event->pos().x()), m_minX, m_maxX);
        } else if (m_activeDrag == DragTimeB) {
            m_timeCursorB = std::clamp(unmapX(event->pos().x()), m_minX, m_maxX);
        } else if (m_activeDrag == DragVoltA) {
            m_voltCursorA = std::clamp(unmapY(event->pos().y()), -4.0, 4.0);
        } else if (m_activeDrag == DragVoltB) {
            m_voltCursorB = std::clamp(unmapY(event->pos().y()), -4.0, 4.0);
        }
        
        emitCursorUpdates();
        update();
        return;
    }

    if (m_cursorMode != CursorNone && plot.contains(event->pos())) {
        auto mapX = [&](double x) {
            double range = std::max(1e-9, m_maxX - m_minX);
            return plot.left() + (x - m_minX) / range * plot.width();
        };
        auto mapY = [&](double divY) {
            double divHeight = static_cast<double>(plot.height()) / 8.0;
            return (plot.top() + plot.height() / 2.0) - (divY * divHeight);
        };

        const double tol = 8.0;
        const double mouseX = event->pos().x();
        const double mouseY = event->pos().y();

        if ((m_cursorMode == CursorTime || m_cursorMode == CursorBoth) &&
            (std::abs(mouseX - mapX(m_timeCursorA)) <= tol || std::abs(mouseX - mapX(m_timeCursorB)) <= tol)) {
            setCursor(Qt::SizeHorCursor);
        } else if ((m_cursorMode == CursorVoltage || m_cursorMode == CursorBoth) &&
                   (std::abs(mouseY - mapY(m_voltCursorA)) <= tol || std::abs(mouseY - mapY(m_voltCursorB)) <= tol)) {
            setCursor(Qt::SizeVerCursor);
        } else {
            setCursor(Qt::CrossCursor);
        }
    } else {
        setCursor(Qt::ArrowCursor);
    }

    QWidget::mouseMoveEvent(event);
}

void MiniScopeWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (m_rubberBandActive && event->button() == Qt::LeftButton) {
        m_rubberBandActive = false;
        if (m_rubberBand) m_rubberBand->hide();

        const QRect plot = plotRectForSize(size());
        if (plot.width() > 0 && plot.height() > 0) {
            QRect rect = QRect(m_rubberBandOrigin, event->pos()).normalized();
            rect = rect.intersected(plot);

            auto unmapX = [&](double px) {
                double range = std::max(1e-9, m_maxX - m_minX);
                return m_minX + ((px - plot.left()) / plot.width()) * range;
            };
            auto unmapY = [&](double py) {
                double divHeight = static_cast<double>(plot.height()) / 8.0;
                return ((plot.top() + plot.height() / 2.0) - py) / divHeight;
            };

            if (rect.width() > 8) {
                double newMinX = unmapX(rect.left());
                double newMaxX = unmapX(rect.right());
                if (newMaxX > newMinX) {
                    m_minX = newMinX;
                    m_maxX = newMaxX;
                    m_timebase = (newMaxX - newMinX) / 10.0;
                    Q_EMIT timebaseChanged(m_timebase);
                }

                if (rect.height() > 8) {
                    double topDiv = unmapY(rect.top());
                    double botDiv = unmapY(rect.bottom());
                    Q_EMIT rubberBandZoomCompleted(m_minX, m_maxX, botDiv, topDiv);
                }
                ensureCursorsInView();
                emitCursorUpdates();
                update();
                return;
            }
        }
    }

    m_activeDrag = DragNone;
    QWidget::mouseReleaseEvent(event);
}

void MiniScopeWidget::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);

    QMenu* cursorMenu = menu.addMenu("Cursors");
    QAction* actCurOff = cursorMenu->addAction("Off");
    QAction* actCurTime = cursorMenu->addAction("Time (X Cursors)");
    QAction* actCurVolt = cursorMenu->addAction("Voltage (Y Cursors)");
    QAction* actCurBoth = cursorMenu->addAction("Both (X & Y Cursors)");

    actCurOff->setCheckable(true);
    actCurTime->setCheckable(true);
    actCurVolt->setCheckable(true);
    actCurBoth->setCheckable(true);

    actCurOff->setChecked(m_cursorMode == CursorNone);
    actCurTime->setChecked(m_cursorMode == CursorTime);
    actCurVolt->setChecked(m_cursorMode == CursorVoltage);
    actCurBoth->setChecked(m_cursorMode == CursorBoth);

    connect(actCurOff, &QAction::triggered, [this]() { setCursorMode(CursorNone); });
    connect(actCurTime, &QAction::triggered, [this]() { setCursorMode(CursorTime); });
    connect(actCurVolt, &QAction::triggered, [this]() { setCursorMode(CursorVoltage); });
    connect(actCurBoth, &QAction::triggered, [this]() { setCursorMode(CursorBoth); });

    menu.addSeparator();

    menu.addAction("Zoom to Fit", [this]() {
        Q_EMIT zoomToFitRequested();
    });
    menu.addAction("Fit Axis Y", [this]() {
        Q_EMIT fitYAxisRequested();
    });

    menu.addSeparator();

    menu.addAction("Freeze Traces", [this]() { freezeCurrentTraces(); });
    menu.addAction("Clear Memories", [this]() { clearMemories(); });

    menu.addSeparator();

    menu.addAction("Copy Image to Clipboard", [this]() {
        QImage img = renderToImage(size());
        QApplication::clipboard()->setImage(img);
    });

    menu.addAction("Export Waveforms (CSV)...", [this]() {
        QString path = QFileDialog::getSaveFileName(this, "Export Waveforms CSV", QString(), "CSV Files (*.csv)");
        if (!path.isEmpty()) exportToCsv(path);
    });

    menu.addAction("Save Display Image...", [this]() {
        QString path = QFileDialog::getSaveFileName(this, "Save Scope Screenshot", QString(), "PNG Images (*.png);;JPEG Images (*.jpg)");
        if (!path.isEmpty()) {
            QImage img = renderToImage(QSize(1200, 720));
            img.save(path);
        }
    });

    menu.addSeparator();
    menu.addAction("Instrument Properties...", [this]() {
        Q_EMIT propertiesRequested();
    });

    menu.exec(event->globalPos());
}

void MiniScopeWidget::zoomToFit() {
    auto overall = getOverallTraceStats();
    if (overall.hasData && overall.maxT > overall.minT) {
        double tSpan = std::max(1e-12, overall.maxT - overall.minT);
        double idealTdiv = tSpan / 10.0;
        double exp = std::floor(std::log10(idealTdiv));
        double mant = idealTdiv / std::pow(10.0, exp);
        double stdMant = 1.0;
        if (mant > 5.0) stdMant = 10.0;
        else if (mant > 2.0) stdMant = 5.0;
        else if (mant > 1.0) stdMant = 2.0;

        double niceTdiv = stdMant * std::pow(10.0, exp);
        niceTdiv = std::clamp(niceTdiv, 1e-9, 10.0);

        m_timebase = niceTdiv;
        m_minX = overall.minT;
        m_maxX = overall.minT + (niceTdiv * 10.0);
        Q_EMIT timebaseChanged(m_timebase);
    }
    ensureCursorsInView();
    emitCursorUpdates();
    update();
}

void MiniScopeWidget::fitYAxis() {
    update();
}
