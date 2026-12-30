/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "property_editor.h"
#include "net_class.h"
#include "../core/visuals/theme_manager.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QColorDialog>
#include <QFileDialog>
#include <QDebug>
#include <QLineEdit>
#include <QComboBox>
#include <QCheckBox>
#include <QPushButton>
#include <QFrame>

namespace {
struct PropPalette {
    QColor bg;
    QColor cardBg;
    QColor altBg;
    QColor headerBg;
    QColor fg;
    QColor headerFg;
    QColor accent;
    QColor border;
    QColor selBg;
    QColor selFg;
    QColor inputBg;
    QColor checkBorder;
};

PropPalette currentPropPalette() {
    auto* theme = ThemeManager::theme();
    if (theme && theme->type() == PCBTheme::Light) {
        return {
            QColor("#ffffff"),
            QColor("#f8fafc"),
            QColor("#f8fafc"),
            QColor("#f1f5f9"),
            QColor("#0f172a"),
            QColor("#475569"),
            QColor("#2563eb"),
            QColor("#e2e8f0"),
            QColor("#dbeafe"),
            QColor("#0f172a"),
            QColor("#ffffff"),
            QColor("#94a3b8")
        };
    }
    if (theme && theme->type() == PCBTheme::Engineering) {
        return {
            QColor("#0b1220"),
            QColor("#0f1a2e"),
            QColor("#0f172a"),
            QColor("#111c30"),
            QColor("#e2e8f0"),
            QColor("#94a3b8"),
            QColor("#06b6d4"),
            QColor("#1e293b"),
            QColor("#0e7490"),
            QColor("#f8fafc"),
            QColor("#0f172a"),
            QColor("#475569")
        };
    }
    return {
        QColor("#16181d"),
        QColor("#1d2028"),
        QColor("#1c1f26"),
        QColor("#232730"),
        QColor("#e2e8f0"),
        QColor("#94a3b8"),
        QColor("#3b82f6"),
        QColor("#2e3340"),
        QColor("#2563eb"),
        QColor("#ffffff"),
        QColor("#12141a"),
        QColor("#64748b")
    };
}
} // namespace

PropertyEditor::PropertyEditor(QWidget *parent)
    : QWidget(parent)
    , m_blockSignals(false)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_stack = new QStackedWidget(this);

    // Page 0: Studio Empty State
    m_emptyState = new QWidget(m_stack);
    auto *emptyOuter = new QVBoxLayout(m_emptyState);
    emptyOuter->setContentsMargins(16, 28, 16, 24);
    emptyOuter->setSpacing(10);
    emptyOuter->addStretch(1);

    auto *emptyCard = new QFrame(m_emptyState);
    emptyCard->setObjectName("propEmptyCard");
    auto *cardLayout = new QVBoxLayout(emptyCard);
    cardLayout->setContentsMargins(18, 22, 18, 20);
    cardLayout->setSpacing(8);
    cardLayout->setAlignment(Qt::AlignCenter);

    m_emptyBadge = new QLabel("INSPECTOR", emptyCard);
    m_emptyBadge->setAlignment(Qt::AlignCenter);
    m_emptyBadge->setObjectName("propEmptyBadge");

    m_emptyTitle = new QLabel("No Item Selected", emptyCard);
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    m_emptyTitle->setObjectName("propEmptyTitle");

    m_emptyHint = new QLabel(
        "Click a pin, shape, or label on the canvas\nto inspect and edit its properties.",
        emptyCard);
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setWordWrap(true);
    m_emptyHint->setObjectName("propEmptyHint");

    m_emptyShortcuts = new QLabel("P Pin   •   L Line   •   R Rect   •   T Text", emptyCard);
    m_emptyShortcuts->setAlignment(Qt::AlignCenter);
    m_emptyShortcuts->setWordWrap(true);
    m_emptyShortcuts->setObjectName("propEmptyShortcuts");

    cardLayout->addWidget(m_emptyBadge, 0, Qt::AlignHCenter);
    cardLayout->addWidget(m_emptyTitle);
    cardLayout->addWidget(m_emptyHint);
    cardLayout->addSpacing(6);
    cardLayout->addWidget(m_emptyShortcuts);

    emptyOuter->addWidget(emptyCard);
    emptyOuter->addStretch(2);

    // Page 1: Property Table
    m_table = new QTableWidget(m_stack);
    m_table->setColumnCount(2);
    m_table->setHorizontalHeaderLabels({"PROPERTY", "VALUE"});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->horizontalHeader()->setMinimumHeight(28);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(28);
    m_table->setAlternatingRowColors(true);
    m_table->setShowGrid(true);
    m_table->setFrameShape(QFrame::NoFrame);

    m_stack->addWidget(m_emptyState);
    m_stack->addWidget(m_table);
    m_stack->setCurrentWidget(m_emptyState);

    layout->addWidget(m_stack);

    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyTheme();
    });
    connect(m_table, &QTableWidget::cellChanged, this, &PropertyEditor::onCellChanged);
}

PropertyEditor::~PropertyEditor() {}

void PropertyEditor::setEmptyStateText(const QString& hint, const QString& shortcuts) {
    if (m_emptyHint && !hint.isEmpty()) m_emptyHint->setText(hint);
    if (m_emptyShortcuts && !shortcuts.isEmpty()) m_emptyShortcuts->setText(shortcuts);
}

void PropertyEditor::setCustomEmptyWidget(QWidget* widget) {
    if (!m_stack || !widget) return;
    if (m_emptyState && m_emptyState != widget) {
        m_stack->removeWidget(m_emptyState);
        m_emptyState->deleteLater();
    }
    m_emptyState = widget;
    m_stack->insertWidget(0, m_emptyState);
    updateEmptyState();
}

void PropertyEditor::updateEmptyState() {
    if (!m_stack || !m_table || !m_emptyState) return;
    m_stack->setCurrentWidget(m_table->rowCount() > 0 ? static_cast<QWidget*>(m_table) : m_emptyState);
}

void PropertyEditor::applyTheme() {
    const PropPalette p = currentPropPalette();
    setStyleSheet(QString(
        "PropertyEditor { background-color: %1; }"
        "QFrame#propEmptyCard {"
        "  background-color: %2;"
        "  border: 1px solid %3;"
        "  border-radius: 10px;"
        "}"
        "QLabel#propEmptyBadge {"
        "  background-color: transparent;"
        "  color: %4;"
        "  border: 1px solid %4;"
        "  border-radius: 9px;"
        "  padding: 2px 10px;"
        "  font-size: 9px;"
        "  font-weight: 700;"
        "  letter-spacing: 0.8px;"
        "}"
        "QLabel#propEmptyTitle {"
        "  background: transparent;"
        "  color: %5;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  margin-top: 2px;"
        "}"
        "QLabel#propEmptyHint {"
        "  background: transparent;"
        "  color: %6;"
        "  font-size: 11px;"
        "}"
        "QLabel#propEmptyShortcuts {"
        "  background-color: %1;"
        "  color: %6;"
        "  border: 1px solid %3;"
        "  border-radius: 6px;"
        "  padding: 6px 8px;"
        "  font-size: 10px;"
        "  font-weight: 600;"
        "}"
    ).arg(p.bg.name(), p.cardBg.name(), p.border.name(), p.accent.name(), p.fg.name(), p.headerFg.name()));

    m_table->setStyleSheet(QString(
        "QTableWidget {"
        " background-color: %1;"
        " alternate-background-color: %2;"
        " color: %3;"
        " border: none;"
        " gridline-color: %4;"
        " selection-background-color: %5;"
        " selection-color: %6;"
        " font-size: 11px;"
        "}"
        "QTableWidget::item { background: transparent; color: %3; padding: 5px 8px; border: none; }"
        "QTableWidget::item:selected { background-color: %5; color: %6; }"
        "QHeaderView::section {"
        " background-color: %7;"
        " color: %8;"
        " border: none;"
        " border-bottom: 1px solid %4;"
        " border-right: 1px solid %4;"
        " padding: 5px 8px;"
        " font-size: 10px;"
        " font-weight: 700;"
        "}"
    ).arg(p.bg.name(), p.altBg.name(), p.fg.name(), p.border.name(),
          p.selBg.name(), p.selFg.name(), p.headerBg.name(), p.headerFg.name()));

    const QString comboQss = QString(
        "QComboBox {"
        " background-color: %1;"
        " color: %2;"
        " border: 1px solid %3;"
        " border-radius: 4px;"
        " padding: 2px 6px;"
        "}"
        "QComboBox QAbstractItemView {"
        " background-color: %4;"
        " color: %2;"
        " selection-background-color: %5;"
        "}"
    ).arg(p.inputBg.name(), p.fg.name(), p.border.name(), p.bg.name(), p.selBg.name());

    const QString checkQss = QString(
        "QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid %1; border-radius: 4px; background: %2; }"
        "QCheckBox::indicator:hover { border-color: %3; }"
        "QCheckBox::indicator:checked { background-color: %4; border-color: %4; image: url(:/icons/check.svg); }"
        "QCheckBox::indicator:indeterminate { background-color: %4; border-color: %4; }"
        "QCheckBox::indicator:disabled { border-color: %5; background-color: %2; }"
    ).arg(p.checkBorder.name(), p.inputBg.name(), p.accent.name(), p.accent.name(), p.border.name());

    const bool wasBlocked = m_blockSignals;
    m_blockSignals = true;
    m_table->blockSignals(true);
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const bool isHeader = (m_table->columnSpan(row, 0) > 1);
        const QColor rowBg = isHeader ? p.headerBg : ((row % 2 == 0) ? p.bg : p.altBg);
        for (int col = 0; col < 2; ++col) {
            if (auto *item = m_table->item(row, col)) {
                item->setBackground(rowBg);
                item->setForeground(isHeader ? p.accent : p.fg);
            }
        }
        if (auto *w = m_table->cellWidget(row, 1)) {
            if (auto *combo = qobject_cast<QComboBox*>(w)) combo->setStyleSheet(comboQss);
            if (auto *check = qobject_cast<QCheckBox*>(w)) check->setStyleSheet(checkQss);
        }
    }
    m_table->blockSignals(wasBlocked);
    m_blockSignals = wasBlocked;
}

void PropertyEditor::clear() {
    const bool wasBlocked = m_blockSignals;
    m_blockSignals = true;
    m_table->blockSignals(true);
    m_table->setRowCount(0);
    m_table->blockSignals(wasBlocked);
    m_blockSignals = wasBlocked;
    updateEmptyState();
}

void PropertyEditor::beginUpdate() {
    m_blockSignals = true;
    m_table->blockSignals(true);
}

void PropertyEditor::endUpdate() {
    m_table->blockSignals(false);
    m_blockSignals = false;
    updateEmptyState();
}

void PropertyEditor::addSectionHeader(const QString &title) {
    const PropPalette p = currentPropPalette();
    int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *item = new QTableWidgetItem(title.toUpper());
    item->setBackground(p.headerBg);
    item->setForeground(p.accent);
    item->setFont(QFont("Inter", 9, QFont::Bold));
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    m_table->setItem(row, 0, item);
    m_table->setSpan(row, 0, 1, 2);
    updateEmptyState();
}

void PropertyEditor::addProperty(const QString &name, const QVariant &value, const QString &hints) {
    const PropPalette p = currentPropPalette();
    int row = m_table->rowCount();
    m_table->insertRow(row);
    const QColor rowBg = (row % 2 == 0) ? p.bg : p.altBg;
    
    auto *nameItem = new QTableWidgetItem(name);
    nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
    nameItem->setBackground(rowBg);
    nameItem->setForeground(p.headerFg);
    m_table->setItem(row, 0, nameItem);

    if (hints.startsWith("enum|")) {
        auto *combo = new QComboBox(this);
        QStringList options = hints.mid(5).split(",");
        combo->addItems(options);
        combo->setCurrentText(value.toString());
        combo->setStyleSheet(QString(
            "QComboBox {"
            " background-color: %1;"
            " color: %2;"
            " border: 1px solid %3;"
            " border-radius: 4px;"
            " padding: 2px 6px;"
            "}"
            "QComboBox QAbstractItemView {"
            " background-color: %4;"
            " color: %2;"
            " selection-background-color: %5;"
            "}"
        ).arg(p.inputBg.name(), p.fg.name(), p.border.name(), p.bg.name(), p.selBg.name()));
        connect(combo, &QComboBox::currentTextChanged, this, [this, name](const QString &text) {
            if (!m_blockSignals) Q_EMIT propertyChanged(name, text);
        });
        m_table->setCellWidget(row, 1, combo);
    } else if (value.typeId() == QMetaType::Bool || value.toString() == "True" || value.toString() == "False") {
        auto *check = new QCheckBox(this);
        check->setChecked(value.toBool() || value.toString() == "True");
        check->setStyleSheet(QString(
            "QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid %1; border-radius: 4px; background: %2; }"
            "QCheckBox::indicator:hover { border-color: %3; }"
            "QCheckBox::indicator:checked { background-color: %4; border-color: %4; image: url(:/icons/check.svg); }"
            "QCheckBox::indicator:indeterminate { background-color: %4; border-color: %4; }"
            "QCheckBox::indicator:disabled { border-color: %5; background-color: %2; }"
        ).arg(p.checkBorder.name(), p.inputBg.name(), p.accent.name(), p.accent.name(), p.border.name()));
        connect(check, &QCheckBox::toggled, this, [this, name](bool checked) {
            if (!m_blockSignals) Q_EMIT propertyChanged(name, checked);
        });
        m_table->setCellWidget(row, 1, check);
    } else {
        auto *valItem = new QTableWidgetItem(value.toString());
        valItem->setBackground(rowBg);
        valItem->setForeground(p.fg);
        if (value.toString() == "<multiple>") {
            valItem->setForeground(p.headerFg);
            valItem->setToolTip("Multiple values selected");
        }
        m_table->setItem(row, 1, valItem);
    }
    updateEmptyState();
}

void PropertyEditor::onCellChanged(int row, int column) {
    if (m_blockSignals || column != 1) return;
    auto *nameItem = m_table->item(row, 0);
    auto *valueItem = m_table->item(row, column);
    if (!nameItem || !valueItem) return;
    Q_EMIT propertyChanged(nameItem->text(), valueItem->text());
}
