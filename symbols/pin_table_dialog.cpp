/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pin_table_dialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QHeaderView>
#include <QFileDialog>
#include <QFile>
#include <QSaveFile>
#include <QTextStream>
#include <QMessageBox>
#include <QSet>

PinTableDialog::PinTableDialog(const QList<SymbolPrimitive>& pins, QWidget* parent)
    : QDialog(parent), m_pins(pins) {
    setWindowTitle("Pin Table - Batch Edit");
    resize(800, 500);
    auto* layout = new QVBoxLayout(this);
    
    m_table = new QTableWidget(pins.size(), 10, this);
    m_table->setHorizontalHeaderLabels({"#", "Name", "Number", "Orientation", "Type", "SwapGrp", "JumperGrp", "Vis", "Stacked", "Alternates"});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    for (int i = 0; i < pins.size(); ++i) {
        const auto& p = pins[i];
        m_table->setItem(i, 0, new QTableWidgetItem(QString::number(i)));
        m_table->item(i, 0)->setFlags(m_table->item(i, 0)->flags() & ~Qt::ItemIsEditable);
        m_table->setItem(i, 1, new QTableWidgetItem(p.data.value("name").toString()));
        const QString numStr = p.data.value("number").toString().trimmed().isEmpty()
            ? p.data.value("num").toString().trimmed()
            : p.data.value("number").toString().trimmed();
        m_table->setItem(i, 2, new QTableWidgetItem(numStr.isEmpty() ? QString::number(p.data.value("number").toInt()) : numStr));
        m_table->setItem(i, 3, new QTableWidgetItem(p.data.value("orientation").toString("Right")));
        m_table->setItem(i, 4, new QTableWidgetItem(p.data.value("electricalType").toString("Passive")));
        m_table->setItem(i, 5, new QTableWidgetItem(QString::number(p.data.value("swapGroup").toInt(0))));
        m_table->setItem(i, 6, new QTableWidgetItem(QString::number(p.data.value("jumperGroup").toInt(0))));
        auto* visItem = new QTableWidgetItem();
        visItem->setCheckState(p.data.value("visible").toBool(true) ? Qt::Checked : Qt::Unchecked);
        m_table->setItem(i, 7, visItem);
        m_table->setItem(i, 8, new QTableWidgetItem(p.data.value("stackedNumbers").toString()));
        m_table->setItem(i, 9, new QTableWidgetItem(p.data.value("alternateNames").toString()));
    }

    layout->addWidget(m_table);

    auto* topBtnBox = new QHBoxLayout();
    auto* importBtn = new QPushButton("Import CSV...");
    auto* exportBtn = new QPushButton("Export CSV...");
    topBtnBox->addWidget(importBtn);
    topBtnBox->addWidget(exportBtn);
    topBtnBox->addStretch();
    layout->insertLayout(1, topBtnBox);

    auto* btnBox = new QHBoxLayout();
    auto* okBtn = new QPushButton("Apply Changes");
    connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);
    auto* cancelBtn = new QPushButton("Cancel");
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    btnBox->addStretch();
    btnBox->addWidget(okBtn);
    btnBox->addWidget(cancelBtn);
    layout->addLayout(btnBox);

    connect(importBtn, &QPushButton::clicked, this, &PinTableDialog::onImportCSV);
    connect(exportBtn, &QPushButton::clicked, this, &PinTableDialog::onExportCSV);
    connect(m_table, &QTableWidget::cellChanged, this, &PinTableDialog::validate);
    
    validate(); // Initial check
}

void PinTableDialog::validate() {
    QSet<QString> names;
    QSet<QString> numbers;
    QSet<QString> dupNames;
    QSet<QString> dupNumbers;

    for (int i = 0; i < m_table->rowCount(); ++i) {
        auto* nameIt = m_table->item(i, 1);
        auto* numIt = m_table->item(i, 2);
        QString name = nameIt ? nameIt->text() : QString();
        QString num = numIt ? numIt->text() : QString();

        if (names.contains(name)) dupNames.insert(name);
        else names.insert(name);

        if (numbers.contains(num)) dupNumbers.insert(num);
        else numbers.insert(num);
    }

    for (int i = 0; i < m_table->rowCount(); ++i) {
        auto* nameItem = m_table->item(i, 1);
        auto* numItem = m_table->item(i, 2);
        if (nameItem) {
            if (dupNames.contains(nameItem->text())) nameItem->setBackground(QBrush(QColor(255, 50, 50, 100)));
            else nameItem->setBackground(Qt::NoBrush);
        }
        if (numItem) {
            if (dupNumbers.contains(numItem->text())) numItem->setBackground(QBrush(QColor(255, 50, 50, 100)));
            else numItem->setBackground(Qt::NoBrush);
        }
    }
}

namespace {

QStringList parseDelimitedLine(const QString& line, QChar delim) {
    QStringList fields;
    QString current;
    bool inQuotes = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line[i];
        if (inQuotes) {
            if (ch == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    current.append('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                current.append(ch);
            }
        } else if (ch == '"' && current.isEmpty()) {
            inQuotes = true;
        } else if (ch == delim) {
            fields.append(current);
            current.clear();
        } else {
            current.append(ch);
        }
    }
    fields.append(current);
    return fields;
}

QString quoteCsvField(const QString& field) {
    if (field.contains(',') || field.contains('"') || field.contains('\n') || field.contains('\r')) {
        QString escaped = field;
        escaped.replace('"', "\"\"");
        return '"' + escaped + '"';
    }
    return field;
}

bool isCsvHeaderRow(const QStringList& fields) {
    if (fields.isEmpty()) return false;
    const QString c0 = fields.value(0).trimmed().toLower();
    const QString c1 = fields.value(1).trimmed().toLower();
    if (c0 == "number" || c0 == "pin" || c0 == "#") return true;
    if (c0 == "name" && (c1 == "number" || c1 == "pin" || c1 == "pin number" || c1 == "#")) return true;
    return false;
}

} // namespace

void PinTableDialog::onImportCSV() {
    QString path = QFileDialog::getOpenFileName(this, "Import Pins", "", "CSV Files (*.csv);;TSV Files (*.tsv);;All Files (*.*)");
    if (path.isEmpty()) return;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(this, "Import Pins", QString("Failed to open file for reading:\n%1\n%2").arg(path, file.errorString()));
        return;
    }

    QTextStream in(&file);
    QStringList lines;
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (!line.trimmed().isEmpty()) lines.append(line);
    }

    if (lines.isEmpty()) return;

    const QChar delim = path.endsWith(".tsv", Qt::CaseInsensitive) ? QLatin1Char('\t') : QLatin1Char(',');
    int startRow = 0;
    const QStringList firstFields = parseDelimitedLine(lines.first(), delim);
    if (isCsvHeaderRow(firstFields)) {
        startRow = 1;
    }

    // Expecting CSV format: Name, Number, Orientation, Type, SwapGrp, JumperGrp, Vis, Stacked, Alternates
    m_table->blockSignals(true);
    m_table->setRowCount(0);
    for (int i = startRow; i < lines.size(); ++i) {
        const QStringList fields = parseDelimitedLine(lines[i], delim);
        if (fields.size() < 2) continue;

        int r = m_table->rowCount();
        m_table->insertRow(r);
        m_table->setItem(r, 0, new QTableWidgetItem(QString::number(r)));
        m_table->item(r, 0)->setFlags(m_table->item(r, 0)->flags() & ~Qt::ItemIsEditable);
        
        m_table->setItem(r, 1, new QTableWidgetItem(fields.value(0).trimmed())); // Name
        m_table->setItem(r, 2, new QTableWidgetItem(fields.value(1).trimmed())); // Num
        m_table->setItem(r, 3, new QTableWidgetItem(fields.value(2, "Right").trimmed())); // Ori
        m_table->setItem(r, 4, new QTableWidgetItem(fields.value(3, "Passive").trimmed())); // Type
        m_table->setItem(r, 5, new QTableWidgetItem(fields.value(4, "0").trimmed())); // SwapGrp
        m_table->setItem(r, 6, new QTableWidgetItem(fields.value(5, "0").trimmed())); // JumperGrp
        auto* visItem = new QTableWidgetItem();
        const QString visText = fields.value(6, "true").trimmed().toLower();
        visItem->setCheckState((visText == "false" || visText == "0" || visText == "no") ? Qt::Unchecked : Qt::Checked);
        m_table->setItem(r, 7, visItem);
        m_table->setItem(r, 8, new QTableWidgetItem(fields.value(7).trimmed())); // Stacked
        m_table->setItem(r, 9, new QTableWidgetItem(fields.value(8).trimmed())); // Alternates
    }
    m_table->blockSignals(false);
    validate();
}

void PinTableDialog::onExportCSV() {
    QString path = QFileDialog::getSaveFileName(this, "Export Pins", "", "CSV Files (*.csv)");
    if (path.isEmpty()) return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, "Export Pins", QString("Failed to open file for writing:\n%1\n%2").arg(path, file.errorString()));
        return;
    }

    QTextStream out(&file);
    out << "Name,Number,Orientation,Type,SwapGrp,JumperGrp,Vis,Stacked,Alternates\n";
    for (int i = 0; i < m_table->rowCount(); ++i) {
        QStringList row;
        for (int j = 1; j < m_table->columnCount(); ++j) {
            if (auto* it = m_table->item(i, j)) {
                if (j == 7) row.append(it->checkState() == Qt::Checked ? "true" : "false");
                else row.append(quoteCsvField(it->text()));
            } else {
                row.append("");
            }
        }
        out << row.join(",") << "\n";
    }
    out.flush();
    if (out.status() == QTextStream::Ok) {
        if (!file.commit()) {
            QMessageBox::warning(this, "Export Pins", QString("Failed to commit exported file:\n%1\n%2").arg(path, file.errorString()));
        }
    } else {
        file.cancelWriting();
        QMessageBox::warning(this, "Export Pins", QString("Failed while writing exported file:\n%1").arg(path));
    }
}

QList<QMap<QString, QVariant>> PinTableDialog::results() const {
    QList<QMap<QString, QVariant>> res;
    auto cellText = [this](int row, int col) -> QString {
        auto* it = m_table->item(row, col);
        return it ? it->text() : QString();
    };
    for (int i = 0; i < m_table->rowCount(); ++i) {
        QMap<QString, QVariant> m;
        m["name"] = cellText(i, 1);
        m["number"] = cellText(i, 2).trimmed();
        m["orientation"] = cellText(i, 3);
        m["electricalType"] = cellText(i, 4);
        m["swapGroup"] = cellText(i, 5).toInt();
        m["jumperGroup"] = cellText(i, 6).toInt();
        auto* visIt = m_table->item(i, 7);
        m["visible"] = visIt ? (visIt->checkState() == Qt::Checked) : true;
        m["stackedNumbers"] = cellText(i, 8);
        m["alternateNames"] = cellText(i, 9);
        res.append(m);
    }
    return res;
}
