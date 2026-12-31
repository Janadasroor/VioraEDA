/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_drc_panel.h"
#include <QPainter>
#include "theme_manager.h"
#include <QHBoxLayout>

PCBDRCPanel::PCBDRCPanel(QWidget* parent)
    : QWidget(parent)
    , m_scene(nullptr)
{
    setupUI();
    applyTheme();

    // Connect DRC signals
    connect(&m_drc, &PCBDRC::checkStarted, this, &PCBDRCPanel::onCheckStarted);
    connect(&m_drc, &PCBDRC::checkProgress, this, &PCBDRCPanel::onCheckProgress);
    connect(&m_drc, &PCBDRC::checkCompleted, this, &PCBDRCPanel::onCheckCompleted);
    connect(&m_drc, &PCBDRC::violationFound, this, [this](const DRCViolation& v) {
        addViolationToList(v);
    });
}

void PCBDRCPanel::setupUI() {
    setObjectName("PCBDRCPanel");
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Compact Severity Filter Bar (replaces redundant title header)
    QWidget* header = new QWidget(this);
    header->setObjectName("DRCHeader");
    header->setFixedHeight(38);
    QHBoxLayout* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(10, 4, 10, 4);
    headerLayout->setSpacing(6);

    auto makeFilterPill = [&](const QString& label, int filterVal) {
        QPushButton* btn = new QPushButton(label, header);
        btn->setObjectName("DRCFilterPill");
        btn->setCheckable(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setChecked(filterVal == -1);
        connect(btn, &QPushButton::clicked, this, [this, filterVal]() {
            m_activeSeverityFilter = filterVal;
            if (m_filterAllBtn) m_filterAllBtn->setChecked(filterVal == -1);
            if (m_filterErrBtn) m_filterErrBtn->setChecked(filterVal == 0);
            if (m_filterWarnBtn) m_filterWarnBtn->setChecked(filterVal == 1);
            applySeverityFilter();
        });
        headerLayout->addWidget(btn);
        return btn;
    };

    m_filterAllBtn = makeFilterPill("All", -1);
    m_filterErrBtn = makeFilterPill("Errors", 0);
    m_filterWarnBtn = makeFilterPill("Warnings", 1);
    headerLayout->addStretch();

    layout->addWidget(header);

    // Status Area
    QWidget* statusArea = new QWidget(this);
    statusArea->setObjectName("DRCStatusArea");
    QVBoxLayout* statusLayout = new QVBoxLayout(statusArea);
    statusLayout->setContentsMargins(12, 12, 12, 12);
    statusLayout->setSpacing(8);

    m_statusLabel = new QLabel("Ready to run DRC");
    m_statusLabel->setObjectName("DRCStatusLabel");
    statusLayout->addWidget(m_statusLabel);

    m_progressBar = new QProgressBar();
    m_progressBar->setObjectName("DRCProgressBar");
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setVisible(false);
    m_progressBar->setTextVisible(false);
    m_progressBar->setFixedHeight(4);
    statusLayout->addWidget(m_progressBar);

    m_summaryLabel = new QLabel();
    m_summaryLabel->setObjectName("DRCSummaryLabel");
    m_summaryLabel->setVisible(false);
    statusLayout->addWidget(m_summaryLabel);

    layout->addWidget(statusArea);

    // Violation list
    m_violationList = new QListWidget();
    m_violationList->setObjectName("DRCViolationList");
    m_violationList->setFrameShape(QFrame::NoFrame);
    connect(m_violationList, &QListWidget::itemClicked, this, &PCBDRCPanel::onViolationSelected);
    layout->addWidget(m_violationList, 1);

    // Footer with buttons
    QWidget* footer = new QWidget(this);
    footer->setObjectName("DRCFooter");
    QHBoxLayout* footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(12, 12, 12, 12);
    footerLayout->setSpacing(8);

    m_runButton = new QPushButton("Run Check");
    m_runButton->setObjectName("DRCRunButton");
    connect(m_runButton, &QPushButton::clicked, this, &PCBDRCPanel::runCheck);
    footerLayout->addWidget(m_runButton);

    m_clearButton = new QPushButton("Clear");
    m_clearButton->setObjectName("DRCClearButton");
    connect(m_clearButton, &QPushButton::clicked, this, &PCBDRCPanel::clearResults);
    footerLayout->addWidget(m_clearButton);

    footerLayout->addStretch();
    layout->addWidget(footer);
}

void PCBDRCPanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString accentHover = theme ? theme->accentHover().name() : "#3b82f6";
    const QString accentText = (theme && theme->type() == PCBTheme::Engineering) ? "#0b1120" : "#ffffff";
    const QString btnBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(125).name() : "#27272a");
    const QString btnHover = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(120).name() : "#3f3f46");
    const QString itemHover = isLight ? "rgba(15, 23, 42, 0.04)" : "rgba(255, 255, 255, 0.04)";
    const QString itemSel = isLight ? "rgba(37, 99, 235, 0.12)" : "rgba(59, 130, 246, 0.18)";

    setStyleSheet(QString(
        "QWidget#DRCHeader, QWidget#DRCFooter { background-color: %1; border-bottom: 1px solid %3; }"
        "QWidget#DRCFooter { border-bottom: none; border-top: 1px solid %3; }"
        "QLabel#DRCTitle { color: %5; font-weight: 800; font-size: 10px; letter-spacing: 1.2px; background: transparent; }"
        "QWidget#DRCStatusArea { background-color: %1; border-bottom: 1px solid %3; }"
        "QLabel#DRCStatusLabel { color: %4; font-size: 11px; font-weight: 600; background: transparent; }"
        "QProgressBar#DRCProgressBar { background: %3; border: none; border-radius: 2px; }"
        "QProgressBar#DRCProgressBar::chunk { background-color: %6; border-radius: 2px; }"
        "QListWidget#DRCViolationList { background: %2; border: none; outline: none; }"
        "QListWidget#DRCViolationList::item { padding: 12px; border-bottom: 1px solid %3; color: %4; font-size: 11px; }"
        "QListWidget#DRCViolationList::item:selected { background-color: %11; color: %4; border-left: 2px solid %6; }"
        "QListWidget#DRCViolationList::item:hover:!selected { background: %10; }"
        "QPushButton#DRCFilterPill { background: %8; border: 1px solid %3; border-radius: 4px; padding: 3px 10px; color: %5; font-size: 10px; font-weight: 600; }"
        "QPushButton#DRCFilterPill:hover { background: %9; color: %4; }"
        "QPushButton#DRCFilterPill:checked { background: %6; border-color: %6; color: %12; }"
        "QPushButton#DRCRunButton { background-color: %6; border: none; border-radius: 4px; padding: 6px 16px; color: %12; font-weight: 700; font-size: 11px; }"
        "QPushButton#DRCRunButton:hover { background-color: %7; }"
        "QPushButton#DRCRunButton:disabled { background-color: %3; color: %5; }"
        "QPushButton#DRCClearButton { background: %8; border: 1px solid %3; border-radius: 4px; padding: 6px 16px; color: %4; font-size: 11px; font-weight: 600; }"
        "QPushButton#DRCClearButton:hover { background: %9; border-color: %6; }"
    ).arg(panelBg, winBg, border, text, textSec, accent, accentHover, btnBg, btnHover, itemHover, itemSel, accentText));

    if (m_hasCompletedCheck) {
        updateSummaryStyle();
    }
}

void PCBDRCPanel::runCheck() {
    if (!m_scene) {
        m_statusLabel->setText("Warning: No scene to check");
        return;
    }

    m_violationList->clear();
    m_drc.runFullCheck(m_scene);
}

void PCBDRCPanel::clearResults() {
    m_violationList->clear();
    m_drc.clearViolations();
    m_statusLabel->setText("Results cleared");
    m_hasCompletedCheck = false;
    m_summaryLabel->setVisible(false);
    m_progressBar->setVisible(false);
    if (m_filterErrBtn) m_filterErrBtn->setText("Errors");
    if (m_filterWarnBtn) m_filterWarnBtn->setText("Warnings");
}

void PCBDRCPanel::onCheckStarted() {
    m_runButton->setEnabled(false);
    m_progressBar->setVisible(true);
    m_progressBar->setValue(0);
    m_violationList->clear();
    m_statusLabel->setText("Running DRC...");
}

void PCBDRCPanel::onCheckProgress(int percent, const QString& message) {
    m_progressBar->setValue(percent);
    m_statusLabel->setText(message);
}

void PCBDRCPanel::updateSummaryStyle() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString fg = theme ? theme->textColor().name() : "#d8d8dc";
    const QString okCol = isLight ? "#15803d" : "#4ade80";
    const QString errCol = isLight ? "#b91c1c" : "#f87171";
    const QString warnCol = isLight ? "#b45309" : "#fbbf24";

    QString summaryText;
    if (m_lastErrorCount == 0 && m_lastWarningCount == 0) {
        summaryText = QString("<b>No DRC violations found.</b><br>"
                              "<span style='color: %1;'>Your design passes all checks.</span>").arg(okCol);
        m_summaryLabel->setStyleSheet(QString(
            "QLabel { background-color: rgba(34, 197, 94, %1); border: 1px solid rgba(34, 197, 94, 110); "
            "border-radius: 4px; padding: 10px 12px; font-size: 12px; color: %2; }"
        ).arg(isLight ? 24 : 30).arg(fg));
    } else {
        const QString errorStyle = QString("color: %1; font-weight: bold;").arg(m_lastErrorCount > 0 ? errCol : okCol);
        const QString warnStyle = QString("color: %1; font-weight: 600;").arg(m_lastWarningCount > 0 ? warnCol : okCol);

        summaryText = QString(
            "<b>DRC Complete</b><br>"
            "<span style='%1'>%2 Error%3</span> • "
            "<span style='%4'>%5 Warning%6</span>"
        ).arg(errorStyle)
         .arg(m_lastErrorCount).arg(m_lastErrorCount == 1 ? "" : "s")
         .arg(warnStyle)
         .arg(m_lastWarningCount).arg(m_lastWarningCount == 1 ? "" : "s");

        const QString bgColor = m_lastErrorCount > 0
            ? QString("rgba(239, 68, 68, %1)").arg(isLight ? 22 : 30)
            : QString("rgba(245, 158, 11, %1)").arg(isLight ? 22 : 30);
        const QString borderColor = m_lastErrorCount > 0 ? "rgba(239, 68, 68, 110)" : "rgba(245, 158, 11, 110)";

        m_summaryLabel->setStyleSheet(QString(
            "QLabel { background-color: %1; border: 1px solid %2; border-radius: 4px; "
            "padding: 10px 12px; font-size: 12px; color: %3; }"
        ).arg(bgColor, borderColor, fg));
    }
    m_summaryLabel->setText(summaryText);
}

void PCBDRCPanel::applySeverityFilter() {
    for (int i = 0; i < m_violationList->count(); ++i) {
        QListWidgetItem* item = m_violationList->item(i);
        const int sev = item->data(Qt::UserRole + 1).toInt();
        bool show = true;
        if (m_activeSeverityFilter == 0) show = (sev == static_cast<int>(DRCViolation::Error));
        else if (m_activeSeverityFilter == 1) show = (sev == static_cast<int>(DRCViolation::Warning));
        item->setHidden(!show);
    }
}

void PCBDRCPanel::onCheckCompleted(int errorCount, int warningCount) {
    m_runButton->setEnabled(true);
    m_progressBar->setVisible(false);
    m_lastErrorCount = errorCount;
    m_lastWarningCount = warningCount;
    m_hasCompletedCheck = true;

    updateSummaryStyle();
    m_summaryLabel->setVisible(true);
    if (m_filterErrBtn) m_filterErrBtn->setText(QString("Errors (%1)").arg(errorCount));
    if (m_filterWarnBtn) m_filterWarnBtn->setText(QString("Warnings (%1)").arg(warningCount));
    applySeverityFilter();

    m_statusLabel->setText(QString("Check complete • %1 violation%2")
        .arg(errorCount + warningCount)
        .arg((errorCount + warningCount) == 1 ? "" : "s"));

    emit checkCompleted(errorCount, warningCount);
}

void PCBDRCPanel::addViolationToList(const DRCViolation& violation) {
    QListWidgetItem* item = new QListWidgetItem();

    QColor dotColor(59, 130, 246);
    switch (violation.severity()) {
        case DRCViolation::Error:   dotColor = QColor(239, 68, 68); break;
        case DRCViolation::Warning: dotColor = QColor(245, 158, 11); break;
        case DRCViolation::Info:    dotColor = QColor(59, 130, 246); break;
    }
    QPixmap dot(24, 24);
    dot.setDevicePixelRatio(2.0);
    dot.fill(Qt::transparent);
    {
        QPainter p(&dot);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(dotColor);
        p.drawEllipse(QRectF(2, 2, 8, 8));
    }
    item->setIcon(QIcon(dot));

    QString text = QString("[%1] %2")
        .arg(violation.typeString())
        .arg(violation.message());

    item->setText(text);
    item->setData(Qt::UserRole, QVariant::fromValue(violation.location()));
    item->setData(Qt::UserRole + 1, static_cast<int>(violation.severity()));
    item->setToolTip(QString("Location: (%1, %2)\nClick to navigate")
        .arg(violation.location().x(), 0, 'f', 2)
        .arg(violation.location().y(), 0, 'f', 2));

    m_violationList->addItem(item);
}

void PCBDRCPanel::onViolationSelected(QListWidgetItem* item) {
    QPointF location = item->data(Qt::UserRole).toPointF();
    emit violationSelected(location);
}
