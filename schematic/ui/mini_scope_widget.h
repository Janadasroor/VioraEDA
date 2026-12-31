/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MINI_SCOPE_WIDGET_H
#define MINI_SCOPE_WIDGET_H

#include <QWidget>
#include <QVector>
#include <QPointF>
#include <QRect>
#include <QMap>
#include <QString>

/**
 * @brief A hardware-realistic oscilloscope waveform display widget.
 */
class MiniScopeWidget : public QWidget {
    Q_OBJECT
public:
    explicit MiniScopeWidget(QWidget* parent = nullptr);

    /**
     * @brief Updates the waveform data for multiple traces.
     */
    void setMultiTraceData(const QMap<QString, QVector<QPointF>>& traces, const QMap<QString, QColor>& colors = {});
    void appendMultiTraceData(const QMap<QString, QVector<QPointF>>& traces, const QMap<QString, QColor>& colors = {});
    void setData(const QVector<QPointF>& points);
    
    /**
     * @brief Snapshot current traces and store in memory.
     */
    void freezeCurrentTraces();
    
    /**
     * @brief Clear all frozen traces.
     */
    void clearMemories();
    int memoryCount() const { return m_memories.size(); }
    
    void clear();

    double timebase() const { return m_timebase; }
    void setTimebase(double t);

    enum TriggerSlope {
        TriggerRising = 0,
        TriggerFalling = 1
    };

    enum AcquisitionState {
        AcqAuto = 0,
        AcqArmed = 1,
        AcqTriggered = 2
    };

    void setTrigger(const QString& source, double level) {
        m_triggerSource = source;
        m_triggerLevel = level;
        update();
    }
    void setTriggerSlope(TriggerSlope slope) {
        m_triggerSlope = slope;
        update();
    }
    TriggerSlope triggerSlope() const { return m_triggerSlope; }

    void setAcquisitionState(AcquisitionState state) {
        m_acqState = state;
        update();
    }
    AcquisitionState acquisitionState() const { return m_acqState; }

    void setXyMode(bool enabled) {
        if (m_xyMode == enabled) return;
        m_xyMode = enabled;
        update();
    }
    bool isXyMode() const { return m_xyMode; }

    /**
     * @brief Set true Volts/div (or Amps/div) and vertical offset (in divisions) for a channel
     * so measurements and cursor readouts report true engineering units.
     */
    void setChannelScaleOffset(const QString& channel, double voltsPerDiv, double offsetDiv);

    /**
     * @brief Render the oscilloscope waveform screen to an image (used for CLI, export, or AI visual inspection).
     */
    void renderToPainter(QPainter& painter, const QSize& size);
    QImage renderToImage(const QSize& size = QSize(1000, 600));

public:
    enum CursorMode {
        CursorNone = 0,
        CursorTime = 1,       // Vertical cursors measuring dt, 1/dt, and gated window stats
        CursorVoltage = 2,    // Horizontal cursors measuring dV
        CursorBoth = 3
    };

    struct CursorMeasurements {
        QString channel;
        double dt = 0.0;
        double freq = 0.0;
        double dvCursors = 0.0;   // |Y1 - Y2| in true units for target channel
        double valAtX1 = 0.0;     // interpolated trace value at X1 (true units)
        double valAtX2 = 0.0;     // interpolated trace value at X2 (true units)
        double deltaAtX = 0.0;    // valAtX2 - valAtX1 (true units)
        double rms = 0.0;         // trapezoidal true RMS over [X1, X2]
        double mean = 0.0;        // trapezoidal true Mean over [X1, X2]
        double minVal = 0.0;      // min over [X1, X2]
        double maxVal = 0.0;      // max over [X1, X2]
        double vpp = 0.0;         // maxVal - minVal
        bool hasWindowStats = false;
    };

    CursorMode cursorMode() const { return m_cursorMode; }
    void setCursorMode(CursorMode mode);

    QString cursorChannel() const { return m_cursorChannel; }
    void setCursorChannel(const QString& channel);

    CursorMeasurements computeCursorMeasurements() const;
    
    double cursorTimeA() const { return m_timeCursorA; }
    double cursorTimeB() const { return m_timeCursorB; }
    double cursorVoltA() const { return m_voltCursorA; }
    double cursorVoltB() const { return m_voltCursorB; }
    
    void setCursorTimeA(double t) { m_timeCursorA = t; emitCursorUpdates(); update(); }
    void setCursorTimeB(double t) { m_timeCursorB = t; emitCursorUpdates(); update(); }
    void setCursorVoltA(double v) { m_voltCursorA = v; emitCursorUpdates(); update(); }
    void setCursorVoltB(double v) { m_voltCursorB = v; emitCursorUpdates(); update(); }

    void exportToCsv(const QString& filePath) const;

    struct TraceStats {
        double minV = 0.0;
        double maxV = 0.0;
        double meanV = 0.0;
        double rmsV = 0.0;
        double minT = 0.0;
        double maxT = 0.0;
        bool hasData = false;
    };
    TraceStats getTraceStats(const QString& channelName) const;
    TraceStats getOverallTraceStats() const;

    void ensureCursorsInView();
    void zoomToFit();
    void fitYAxis();

Q_SIGNALS:
    void cursorsChanged(double dt, double freq, double dv);
    void cursorMeasurementsChanged(const MiniScopeWidget::CursorMeasurements& meas);
    void cursorModeChanged(MiniScopeWidget::CursorMode mode);
    void propertiesRequested();
    void zoomToFitRequested();
    void fitYAxisRequested();
    void timebaseChanged(double newTimebase);
    void rubberBandZoomCompleted(double tMin, double tMax, double yMinDiv, double yMaxDiv);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct TraceData {
        QVector<QPointF> points;
        QColor color;
        double minV = 0.0;
        double maxV = 0.0;
        double mean = 0.0;
        double rms = 0.0;
        double freq = 0.0;
    };

    struct ChannelTransform {
        double voltsPerDiv = 1.0;
        double offsetDiv = 0.0;
    };

    QRect plotRectForSize(const QSize& sz) const;
    double divToUnit(const QString& channel, double yDiv) const;
    double unitToDiv(const QString& channel, double val) const;
    QString resolveCursorChannel() const;
    void emitCursorUpdates();
    void calculateMeasurements(const QString& name, const QVector<QPointF>& points);
    
    QMap<QString, TraceData> m_traces;
    QMap<QString, ChannelTransform> m_channelTransforms;
    QList<QMap<QString, TraceData>> m_memories;
    double m_globalMinY = -1.0;
    double m_globalMaxY = 1.0;
    double m_minX = 0.0;
    double m_maxX = 0.02;
    double m_timebase = 1e-3; // 1ms per division (10 divisions total = 10ms screen)
    QString m_triggerSource = "CH1";
    double m_triggerLevel = 0.0;
    TriggerSlope m_triggerSlope = TriggerRising;
    AcquisitionState m_acqState = AcqAuto;
    bool m_xyMode = false;
    bool m_useTimebaseWindow = true;

    // Rubber band zoom state
    class QRubberBand* m_rubberBand = nullptr;
    QPoint m_rubberBandOrigin;
    bool m_rubberBandActive = false;

    // Cursors state
    CursorMode m_cursorMode = CursorNone;
    QString m_cursorChannel = "CH1";
    double m_timeCursorA = 0.0;
    double m_timeCursorB = 0.0;
    double m_voltCursorA = 0.0;
    double m_voltCursorB = 0.0;
    bool m_cursorsInitialized = false;

    enum ActiveDrag {
        DragNone,
        DragTimeA,
        DragTimeB,
        DragVoltA,
        DragVoltB
    };
    ActiveDrag m_activeDrag = DragNone;
};

#endif // MINI_SCOPE_WIDGET_H
