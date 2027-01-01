// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Janada Sroor

#pragma once

#include <QWidget>
#include <QtCharts/QChartView>
#include <QtCharts/QLineSeries>
#include <QtCharts/QValueAxis>
#include <QListWidget>
#include <QStringList>
#include <QMap>
#include <QColor>
#include <QVector>
#include <vector>
#include <QLabel>
#include <QComboBox>
class QTableWidget;
class QFrame;
class QToolButton;
class QDialog;
#include <QtCharts/QChart>
#include <QStack>
#include <QSplitter>
#include "measurement_dialog.h"
#include "analysis_dialog.h"
#include "fft_analyzer.h"

QT_USE_NAMESPACE

// True when the Qt Charts OpenGL series renderer is backed by a software GL
// implementation (RDP/headless: GDI Generic, llvmpipe, Microsoft Basic Render,
// ...). Callers should disable per-series OpenGL rendering in that case.
bool isSoftwareOpenGlRenderer();

class VioChartView : public QChartView {
    Q_OBJECT
public:
    VioChartView(QChart *chart, QWidget *parent = nullptr);
Q_SIGNALS:
    void mouseMoved(const QPointF &value);
    void cursorMoved(int id, double x);
    void cursorsMoved();
    void legendCtrlClicked(const QString &seriesName);
    void contextMenuRequested(const QPoint &globalPos);
    void zoomRectCompleted(const QRectF &valueRect);
    void clicked();
    void signalDropped(const QString& signalName);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void drawForeground(QPainter *painter, const QRectF &rect) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    int m_movingCursor = 0; // 0: none, 1: cursor1, 2: cursor2
    double m_c1x = -1, m_c2x = -1;
    double m_c1y = 0, m_c2y = 0;
    QLineSeries *m_activeSeries = nullptr;
    bool m_showCursors = false;
    bool m_crosshairEnabled = false;
    QPointF m_mousePos;
    bool m_panning = false;
    QPointF m_panStart;
    bool m_zoomRectActive = false;
    QPoint m_zoomRectStart;
    QRubberBand *m_rubberBand = nullptr;
public:
    struct BodeMarker {
        double logFreq = 0.0;
        double gainDb = 0.0;
        QString label;
        QColor color;
    };

private:
    bool m_dropHighlight = false;
    QString m_cursorHudText;
    QString m_bodeHudText;
    QVector<BodeMarker> m_bodeMarkers;
    QString m_crossProbeBadgeText;
    QColor m_crossProbeBadgeColor = QColor("#38bdf8");

public:
    void setCursorsEnabled(bool enabled) { m_showCursors = enabled; viewport()->update(); }
    void setCrosshairEnabled(bool enabled) { m_crosshairEnabled = enabled; viewport()->update(); }
    void setCursorPositions(double c1x, double c1y, double c2x, double c2y, QLineSeries *series = nullptr);
    void setCursorHudText(const QString& text) { m_cursorHudText = text; viewport()->update(); }
    void setBodeOverlay(const QString& summaryHud, const QVector<BodeMarker>& markers) {
        m_bodeHudText = summaryHud;
        m_bodeMarkers = markers;
        viewport()->update();
    }
    void setCrossProbeBadge(const QString& text, const QColor& color = QColor("#38bdf8")) {
        if (m_crossProbeBadgeText != text || m_crossProbeBadgeColor != color) {
            m_crossProbeBadgeText = text;
            m_crossProbeBadgeColor = color;
            viewport()->update();
        }
    }
    void clearBodeOverlay() {
        if (!m_bodeHudText.isEmpty() || !m_bodeMarkers.isEmpty()) {
            m_bodeHudText.clear();
            m_bodeMarkers.clear();
            viewport()->update();
        }
    }
    double snapToSeries(double x, QLineSeries *series);
    double snapToFeature(double x, QLineSeries *series, QString* snappedTag = nullptr);
    bool isCrosshairEnabled() const { return m_crosshairEnabled; }
    double cursor1X() const { return m_c1x; }
    double cursor2X() const { return m_c2x; }
};

class WaveformViewer : public QWidget {
    Q_OBJECT

public:
    enum class PlotQuality {
        HighQuality = 0,
        Balanced,
        Fast
    };

    WaveformViewer(QWidget *parent = nullptr);
    ~WaveformViewer();
    void loadCsv(const QString &fileName);
    void addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values);
    void addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values, const QVector<double>& phase);
    void addSignal(const QString& name, const QVector<double>& time, const QVector<double>& values, const QColor &color);
    void setSignalChecked(const QString& name, bool checked);
    void appendPoint(const QString& name, double x, double y);
    void appendPoints(const QString& name, const std::vector<double>& times, const std::vector<double>& values);
    void removeSignal(const QString& name);
    void beginBatchUpdate() { m_blockUpdates = true; }
    void endBatchUpdate() { m_blockUpdates = false; updatePlot(true); }
    void clear();
    void clearPane(int index = -1);
    void zoomFit();
    void setAcMode(bool enabled);
    bool currentXRange(double& minX, double& maxX) const;
    void preserveXRangeOnce(double minX, double maxX);
    static QString formatValue(double val, const QString &unit = "");
    // Name-stable trace color shared by every view (viewer list, viewer
    // traces, panel list, live preview series): the same signal always gets
    // the same color, live or finished, across reruns and restarts.
    static QColor stableSignalColor(const QString& name);
    Q_INVOKABLE void updatePlot(bool autoScale = false);
    void setPlotQuality(PlotQuality quality);
    PlotQuality plotQuality() const { return m_plotQuality; }
    void setSourceSchematicName(const QString& name);
    void setNodeListVisible(bool visible) { if (m_nodeList) m_nodeList->setVisible(visible); }
    void setSourceLabelVisible(bool visible) { if (m_sourceLabel) m_sourceLabel->setVisible(visible); }
    void setWindowTime(double seconds) { m_windowTime = seconds; }
    int maxDataSize() const { return m_maxDataSize; }
    void setMaxDataSize(int points) { m_maxDataSize = points; }
    void applyTheme() { setupStyle(); }

    struct SignalExport {
        QString name;
        QVector<double> time;
        QVector<double> values;
        QVector<double> phase;
        bool hasPhase = false;
        bool checked = false;
        bool selected = false;
        QColor customColor;
        double lineWidth = 1.5;
        Qt::PenStyle penStyle = Qt::SolidLine;
        int paneIndex = -1;
    };
    QList<SignalExport> exportSignals() const;
    void importSignals(const QList<SignalExport>& signalExports);
    bool getSignalData(const QString& name, QVector<double>& time, QVector<double>& values);
    QStringList getSignalNames() const;
    bool openExpressionDialogForSignal(const QString& name);
    bool renameSignal(const QString& oldName, const QString& newName);
    bool setSignalColor(const QString& name, const QColor& color);
    int focusedPaneIndex() const;
    int paneCount() const { return m_panes.size(); }
    QString currentSignalName() const;
    void ensurePaneCount(int count);
    void setFocusedPaneIndex(int index);
    void setSignalPaneIndex(const QString& name, int paneIndex);
    void setCurrentSignal(const QString& name);
    QStringList getSignalsInPane(int index) const;
    bool exportMeasurementsCsv(const QString& filePath = QString());
    void setHighlightedSignal(const QString& netOrSignalName);
    bool focusSignalByNet(const QString& netOrSignalName);
    QString highlightedSignal() const { return m_highlightedNetOrSignal; }

Q_SIGNALS:
    void signalCrossProbeRequested(const QString& targetType, const QString& targetId);

protected:
    void keyPressEvent(QKeyEvent *event) override;

private Q_SLOTS:
    void onNodeSelected();
    void zoomIn();
    void zoomOut();
    void resetZoom();
    void undoZoom();
    void redoZoom();
    void onMouseMoved(const QPointF &value);
    void onContextMenuRequested(const QPoint &globalPos);
    void toggleCursors();
    void toggleCrosshair();
    void updateCursors();
    void onNodeClicked(QListWidgetItem *item);
    void onNodeListContextMenuRequested(const QPoint &pos);
    void updateZoomAnalysis();
    void onSubtractRequested();
    void onAddRmsTraceRequested();
    void onAddPaneRequested();
    void onStackCheckedSignals();
    void onStepFilterChanged(int index);
    void addRollingRmsTrace(const QString& sourceName);
    void onFftRequested();
    void onToggleMeasDock(bool checked);
    void refreshMeasurementsTable();
    void onExportMeasCsvRequested();
    void onCopyMeasTsvRequested();
    void onToggleMeasPopOut();
    void onPlotMeasCurveRequested();
    void exportImage();
    void onExpressionSubmitted(const QString &expression, const QColor &color = QColor(), const QString &targetName = QString());
    void onLegendCtrlClicked(const QString &seriesName);
    void onPaneClicked();
    void onZoomRectCompleted(const QRectF &valueRect);

private:
    enum class SignalType { VOLTAGE, CURRENT, POWER, OTHER };

    struct ChartPane {
        VioChartView* view = nullptr;
        QChart* chart = nullptr;
        SignalType type = SignalType::OTHER;
        SignalType secondaryType = SignalType::OTHER;
        QValueAxis* axisY = nullptr;
        QValueAxis* axisY2 = nullptr;
        QValueAxis* axisPhaseY = nullptr;
        QValueAxis* axisX = nullptr;
    };

    QList<ChartPane*> m_panes;
    ChartPane* m_focusedPane = nullptr;
    QSplitter* m_splitter;
    QListWidget *m_nodeList;
    QLabel *m_sourceLabel;
    QLabel *m_stepFilterLabel = nullptr;
    QComboBox *m_stepFilterCombo = nullptr;
    QAction *m_stepFilterLabelAction = nullptr;
    QAction *m_stepFilterComboAction = nullptr;
    QString m_selectedStepFilter; // empty = All Steps
    QString m_highlightedNetOrSignal;
    void emitCrossProbeForSignal(const QString& signalName);
    void refreshStepFilterOptions();
    QSplitter *m_measSplitter = nullptr;
    QAction *m_measAction = nullptr;
    QToolButton *m_measPopoutBtn = nullptr;
    QDialog *m_measPopoutDialog = nullptr;
    bool m_measPoppedOut = false;
    QFrame *m_measDock = nullptr;
    QTableWidget *m_measTable = nullptr;
    QComboBox *m_measSignalCombo = nullptr;
    QComboBox *m_measRangeCombo = nullptr;
    QComboBox *m_measPinCombo = nullptr;
    QComboBox *m_measPoutCombo = nullptr;
    QLabel *m_measSummaryLabel = nullptr;
    struct MeasRow {
        QString signalKey;
        QString baseName;
        QString stepLabel;
        QString unit;
        QString paramName;
        double paramValue = 0.0;
        bool hasParamValue = false;
        double rms = 0.0, mean = 0.0, minV = 0.0, maxV = 0.0, vpp = 0.0;
        double riseT = 0.0, fallT = 0.0, freqHz = 0.0, dutyPct = 0.0, thdPct = 0.0, effPct = 0.0;
        bool hasRise = false, hasFall = false, hasDuty = false, hasThd = false, hasEff = false;
    };
    QVector<MeasRow> m_lastMeasRows;
    void refreshMeasSelectors();
    QLabel *m_coordLabel;
    QHBoxLayout *m_legendLayout;
    QLabel *m_xAxisTitleLabel;
    QWidget *m_legendContainer;
    MeasurementDialog *m_measureDialog;
    AnalysisDialog *m_analysisDialog = nullptr;
    bool m_cursorsEnabled;
    bool m_blockUpdates = false;
    bool m_acMode = false;
    PlotQuality m_plotQuality = PlotQuality::Balanced;
    double m_cursor1X, m_cursor2X;
    QString m_activeCursorSeries;
    
    QLabel *m_statsLabel;
    QString m_activeSeriesName;
    SignalType m_activeSeriesType;
    double m_timeMultiplier = 1.0;
    QString m_timeUnit = "s";
    double m_vMultiplier = 1.0, m_iMultiplier = 1.0, m_pMultiplier = 1.0;
    QString m_vUnit = "V", m_iUnit = "A", m_pUnit = "W";
    
    struct SignalData {
        QString name;
        SignalType type;
        QVector<double> time;
        QVector<double> values;
        QVector<double> phase;
        bool hasPhase = false;
        QColor customColor;
        double lineWidth = 1.5;
        Qt::PenStyle penStyle = Qt::SolidLine;
        int paneIndex = -1;
    };
    
    QMap<QString, SignalData> m_signals;
    QMap<QString, int> m_pointCounters;
    QStringList m_nodeNames;
    
    void setupUi();
    void setupStyle();
    ChartPane* createPane(SignalType type);
    void removePane(int index);
    ChartPane* getPaneForType(SignalType type);
    void syncAxesX(QValueAxis* source);
    void zoomFitYOnly();
    void updateNodeItemStyle(QListWidgetItem* item);
    void updateLegend();
    void showAnalysisForSeries(const QString &seriesName);
    void exportSignalsCsv();
    bool buildValueAtCursor(QString &outText) const;
    void applyPlotQualityToViews();
    bool shouldUseOpenGL() const;
    bool shouldUseAntialiasing() const;
    int visiblePointBudget(int viewportWidth) const;
    void scheduleVisibleRangeRefresh();
    void showSignalContextMenu(const QString& seriesName, const QPoint& globalPos);

    bool m_preserveXRangeOnce = false;
    double m_preserveXMin = 0.0;
    double m_preserveXMax = 0.0;
    int m_holdXRangeCount = 0;
    double m_holdXMin = 0.0;
    double m_holdXMax = 0.0;
    bool m_rebuildQueued = false;
    QPointF m_lastMouseValue;
    bool m_hasLastMouseValue = false;
    double m_windowTime = 0.0;
    int m_maxDataSize = 1000000;

    struct ZoomState {
        double xMin, xMax;
        QList<QPair<double, double>> yRanges;  // Left Y-axis range per pane
        QList<QPair<double, double>> y2Ranges; // Right Y2-axis range per pane
    };
    QStack<ZoomState> m_zoomUndo;
    QStack<ZoomState> m_zoomRedo;
    void pushZoomState();
    void applyZoomState(const ZoomState &s);
};
