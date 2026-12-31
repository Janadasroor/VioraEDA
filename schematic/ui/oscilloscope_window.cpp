/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "oscilloscope_window.h"
#if __has_include("../../core/remote_display_server.h") && __has_include(<QtWebSockets/QWebSocketServer>)
#include "remote_display_server.h"
#define VIOSPICE_HAS_REMOTE_DISPLAY 1
#endif
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFrame>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QPushButton>
#include <QScrollArea>
#include <QFileDialog>
#include <QCloseEvent>
#include <QDebug>
#include <QJsonArray>
#include <QDateTime>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include "net_manager.h"

namespace {

QString formatBenchSI(double val, const QString& unit) {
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

double step125(double current, int direction, double minVal, double maxVal) {
    if (current <= 0.0) current = minVal;
    const double exp = std::floor(std::log10(current));
    const double base = std::pow(10.0, exp);
    const double mant = current / base;

    int idx = 0; // 0->1, 1->2, 2->5
    if (mant >= 3.5) idx = 2;
    else if (mant >= 1.5) idx = 1;
    else idx = 0;

    static constexpr double kSteps[3] = {1.0, 2.0, 5.0};
    int nextIdx = idx + (direction >= 0 ? 1 : -1);
    double nextBase = base;
    if (nextIdx > 2) { nextIdx = 0; nextBase *= 10.0; }
    else if (nextIdx < 0) { nextIdx = 2; nextBase /= 10.0; }

    return std::clamp(kSteps[nextIdx] * nextBase, minVal, maxVal);
}

QFrame* makeSectionCard(const QString& title, QWidget* parent, QVBoxLayout*& outBodyLayout, QWidget* headerRightWidget = nullptr) {
    QFrame* card = new QFrame(parent);
    card->setObjectName("BenchCard");
    QVBoxLayout* vl = new QVBoxLayout(card);
    vl->setContentsMargins(10, 7, 10, 8);
    vl->setSpacing(6);

    QHBoxLayout* hdrRow = new QHBoxLayout();
    hdrRow->setContentsMargins(0, 0, 0, 0);
    hdrRow->setSpacing(6);
    QLabel* hdr = new QLabel(title, card);
    hdr->setObjectName("BenchSectionTitle");
    hdrRow->addWidget(hdr);
    hdrRow->addStretch(1);
    if (headerRightWidget) {
        headerRightWidget->setParent(card);
        hdrRow->addWidget(headerRightWidget);
    }
    vl->addLayout(hdrRow);

    outBodyLayout = vl;
    return card;
}

} // namespace

OscilloscopeWindow::OscilloscopeWindow(const QUuid& itemId, const QString& itemName, QWidget* parent)
    : QMainWindow(parent), m_itemId(itemId), m_itemName(itemName) {
    
    setWindowTitle(QString("Viora MSO Oscilloscope — %1").arg(itemName));
    setObjectName("OscilloscopeWindow");
    setMinimumSize(960, 620);
    
    m_config = OscilloscopeItem::Config();

    setupUI();
    applyBenchStyle();
    syncScopeChannelTransforms();
}

OscilloscopeWindow::~OscilloscopeWindow() {}

void OscilloscopeWindow::applyBenchStyle() {
    setStyleSheet(QStringLiteral(R"(
        #OscilloscopeWindow, #OscilloscopeCentral {
            background-color: #0c1018;
            color: #e2e8f0;
            font-family: "Inter", "Segoe UI", sans-serif;
        }
        #BenchTopBar {
            background-color: #111622;
            border-bottom: 1px solid #1e293b;
        }
        #BenchBrand {
            color: #f8fafc;
            font-size: 12px;
            font-weight: 700;
            letter-spacing: 0.8px;
        }
        #BenchItemBadge {
            background-color: rgba(34, 211, 238, 0.12);
            color: #22d3ee;
            border: 1px solid rgba(34, 211, 238, 0.35);
            border-radius: 4px;
            padding: 2px 7px;
            font-family: monospace;
            font-size: 10px;
            font-weight: 700;
        }
        QPushButton#BenchTopBtn {
            background-color: #192131;
            color: #cbd5e1;
            border: 1px solid #283449;
            border-radius: 5px;
            padding: 4px 10px;
            font-size: 11px;
            font-weight: 600;
        }
        QPushButton#BenchTopBtn:hover {
            background-color: #222d42;
            color: #f8fafc;
            border-color: #3b4c6b;
        }
        QPushButton#BenchTopBtn:checked {
            background-color: rgba(245, 158, 11, 0.22);
            color: #fbbf24;
            border-color: #f59e0b;
        }
        QPushButton#BenchTopBtnPrimary {
            background-color: rgba(14, 165, 233, 0.18);
            color: #38bdf8;
            border: 1px solid rgba(56, 189, 248, 0.45);
            border-radius: 5px;
            padding: 4px 11px;
            font-size: 11px;
            font-weight: 700;
        }
        QPushButton#BenchTopBtnPrimary:hover {
            background-color: rgba(14, 165, 233, 0.30);
            color: #e0f2fe;
        }
        #BenchControlRail {
            background-color: #101520;
            border-left: 1px solid #1e293b;
        }
        #BenchSectionTitle {
            color: #64748b;
            font-size: 9px;
            font-weight: 700;
            letter-spacing: 0.9px;
        }
        #BenchCard {
            background-color: #151c29;
            border: 1px solid #222d40;
            border-radius: 6px;
        }
        #BenchFieldLabel {
            color: #94a3b8;
            font-size: 10px;
            font-weight: 600;
        }
        #TimebaseReadout {
            background-color: #0b0f17;
            color: #38bdf8;
            border: 1px solid #222f45;
            border-radius: 4px;
            padding: 3px 6px;
            font-family: monospace;
            font-size: 11px;
            font-weight: 700;
        }
        QPushButton#StepBtn {
            background-color: #1c2536;
            color: #cbd5e1;
            border: 1px solid #2b384e;
            border-radius: 4px;
            font-size: 12px;
            font-weight: 700;
            padding: 0px;
        }
        QPushButton#StepBtn:hover {
            background-color: #26334a;
            color: #ffffff;
            border-color: #475d82;
        }
        QPushButton#SegBtn {
            background-color: #0e131d;
            color: #94a3b8;
            border: 1px solid #222d40;
            border-radius: 4px;
            padding: 4px 4px;
            font-size: 10px;
            font-weight: 600;
        }
        QPushButton#SegBtn:hover {
            background-color: #1a2334;
            color: #e2e8f0;
        }
        QPushButton#SegBtn:checked {
            background-color: rgba(56, 189, 248, 0.18);
            color: #38bdf8;
            border-color: #38bdf8;
        }
        QDoubleSpinBox, QComboBox {
            background-color: #0b0f17;
            color: #e2e8f0;
            border: 1px solid #253146;
            border-radius: 4px;
            padding: 2px 5px;
            font-family: monospace;
            font-size: 10px;
            min-height: 20px;
        }
        QDoubleSpinBox:focus, QComboBox:focus {
            border-color: #38bdf8;
        }
        QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {
            width: 14px;
            background-color: #182030;
            border-left: 1px solid #253146;
        }
        QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover {
            background-color: #243047;
        }
        QComboBox::drop-down {
            border: none;
            width: 16px;
        }
        QComboBox QAbstractItemView {
            background-color: #131926;
            color: #e2e8f0;
            border: 1px solid #2b384e;
            selection-background-color: #1e3a5f;
        }
        QScrollArea {
            background: transparent;
            border: none;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 5px;
            margin: 0px;
        }
        QScrollBar::handle:vertical {
            background: #2b384e;
            border-radius: 2px;
            min-height: 20px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
    )"));
}

void OscilloscopeWindow::syncScopeChannelTransforms() {
    if (!m_scopeDisplay) return;
    for (int i = 0; i < m_config.channelCount && i < m_config.channels.size(); ++i) {
        const double vPerDiv = (m_config.channels[i].scale > 0.0) ? (1.0 / m_config.channels[i].scale) : 1.0;
        m_scopeDisplay->setChannelScaleOffset(QString("CH%1").arg(i + 1), vPerDiv, m_config.channels[i].offset);
    }
}

void OscilloscopeWindow::setConfig(const OscilloscopeItem::Config& cfg) {
    m_config = cfg;
    
    if (m_triggerSourceCombo) {
        m_triggerSourceCombo->blockSignals(true);
        m_triggerSourceCombo->clear();
        for (int i = 1; i <= m_config.channelCount; ++i) {
            m_triggerSourceCombo->addItem(QString("CH%1").arg(i));
        }
        m_triggerSourceCombo->setCurrentText(m_config.triggerSource);
        m_triggerSourceCombo->blockSignals(false);
    }

    if (m_cursorChannelCombo) {
        const QString prev = m_cursorChannelCombo->currentText();
        m_cursorChannelCombo->blockSignals(true);
        m_cursorChannelCombo->clear();
        for (int i = 1; i <= m_config.channelCount; ++i) {
            m_cursorChannelCombo->addItem(QString("CH%1").arg(i));
        }
        int idx = m_cursorChannelCombo->findText(prev);
        m_cursorChannelCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        m_cursorChannelCombo->blockSignals(false);
    }

    updateTimebaseReadout();

    if (m_triggerLevelSpin) {
        m_triggerLevelSpin->blockSignals(true);
        m_triggerLevelSpin->setValue(m_config.triggerLevel);
        m_triggerLevelSpin->blockSignals(false);
    }

    if (m_scopeDisplay) {
        m_scopeDisplay->setTimebase(m_config.timebase);
        m_scopeDisplay->setTrigger(m_config.triggerSource, m_config.triggerLevel);
        syncScopeChannelTransforms();
    }

    rebuildChannelControls();
}

void OscilloscopeWindow::updateTimebaseReadout() {
    if (m_timebaseReadout) {
        m_timebaseReadout->setText(formatBenchSI(m_config.timebase, "s") + "/div");
    }
}

void OscilloscopeWindow::stepTimebase(int direction) {
    const double next = step125(m_config.timebase, direction, 1e-9, 10.0);
    onTimebaseChanged(next);
}

void OscilloscopeWindow::stepChannelVoltsDiv(int ch, int direction) {
    if (ch < 0 || ch >= m_config.channels.size()) return;
    const double curVdiv = m_config.channels[ch].scale > 0 ? (1.0 / m_config.channels[ch].scale) : 1.0;
    const double next = step125(curVdiv, direction, 0.001, 1000.0);
    if (ch < m_channelUIs.size() && m_channelUIs[ch].voltsDiv) {
        m_channelUIs[ch].voltsDiv->setValue(next);
    } else {
        onVoltsDivChanged(ch, next);
    }
}

void OscilloscopeWindow::syncCursorButtons(MiniScopeWidget::CursorMode mode) {
    const int idx = static_cast<int>(mode);
    for (int i = 0; i < 4; ++i) {
        if (m_cursorBtns[i]) {
            m_cursorBtns[i]->blockSignals(true);
            m_cursorBtns[i]->setChecked(i == idx);
            m_cursorBtns[i]->blockSignals(false);
        }
    }
}

void OscilloscopeWindow::updateCursorTelemetry(const MiniScopeWidget::CursorMeasurements& m) {
    const bool active = m_scopeDisplay && m_scopeDisplay->cursorMode() != MiniScopeWidget::CursorNone;
    const bool hasX = m_scopeDisplay && (m_scopeDisplay->cursorMode() == MiniScopeWidget::CursorTime ||
                                         m_scopeDisplay->cursorMode() == MiniScopeWidget::CursorBoth);
    const bool hasY = m_scopeDisplay && (m_scopeDisplay->cursorMode() == MiniScopeWidget::CursorVoltage ||
                                         m_scopeDisplay->cursorMode() == MiniScopeWidget::CursorBoth);

    if (!active) {
        if (m_cursorDeltaTimeLabel) m_cursorDeltaTimeLabel->setText("ΔX\n--");
        if (m_cursorFreqLabel)      m_cursorFreqLabel->setText("1/ΔX\n--");
        if (m_cursorDeltaVoltLabel) m_cursorDeltaVoltLabel->setText("ΔY\n--");
        if (m_cursorRmsLabel)       m_cursorRmsLabel->setText("RMS\n--");
        if (m_cursorMeanLabel)      m_cursorMeanLabel->setText("Mean\n--");
        if (m_cursorVppLabel)       m_cursorVppLabel->setText("Vpp\n--");
        if (m_cursorMinLabel)       m_cursorMinLabel->setText("Min\n--");
        if (m_cursorMaxLabel)       m_cursorMaxLabel->setText("Max\n--");
        if (m_cursorDeltaAtXLabel)  m_cursorDeltaAtXLabel->setText("ΔV(X)\n--");
        return;
    }

    if (m_cursorDeltaTimeLabel) m_cursorDeltaTimeLabel->setText(hasX ? ("ΔX\n" + formatBenchSI(m.dt, "s")) : "ΔX\n--");
    if (m_cursorFreqLabel)      m_cursorFreqLabel->setText(hasX ? ("1/ΔX\n" + formatBenchSI(m.freq, "Hz")) : "1/ΔX\n--");
    if (m_cursorDeltaVoltLabel) m_cursorDeltaVoltLabel->setText(hasY ? ("ΔY\n" + formatBenchSI(m.dvCursors, "V")) : "ΔY\n--");

    const bool showWin = hasX && m.hasWindowStats;
    if (m_cursorRmsLabel)       m_cursorRmsLabel->setText(showWin ? ("RMS\n" + formatBenchSI(m.rms, "V")) : "RMS\n--");
    if (m_cursorMeanLabel)      m_cursorMeanLabel->setText(showWin ? ("Mean\n" + formatBenchSI(m.mean, "V")) : "Mean\n--");
    if (m_cursorVppLabel)       m_cursorVppLabel->setText(showWin ? ("Vpp\n" + formatBenchSI(m.vpp, "V")) : "Vpp\n--");
    if (m_cursorMinLabel)       m_cursorMinLabel->setText(showWin ? ("Min\n" + formatBenchSI(m.minVal, "V")) : "Min\n--");
    if (m_cursorMaxLabel)       m_cursorMaxLabel->setText(showWin ? ("Max\n" + formatBenchSI(m.maxVal, "V")) : "Max\n--");
    if (m_cursorDeltaAtXLabel)  m_cursorDeltaAtXLabel->setText(showWin ? ("ΔV(X)\n" + formatBenchSI(m.deltaAtX, "V")) : "ΔV(X)\n--");
}

void OscilloscopeWindow::setupUI() {
    QWidget* central = new QWidget(this);
    central->setObjectName("OscilloscopeCentral");
    setCentralWidget(central);
    
    QVBoxLayout* rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 1. Flagship Bench Instrument Header Bar
    QFrame* topBar = new QFrame(central);
    topBar->setObjectName("BenchTopBar");
    topBar->setFixedHeight(42);
    QHBoxLayout* topHl = new QHBoxLayout(topBar);
    topHl->setContentsMargins(14, 0, 14, 0);
    topHl->setSpacing(8);

    QLabel* ledDot = new QLabel(topBar);
    ledDot->setFixedSize(8, 8);
    ledDot->setStyleSheet("background-color: #22d3ee; border-radius: 4px;");
    topHl->addWidget(ledDot);

    QLabel* brandLbl = new QLabel("VIORA MSO", topBar);
    brandLbl->setObjectName("BenchBrand");
    topHl->addWidget(brandLbl);

    QLabel* itemBadge = new QLabel(m_itemName.toUpper(), topBar);
    itemBadge->setObjectName("BenchItemBadge");
    itemBadge->setFixedHeight(22);
    topHl->addWidget(itemBadge);

    topHl->addStretch(1);

    QPushButton* autoSetBtn = new QPushButton("Auto Set", topBar);
    autoSetBtn->setObjectName("BenchTopBtnPrimary");
    autoSetBtn->setToolTip("Auto-scale vertical V/div and horizontal timebase to fit active waveforms");
    topHl->addWidget(autoSetBtn);

    QPushButton* fitYBtn = new QPushButton("Fit Y", topBar);
    fitYBtn->setObjectName("BenchTopBtn");
    fitYBtn->setToolTip("Auto-scale vertical V/div for active channels");
    topHl->addWidget(fitYBtn);

    m_singleBtn = new QPushButton("Single", topBar);
    m_singleBtn->setObjectName("BenchTopBtn");
    m_singleBtn->setCheckable(true);
    m_singleBtn->setToolTip("Arm single-shot trigger capture (freezes on next valid trigger edge)");
    topHl->addWidget(m_singleBtn);

    m_xyBtn = new QPushButton("X–Y", topBar);
    m_xyBtn->setObjectName("BenchTopBtn");
    m_xyBtn->setCheckable(true);
    m_xyBtn->setChecked(m_config.xyMode);
    m_xyBtn->setToolTip("Toggle X–Y Lissajous mode (CH1 on X axis vs CH2 on Y axis)");
    topHl->addWidget(m_xyBtn);

    m_freezeBtn = new QPushButton("Freeze", topBar);
    m_freezeBtn->setObjectName("BenchTopBtn");
    m_freezeBtn->setToolTip("Capture current waveforms as a ghost reference memory layer");
    topHl->addWidget(m_freezeBtn);

    m_clearMemBtn = new QPushButton("Clear Mem", topBar);
    m_clearMemBtn->setObjectName("BenchTopBtn");
    m_clearMemBtn->setToolTip("Clear all frozen memory reference layers");
    topHl->addWidget(m_clearMemBtn);

    QPushButton* csvBtn = new QPushButton("Export CSV", topBar);
    csvBtn->setObjectName("BenchTopBtn");
    csvBtn->setToolTip("Export active oscilloscope traces to CSV");
    topHl->addWidget(csvBtn);

    QPushButton* propBtn = new QPushButton("Properties", topBar);
    propBtn->setObjectName("BenchTopBtn");
    propBtn->setToolTip("Open Oscilloscope channel and probe properties");
    topHl->addWidget(propBtn);

    rootLayout->addWidget(topBar);

    // 2. Main Bench Body (OLED Display + Right Instrument Control Rail)
    QHBoxLayout* bodyLayout = new QHBoxLayout();
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    rootLayout->addLayout(bodyLayout, 1);

    QWidget* displayWrap = new QWidget(central);
    QVBoxLayout* displayVl = new QVBoxLayout(displayWrap);
    displayVl->setContentsMargins(10, 10, 10, 10);
    displayVl->setSpacing(0);

    m_scopeDisplay = new MiniScopeWidget(displayWrap);
    displayVl->addWidget(m_scopeDisplay);
    bodyLayout->addWidget(displayWrap, 1);
    
    // Right Bench Control Rail
    QFrame* controlRail = new QFrame(central);
    controlRail->setObjectName("BenchControlRail");
    controlRail->setFixedWidth(292);
    QVBoxLayout* controlLayout = new QVBoxLayout(controlRail);
    controlLayout->setContentsMargins(10, 9, 10, 9);
    controlLayout->setSpacing(7);
    bodyLayout->addWidget(controlRail);

    // Channels header + Scroll Area
    QLabel* chSectionLbl = new QLabel("VERTICAL CHANNELS", controlRail);
    chSectionLbl->setObjectName("BenchSectionTitle");
    controlLayout->addWidget(chSectionLbl);

    QScrollArea* scrollArea = new QScrollArea(controlRail);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QWidget* channelsContainer = new QWidget(scrollArea);
    channelsContainer->setStyleSheet("background: transparent;");
    m_channelsContainerLayout = new QVBoxLayout(channelsContainer);
    m_channelsContainerLayout->setContentsMargins(0, 0, 2, 0);
    m_channelsContainerLayout->setSpacing(5);
    scrollArea->setWidget(channelsContainer);
    controlLayout->addWidget(scrollArea, 1);

    rebuildChannelControls();
    
    // Horizontal & Trigger Card
    QVBoxLayout* hBody = nullptr;
    QFrame* hCard = makeSectionCard("HORIZONTAL & TRIGGER", controlRail, hBody);

    QHBoxLayout* tbRow = new QHBoxLayout();
    tbRow->setSpacing(5);
    QLabel* tbLbl = new QLabel("T/div", hCard);
    tbLbl->setObjectName("BenchFieldLabel");
    tbLbl->setFixedWidth(34);
    tbRow->addWidget(tbLbl);

    QPushButton* tbDecBtn = new QPushButton("−", hCard);
    tbDecBtn->setObjectName("StepBtn");
    tbDecBtn->setFixedSize(22, 22);
    tbRow->addWidget(tbDecBtn);

    m_timebaseReadout = new QLabel(hCard);
    m_timebaseReadout->setObjectName("TimebaseReadout");
    m_timebaseReadout->setAlignment(Qt::AlignCenter);
    updateTimebaseReadout();
    tbRow->addWidget(m_timebaseReadout, 1);

    QPushButton* tbIncBtn = new QPushButton("+", hCard);
    tbIncBtn->setObjectName("StepBtn");
    tbIncBtn->setFixedSize(22, 22);
    tbRow->addWidget(tbIncBtn);
    hBody->addLayout(tbRow);

    QHBoxLayout* trigRow = new QHBoxLayout();
    trigRow->setSpacing(6);
    QLabel* trigSrcLbl = new QLabel("Trig", hCard);
    trigSrcLbl->setObjectName("BenchFieldLabel");
    trigSrcLbl->setFixedWidth(34);
    trigRow->addWidget(trigSrcLbl);

    m_triggerSourceCombo = new QComboBox(hCard);
    for (int i = 1; i <= m_config.channelCount; ++i) {
        m_triggerSourceCombo->addItem(QString("CH%1").arg(i));
    }
    m_triggerSourceCombo->setCurrentText(m_config.triggerSource);
    m_triggerSourceCombo->setFixedWidth(66);
    trigRow->addWidget(m_triggerSourceCombo);

    QLabel* trigLvlLbl = new QLabel("Lvl", hCard);
    trigLvlLbl->setObjectName("BenchFieldLabel");
    trigRow->addWidget(trigLvlLbl);

    m_triggerLevelSpin = new QDoubleSpinBox(hCard);
    m_triggerLevelSpin->setRange(-4.0, 4.0);
    m_triggerLevelSpin->setSingleStep(0.25);
    m_triggerLevelSpin->setDecimals(2);
    m_triggerLevelSpin->setSuffix(" div");
    m_triggerLevelSpin->setValue(m_config.triggerLevel);
    trigRow->addWidget(m_triggerLevelSpin, 1);

    m_triggerSlopeBtn = new QPushButton(m_config.triggerSlope == OscilloscopeItem::TriggerFalling ? "↘" : "↗", hCard);
    m_triggerSlopeBtn->setObjectName("SegBtn");
    m_triggerSlopeBtn->setCheckable(true);
    m_triggerSlopeBtn->setChecked(m_config.triggerSlope == OscilloscopeItem::TriggerFalling);
    m_triggerSlopeBtn->setFixedSize(26, 22);
    m_triggerSlopeBtn->setToolTip("Trigger slope: Rising (↗) or Falling (↘)");
    trigRow->addWidget(m_triggerSlopeBtn);
    hBody->addLayout(trigRow);

    QHBoxLayout* mathRow = new QHBoxLayout();
    mathRow->setSpacing(6);
    QLabel* mathLbl = new QLabel("Math", hCard);
    mathLbl->setObjectName("BenchFieldLabel");
    mathLbl->setFixedWidth(34);
    mathRow->addWidget(mathLbl);

    m_mathModeCombo = new QComboBox(hCard);
    m_mathModeCombo->addItem("Off");
    m_mathModeCombo->addItem("CH1 − CH2");
    m_mathModeCombo->addItem("CH1 + CH2");
    m_mathModeCombo->addItem("CH1 × CH2");
    m_mathModeCombo->setCurrentIndex(std::clamp(m_config.mathMode, 0, 3));
    m_mathModeCombo->setToolTip("Real-time Math channel computed from CH1 and CH2 in engineering units");
    mathRow->addWidget(m_mathModeCombo, 1);
    hBody->addLayout(mathRow);

    controlLayout->addWidget(hCard);

    // Precision Cursors & Gated Window Measurements Card
    m_cursorChannelCombo = new QComboBox(controlRail);
    m_cursorChannelCombo->setFixedWidth(62);
    m_cursorChannelCombo->setFixedHeight(20);
    for (int i = 1; i <= m_config.channelCount; ++i) {
        m_cursorChannelCombo->addItem(QString("CH%1").arg(i));
    }
    m_cursorChannelCombo->setToolTip("Channel measured between X1 and X2 cursors (RMS, Mean, Min, Max, Vpp, ΔV)");

    QVBoxLayout* curBody = nullptr;
    QFrame* curCard = makeSectionCard("CURSORS & WINDOW STATS", controlRail, curBody, m_cursorChannelCombo);

    QHBoxLayout* segRow = new QHBoxLayout();
    segRow->setSpacing(4);
    static const char* kCurLabels[4] = {"Off", "Time X", "Volt Y", "X + Y"};
    for (int i = 0; i < 4; ++i) {
        QPushButton* btn = new QPushButton(kCurLabels[i], curCard);
        btn->setObjectName("SegBtn");
        btn->setCheckable(true);
        btn->setChecked(i == 0);
        m_cursorBtns[i] = btn;
        segRow->addWidget(btn, 1);
        connect(btn, &QPushButton::clicked, this, [this, i]() {
            if (m_scopeDisplay) {
                m_scopeDisplay->setCursorMode(static_cast<MiniScopeWidget::CursorMode>(i));
            }
        });
    }
    curBody->addLayout(segRow);

    // 3x3 Telemetry Grid: ΔX, 1/ΔX, ΔY | RMS, Mean, Vpp | Min, Max, ΔV(X)
    QGridLayout* curReadGrid = new QGridLayout();
    curReadGrid->setContentsMargins(0, 1, 0, 0);
    curReadGrid->setHorizontalSpacing(4);
    curReadGrid->setVerticalSpacing(4);

    auto makeStatTile = [&](const QString& initText, const QString& colorHex) {
        QLabel* l = new QLabel(initText, curCard);
        l->setStyleSheet(QString(
            "background-color: #0b0f17; color: %1; border: 1px solid #1e293b; border-radius: 4px; "
            "padding: 3px 4px; font-family: monospace; font-size: 9px; font-weight: 700;"
        ).arg(colorHex));
        l->setAlignment(Qt::AlignCenter);
        return l;
    };

    m_cursorDeltaTimeLabel = makeStatTile("ΔX\n--", "#22d3ee");
    m_cursorFreqLabel      = makeStatTile("1/ΔX\n--", "#38bdf8");
    m_cursorDeltaVoltLabel = makeStatTile("ΔY\n--", "#e879f9");

    m_cursorRmsLabel       = makeStatTile("RMS\n--", "#facc15");
    m_cursorMeanLabel      = makeStatTile("Mean\n--", "#34d399");
    m_cursorVppLabel       = makeStatTile("Vpp\n--", "#cbd5e1");

    m_cursorMinLabel       = makeStatTile("Min\n--", "#94a3b8");
    m_cursorMaxLabel       = makeStatTile("Max\n--", "#94a3b8");
    m_cursorDeltaAtXLabel  = makeStatTile("ΔV(X)\n--", "#fb923c");

    curReadGrid->addWidget(m_cursorDeltaTimeLabel, 0, 0);
    curReadGrid->addWidget(m_cursorFreqLabel,      0, 1);
    curReadGrid->addWidget(m_cursorDeltaVoltLabel, 0, 2);
    curReadGrid->addWidget(m_cursorRmsLabel,       1, 0);
    curReadGrid->addWidget(m_cursorMeanLabel,      1, 1);
    curReadGrid->addWidget(m_cursorVppLabel,       1, 2);
    curReadGrid->addWidget(m_cursorMinLabel,       2, 0);
    curReadGrid->addWidget(m_cursorMaxLabel,       2, 1);
    curReadGrid->addWidget(m_cursorDeltaAtXLabel,  2, 2);
    curBody->addLayout(curReadGrid);

    controlLayout->addWidget(curCard);

    // Wire bench actions
    connect(autoSetBtn, &QPushButton::clicked, this, &OscilloscopeWindow::zoomToFit);
    connect(fitYBtn, &QPushButton::clicked, this, &OscilloscopeWindow::fitYAxis);
    connect(m_freezeBtn, &QPushButton::clicked, this, &OscilloscopeWindow::onFreezeClicked);
    connect(m_clearMemBtn, &QPushButton::clicked, this, &OscilloscopeWindow::onClearMemoriesClicked);
    connect(csvBtn, &QPushButton::clicked, this, [this]() {
        if (!m_scopeDisplay) return;
        const QString path = QFileDialog::getSaveFileName(this, "Export Waveforms CSV", QString(), "CSV Files (*.csv)");
        if (!path.isEmpty()) m_scopeDisplay->exportToCsv(path);
    });
    connect(propBtn, &QPushButton::clicked, this, [this]() {
        Q_EMIT propertiesRequested(m_itemId);
    });
    connect(m_scopeDisplay, &MiniScopeWidget::propertiesRequested, this, [this]() {
        Q_EMIT propertiesRequested(m_itemId);
    });

    connect(tbDecBtn, &QPushButton::clicked, this, [this]() { stepTimebase(-1); });
    connect(tbIncBtn, &QPushButton::clicked, this, [this]() { stepTimebase(+1); });

    connect(m_cursorChannelCombo, &QComboBox::currentTextChanged, this, [this](const QString& ch) {
        if (m_scopeDisplay) m_scopeDisplay->setCursorChannel(ch);
    });

    connect(m_scopeDisplay, &MiniScopeWidget::zoomToFitRequested, this, &OscilloscopeWindow::zoomToFit);
    connect(m_scopeDisplay, &MiniScopeWidget::fitYAxisRequested, this, &OscilloscopeWindow::fitYAxis);
    connect(m_scopeDisplay, &MiniScopeWidget::timebaseChanged, this, [this](double tb) {
        m_config.timebase = tb;
        updateTimebaseReadout();
        Q_EMIT configChanged(m_itemId, m_config);
    });
    connect(m_scopeDisplay, &MiniScopeWidget::cursorModeChanged, this, &OscilloscopeWindow::syncCursorButtons);
    connect(m_scopeDisplay, &MiniScopeWidget::cursorMeasurementsChanged, this, &OscilloscopeWindow::updateCursorTelemetry);

    connect(m_scopeDisplay, &MiniScopeWidget::rubberBandZoomCompleted, this, [this](double /*tMin*/, double /*tMax*/, double yMinDiv, double yMaxDiv) {
        double divSpan = std::abs(yMaxDiv - yMinDiv);
        if (divSpan > 0.3) {
            double centerDiv = (yMinDiv + yMaxDiv) / 2.0;
            double zoomFactor = 8.0 / divSpan;
            int count = m_config.channelCount;
            for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
                if (!m_config.channels[i].enabled) continue;
                double oldScale = m_config.channels[i].scale;
                double oldOffset = m_config.channels[i].offset;
                double newScale = oldScale * zoomFactor;
                double newOffset = (oldOffset - centerDiv) * zoomFactor;
                m_config.channels[i].scale = newScale;
                m_config.channels[i].offset = newOffset;
                if (i < m_channelUIs.size()) {
                    if (m_channelUIs[i].voltsDiv) {
                        m_channelUIs[i].voltsDiv->blockSignals(true);
                        m_channelUIs[i].voltsDiv->setValue(1.0 / std::max(1e-6, newScale));
                        m_channelUIs[i].voltsDiv->blockSignals(false);
                    }
                    if (m_channelUIs[i].offset) {
                        m_channelUIs[i].offset->blockSignals(true);
                        m_channelUIs[i].offset->setValue(newOffset);
                        m_channelUIs[i].offset->blockSignals(false);
                    }
                }
            }
            syncScopeChannelTransforms();
            Q_EMIT configChanged(m_itemId, m_config);
            reprocessTraces();
        }
    });

    connect(m_triggerSourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OscilloscopeWindow::onTriggerSourceChanged);
    connect(m_triggerLevelSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &OscilloscopeWindow::onTriggerLevelChanged);
    connect(m_triggerSlopeBtn, &QPushButton::toggled, this, &OscilloscopeWindow::onTriggerSlopeToggled);
    connect(m_singleBtn, &QPushButton::clicked, this, &OscilloscopeWindow::onSingleClicked);
    connect(m_xyBtn, &QPushButton::toggled, this, &OscilloscopeWindow::onXyToggled);
    connect(m_mathModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &OscilloscopeWindow::onMathModeChanged);
}

void OscilloscopeWindow::rebuildChannelControls() {
    if (!m_channelsContainerLayout) return;

    QLayoutItem* item;
    while ((item = m_channelsContainerLayout->takeAt(0)) != nullptr) {
        if (item->widget()) delete item->widget();
        delete item;
    }
    m_channelUIs.clear();

    const int count = m_config.channelCount;
    m_channelUIs.resize(count);

    for (int i = 0; i < count; ++i) {
        const auto& ch = (i < m_config.channels.size()) ? m_config.channels[i] : OscilloscopeItem::ChannelConfig();
        const QString colHex = ch.color.name();

        QFrame* card = new QFrame(this);
        card->setStyleSheet(QString(
            "QFrame { background-color: #151c29; border: 1px solid #222d40; border-left: 3px solid %1; border-radius: 6px; }"
        ).arg(colHex));

        QVBoxLayout* vl = new QVBoxLayout(card);
        vl->setContentsMargins(8, 5, 8, 5);
        vl->setSpacing(4);

        QHBoxLayout* row1 = new QHBoxLayout();
        row1->setSpacing(5);

        QPushButton* enBtn = new QPushButton(QString("● CH%1").arg(i + 1), card);
        enBtn->setCheckable(true);
        enBtn->setChecked(ch.enabled);
        enBtn->setFixedHeight(21);
        enBtn->setStyleSheet(QString(
            "QPushButton { background-color: #0e131d; color: #64748b; border: 1px solid #253146; border-radius: 4px; padding: 0 7px; font-size: 10px; font-weight: 700; }"
            "QPushButton:checked { background-color: rgba(%1,%2,%3, 42); color: %4; border-color: %4; }"
        ).arg(ch.color.red()).arg(ch.color.green()).arg(ch.color.blue()).arg(colHex));
        row1->addWidget(enBtn);

        QPushButton* diffBtn = new QPushButton("DIFF", card);
        diffBtn->setCheckable(true);
        diffBtn->setChecked(ch.floatingGround);
        diffBtn->setFixedHeight(21);
        diffBtn->setToolTip("Measure differential (CH+ − CH−) across floating nodes");
        diffBtn->setStyleSheet(
            "QPushButton { background-color: #0e131d; color: #64748b; border: 1px solid #253146; border-radius: 4px; padding: 0 6px; font-size: 9px; font-weight: 700; }"
            "QPushButton:checked { background-color: rgba(245, 158, 11, 0.20); color: #fbbf24; border-color: #f59e0b; }"
        );
        row1->addWidget(diffBtn);

        auto couplingLabel = [](int c) -> QString {
            if (c == OscilloscopeItem::CouplingAC) return QStringLiteral("AC");
            if (c == OscilloscopeItem::CouplingGND) return QStringLiteral("GND");
            return QStringLiteral("DC");
        };
        auto couplingStyle = [](int c) -> QString {
            if (c == OscilloscopeItem::CouplingAC) {
                return QStringLiteral("QPushButton { background-color: rgba(16, 185, 129, 0.20); color: #34d399; border: 1px solid #10b981; border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
            }
            if (c == OscilloscopeItem::CouplingGND) {
                return QStringLiteral("QPushButton { background-color: rgba(100, 116, 139, 0.25); color: #94a3b8; border: 1px solid #64748b; border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
            }
            return QStringLiteral("QPushButton { background-color: rgba(56, 189, 248, 0.16); color: #38bdf8; border: 1px solid rgba(56, 189, 248, 0.55); border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
        };
        QPushButton* coupBtn = new QPushButton(couplingLabel(ch.coupling), card);
        coupBtn->setFixedHeight(21);
        coupBtn->setMinimumWidth(30);
        coupBtn->setToolTip("Input coupling: DC (direct), AC (DC-blocked ripple), GND (0 V baseline)");
        coupBtn->setStyleSheet(couplingStyle(ch.coupling));
        row1->addWidget(coupBtn);

        row1->addStretch(1);

        QLabel* offsLbl = new QLabel("Offs", card);
        offsLbl->setStyleSheet("border: none; background: transparent; color: #64748b; font-size: 9px; font-weight: 600;");
        row1->addWidget(offsLbl);

        QDoubleSpinBox* offsSpin = new QDoubleSpinBox(card);
        offsSpin->setRange(-1000.0, 1000.0);
        offsSpin->setSingleStep(0.5);
        offsSpin->setDecimals(2);
        offsSpin->setFixedWidth(64);
        offsSpin->setValue(ch.offset);
        row1->addWidget(offsSpin);

        vl->addLayout(row1);

        QHBoxLayout* row2 = new QHBoxLayout();
        row2->setSpacing(4);

        QLabel* vdivLbl = new QLabel("V/div", card);
        vdivLbl->setStyleSheet("border: none; background: transparent; color: #94a3b8; font-size: 10px; font-weight: 600;");
        vdivLbl->setFixedWidth(34);
        row2->addWidget(vdivLbl);

        QPushButton* decBtn = new QPushButton("−", card);
        decBtn->setObjectName("StepBtn");
        decBtn->setFixedSize(21, 21);
        row2->addWidget(decBtn);

        QDoubleSpinBox* vdivSpin = new QDoubleSpinBox(card);
        vdivSpin->setRange(0.001, 1000.0);
        vdivSpin->setDecimals(3);
        vdivSpin->setSuffix(" V");
        vdivSpin->setValue(ch.scale > 0 ? (1.0 / ch.scale) : 1.0);
        row2->addWidget(vdivSpin, 1);

        QPushButton* incBtn = new QPushButton("+", card);
        incBtn->setObjectName("StepBtn");
        incBtn->setFixedSize(21, 21);
        row2->addWidget(incBtn);

        vl->addLayout(row2);

        m_channelUIs[i].card = card;
        m_channelUIs[i].enabledBtn = enBtn;
        m_channelUIs[i].floatingBtn = diffBtn;
        m_channelUIs[i].couplingBtn = coupBtn;
        m_channelUIs[i].voltsDiv = vdivSpin;
        m_channelUIs[i].offset = offsSpin;

        m_channelsContainerLayout->addWidget(card);

        connect(enBtn, &QPushButton::toggled, this, [this, i](bool c) { onChannelToggled(i, c); });
        connect(diffBtn, &QPushButton::toggled, this, [this, i](bool c) { onFloatingToggled(i, c); });
        connect(coupBtn, &QPushButton::clicked, this, [this, i]() { onCouplingCycled(i); });
        connect(vdivSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, i](double v) { onVoltsDivChanged(i, v); });
        connect(offsSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, i](double v) { onOffsetChanged(i, v); });
        connect(decBtn, &QPushButton::clicked, this, [this, i]() { stepChannelVoltsDiv(i, -1); });
        connect(incBtn, &QPushButton::clicked, this, [this, i]() { stepChannelVoltsDiv(i, +1); });
    }

    m_channelsContainerLayout->addStretch(1);
}

void OscilloscopeWindow::updateRealTimeData(const std::vector<double>& times, const std::vector<std::vector<double>>& values, const QStringList& names, SchematicItem* item, NetManager* netManager) {
    if (times.empty() || values.empty() || names.empty()) return;
    if (m_singleArmed && m_singleCaptured) return;

    if (netManager) {
        m_lastNetManager = netManager;
    }
    if (item) {
        m_cachedItem = item;
    }

    QMap<QString, QVector<QPointF>> visibleTraces;
    int count = m_config.channelCount;
    
    auto cleanNetName = [](const QString& s) -> QString {
        QString t = s.trimmed();
        if (t.startsWith("v(", Qt::CaseInsensitive) && t.endsWith(")")) {
            t = t.mid(2, t.length() - 3).trimmed();
        }
        return t;
    };

    auto findWaveIdx = [&](const QString& net) -> int {
        if (net.isEmpty()) return -1;
        const QString cNet = cleanNetName(net);
        for (int idx = 0; idx < names.size(); ++idx) {
            const QString cName = cleanNetName(names[idx]);
            if (cName.compare(cNet, Qt::CaseInsensitive) == 0) {
                return idx;
            }
        }
        return -1;
    };

    for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
        if (!m_config.channels[i].enabled) continue;
        
        QString posNet, negNet;
        if (m_cachedItem && m_lastNetManager) {
            const auto pts = m_cachedItem->connectionPoints();
            if (i < pts.size()) {
                posNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[i]));
            }
            if (count + i < pts.size()) {
                negNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[count + i]));
            }
        }

        if (posNet.isEmpty()) continue;

        int posIdx = findWaveIdx(posNet);
        if (posIdx < 0) continue;

        int negIdx = findWaveIdx(negNet);

        QVector<QPointF> points;
        points.reserve(times.size());

        double scale = m_config.channels[i].scale;
        double offset = m_config.channels[i].offset;
        bool floating = m_config.channels[i].floatingGround;
        const int coupling = m_config.channels[i].coupling;

        double dcMean = 0.0;
        if (coupling == OscilloscopeItem::CouplingAC) {
            size_t cnt = 0;
            for (size_t s = 0; s < times.size() && s < values.size(); ++s) {
                const auto& row = values[s];
                if (posIdx >= (int)row.size()) break;
                double v = row[posIdx];
                if (floating && negIdx >= 0 && negIdx < (int)row.size()) v -= row[negIdx];
                dcMean += v;
                ++cnt;
            }
            if (cnt > 0) dcMean /= static_cast<double>(cnt);
        }

        for (size_t s = 0; s < times.size(); ++s) {
            if (s >= values.size()) break;
            const auto& row = values[s];
            if (posIdx >= (int)row.size()) break;

            double v = 0.0;
            if (coupling != OscilloscopeItem::CouplingGND) {
                v = row[posIdx];
                if (floating && negIdx >= 0 && negIdx < (int)row.size()) {
                    v -= row[negIdx];
                }
                if (coupling == OscilloscopeItem::CouplingAC) {
                    v -= dcMean;
                }
            }
            points.append(QPointF(times[s], (v * scale) + offset));
        }

        if (!points.isEmpty()) {
            visibleTraces[QString("CH%1").arg(i+1)] = points;
        }
    }

    QMap<QString, QColor> traceColors;
    for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
        traceColors[QString("CH%1").arg(i + 1)] = m_config.channels[i].color;
    }

    if (m_scopeDisplay) {
        syncScopeChannelTransforms();
        m_scopeDisplay->setTimebase(m_config.timebase);
        if (!visibleTraces.isEmpty()) {
            m_scopeDisplay->appendMultiTraceData(visibleTraces, traceColors);
        }
    }
}

void OscilloscopeWindow::updateResults(const SimResults& results, NetManager* netManager, SchematicItem* item) {
    m_lastNetManager = netManager;
    m_cachedResults = results;
    m_hasCachedResults = true;
    m_cachedItem = item;

    if (!m_initialFitDone) {
        m_initialFitDone = true;
        zoomToFit();
    } else {
        reprocessTraces();
    }
}

static QString cleanNetName(const QString& s) {
    QString t = s.trimmed();
    if (t.startsWith("v(", Qt::CaseInsensitive) && t.endsWith(")")) {
        t = t.mid(2, t.length() - 3).trimmed();
    }
    return t;
}

void OscilloscopeWindow::autoScaleChannels() {
    int count = m_config.channelCount;
    bool changed = false;

    if (m_hasCachedResults) {
        for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
            if (!m_config.channels[i].enabled) continue;

            QString posNet, negNet;
            if (m_cachedItem && m_lastNetManager) {
                const auto pts = m_cachedItem->connectionPoints();
                if (i < pts.size()) posNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[i]));
                if (count + i < pts.size()) negNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[count + i]));
            }

            if (posNet.isEmpty()) continue;

            auto matchWave = [](const SimWaveform& wave, const QString& targetNet) -> bool {
                if (targetNet.isEmpty()) return false;
                const QString wName = QString::fromStdString(wave.name);
                const QString cTarget = cleanNetName(targetNet);
                const QString cWave = cleanNetName(wName);

                if (cTarget.compare(cWave, Qt::CaseInsensitive) == 0) return true;
                if (wName.compare(targetNet, Qt::CaseInsensitive) == 0) return true;
                if (wName.compare("V(" + targetNet + ")", Qt::CaseInsensitive) == 0) return true;
                if (wName.endsWith("(" + targetNet + ")", Qt::CaseInsensitive)) return true;
                return false;
            };

            const SimWaveform* pWave = nullptr;
            const SimWaveform* nWave = nullptr;

            for (const auto& wave : m_cachedResults.waveforms) {
                if (!pWave && matchWave(wave, posNet)) pWave = &wave;
                else if (!nWave && matchWave(wave, negNet)) nWave = &wave;
            }

            if (pWave && !pWave->yData.empty()) {
                double minY = pWave->yData[0];
                double maxY = pWave->yData[0];
                bool floating = m_config.channels[i].floatingGround;

                for (size_t s = 0; s < pWave->yData.size(); ++s) {
                    double v = pWave->yData[s];
                    if (floating && nWave && s < nWave->yData.size()) v -= nWave->yData[s];
                    minY = std::min(minY, v);
                    maxY = std::max(maxY, v);
                }

                double vpp = std::max(1e-4, maxY - minY);
                double idealVdiv = vpp / 6.0;

                double exponent = std::floor(std::log10(idealVdiv));
                double mantissa = idealVdiv / std::pow(10.0, exponent);
                double standardMantissa = 1.0;
                if (mantissa > 5.0) standardMantissa = 10.0;
                else if (mantissa > 2.0) standardMantissa = 5.0;
                else if (mantissa > 1.0) standardMantissa = 2.0;

                double niceVdiv = standardMantissa * std::pow(10.0, exponent);
                niceVdiv = std::clamp(niceVdiv, 0.001, 1000.0);

                double midV = (minY + maxY) / 2.0;
                double idealOffsetDivs = -midV / niceVdiv;

                m_config.channels[i].scale = 1.0 / niceVdiv;
                m_config.channels[i].offset = idealOffsetDivs;
                changed = true;

                if (i < m_channelUIs.size()) {
                    if (m_channelUIs[i].voltsDiv) {
                        m_channelUIs[i].voltsDiv->blockSignals(true);
                        m_channelUIs[i].voltsDiv->setValue(niceVdiv);
                        m_channelUIs[i].voltsDiv->blockSignals(false);
                    }
                    if (m_channelUIs[i].offset) {
                        m_channelUIs[i].offset->blockSignals(true);
                        m_channelUIs[i].offset->setValue(idealOffsetDivs);
                        m_channelUIs[i].offset->blockSignals(false);
                    }
                }
            }
        }
    } else if (m_scopeDisplay) {
        for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
            if (!m_config.channels[i].enabled) continue;
            QString chKey = QString("CH%1").arg(i + 1);
            auto stats = m_scopeDisplay->getTraceStats(chKey);
            if (stats.hasData && stats.maxV > stats.minV) {
                double vpp = std::max(1e-4, stats.maxV - stats.minV);
                double idealVdiv = vpp / 6.0;

                double exponent = std::floor(std::log10(idealVdiv));
                double mantissa = idealVdiv / std::pow(10.0, exponent);
                double standardMantissa = 1.0;
                if (mantissa > 5.0) standardMantissa = 10.0;
                else if (mantissa > 2.0) standardMantissa = 5.0;
                else if (mantissa > 1.0) standardMantissa = 2.0;

                double niceVdiv = standardMantissa * std::pow(10.0, exponent);
                niceVdiv = std::clamp(niceVdiv, 0.001, 1000.0);

                double midV = (stats.minV + stats.maxV) / 2.0;
                double idealOffsetDivs = -midV / niceVdiv;

                m_config.channels[i].scale = 1.0 / niceVdiv;
                m_config.channels[i].offset = idealOffsetDivs;
                changed = true;

                if (i < m_channelUIs.size()) {
                    if (m_channelUIs[i].voltsDiv) {
                        m_channelUIs[i].voltsDiv->blockSignals(true);
                        m_channelUIs[i].voltsDiv->setValue(niceVdiv);
                        m_channelUIs[i].voltsDiv->blockSignals(false);
                    }
                    if (m_channelUIs[i].offset) {
                        m_channelUIs[i].offset->blockSignals(true);
                        m_channelUIs[i].offset->setValue(idealOffsetDivs);
                        m_channelUIs[i].offset->blockSignals(false);
                    }
                }
            }
        }
    }

    if (changed) {
        syncScopeChannelTransforms();
        Q_EMIT configChanged(m_itemId, m_config);
    }
    if (m_hasCachedResults) {
        reprocessTraces();
    }
}

void OscilloscopeWindow::fitYAxis() {
    autoScaleChannels();
}

void OscilloscopeWindow::zoomToFit() {
    autoScaleChannels();

    double maxSpan = 0.0;
    if (m_hasCachedResults) {
        for (const auto& wave : m_cachedResults.waveforms) {
            if (wave.xData.size() > 1) {
                double tSpan = wave.xData.back() - wave.xData.front();
                if (tSpan > maxSpan) maxSpan = tSpan;
            }
        }
    } else if (m_scopeDisplay) {
        auto overall = m_scopeDisplay->getOverallTraceStats();
        if (overall.hasData && overall.maxT > overall.minT) {
            maxSpan = overall.maxT - overall.minT;
        }
    }

    if (maxSpan > 1e-12) {
        double idealTdiv = maxSpan / 10.0;
        double exp = std::floor(std::log10(idealTdiv));
        double mant = idealTdiv / std::pow(10.0, exp);
        double stdMant = 1.0;
        if (mant > 5.0) stdMant = 10.0;
        else if (mant > 2.0) stdMant = 5.0;
        else if (mant > 1.0) stdMant = 2.0;

        double niceTdiv = stdMant * std::pow(10.0, exp);
        niceTdiv = std::clamp(niceTdiv, 1e-9, 10.0);

        m_config.timebase = niceTdiv;
        updateTimebaseReadout();
        if (m_scopeDisplay) {
            m_scopeDisplay->setTimebase(niceTdiv);
        }
        Q_EMIT configChanged(m_itemId, m_config);
    }

    if (m_hasCachedResults) {
        reprocessTraces();
    }
}

void OscilloscopeWindow::reprocessTraces() {
    if (!m_hasCachedResults || !m_scopeDisplay) return;

    syncScopeChannelTransforms();

    QMap<QString, QVector<QPointF>> visibleTraces;
    QMap<QString, QColor> traceColors;
    QJsonObject remoteData;
    QJsonArray remoteTraces;
    int count = m_config.channelCount;
    
    for (int i = 0; i < count && i < m_config.channels.size(); ++i) {
        traceColors[QString("CH%1").arg(i + 1)] = m_config.channels[i].color;
        if (!m_config.channels[i].enabled) continue;
        
        QString posNet, negNet;
        if (m_cachedItem && m_lastNetManager) {
            const auto pts = m_cachedItem->connectionPoints();
            if (i < pts.size()) {
                posNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[i]));
            }
            if (count + i < pts.size()) {
                negNet = m_lastNetManager->findNetAtPoint(m_cachedItem->mapToScene(pts[count + i]));
            }
        }

        if (posNet.isEmpty()) continue;

        auto matchWave = [](const SimWaveform& wave, const QString& targetNet) -> bool {
            if (targetNet.isEmpty()) return false;
            const QString wName = QString::fromStdString(wave.name);
            const QString cTarget = cleanNetName(targetNet);
            const QString cWave = cleanNetName(wName);

            if (cTarget.compare(cWave, Qt::CaseInsensitive) == 0) return true;
            if (wName.compare(targetNet, Qt::CaseInsensitive) == 0) return true;
            if (wName.compare("V(" + targetNet + ")", Qt::CaseInsensitive) == 0) return true;
            if (wName.endsWith("(" + targetNet + ")", Qt::CaseInsensitive)) return true;
            return false;
        };

        const SimWaveform* pWave = nullptr;
        const SimWaveform* nWave = nullptr;

        for (const auto& wave : m_cachedResults.waveforms) {
            if (!pWave && matchWave(wave, posNet)) {
                pWave = &wave;
            } else if (!nWave && matchWave(wave, negNet)) {
                nWave = &wave;
            }
        }
        
        if (pWave) {
            const size_t total = std::min(pWave->xData.size(), pWave->yData.size());
            constexpr size_t kCols = 600;

            QVector<QPointF> points;
            points.reserve((qsizetype)std::min<size_t>(total, 4 * kCols));

            QJsonArray xArray;
            QJsonArray yArray;

            double scale = m_config.channels[i].scale;
            double offset = m_config.channels[i].offset;
            bool floating = m_config.channels[i].floatingGround;
            const int coupling = m_config.channels[i].coupling;

            double dcMean = 0.0;
            if (coupling == OscilloscopeItem::CouplingAC && total > 0) {
                for (size_t s = 0; s < total; ++s) {
                    double v = pWave->yData[s];
                    if (floating && nWave && s < nWave->yData.size()) v -= nWave->yData[s];
                    dcMean += v;
                }
                dcMean /= static_cast<double>(total);
            }

            auto evalDiv = [&](size_t s) -> double {
                if (coupling == OscilloscopeItem::CouplingGND) return offset;
                double v = pWave->yData[s];
                if (floating && nWave && s < nWave->yData.size()) v -= nWave->yData[s];
                if (coupling == OscilloscopeItem::CouplingAC) v -= dcMean;
                return (v * scale) + offset;
            };

            auto pushPoint = [&](size_t s) {
                const double x = pWave->xData[s];
                const double y = evalDiv(s);
                points.append(QPointF(x, y));
                xArray.append(x);
                yArray.append(y);
            };

            // Time-based M4 (first, min, max, last) pixel-column decimation
            if (total <= 4 * kCols || total < 2) {
                for (size_t s = 0; s < total; ++s) pushPoint(s);
            } else {
                const double xMin = pWave->xData.front();
                const double xMax = pWave->xData.back();
                const double span = xMax - xMin;
                if (!(span > 0.0)) {
                    for (size_t s = 0; s < total; ++s) pushPoint(s);
                } else {
                    const double invCol = static_cast<double>(kCols) / span;
                    int curCol = -2;
                    size_t iFirst = 0, iLast = 0, iMin = 0, iMax = 0;
                    double yMin = 0.0, yMax = 0.0;
                    bool hasBucket = false;
                    auto flush = [&]() {
                        if (!hasBucket) return;
                        size_t idxs[4];
                        int cnt = 0;
                        idxs[cnt++] = iFirst;
                        if (iMin < iMax) {
                            if (iMin != iFirst && iMin != iLast) idxs[cnt++] = iMin;
                            if (iMax != iFirst && iMax != iLast && iMax != iMin) idxs[cnt++] = iMax;
                        } else {
                            if (iMax != iFirst && iMax != iLast) idxs[cnt++] = iMax;
                            if (iMin != iFirst && iMin != iLast && iMin != iMax) idxs[cnt++] = iMin;
                        }
                        if (iLast != iFirst) idxs[cnt++] = iLast;
                        for (int k = 0; k < cnt; ++k) pushPoint(idxs[k]);
                        hasBucket = false;
                    };
                    for (size_t s = 0; s < total; ++s) {
                        int col = static_cast<int>((pWave->xData[s] - xMin) * invCol);
                        col = std::clamp(col, 0, static_cast<int>(kCols) - 1);
                        const double y = evalDiv(s);
                        if (!hasBucket || col != curCol) {
                            flush();
                            curCol = col;
                            iFirst = iLast = iMin = iMax = s;
                            yMin = yMax = y;
                            hasBucket = true;
                        } else {
                            iLast = s;
                            if (y < yMin) { yMin = y; iMin = s; }
                            if (y > yMax) { yMax = y; iMax = s; }
                        }
                    }
                    flush();
                }
            }
            visibleTraces[QString("CH%1").arg(i+1)] = points;

            QJsonObject traceObj;
            traceObj["channel"] = i + 1;
            traceObj["x"] = xArray;
            traceObj["y"] = yArray;
            traceObj["color"] = m_config.channels[i].color.name();
            remoteTraces.append(traceObj);
        }
    }

    // Real-time Math channel (CH1 - CH2, CH1 + CH2, CH1 * CH2) in true engineering units
    if (m_config.mathMode != OscilloscopeItem::MathOff &&
        visibleTraces.contains("CH1") && visibleTraces.contains("CH2") &&
        m_config.channels.size() >= 2) {
        const auto& pts1 = visibleTraces["CH1"];
        const auto& pts2 = visibleTraces["CH2"];
        const double s1 = std::max(1e-9, m_config.channels[0].scale);
        const double o1 = m_config.channels[0].offset;
        const double s2 = std::max(1e-9, m_config.channels[1].scale);
        const double o2 = m_config.channels[1].offset;

        auto sampleCh2 = [&](double t) -> double {
            if (pts2.isEmpty()) return 0.0;
            if (t <= pts2.first().x()) return (pts2.first().y() - o2) / s2;
            if (t >= pts2.last().x()) return (pts2.last().y() - o2) / s2;
            auto it = std::lower_bound(pts2.begin(), pts2.end(), t,
                                       [](const QPointF& p, double v) { return p.x() < v; });
            const int i1 = static_cast<int>(std::distance(pts2.begin(), it));
            const int i0 = std::max(0, i1 - 1);
            const double dx = pts2[i1].x() - pts2[i0].x();
            const double v0 = (pts2[i0].y() - o2) / s2;
            const double v1 = (pts2[i1].y() - o2) / s2;
            if (std::abs(dx) < 1e-18) return v0;
            return v0 + (t - pts2[i0].x()) / dx * (v1 - v0);
        };

        QVector<double> rawMath;
        rawMath.reserve(pts1.size());
        double maxAbs = 1e-6;
        for (const QPointF& p1 : pts1) {
            const double v1 = (p1.y() - o1) / s1;
            const double v2 = sampleCh2(p1.x());
            double vm = 0.0;
            if (m_config.mathMode == OscilloscopeItem::MathSub) vm = v1 - v2;
            else if (m_config.mathMode == OscilloscopeItem::MathAdd) vm = v1 + v2;
            else if (m_config.mathMode == OscilloscopeItem::MathMul) vm = v1 * v2;
            rawMath.append(vm);
            maxAbs = std::max(maxAbs, std::abs(vm));
        }

        // Nice 1-2-5 V/div auto-scale for MATH so it fits comfortably within ±3 div
        const double idealDiv = maxAbs / 3.0;
        const double exp10 = std::floor(std::log10(idealDiv));
        const double mant = idealDiv / std::pow(10.0, exp10);
        const double niceMant = (mant > 5.0) ? 10.0 : (mant > 2.0 ? 5.0 : (mant > 1.0 ? 2.0 : 1.0));
        const double mathVdiv = std::max(1e-6, niceMant * std::pow(10.0, exp10));

        QVector<QPointF> mathPts;
        mathPts.reserve(pts1.size());
        for (int k = 0; k < pts1.size(); ++k) {
            mathPts.append(QPointF(pts1[k].x(), rawMath[k] / mathVdiv));
        }
        visibleTraces["MATH"] = mathPts;
        traceColors["MATH"] = QColor("#c084fc");
        if (m_scopeDisplay) {
            m_scopeDisplay->setChannelScaleOffset("MATH", mathVdiv, 0.0);
        }
    }

    // Trigger slope detection for Single-Shot latching
    if (m_singleArmed && !m_singleCaptured && visibleTraces.contains(m_config.triggerSource)) {
        const auto& trigPts = visibleTraces[m_config.triggerSource];
        const double lvl = m_config.triggerLevel;
        const bool falling = (m_config.triggerSlope == OscilloscopeItem::TriggerFalling);
        bool triggered = false;
        for (int k = 1; k < trigPts.size(); ++k) {
            const double y0 = trigPts[k - 1].y();
            const double y1 = trigPts[k].y();
            if ((!falling && y0 < lvl && y1 >= lvl) || (falling && y0 > lvl && y1 <= lvl)) {
                triggered = true;
                break;
            }
        }
        if (triggered) {
            m_singleCaptured = true;
            if (m_scopeDisplay) m_scopeDisplay->setAcquisitionState(MiniScopeWidget::AcqTriggered);
        }
    }

    if (m_scopeDisplay) {
        m_scopeDisplay->setTriggerSlope(m_config.triggerSlope == OscilloscopeItem::TriggerFalling
            ? MiniScopeWidget::TriggerFalling : MiniScopeWidget::TriggerRising);
        m_scopeDisplay->setXyMode(m_config.xyMode);
    }
    m_scopeDisplay->setMultiTraceData(visibleTraces, traceColors);

    remoteData["traces"] = remoteTraces;
    remoteData["timebase"] = m_config.timebase;
    remoteData["name"] = m_itemName;
    
    static qint64 lastBroadcast = 0;
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastBroadcast > 50) {
#ifdef VIOSPICE_HAS_REMOTE_DISPLAY
        RemoteDisplayServer::instance().broadcastUpdate("oscilloscope", m_itemId, remoteData);
#endif
        lastBroadcast = now;
    }
}

void OscilloscopeWindow::clear() {
    m_hasCachedResults = false;
    m_scopeDisplay->clear();
}

QImage OscilloscopeWindow::renderToImage(const QSize& size) {
    return m_scopeDisplay->renderToImage(size);
}

void OscilloscopeWindow::closeEvent(QCloseEvent* event) {
    Q_EMIT windowClosing(m_itemId);
    event->accept();
}

void OscilloscopeWindow::onChannelToggled(int ch, bool checked) {
    if (ch >= 0 && ch < m_config.channels.size()) {
        m_config.channels[ch].enabled = checked;
        reprocessTraces();
        Q_EMIT configChanged(m_itemId, m_config);
    }
}

void OscilloscopeWindow::onFloatingToggled(int ch, bool checked) {
    if (ch >= 0 && ch < m_config.channels.size()) {
        m_config.channels[ch].floatingGround = checked;
        reprocessTraces();
        Q_EMIT configChanged(m_itemId, m_config);
    }
}

void OscilloscopeWindow::onTimebaseChanged(double value) {
    m_config.timebase = std::clamp(value, 1e-9, 10.0);
    updateTimebaseReadout();
    if (m_scopeDisplay) {
        m_scopeDisplay->setTimebase(m_config.timebase);
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onVoltsDivChanged(int ch, double value) {
    if (value > 0 && ch >= 0 && ch < m_config.channels.size()) {
        m_config.channels[ch].scale = 1.0 / value;
        syncScopeChannelTransforms();
        reprocessTraces();
        Q_EMIT configChanged(m_itemId, m_config);
    }
}

void OscilloscopeWindow::onOffsetChanged(int ch, double value) {
    if (ch >= 0 && ch < m_config.channels.size()) {
        m_config.channels[ch].offset = value;
        syncScopeChannelTransforms();
        reprocessTraces();
        Q_EMIT configChanged(m_itemId, m_config);
    }
}

void OscilloscopeWindow::onTriggerSourceChanged(int index) {
    m_config.triggerSource = QString("CH%1").arg(index + 1);
    if (m_scopeDisplay) {
        m_scopeDisplay->setTrigger(m_config.triggerSource, m_config.triggerLevel);
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onTriggerLevelChanged(double value) {
    m_config.triggerLevel = value;
    if (m_scopeDisplay) {
        m_scopeDisplay->setTrigger(m_config.triggerSource, m_config.triggerLevel);
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onFreezeClicked() {
    if (m_scopeDisplay) {
        m_scopeDisplay->freezeCurrentTraces();
    }
}

void OscilloscopeWindow::onClearMemoriesClicked() {
    if (m_scopeDisplay) {
        m_scopeDisplay->clearMemories();
    }
}

void OscilloscopeWindow::onCouplingCycled(int ch) {
    if (ch < 0 || ch >= m_config.channels.size()) return;
    int next = (m_config.channels[ch].coupling + 1) % 3;
    m_config.channels[ch].coupling = next;
    if (ch < m_channelUIs.size() && m_channelUIs[ch].couplingBtn) {
        QPushButton* btn = m_channelUIs[ch].couplingBtn;
        if (next == OscilloscopeItem::CouplingAC) {
            btn->setText("AC");
            btn->setStyleSheet("QPushButton { background-color: rgba(16, 185, 129, 0.20); color: #34d399; border: 1px solid #10b981; border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
        } else if (next == OscilloscopeItem::CouplingGND) {
            btn->setText("GND");
            btn->setStyleSheet("QPushButton { background-color: rgba(100, 116, 139, 0.25); color: #94a3b8; border: 1px solid #64748b; border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
        } else {
            btn->setText("DC");
            btn->setStyleSheet("QPushButton { background-color: rgba(56, 189, 248, 0.16); color: #38bdf8; border: 1px solid rgba(56, 189, 248, 0.55); border-radius: 4px; padding: 0 5px; font-size: 9px; font-weight: 700; }");
        }
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onTriggerSlopeToggled(bool falling) {
    m_config.triggerSlope = falling ? OscilloscopeItem::TriggerFalling : OscilloscopeItem::TriggerRising;
    if (m_triggerSlopeBtn) {
        m_triggerSlopeBtn->setText(falling ? "↘" : "↗");
    }
    if (m_scopeDisplay) {
        m_scopeDisplay->setTriggerSlope(falling ? MiniScopeWidget::TriggerFalling : MiniScopeWidget::TriggerRising);
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onSingleClicked() {
    if (!m_singleBtn) return;
    if (m_singleBtn->isChecked()) {
        m_singleArmed = true;
        m_singleCaptured = false;
        if (m_scopeDisplay) m_scopeDisplay->setAcquisitionState(MiniScopeWidget::AcqArmed);
        reprocessTraces();
    } else {
        m_singleArmed = false;
        m_singleCaptured = false;
        if (m_scopeDisplay) m_scopeDisplay->setAcquisitionState(MiniScopeWidget::AcqAuto);
        reprocessTraces();
    }
}

void OscilloscopeWindow::onXyToggled(bool enabled) {
    m_config.xyMode = enabled;
    if (m_scopeDisplay) {
        m_scopeDisplay->setXyMode(enabled);
    }
    Q_EMIT configChanged(m_itemId, m_config);
}

void OscilloscopeWindow::onMathModeChanged(int index) {
    m_config.mathMode = std::clamp(index, 0, 3);
    if (m_cursorChannelCombo) {
        const int mathIdx = m_cursorChannelCombo->findText("MATH");
        if (m_config.mathMode != OscilloscopeItem::MathOff && mathIdx < 0) {
            m_cursorChannelCombo->addItem("MATH");
        } else if (m_config.mathMode == OscilloscopeItem::MathOff && mathIdx >= 0) {
            m_cursorChannelCombo->removeItem(mathIdx);
        }
    }
    reprocessTraces();
    Q_EMIT configChanged(m_itemId, m_config);
}
