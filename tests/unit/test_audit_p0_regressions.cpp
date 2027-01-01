/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include <QtTest/QtTest>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QGraphicsScene>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>

#include "pcb/gerber/gerber_exporter.h"
#include "pcb/items/trace_item.h"
#include "pcb/layers/pcb_layer.h"
#include "schematic/dialogs/batch_edit_dialog.h"
#include "schematic/dialogs/voltage_source_properties_dialog.h"
#include "schematic/items/resistor_item.h"
#include "schematic/items/voltage_source_item.h"
#include "simulator/core/sim_expression.h"
#include "simulator/core/sim_value_parser.h"

class TestAuditP0Regressions : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testGerberDirectiveSyntax() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        QGraphicsScene scene;
        auto* trace = new TraceItem(QPointF(0.0, 0.0), QPointF(10.0, 0.0), 0.25);
        trace->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(trace);

        const QString outPath = tempDir.filePath("top_copper.gbr");
        GerberExportSettings settings;
        settings.outputDirectory = tempDir.path();
        settings.decimalPlaces = 4;

        QVERIFY(GerberExporter::exportLayer(&scene, PCBLayerManager::TopCopper, outPath, settings));

        QFile f(outPath);
        QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString content = QString::fromUtf8(f.readAll());
        f.close();

        QVERIFY2(content.contains("%FSLAX"), "Missing valid RS-274X %FSLAX directive");
        QVERIFY2(content.contains("%MOMM*%"), "Missing valid RS-274X %MOMM*% directive");
        QVERIFY2(!content.contains("%%FSLAX"), "Malformed doubled %%FSLAX directive detected");
        QVERIFY2(!content.contains("%%MOMM"), "Malformed doubled %%MOMM directive detected");
    }

    void testVoltageSourceDialogPreservesNonDcType() {
        QGraphicsScene scene;
        QUndoStack undoStack;
        auto* source = new VoltageSourceItem(QPointF(0, 0), "SINE(0 5 1k)", VoltageSourceItem::Sine);
        source->setReference("V1");
        scene.addItem(source);

        VoltageSourcePropertiesDialog dlg(source, &undoStack, &scene);
        // Triggering apply without modifying type must preserve Sine (non-DC)
        QMetaObject::invokeMethod(&dlg, "onApply");

        QCOMPARE(source->sourceType(), VoltageSourceItem::Sine);
    }

    void testBatchEditDialogCheckboxSelection() {
        QGraphicsScene scene;
        auto* r1 = new ResistorItem(QPointF(0, 0), "1k");
        r1->setReference("R1");
        auto* r2 = new ResistorItem(QPointF(100, 0), "2k");
        r2->setReference("R2");
        scene.addItem(r1);
        scene.addItem(r2);

        BatchEditDialog dlg({r1, r2});
        auto* table = dlg.findChild<QTableWidget*>();
        QVERIFY(table != nullptr);
        QCOMPARE(table->rowCount(), 2);

        // Uncheck row 1 (R2) via the embedded QCheckBox
        QWidget* cellWidget1 = table->cellWidget(1, 0);
        QVERIFY(cellWidget1 != nullptr);
        QCheckBox* cb1 = qobject_cast<QCheckBox*>(cellWidget1);
        if (!cb1) cb1 = cellWidget1->findChild<QCheckBox*>();
        QVERIFY(cb1 != nullptr);
        cb1->setChecked(false);

        // Enter new value pattern and apply (dismiss modal success QMessageBox under offscreen Qt)
        auto* patternEdit = dlg.findChild<QLineEdit*>();
        QVERIFY(patternEdit != nullptr);
        patternEdit->setText("10k");

        QTimer::singleShot(0, []() {
            if (QWidget* modal = QApplication::activeModalWidget()) {
                modal->close();
            }
        });
        QMetaObject::invokeMethod(&dlg, "onApply");

        QCOMPARE(r1->value(), QString("10k"));
        QCOMPARE(r2->value(), QString("2k"));
    }

    void testSimValueParserRejectsJunk() {
        double val = 0.0;

        QVERIFY(SimValueParser::parseSpiceNumber(std::string("1k"), val));
        QVERIFY(qAbs(val - 1000.0) < 1e-6);

        QVERIFY(SimValueParser::parseSpiceNumber(std::string("4.7u"), val));
        QVERIFY(qAbs(val - 4.7e-6) < 1e-12);

        QVERIFY(SimValueParser::parseSpiceNumber(std::string("10meg"), val));
        QVERIFY(qAbs(val - 10e6) < 1e-3);

        QVERIFY(SimValueParser::parseSpiceNumber(std::string("-5e-6A"), val));
        QVERIFY(qAbs(val - (-5e-6)) < 1e-12);

        QVERIFY(!SimValueParser::parseSpiceNumber(std::string(""), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("   "), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("1..2"), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("1e"), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("10k!"), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("123@4"), val));
        QVERIFY(!SimValueParser::parseSpiceNumber(std::string("not_a_number"), val));
    }

    void testSimExpressionUnaryMinus() {
        const std::map<std::string, double> emptyVars;
        Sim::Expression e1("-3 + 5");
        QVERIFY(qAbs(e1.evaluate(emptyVars) - 2.0) < 1e-9);

        Sim::Expression e2("-(2 + 3)");
        QVERIFY(qAbs(e2.evaluate(emptyVars) - (-5.0)) < 1e-9);

        Sim::Expression e3("10 * -2");
        QVERIFY(qAbs(e3.evaluate(emptyVars) - (-20.0)) < 1e-9);

        Sim::Expression e4("-x");
        QVERIFY(qAbs(e4.evaluate({{"x", 4.5}}) - (-4.5)) < 1e-9);
    }
};

QTEST_MAIN(TestAuditP0Regressions)
#include "test_audit_p0_regressions.moc"
