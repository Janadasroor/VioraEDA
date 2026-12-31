/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "smart_probe_overlay.h"
#include <QPainter>
#include <QGraphicsDropShadowEffect>
#include <QFontDatabase>
#include <QScreen>
#include <QGuiApplication>
#include "theme_manager.h"

SmartProbeOverlay::SmartProbeOverlay(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFixedSize(296, 148);
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(14, 11, 14, 11);
    layout->setSpacing(5);
    m_netLabel = new QLabel(this);
    layout->addWidget(m_netLabel);

    m_instantLabel = new QLabel(this);
    layout->addWidget(m_instantLabel);

    m_contextLabel = new QLabel(this);
    m_contextLabel->setWordWrap(true);
    layout->addWidget(m_contextLabel);

    m_separator = new QFrame(this);
    m_separator->setFrameShape(QFrame::HLine);
    m_separator->setFrameShadow(QFrame::Plain);
    layout->addWidget(m_separator);

    m_aiStatusLabel = new QLabel(this);
    layout->addWidget(m_aiStatusLabel);

    m_aiLabel = new QLabel(this);
    m_aiLabel->setWordWrap(true);
    m_aiLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(m_aiLabel, 1);

    refreshTheme();

    m_fadeAnimation = new QPropertyAnimation(this, "opacity", this);
    m_fadeAnimation->setDuration(150);
    m_fadeAnimation->setEasingCurve(QEasingCurve::OutCubic);
    
    // Single persistent connection to avoid leaks and race conditions
    connect(m_fadeAnimation, &QPropertyAnimation::finished, this, [this]() {
        if (m_fadeAnimation->endValue().toDouble() == 0.0) {
            hide();
        }
    });

    hide();
}

void SmartProbeOverlay::refreshTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && (theme->type() == PCBTheme::Light);
    const bool isEng = theme && (theme->type() == PCBTheme::Engineering);

    const QString primaryColor = isLight ? "#0f172a" : "#f1f5f9";
    const QString secondaryColor = isLight ? "#64748b" : "#94a3b8";
    const QString accentColor = isEng ? "#38bdf8" : (isLight ? "#2563eb" : "#60a5fa");
    const QString pillBg = isEng ? "rgba(56, 189, 248, 0.14)" : (isLight ? "rgba(37, 99, 235, 0.10)" : "rgba(59, 130, 246, 0.16)");
    const QString pillBorder = isEng ? "rgba(56, 189, 248, 0.35)" : (isLight ? "rgba(37, 99, 235, 0.25)" : "rgba(96, 165, 250, 0.30)");
    const QString sepColor = isEng ? "#1e3a5f" : (isLight ? "#e2e8f0" : "#2e3444");

    m_netLabel->setStyleSheet(QString("background: transparent; color: %1; font-weight: 700; font-size: 13px;").arg(primaryColor));
    m_instantLabel->setStyleSheet(QString("background-color: %1; color: %2; border: 1px solid %3; border-radius: 5px; padding: 3px 7px; font-family: 'JetBrains Mono', 'Monospace'; font-weight: 700; font-size: 11px;").arg(pillBg, accentColor, pillBorder));
    m_contextLabel->setStyleSheet(QString("background: transparent; color: %1; font-size: 10px;").arg(secondaryColor));
    m_separator->setStyleSheet(QString("background-color: %1; border: none; max-height: 1px; min-height: 1px;").arg(sepColor));
    m_aiStatusLabel->setStyleSheet(QString("background: transparent; color: %1; font-style: italic; font-size: 10px;").arg(accentColor));
    m_aiLabel->setStyleSheet(QString("background: transparent; color: %1; font-size: 11px;").arg(primaryColor));
}

void SmartProbeOverlay::clearAIAnnotation() {
    if (m_aiLabel) m_aiLabel->clear();
    if (m_aiStatusLabel) m_aiStatusLabel->clear();
    if (m_separator) m_separator->hide();
}

void SmartProbeOverlay::showAt(const QPoint& pos, const QString& netName, const QString& instantVal, const QString& context) {
    refreshTheme(); // Sync with current theme before showing
    
    m_netLabel->setText("Net: " + netName);
    m_instantLabel->setText(instantVal);
    m_contextLabel->setText("Connected: " + context);
    m_aiLabel->clear();
    m_aiStatusLabel->setText("Viora is thinking...");
    
    // Stop any running fade-out animation
    m_fadeAnimation->stop();
    
    // Convert global coordinates to parent-relative coordinates
    QPoint localPos = pos;
    if (parentWidget()) {
        localPos = parentWidget()->mapFromGlobal(pos);
    }
    
    // Clamp to parent bounds
    if (parentWidget()) {
        QRect parentRect = parentWidget()->rect();
        localPos.setX(qBound(0, localPos.x(), parentRect.width() - width()));
        localPos.setY(qBound(0, localPos.y(), parentRect.height() - height()));
    }
    
    move(localPos);
    show(); // show() before animation starts so it's visible while fading in
    
    m_fadeAnimation->setStartValue(m_opacity);
    m_fadeAnimation->setEndValue(1.0);
    m_fadeAnimation->start();
}

void SmartProbeOverlay::moveClipped(const QPoint& pos) {
    QPoint localPos = pos;
    if (parentWidget()) {
        localPos = parentWidget()->mapFromGlobal(pos);
        QRect parentRect = parentWidget()->rect();
        localPos.setX(qBound(0, localPos.x(), parentRect.width() - width()));
        localPos.setY(qBound(0, localPos.y(), parentRect.height() - height()));
    }
    move(localPos);
}

void SmartProbeOverlay::updateAIAnnotation(const QString& text) {
    m_aiLabel->setText(text);
    m_aiStatusLabel->clear();
    m_aiStatusLabel->hide();
    if (m_separator) m_separator->setVisible(!text.isEmpty());
}

void SmartProbeOverlay::setAIStatus(const QString& status) {
    m_aiStatusLabel->setText(status);
    m_aiStatusLabel->setVisible(!status.isEmpty());
}

void SmartProbeOverlay::hideOverlay() {
    if (m_fadeAnimation->state() == QAbstractAnimation::Running && 
        m_fadeAnimation->endValue().toDouble() == 0.0) {
        return; // Already fading out
    }

    m_fadeAnimation->stop();
    m_fadeAnimation->setStartValue(m_opacity);
    m_fadeAnimation->setEndValue(0.0);
    m_fadeAnimation->start();
}

void SmartProbeOverlay::setOpacity(double opacity) {
    m_opacity = opacity;
    update();
}

void SmartProbeOverlay::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(m_opacity);

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && (theme->type() == PCBTheme::Light);
    const bool isEng = theme && (theme->type() == PCBTheme::Engineering);

    QColor bgColor = isLight ? QColor(255, 255, 255, 246)
                             : (isEng ? QColor(11, 21, 38, 242) : QColor(20, 23, 31, 242));
    QColor borderColor = isLight ? QColor(203, 213, 225, 230)
                                 : (isEng ? QColor(56, 189, 248, 120) : QColor(59, 130, 246, 110));

    painter.setBrush(bgColor);
    painter.setPen(QPen(borderColor, 1.2));
    painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 10, 10);
}
