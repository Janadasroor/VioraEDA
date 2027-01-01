/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_pin_table_panel.h"
#include "../symbol_editor.h"
#include "../symbol_commands.h"
#include "theme_manager.h"
#include <QHeaderView>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>
#include <QLabel>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

SymbolPinTablePanel::SymbolPinTablePanel(SymbolEditor* editor, QWidget* parent)
    : QWidget(parent)
    , m_editor(editor)
{
    setupUI();
}

void SymbolPinTablePanel::setupUI() {
    auto* pinLayout = new QVBoxLayout(this);
    pinLayout->setContentsMargins(8, 6, 8, 8);
    pinLayout->setSpacing(6);

    createPinTable();

    auto* pinOps = new QHBoxLayout();
    pinOps->setSpacing(6);

    m_pinFilterEdit = new QLineEdit(this);
    m_pinFilterEdit->setPlaceholderText("Filter pins (#, name, type)...");
    m_pinFilterEdit->setClearButtonEnabled(true);
    m_pinFilterEdit->setMaximumWidth(200);
    m_pinFilterEdit->setMinimumHeight(26);
    connect(m_pinFilterEdit, &QLineEdit::textChanged, this, &SymbolPinTablePanel::onPinFilterChanged);

    m_pinCountBadge = new QLabel("0 pins", this);
    m_pinCountBadge->setObjectName("pinCountBadge");

    auto* renumberBtn = new QPushButton("Renumber 1..N", this);
    renumberBtn->setCursor(Qt::PointingHandCursor);
    connect(renumberBtn, &QPushButton::clicked, this, &SymbolPinTablePanel::onPinRenumberSequential);

    m_pinBulkOrientation = new QComboBox(this);
    m_pinBulkOrientation->addItems({"Right", "Left", "Up", "Down"});
    auto* applyOrientationBtn = new QPushButton("Set Ori", this);
    applyOrientationBtn->setCursor(Qt::PointingHandCursor);
    connect(applyOrientationBtn, &QPushButton::clicked, this, &SymbolPinTablePanel::onPinApplyOrientation);

    m_pinBulkType = new QComboBox(this);
    m_pinBulkType->addItems({"Input", "Output", "Bidirectional", "Tri-state", "Passive", "Free", "Unspecified", "Power Input", "Power Output", "Open Collector", "Open Emitter"});
    auto* applyTypeBtn = new QPushButton("Set Type", this);
    applyTypeBtn->setCursor(Qt::PointingHandCursor);
    connect(applyTypeBtn, &QPushButton::clicked, this, &SymbolPinTablePanel::onPinApplyType);

    auto* distributeBtn = new QPushButton("Distribute", this);
    distributeBtn->setCursor(Qt::PointingHandCursor);
    connect(distributeBtn, &QPushButton::clicked, this, &SymbolPinTablePanel::onPinDistributeSelected);

    auto* sortByNumBtn = new QPushButton("Sort #", this);
    sortByNumBtn->setCursor(Qt::PointingHandCursor);
    connect(sortByNumBtn, &QPushButton::clicked, this, &SymbolPinTablePanel::onPinSortByNumber);

    pinOps->addWidget(m_pinFilterEdit);
    pinOps->addWidget(m_pinCountBadge);
    pinOps->addSpacing(6);
    pinOps->addWidget(renumberBtn);
    pinOps->addWidget(sortByNumBtn);
    pinOps->addWidget(distributeBtn);
    pinOps->addSpacing(6);
    pinOps->addWidget(m_pinBulkOrientation);
    pinOps->addWidget(applyOrientationBtn);
    pinOps->addSpacing(4);
    pinOps->addWidget(m_pinBulkType);
    pinOps->addWidget(applyTypeBtn);
    pinOps->addStretch();

    pinLayout->addLayout(pinOps);
    pinLayout->addWidget(m_pinTable);
}

void SymbolPinTablePanel::createPinTable() {
    m_pinTable = new QTableWidget(0, 10, this);
    m_pinTable->setHorizontalHeaderLabels({"#", "Name", "Type", "Ori", "Len", "Vis", "Swap", "Jumper", "Stacked", "Alts"});
    m_pinTable->setAlternatingRowColors(true);
    m_pinTable->verticalHeader()->setVisible(false);
    m_pinTable->verticalHeader()->setDefaultSectionSize(26);
    m_pinTable->horizontalHeader()->setMinimumHeight(26);
    auto* hdr = m_pinTable->horizontalHeader();
    hdr->setSectionResizeMode(QHeaderView::ResizeToContents);
    hdr->setSectionResizeMode(1, QHeaderView::Stretch);
    hdr->setSectionResizeMode(2, QHeaderView::Interactive);
    hdr->setSectionResizeMode(9, QHeaderView::Stretch);
    m_pinTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_pinTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_pinTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_pinTable, &QTableWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(this);
        menu.setStyleSheet(ThemeManager::theme() ? ThemeManager::theme()->widgetStylesheet() : "");

        QAction* ren = menu.addAction("Renumber 1..N");
        QAction* sortNum = menu.addAction("Auto-sort by Number");
        menu.addSeparator();
        QAction* stack = menu.addAction("Stack Selected Pins");
        QAction* dist = menu.addAction("Distribute Evenly");

        QAction* selected = menu.exec(m_pinTable->mapToGlobal(pos));
        if (selected == ren) onPinRenumberSequential();
        else if (selected == sortNum) onPinSortByNumber();
        else if (selected == stack) onPinStackSelected();
        else if (selected == dist) onPinDistributeSelected();
    });
    connect(m_pinTable, &QTableWidget::cellChanged, this, &SymbolPinTablePanel::onPinTableItemChanged);
}

void SymbolPinTablePanel::updatePinTable() {
    if (!m_pinTable) return;
    m_pinTable->blockSignals(true);
    m_pinTable->setColumnCount(10);
    m_pinTable->setHorizontalHeaderLabels({"#", "Name", "Type", "Ori", "Len", "Vis", "Swap", "Jumper", "Stacked", "Alts"});
    m_pinTable->setRowCount(0);
    
    const auto& symbol = m_editor->m_symbol;
    for (int primIdx = 0; primIdx < symbol.primitives().size(); ++primIdx) {
        const auto& prim = symbol.primitives().at(primIdx);
        if (prim.type == SymbolPrimitive::Pin) {
            int row = m_pinTable->rowCount();
            m_pinTable->insertRow(row);

            const QJsonValue numVal = prim.data.value("number");
            const QString numStr = numVal.isString() ? numVal.toString() : QString::number(numVal.toInt());
            auto* numItem = new QTableWidgetItem(numStr);
            auto* nameItem = new QTableWidgetItem(prim.data["name"].toString());
            auto* typeItem = new QTableWidgetItem(prim.data.value("electricalType").toString("Passive"));
            auto* oriItem = new QTableWidgetItem(prim.data.value("orientation").toString("Right"));
            auto* lenItem = new QTableWidgetItem(QString::number(prim.data.value("length").toDouble(15.0)));
            auto* visItem = new QTableWidgetItem();
            visItem->setCheckState(prim.data.value("visible").toBool(true) ? Qt::Checked : Qt::Unchecked);
            auto* swapItem = new QTableWidgetItem(QString::number(prim.data.value("swapGroup").toInt(0)));
            auto* jumpItem = new QTableWidgetItem(QString::number(prim.data.value("jumperGroup").toInt(0)));
            auto* stackItem = new QTableWidgetItem(prim.data.value("stackedNumbers").toString());
            auto* altsItem = new QTableWidgetItem(prim.data.value("alternateNames").toString());

            numItem->setData(Qt::UserRole, primIdx);
            nameItem->setData(Qt::UserRole, primIdx);
            typeItem->setData(Qt::UserRole, primIdx);
            oriItem->setData(Qt::UserRole, primIdx);
            lenItem->setData(Qt::UserRole, primIdx);
            visItem->setData(Qt::UserRole, primIdx);
            swapItem->setData(Qt::UserRole, primIdx);
            jumpItem->setData(Qt::UserRole, primIdx);
            stackItem->setData(Qt::UserRole, primIdx);
            altsItem->setData(Qt::UserRole, primIdx);

            m_pinTable->setItem(row, 0, numItem);
            m_pinTable->setItem(row, 1, nameItem);
            applyTypeColor(typeItem, typeItem->text());
            m_pinTable->setItem(row, 2, typeItem);
            m_pinTable->setItem(row, 3, oriItem);
            m_pinTable->setItem(row, 4, lenItem);
            m_pinTable->setItem(row, 5, visItem);
            m_pinTable->setItem(row, 6, swapItem);
            m_pinTable->setItem(row, 7, jumpItem);
            m_pinTable->setItem(row, 8, stackItem);
            m_pinTable->setItem(row, 9, altsItem);
        }
    }
    m_pinTable->blockSignals(false);
    if (m_pinCountBadge) {
        const int n = m_pinTable->rowCount();
        m_pinCountBadge->setText(QString("%1 pin%2").arg(n).arg(n == 1 ? "" : "s"));
    }
    if (m_pinFilterEdit && !m_pinFilterEdit->text().isEmpty()) {
        onPinFilterChanged(m_pinFilterEdit->text());
    }
}

void SymbolPinTablePanel::applyTypeColor(QTableWidgetItem* item, const QString& typeText) const {
    if (!item) return;
    const bool isLight = ThemeManager::theme() && ThemeManager::theme()->type() == PCBTheme::Light;
    const QString t = typeText.trimmed().toLower();
    QColor c;
    if (t == "input") c = isLight ? QColor("#1d4ed8") : QColor("#60a5fa");
    else if (t == "output") c = isLight ? QColor("#047857") : QColor("#34d399");
    else if (t.contains("power")) c = isLight ? QColor("#b91c1c") : QColor("#f87171");
    else if (t == "bidirectional" || t == "tri-state") c = isLight ? QColor("#0e7490") : QColor("#22d3ee");
    else if (t.contains("open")) c = isLight ? QColor("#b45309") : QColor("#fbbf24");
    else c = isLight ? QColor("#475569") : QColor("#94a3b8");
    item->setForeground(QBrush(c));
    QFont f = item->font();
    f.setWeight(QFont::DemiBold);
    item->setFont(f);
}

void SymbolPinTablePanel::onPinFilterChanged(const QString& text) {
    if (!m_pinTable) return;
    const QString q = text.trimmed().toLower();
    int visibleCount = 0;
    for (int r = 0; r < m_pinTable->rowCount(); ++r) {
        bool match = q.isEmpty();
        if (!match) {
            for (int c : {0, 1, 2, 3}) {
                if (auto* it = m_pinTable->item(r, c)) {
                    if (it->text().toLower().contains(q)) { match = true; break; }
                }
            }
        }
        m_pinTable->setRowHidden(r, !match);
        if (match) ++visibleCount;
    }
    if (m_pinCountBadge) {
        const int total = m_pinTable->rowCount();
        m_pinCountBadge->setText(q.isEmpty()
            ? QString("%1 pin%2").arg(total).arg(total == 1 ? "" : "s")
            : QString("%1 / %2 pins").arg(visibleCount).arg(total));
    }
}

void SymbolPinTablePanel::onPinTableItemChanged(int row, int col) {
    if (!m_pinTable || row < 0 || row >= m_pinTable->rowCount() || col < 0) return;
    QTableWidgetItem* item = m_pinTable->item(row, col);
    if (!item) return;

    const int primIdx = item->data(Qt::UserRole).toInt();
    auto& symbol = m_editor->m_symbol;
    if (primIdx < 0 || primIdx >= symbol.primitives().size()) return;
    if (symbol.primitives().at(primIdx).type != SymbolPrimitive::Pin) return;

    SymbolDefinition oldDef = m_editor->symbolDefinition();
    SymbolDefinition newDef = oldDef;
    SymbolPrimitive& pin = newDef.primitives()[primIdx];

    switch (col) {
    case 0: {
        const QString txt = item->text().trimmed();
        if (txt.isEmpty()) {
            QSignalBlocker blocker(m_pinTable);
            const QJsonValue oldVal = oldDef.primitives().at(primIdx).data.value("number");
            item->setText(oldVal.isString() ? oldVal.toString() : QString::number(oldVal.toInt()));
            return;
        }
        for (int i = 0; i < oldDef.primitives().size(); ++i) {
            if (i == primIdx || oldDef.primitives().at(i).type != SymbolPrimitive::Pin) continue;
            const QJsonValue otherVal = oldDef.primitives().at(i).data.value("number");
            const QString otherStr = (otherVal.isString() ? otherVal.toString() : QString::number(otherVal.toInt())).trimmed();
            if (otherStr == txt) {
                if (m_editor->statusBar()) {
                    m_editor->statusBar()->showMessage(QString("Duplicate pin number '%1' ignored.").arg(txt), 3000);
                }
                QSignalBlocker blocker(m_pinTable);
                const QJsonValue oldVal = oldDef.primitives().at(primIdx).data.value("number");
                item->setText(oldVal.isString() ? oldVal.toString() : QString::number(oldVal.toInt()));
                return;
            }
        }
        bool isInt = false;
        const int intVal = txt.toInt(&isInt);
        if (isInt && QString::number(intVal) == txt) pin.data["number"] = intVal;
        else pin.data["number"] = txt;
        break;
    }
    case 1: pin.data["name"] = item->text(); break;
    case 2: pin.data["electricalType"] = item->text().trimmed(); break;
    case 3: pin.data["orientation"] = item->text().trimmed(); break;
    case 4: {
        bool ok = false;
        const double len = item->text().trimmed().toDouble(&ok);
        if (!ok || len <= 0.0) {
            if (m_editor->statusBar()) {
                m_editor->statusBar()->showMessage("Pin length must be a positive number.", 3000);
            }
            QSignalBlocker blocker(m_pinTable);
            item->setText(QString::number(oldDef.primitives().at(primIdx).data.value("length").toDouble(15.0)));
            return;
        }
        pin.data["length"] = len;
        break;
    }
    case 5: pin.data["visible"] = (item->checkState() == Qt::Checked); break;
    case 6: {
        bool ok = false;
        const int val = item->text().trimmed().toInt(&ok);
        if (!ok) {
            QSignalBlocker blocker(m_pinTable);
            item->setText(QString::number(oldDef.primitives().at(primIdx).data.value("swapGroup").toInt(0)));
            return;
        }
        pin.data["swapGroup"] = val;
        break;
    }
    case 7: {
        bool ok = false;
        const int val = item->text().trimmed().toInt(&ok);
        if (!ok) {
            QSignalBlocker blocker(m_pinTable);
            item->setText(QString::number(oldDef.primitives().at(primIdx).data.value("jumperGroup").toInt(0)));
            return;
        }
        pin.data["jumperGroup"] = val;
        break;
    }
    case 8: pin.data["stackedNumbers"] = item->text(); break;
    case 9: pin.data["alternateNames"] = item->text(); break;
    default: return;
    }

    m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, "Edit Pin"));
}

QList<int> SymbolPinTablePanel::selectedPinRows() const {
    QList<int> rows;
    if (!m_pinTable) return rows;
    for (const QModelIndex& idx : m_pinTable->selectionModel()->selectedRows()) {
        if (!m_pinTable->isRowHidden(idx.row())) {
            rows.append(idx.row());
        }
    }
    if (rows.isEmpty()) {
        for (int r = 0; r < m_pinTable->rowCount(); ++r) {
            if (!m_pinTable->isRowHidden(r)) {
                rows.append(r);
            }
        }
    }
    return rows;
}

void SymbolPinTablePanel::applyPinEditsToRows(const QList<int>& rows, const std::function<void(SymbolPrimitive&)>& edit, const QString& label) {
    if (rows.isEmpty()) return;

    SymbolDefinition oldDef = m_editor->symbolDefinition();
    SymbolDefinition newDef = oldDef;
    bool changed = false;

    for (int row : rows) {
        if (row < 0 || row >= m_pinTable->rowCount()) continue;
        QTableWidgetItem* item0 = m_pinTable->item(row, 0);
        if (!item0) continue;
        int primIdx = item0->data(Qt::UserRole).toInt();
        if (primIdx < 0 || primIdx >= newDef.primitives().size()) continue;
        SymbolPrimitive& prim = newDef.primitives()[primIdx];
        if (prim.type != SymbolPrimitive::Pin) continue;
        edit(prim);
        changed = true;
    }

    if (changed) {
        m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, label));
    }
}

void SymbolPinTablePanel::onPinRenumberSequential() {
    const QList<int> rows = selectedPinRows();
    if (rows.isEmpty()) return;

    SymbolDefinition oldDef = m_editor->symbolDefinition();
    SymbolDefinition newDef = oldDef;

    QSet<int> selectedPrimIndices;
    for (int row : rows) {
        if (row < 0 || row >= m_pinTable->rowCount()) continue;
        if (auto* item0 = m_pinTable->item(row, 0)) {
            selectedPrimIndices.insert(item0->data(Qt::UserRole).toInt());
        }
    }

    QSet<QString> usedNumbers;
    for (int i = 0; i < newDef.primitives().size(); ++i) {
        if (selectedPrimIndices.contains(i)) continue;
        const SymbolPrimitive& p = newDef.primitives().at(i);
        if (p.type != SymbolPrimitive::Pin) continue;
        const QJsonValue nv = p.data.value("number");
        const QString ns = (nv.isString() ? nv.toString() : QString::number(nv.toInt())).trimmed();
        if (!ns.isEmpty()) usedNumbers.insert(ns);
    }

    bool changed = false;
    int nextNum = 1;
    for (int row : rows) {
        if (row < 0 || row >= m_pinTable->rowCount()) continue;
        QTableWidgetItem* item0 = m_pinTable->item(row, 0);
        if (!item0) continue;
        int primIdx = item0->data(Qt::UserRole).toInt();
        if (primIdx < 0 || primIdx >= newDef.primitives().size()) continue;
        SymbolPrimitive& prim = newDef.primitives()[primIdx];
        if (prim.type != SymbolPrimitive::Pin) continue;
        while (usedNumbers.contains(QString::number(nextNum))) {
            ++nextNum;
        }
        prim.data["number"] = nextNum;
        usedNumbers.insert(QString::number(nextNum));
        ++nextNum;
        changed = true;
    }

    if (changed) {
        m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, "Renumber Pins"));
    }
}

void SymbolPinTablePanel::onPinApplyOrientation() {
    if (!m_pinBulkOrientation) return;
    const QString orientation = m_pinBulkOrientation->currentText();
    applyPinEditsToRows(selectedPinRows(), [orientation](SymbolPrimitive& prim) {
        prim.data["orientation"] = orientation;
    }, "Set Pin Orientation");
}

void SymbolPinTablePanel::onPinApplyType() {
    if (!m_pinBulkType) return;
    const QString type = m_pinBulkType->currentText();
    applyPinEditsToRows(selectedPinRows(), [type](SymbolPrimitive& prim) {
        prim.data["electricalType"] = type;
    }, "Set Pin Type");
}

void SymbolPinTablePanel::onPinDistributeSelected() {
    QList<int> rows = selectedPinRows();
    if (rows.size() < 3) return;

    struct PinRef {
        int primIdx;
        QString orientation;
        qreal x;
        qreal y;
    };

    QList<PinRef> pins;
    SymbolDefinition oldDef = m_editor->symbolDefinition();
    for (int row : rows) {
        if (row < 0 || row >= m_pinTable->rowCount()) continue;
        QTableWidgetItem* item0 = m_pinTable->item(row, 0);
        if (!item0) continue;
        int primIdx = item0->data(Qt::UserRole).toInt();
        if (primIdx < 0 || primIdx >= oldDef.primitives().size()) continue;
        const SymbolPrimitive& p = oldDef.primitives().at(primIdx);
        if (p.type != SymbolPrimitive::Pin) continue;
        pins.append({primIdx,
                     p.data.value("orientation").toString("Right"),
                     p.data.value("x").toDouble(),
                     p.data.value("y").toDouble()});
    }
    if (pins.size() < 3) return;

    bool alongY = true;
    const QString ori = pins.first().orientation;
    if (ori == "Up" || ori == "Down") alongY = false;

    std::sort(pins.begin(), pins.end(), [alongY](const PinRef& a, const PinRef& b) {
        return alongY ? (a.y < b.y) : (a.x < b.x);
    });

    SymbolDefinition newDef = oldDef;
    if (alongY) {
        const qreal y0 = pins.first().y;
        const qreal y1 = pins.last().y;
        const qreal step = (y1 - y0) / qMax(1, pins.size() - 1);
        for (int i = 0; i < pins.size(); ++i) {
            newDef.primitives()[pins[i].primIdx].data["y"] = y0 + i * step;
        }
    } else {
        const qreal x0 = pins.first().x;
        const qreal x1 = pins.last().x;
        const qreal step = (x1 - x0) / qMax(1, pins.size() - 1);
        for (int i = 0; i < pins.size(); ++i) {
            newDef.primitives()[pins[i].primIdx].data["x"] = x0 + i * step;
        }
    }

    m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, "Distribute Pins"));
}

void SymbolPinTablePanel::onPinSortByNumber() {
    QList<int> rows = selectedPinRows();
    if (rows.size() < 2) return;

    struct PinRef {
        int primIdx;
        QString numberText;
        bool isPureInt;
        int intValue;
        QString prefix;
        bool hasSuffixInt;
        int suffixInt;
        QString orientation;
        qreal x;
        qreal y;
    };

    static const QRegularExpression alnumRe(QStringLiteral("^([A-Za-z]+)(\\d+)$"));

    QList<PinRef> pins;
    SymbolDefinition oldDef = m_editor->symbolDefinition();
    for (int row : rows) {
        if (row < 0 || row >= m_pinTable->rowCount()) continue;
        QTableWidgetItem* item0 = m_pinTable->item(row, 0);
        if (!item0) continue;
        int primIdx = item0->data(Qt::UserRole).toInt();
        if (primIdx < 0 || primIdx >= oldDef.primitives().size()) continue;
        const SymbolPrimitive& p = oldDef.primitives().at(primIdx);
        if (p.type != SymbolPrimitive::Pin) continue;

        const QJsonValue nv = p.data.value("number");
        const QString numText = (nv.isString() ? nv.toString() : QString::number(nv.toInt())).trimmed();
        bool isInt = false;
        const int intVal = numText.toInt(&isInt);
        const bool pureInt = isInt && (QString::number(intVal) == numText);

        QString prefix;
        bool hasSuffix = false;
        int suffix = 0;
        if (!pureInt) {
            const auto m = alnumRe.match(numText);
            if (m.hasMatch()) {
                prefix = m.captured(1).toUpper();
                suffix = m.captured(2).toInt(&hasSuffix);
            }
        }

        pins.append({primIdx,
                     numText,
                     pureInt,
                     pureInt ? intVal : 0,
                     prefix,
                     hasSuffix,
                     suffix,
                     p.data.value("orientation").toString("Right"),
                     p.data.value("x").toDouble(),
                     p.data.value("y").toDouble()});
    }
    if (pins.size() < 2) return;

    bool alongY = true;
    const QString ori = pins.first().orientation;
    if (ori == "Up" || ori == "Down") alongY = false;

    QList<qreal> positions;
    for (const PinRef& p : pins) positions.append(alongY ? p.y : p.x);
    std::sort(positions.begin(), positions.end());

    std::sort(pins.begin(), pins.end(), [](const PinRef& a, const PinRef& b) {
        if (a.isPureInt != b.isPureInt) return a.isPureInt;
        if (a.isPureInt && b.isPureInt) return a.intValue < b.intValue;
        if (a.hasSuffixInt && b.hasSuffixInt) {
            if (a.prefix != b.prefix) return a.prefix < b.prefix;
            if (a.suffixInt != b.suffixInt) return a.suffixInt < b.suffixInt;
        }
        return a.numberText.compare(b.numberText, Qt::CaseInsensitive) < 0;
    });

    SymbolDefinition newDef = oldDef;
    for (int i = 0; i < pins.size(); ++i) {
        if (alongY) newDef.primitives()[pins[i].primIdx].data["y"] = positions[i];
        else newDef.primitives()[pins[i].primIdx].data["x"] = positions[i];
    }

    m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, "Sort Pins by Number"));
}

void SymbolPinTablePanel::onPinStackSelected() {
    QList<int> rows = selectedPinRows();
    if (rows.size() < 2) {
        QMessageBox::information(this, "Stack Pins", "Please select at least two pins to stack.");
        return;
    }

    SymbolDefinition oldDef = m_editor->symbolDefinition();
    SymbolDefinition newDef = oldDef;

    // 1. Get primitive indices from rows
    QList<int> primIndices;
    for (int row : rows) {
        if (auto* item = m_pinTable->item(row, 0)) {
            primIndices.append(item->data(Qt::UserRole).toInt());
        }
    }

    if (primIndices.size() < 2) return;

    // 2. Identify Master (first one) and Slaves
    int masterIdx = primIndices.first();
    QStringList slaveNumbers;
    
    // Sort indices in descending order to avoid index shift during removal
    QList<int> sortedIndices = primIndices;
    std::sort(sortedIndices.begin(), sortedIndices.end(), std::greater<int>());
    int removedBeforeMaster = 0;

    if (masterIdx < 0 || masterIdx >= oldDef.primitives().size()) return;
    for (int idx : sortedIndices) {
        if (idx == masterIdx) continue;
        if (idx < 0 || idx >= oldDef.primitives().size()) continue;
        
        const auto& slave = oldDef.primitives().at(idx);
        const QJsonValue sv = slave.data.value("number");
        slaveNumbers.append(sv.isString() ? sv.toString() : QString::number(sv.toInt()));
        
        // Also capture any existing stacked numbers from slave
        QString existing = slave.data.value("stackedNumbers").toString();
        if (!existing.isEmpty()) slaveNumbers << existing.split(",", Qt::SkipEmptyParts);
        
        newDef.removePrimitive(idx);
        if (idx < masterIdx) {
            ++removedBeforeMaster;
        }
    }

    // 3. Update Master
    const QJsonValue mv = oldDef.primitives().at(masterIdx).data.value("number");
    const QString masterNumber = mv.isString() ? mv.toString() : QString::number(mv.toInt());
    const int newMasterIdx = masterIdx - removedBeforeMaster;

    if (newMasterIdx >= 0 && newMasterIdx < newDef.primitives().size() &&
        newDef.primitives()[newMasterIdx].type == SymbolPrimitive::Pin) {
        SymbolPrimitive& master = newDef.primitives()[newMasterIdx];
        QString currentStacked = master.data.value("stackedNumbers").toString();
        QStringList all = currentStacked.split(",", Qt::SkipEmptyParts);
        all << slaveNumbers;
        all.removeDuplicates();
        master.data["stackedNumbers"] = all.join(",");
    }

    m_editor->m_undoStack->push(new UpdateSymbolCommand(m_editor, oldDef, newDef, "Stack Pins"));
    if (m_editor->statusBar()) {
        m_editor->statusBar()->showMessage(QString("Stacked %1 pins into Master Pin %2")
            .arg(slaveNumbers.size())
            .arg(masterNumber), 3000);
    }
}

void SymbolPinTablePanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;

    const bool isLight = (theme->type() == PCBTheme::Light);
    const bool isEng = (theme->type() == PCBTheme::Engineering);
    const QString panelBg = isLight ? "#f1f5f9" : (isEng ? "#111c30" : "#232730");
    const QString inputBg = isLight ? "#ffffff" : (isEng ? "#0b1220" : "#111318");
    const QString altBg = isLight ? "#f8fafc" : (isEng ? "#0f172a" : "#1a1d24");
    const QString selBg = isLight ? "#dbeafe" : (isEng ? "#0e7490" : "#2563eb");
    const QString selFg = isLight ? "#0f172a" : "#ffffff";
    const QString border = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString fg = theme->textColor().name();
    const QString accent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString badgeBg = isLight ? "#e2e8f0" : (isEng ? "#172554" : "#252a36");

    setStyleSheet(QString(
        "QLabel#pinCountBadge { background-color: %1; color: %2; border: 1px solid %3; border-radius: 9px; padding: 2px 8px; font-size: 10px; font-weight: 700; }"
    ).arg(badgeBg, accent, border));

    if (m_pinTable) {
        m_pinTable->setStyleSheet(QString(
            "QTableWidget { background-color: %1; alternate-background-color: %2; color: %3; gridline-color: %4; border: 1px solid %4; border-radius: 6px; selection-background-color: %5; selection-color: %6; font-size: 11px; }"
            "QHeaderView::section { background-color: %7; color: %3; padding: 5px 6px; border: none; border-bottom: 1px solid %4; border-right: 1px solid %4; font-size: 10px; font-weight: 700; }"
        ).arg(inputBg, altBg, fg, border, selBg, selFg, panelBg));

        // Re-tint electrical type column for current theme
        m_pinTable->blockSignals(true);
        for (int r = 0; r < m_pinTable->rowCount(); ++r) {
            if (auto* it = m_pinTable->item(r, 2)) {
                applyTypeColor(it, it->text());
            }
        }
        m_pinTable->blockSignals(false);
    }
}
