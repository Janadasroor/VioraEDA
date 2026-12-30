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
    QColor altBg;
    QColor headerBg;
    QColor fg;
    QColor headerFg;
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
            QColor("#f1f5f9"),
            QColor("#0f172a"),
            QColor("#475569"),
            QColor("#e2e8f0"),
            QColor("#e2e8f0"),
            QColor("#0f172a"),
            QColor("#ffffff"),
            QColor("#94a3b8")
        };
    }
    if (theme && theme->type() == PCBTheme::Engineering) {
        return {
            QColor("#0b1220"),
            QColor("#0f172a"),
            QColor("#111c30"),
            QColor("#e2e8f0"),
            QColor("#94a3b8"),
            QColor("#1e293b"),
            QColor("#0e7490"),
            QColor("#f8fafc"),
            QColor("#0f172a"),
            QColor("#475569")
        };
    }
    return {
        QColor("#1e1e1e"),
        QColor("#252526"),
        QColor("#2d2d2d"),
        QColor("#d4d4d4"),
        QColor("#888888"),
        QColor("#333333"),
        QColor("#3f3f46"),
        QColor("#ffffff"),
        QColor("#2d2d2d"),
        QColor("#8a8a8a")
    };
}
} // namespace

PropertyEditor::PropertyEditor(QWidget *parent)
    : QWidget(parent)
    , m_blockSignals(false)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(2);
    m_table->setHorizontalHeaderLabels({"Property", "Value"});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    m_table->setAlternatingRowColors(true);
    m_table->setFrameShape(QFrame::NoFrame);

    layout->addWidget(m_table);

    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyTheme();
    });
    connect(m_table, &QTableWidget::cellChanged, this, &PropertyEditor::onCellChanged);
}

PropertyEditor::~PropertyEditor() {}

void PropertyEditor::applyTheme() {
    const PropPalette p = currentPropPalette();
    setStyleSheet(QString("background-color: %1;").arg(p.bg.name()));
    m_table->setStyleSheet(QString(
        "QTableWidget {"
        " background-color: %1;"
        " alternate-background-color: %2;"
        " color: %3;"
        " border: none;"
        " gridline-color: %4;"
        " selection-background-color: %5;"
        " selection-color: %6;"
        "}"
        "QTableWidget::item { background: transparent; color: %3; padding: 4px; border: none; }"
        "QTableWidget::item:selected { background-color: %5; color: %6; }"
        "QHeaderView::section { background-color: %7; color: %8; border: 1px solid %4; padding: 4px; }"
    ).arg(p.bg.name(), p.altBg.name(), p.fg.name(), p.border.name(),
          p.selBg.name(), p.selFg.name(), p.headerBg.name(), p.headerFg.name()));

    const QString comboQss = QString(
        "QComboBox {"
        " background-color: %1;"
        " color: %2;"
        " border: 1px solid %3;"
        " padding: 2px;"
        "}"
        "QComboBox QAbstractItemView {"
        " background-color: %4;"
        " color: %2;"
        " selection-background-color: %5;"
        "}"
    ).arg(p.inputBg.name(), p.fg.name(), p.border.name(), p.bg.name(), p.selBg.name());

    const QString checkQss = QString(
        "QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %1; border-radius: 3px; background: %2; }"
        "QCheckBox::indicator:hover { border-color: %3; }"
        "QCheckBox::indicator:checked { background-color: %4; border-color: %4; image: url(:/icons/check.svg); }"
        "QCheckBox::indicator:indeterminate { background-color: %4; border-color: %4; }"
        "QCheckBox::indicator:disabled { border-color: %5; background-color: %2; }"
    ).arg(p.checkBorder.name(), p.inputBg.name(), p.headerFg.name(), p.selBg.name(), p.border.name());

    const bool wasBlocked = m_blockSignals;
    m_blockSignals = true;
    m_table->blockSignals(true);
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const bool isHeader = (m_table->columnSpan(row, 0) > 1);
        const QColor rowBg = isHeader ? p.headerBg : ((row % 2 == 0) ? p.bg : p.altBg);
        for (int col = 0; col < 2; ++col) {
            if (auto *item = m_table->item(row, col)) {
                item->setBackground(rowBg);
                item->setForeground(isHeader ? p.headerFg : p.fg);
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
}

void PropertyEditor::beginUpdate() {
    m_blockSignals = true;
    m_table->blockSignals(true);
}

void PropertyEditor::endUpdate() {
    m_table->blockSignals(false);
    m_blockSignals = false;
}

void PropertyEditor::addSectionHeader(const QString &title) {
    const PropPalette p = currentPropPalette();
    int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *item = new QTableWidgetItem(title);
    item->setBackground(p.headerBg);
    item->setForeground(p.headerFg);
    item->setFont(QFont("Inter", 10, QFont::Bold));
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    m_table->setItem(row, 0, item);
    m_table->setSpan(row, 0, 1, 2);
}

void PropertyEditor::addProperty(const QString &name, const QVariant &value, const QString &hints) {
    const PropPalette p = currentPropPalette();
    int row = m_table->rowCount();
    m_table->insertRow(row);
    const QColor rowBg = (row % 2 == 0) ? p.bg : p.altBg;
    
    auto *nameItem = new QTableWidgetItem(name);
    nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
    nameItem->setBackground(rowBg);
    nameItem->setForeground(p.fg);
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
            " padding: 2px;"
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
            "QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %1; border-radius: 3px; background: %2; }"
            "QCheckBox::indicator:hover { border-color: %3; }"
            "QCheckBox::indicator:checked { background-color: %4; border-color: %4; image: url(:/icons/check.svg); }"
            "QCheckBox::indicator:indeterminate { background-color: %4; border-color: %4; }"
            "QCheckBox::indicator:disabled { border-color: %5; background-color: %2; }"
        ).arg(p.checkBorder.name(), p.inputBg.name(), p.headerFg.name(), p.selBg.name(), p.border.name()));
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
}

void PropertyEditor::onCellChanged(int row, int column) {
    if (m_blockSignals || column != 1) return;
    auto *nameItem = m_table->item(row, 0);
    auto *valueItem = m_table->item(row, column);
    if (!nameItem || !valueItem) return;
    Q_EMIT propertyChanged(nameItem->text(), valueItem->text());
}
