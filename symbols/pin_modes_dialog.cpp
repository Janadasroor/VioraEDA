/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pin_modes_dialog.h"
#include "core/visuals/theme_manager.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QComboBox>
#include <QPushButton>
#include <QSet>
#include <algorithm>

PinModesDialog::PinModesDialog(const QJsonArray& modes, QWidget* parent) : QDialog(parent) {
    setWindowTitle("Edit Pin Modes / Alternates");
    resize(500, 400);

    auto* layout = new QVBoxLayout(this);

    m_table = new QTableWidget(0, 2);
    m_table->setHorizontalHeaderLabels({"Mode Name", "Electrical Type"});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(m_table);

    for (int i = 0; i < modes.size(); ++i) {
        addModeRow(modes[i].toObject());
    }

    auto* btnLayout = new QHBoxLayout();
    auto* addBtn = new QPushButton("Add Mode");
    auto* delBtn = new QPushButton("Remove Selected");
    btnLayout->addWidget(addBtn);
    btnLayout->addWidget(delBtn);
    btnLayout->addStretch();
    layout->addLayout(btnLayout);

    auto* okCancel = new QHBoxLayout();
    auto* okBtn = new QPushButton("Save");
    auto* cancelBtn = new QPushButton("Cancel");
    okCancel->addStretch();
    okCancel->addWidget(okBtn);
    okCancel->addWidget(cancelBtn);
    layout->addLayout(okCancel);

    connect(addBtn, &QPushButton::clicked, this, [this](){ addModeRow(); });
    connect(delBtn, &QPushButton::clicked, this, [this](){
        QList<int> rows;
        for (const QModelIndex& idx : m_table->selectionModel()->selectedRows()) {
            rows.append(idx.row());
        }
        if (rows.isEmpty()) {
            const int row = m_table->currentRow();
            if (row >= 0) rows.append(row);
        }
        std::sort(rows.begin(), rows.end(), std::greater<int>());
        rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        for (int row : rows) {
            if (row >= 0 && row < m_table->rowCount()) m_table->removeRow(row);
        }
    });
    connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    if (PCBTheme* theme = ThemeManager::theme()) {
        setStyleSheet(QString(
            "QDialog { background-color: %1; color: %2; }"
            "QTableWidget { background-color: %3; color: %2; gridline-color: %4; border: 1px solid %4; }"
            "QHeaderView::section { background-color: %1; color: %2; border: 1px solid %4; padding: 4px; }"
            "QPushButton { background-color: %1; color: %2; border: 1px solid %4; border-radius: 4px; padding: 5px 12px; }"
            "QPushButton:hover { border-color: %5; }"
        ).arg(theme->panelBackground().name(),
              theme->textColor().name(),
              theme->canvasBackground().name(),
              theme->panelBorder().name(),
              theme->accentColor().name()));
    }
}

QJsonArray PinModesDialog::results() const {
    QJsonArray arr;
    QSet<QString> seenNames;
    for (int i = 0; i < m_table->rowCount(); ++i) {
        auto* item = m_table->item(i, 0);
        const QString name = item ? item->text().trimmed() : QString();
        if (name.isEmpty()) continue;
        const QString key = name.toLower();
        if (seenNames.contains(key)) continue;
        seenNames.insert(key);

        QJsonObject obj;
        obj["name"] = name;
        auto* combo = qobject_cast<QComboBox*>(m_table->cellWidget(i, 1));
        obj["type"] = combo ? combo->currentText() : "Passive";
        arr.append(obj);
    }
    return arr;
}

void PinModesDialog::addModeRow(const QJsonObject& data) {
    int row = m_table->rowCount();
    m_table->insertRow(row);

    m_table->setItem(row, 0, new QTableWidgetItem(data["name"].toString()));

    auto* combo = new QComboBox();
    combo->addItems({"Input", "Output", "Bidirectional", "Tri-state", "Passive", "Free", "Unspecified", "Power Input", "Power Output", "Open Collector", "Open Emitter"});
    combo->setCurrentText(data["type"].toString("Passive"));
    m_table->setCellWidget(row, 1, combo);
}
