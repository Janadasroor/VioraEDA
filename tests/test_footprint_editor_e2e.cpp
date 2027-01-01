/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_footprint_editor_e2e.h"

#include "footprints/models/footprint_definition.h"
#include "footprints/models/footprint_primitive.h"
#include "footprints/models/footprint_schema.h"
#include "footprints/footprint_editor.h"
#include "footprints/footprint_commands.h"
#include "footprints/footprint_wizard.h"
#include "footprints/kicad_footprint_importer.h"
#include "footprints/analysis/footprint_engine.h"

#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QImage>
#include <QProcess>
#include <QUndoStack>
#include <QGraphicsScene>
#include <QCoreApplication>
#include <cmath>

using Flux::Model::FootprintDefinition;
using Flux::Model::FootprintPrimitive;
using Flux::Model::Footprint3DModel;
using Flux::Analysis::FootprintEngine;
using Flux::Analysis::FootprintViolation;

namespace {

int countSeverity(const QList<FootprintViolation>& violations, FootprintViolation::Severity sev) {
    int count = 0;
    for (const auto& v : violations) {
        if (v.severity == sev) ++count;
    }
    return count;
}

bool containsMessage(const QList<FootprintViolation>& violations, const QString& needle, FootprintViolation::Severity* outSev = nullptr) {
    for (const auto& v : violations) {
        if (v.message.contains(needle, Qt::CaseInsensitive)) {
            if (outSev) *outSev = v.severity;
            return true;
        }
    }
    return false;
}

QString resolveVioraBinary() {
#ifdef VIO_CMD_PATH
    QString p = QString::fromUtf8(VIO_CMD_PATH);
    if (QFile::exists(p)) return p;
#endif
    return QCoreApplication::applicationDirPath() + QStringLiteral("/viora");
}

bool runViora(const QStringList& args, int* exitCode, QByteArray* stdOut, QByteArray* stdErr) {
    const QString bin = resolveVioraBinary();
    if (!QFile::exists(bin)) return false;
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    proc.setProcessEnvironment(env);
    proc.start(bin, args);
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        return false;
    }
    if (exitCode) *exitCode = proc.exitCode();
    if (stdOut) *stdOut = proc.readAllStandardOutput();
    if (stdErr) *stdErr = proc.readAllStandardError();
    return true;
}

} // namespace

void TestFootprintEditorE2E::testModelSerializationAndTransforms() {
    // 1. createPad() defaults to Top_Copper
    FootprintPrimitive pad = FootprintPrimitive::createPad(QPointF(1.0, 2.0), "1", "Rect", QSizeF(1.6, 0.8));
    QCOMPARE(pad.layer, FootprintPrimitive::Top_Copper);

    // 2. Polygon move() translates all vertices
    FootprintPrimitive poly;
    poly.type = FootprintPrimitive::Polygon;
    poly.layer = FootprintPrimitive::Top_Silkscreen;
    QJsonArray pts;
    pts.append(QJsonObject{{"x", 0.0}, {"y", 0.0}});
    pts.append(QJsonObject{{"x", 2.0}, {"y", 0.0}});
    pts.append(QJsonObject{{"x", 2.0}, {"y", 1.0}});
    poly.data["points"] = pts;
    poly.move(3.5, -2.0);
    const QJsonArray moved = poly.data["points"].toArray();
    QCOMPARE(moved.size(), 3);
    QVERIFY(std::abs(moved[0].toObject()["x"].toDouble() - 3.5) < 1e-6);
    QVERIFY(std::abs(moved[0].toObject()["y"].toDouble() - (-2.0)) < 1e-6);
    QVERIFY(std::abs(moved[2].toObject()["x"].toDouble() - 5.5) < 1e-6);
    QVERIFY(std::abs(moved[2].toObject()["y"].toDouble() - (-1.0)) < 1e-6);

    // 3. Rotated pad, Via, and NPTH boundingRect()
    FootprintDefinition fp("BoundsTest");
    FootprintPrimitive rotPad = FootprintPrimitive::createPad(QPointF(0, 0), "1", "Rect", QSizeF(4.0, 1.0));
    rotPad.data["rotation"] = 90.0;
    fp.addPrimitive(rotPad);
    QRectF brRot = fp.boundingRect();
    QVERIFY(brRot.height() >= 3.9);
    QVERIFY(brRot.width() <= 1.2);

    FootprintPrimitive via;
    via.type = FootprintPrimitive::Via;
    via.layer = FootprintPrimitive::Top_Copper;
    via.data["x"] = 10.0;
    via.data["y"] = 0.0;
    via.data["width"] = 0.8;
    via.data["diameter"] = 0.8;
    via.data["drill_size"] = 0.4;
    fp.addPrimitive(via);
    QVERIFY(fp.boundingRect().right() >= 10.39);

    FootprintPrimitive npth = FootprintPrimitive::createPad(QPointF(-8.0, 0.0), "", "Circle", QSizeF(2.0, 2.0));
    npth.data["pad_type"] = "NPTH";
    npth.data["drill_size"] = 2.0;
    npth.data["plated"] = false;
    fp.addPrimitive(npth);
    QVERIFY(fp.boundingRect().left() <= -8.99);

    // 4. Empty models3D round-trip produces no phantom 3D model
    FootprintDefinition emptyModels("NoModels");
    emptyModels.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "1"));
    QJsonObject json = emptyModels.toJson();
    FootprintDefinition roundTripped = FootprintDefinition::fromJson(json);
    QCOMPARE(roundTripped.models3D().size(), 0);
    QVERIFY(roundTripped.model3D().filename.isEmpty());

    // 5. Footprint3DModel partial scale JSON defaults missing axes to 1.0
    QJsonObject modelJson;
    modelJson["filename"] = "part.step";
    modelJson["scale"] = QJsonObject{{"x", 2.0}};
    Footprint3DModel m = Footprint3DModel::fromJson(modelJson);
    QCOMPARE(m.filename, QString("part.step"));
    QVERIFY(std::abs(m.scale.x() - 2.0f) < 1e-5f);
    QVERIFY(std::abs(m.scale.y() - 1.0f) < 1e-5f);
    QVERIFY(std::abs(m.scale.z() - 1.0f) < 1e-5f);
}

void TestFootprintEditorE2E::testEditorCanvasUndoAndLayerVisibility() {
    FootprintDefinition initial("EditorE2E");
    initial.addPrimitive(FootprintPrimitive::createPad(QPointF(-1.0, 0.0), "1", "Rect", QSizeF(1.0, 1.0)));
    FootprintPrimitive silkLine = FootprintPrimitive::createLine(QPointF(-2.0, -2.0), QPointF(2.0, -2.0), 0.15);
    silkLine.layer = FootprintPrimitive::Top_Silkscreen;
    initial.addPrimitive(silkLine);

    FootprintEditor editor(initial);
    QCOMPARE(editor.footprintDefinition().primitives().size(), 2);

    // Add via QUndoStack
    QUndoStack* stack = editor.undoStack();
    QVERIFY(stack != nullptr);
    FootprintPrimitive pad2 = FootprintPrimitive::createPad(QPointF(1.0, 0.0), "2", "Rect", QSizeF(1.0, 1.0));
    stack->push(new AddFootprintPrimitiveCommand(&editor, pad2));
    QCOMPARE(editor.footprintDefinition().primitives().size(), 3);

    // Undo / Redo Add
    stack->undo();
    QCOMPARE(editor.footprintDefinition().primitives().size(), 2);
    stack->redo();
    QCOMPARE(editor.footprintDefinition().primitives().size(), 3);

    // Remove via QUndoStack
    stack->push(new RemoveFootprintPrimitiveCommand(&editor, 2));
    QCOMPARE(editor.footprintDefinition().primitives().size(), 2);
    stack->undo();
    QCOMPARE(editor.footprintDefinition().primitives().size(), 3);

    // UpdateFootprintCommand including 3D model edit + undo/redo
    FootprintDefinition withModel = editor.footprintDefinition();
    Footprint3DModel m3d;
    m3d.filename = "models/qfn.step";
    m3d.offset = QVector3D(0.0f, 0.0f, 0.5f);
    withModel.addModel3D(m3d);
    stack->push(new UpdateFootprintCommand(&editor, editor.footprintDefinition(), withModel, "Add 3D Model"));
    QCOMPARE(editor.footprintDefinition().models3D().size(), 1);
    QCOMPARE(editor.footprintDefinition().models3D().first().filename, QString("models/qfn.step"));
    stack->undo();
    QCOMPARE(editor.footprintDefinition().models3D().size(), 0);
    stack->redo();
    QCOMPARE(editor.footprintDefinition().models3D().size(), 1);

    // Verify setFootprintDefinition() does not crash with scene geometry changes
    FootprintDefinition replacement = withModel;
    replacement.setName("EditorE2E_Replaced");
    editor.setFootprintDefinition(replacement);
    QCOMPARE(editor.footprintDefinition().name(), QString("EditorE2E_Replaced"));

    // Verify layer visibility toggle and restoreAllLayerVisibility
    editor.restoreAllLayerVisibility();
    QVERIFY(editor.isLayerVisible(FootprintPrimitive::Top_Silkscreen));
    QVERIFY(editor.isLayerVisible(FootprintPrimitive::Top_Copper));
    editor.setLayerVisibility(FootprintPrimitive::Top_Silkscreen, false);
    QVERIFY(!editor.isLayerVisible(FootprintPrimitive::Top_Silkscreen));
    QVERIFY(editor.isLayerVisible(FootprintPrimitive::Top_Copper));
    editor.restoreAllLayerVisibility();
    QVERIFY(editor.isLayerVisible(FootprintPrimitive::Top_Silkscreen));

    // Verify Polygon rotation via editor onRotate()
    FootprintDefinition polyDef("PolyRotateTest");
    FootprintPrimitive poly;
    poly.type = FootprintPrimitive::Polygon;
    poly.layer = FootprintPrimitive::Top_Silkscreen;
    QJsonArray pPts;
    pPts.append(QJsonObject{{"x", 2.0}, {"y", 0.0}});
    pPts.append(QJsonObject{{"x", 4.0}, {"y", 0.0}});
    pPts.append(QJsonObject{{"x", 3.0}, {"y", 1.0}});
    poly.data["points"] = pPts;
    polyDef.addPrimitive(poly);
    editor.setFootprintDefinition(polyDef);
    if (!editor.m_drawnItems.isEmpty() && editor.m_drawnItems.first()) {
        editor.m_drawnItems.first()->setSelected(true);
        QMetaObject::invokeMethod(&editor, "onRotate");
        const QJsonArray rotPts = editor.footprintDefinition().primitives().first().data["points"].toArray();
        QVERIFY(rotPts.size() == 3);
        const bool movedAny =
            std::abs(rotPts[0].toObject()["x"].toDouble() - 2.0) > 1e-3 ||
            std::abs(rotPts[0].toObject()["y"].toDouble() - 0.0) > 1e-3;
        QVERIFY(movedAny);
    }
}

void TestFootprintEditorE2E::testWizardAllPackagesAndBgaJedec() {
    const QStringList packages = {
        "DIP-8", "SOIC-16", "TSSOP-8", "QFP-44", "QFN-16", "BGA-16", "BGA-64", "0603"
    };

    for (const QString& pkg : packages) {
        FootprintWizard::WizardParams params = FootprintWizard::getPredefined(pkg);
        if (pkg != "0603") {
            QVERIFY2(params.pinCount > 0, qPrintable(QString("Expected positive pinCount for %1").arg(pkg)));
        }
        FootprintDefinition fp = FootprintWizard::generate(params);
        QVERIFY2(fp.isValid(), qPrintable(QString("Generated footprint invalid for %1").arg(pkg)));

        const auto violations = FootprintEngine::checkFootprint(fp);
        const int crit = countSeverity(violations, FootprintViolation::Critical);
        const int errs = countSeverity(violations, FootprintViolation::Error);
        QVERIFY2(crit == 0 && errs == 0,
                 qPrintable(QString("Package %1 had %2 critical / %3 error FRC violations").arg(pkg).arg(crit).arg(errs)));

        QList<FootprintPrimitive> pads;
        for (const auto& p : fp.primitives()) {
            if (p.type == FootprintPrimitive::Pad) pads.append(p);
        }
        QVERIFY(!pads.isEmpty());

        if (pkg == "DIP-8" || pkg == "SOIC-16") {
            // CCW pin numbering: pin 1 top-left/bottom-left opposite side from last pin
            QPointF p1, pLast;
            bool found1 = false, foundLast = false;
            const QString lastNum = QString::number(params.pinCount);
            for (const auto& pad : pads) {
                const QString num = pad.data["number"].toString();
                if (num == "1") {
                    p1 = QPointF(pad.data["x"].toDouble(), pad.data["y"].toDouble());
                    found1 = true;
                } else if (num == lastNum) {
                    pLast = QPointF(pad.data["x"].toDouble(), pad.data["y"].toDouble());
                    foundLast = true;
                }
            }
            QVERIFY(found1 && foundLast);
            QVERIFY(std::abs(p1.y() - pLast.y()) < 0.05);
            QVERIFY(p1.x() * pLast.x() < 0.0);
        }

        if (pkg == "QFN-16") {
            bool hasEP = false;
            for (const auto& pad : pads) {
                if (pad.data["number"].toString() == "EP") {
                    hasEP = true;
                    break;
                }
            }
            QVERIFY2(hasEP, "QFN-16 must include exposed pad EP");
        }

        if (pkg == "BGA-64" || pkg == "BGA-16") {
            for (const auto& pad : pads) {
                const QString num = pad.data["number"].toString();
                QVERIFY2(!num.contains("651"), qPrintable("Invalid BGA pad label: " + num));
                for (QChar ch : num) {
                    if (ch.isLetter()) {
                        const QChar u = ch.toUpper();
                        QVERIFY2(u != 'I' && u != 'O' && u != 'Q' && u != 'S' && u != 'X' && u != 'Z',
                                 qPrintable("BGA label violated JEDEC skip letters: " + num));
                    }
                }
                QVERIFY2(pad.data["drill_size"].toDouble(0.0) <= 0.001, "BGA SMD pad must have no drill");
            }
        }
    }
}

void TestFootprintEditorE2E::testKicad89ImportAndExportRoundTrip() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString inPath = tmpDir.filePath("kicad89_sample.kicad_mod");
    const QString kicadMod = QStringLiteral(
        "(footprint \"Sample_K89\" (version 20240108) (generator \"kicad\") (layer \"F.Cu\")\n"
        "  (descr \"Test escaped path C:\\\\temp\\\\mod\")\n"
        "  (property \"Reference\" \"U?\" (at 0 -3 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "  (property \"Value\" \"Sample_K89\" (at 0 3 0) (layer \"F.Fab\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "  (fp_line (start -2 1e-5) (end 2 1e-5) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n"
        "  (pad \"1\" thru_hole oval (at -2.54 0 0) (size 2.0 3.0) (drill oval 0.8 1.6) (layers \"*.Cu\" \"*.Mask\"))\n"
        "  (pad \"2\" smd roundrect (at 2.54 0 90) (size 1.4 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (roundrect_rratio 0.25))\n"
        "  (model \"${KICAD8_3DMODEL_DIR}/sample.step\"\n"
        "    (at (xyz 0.1 0.2 0.3))\n"
        "    (scale (xyz 1 1 1))\n"
        "    (rotate (xyz 0 0 90))\n"
        "  )\n"
        ")\n");

    QFile inFile(inPath);
    QVERIFY(inFile.open(QIODevice::WriteOnly | QIODevice::Text));
    inFile.write(kicadMod.toUtf8());
    inFile.close();

    FootprintDefinition imported = KicadFootprintImporter::importFootprint(inPath);
    QVERIFY(imported.isValid());
    QCOMPARE(imported.name(), QString("Sample_K89"));
    QVERIFY(imported.description().contains("escaped"));

    bool foundOvalSlot = false;
    bool foundLineSci = false;
    for (const auto& p : imported.primitives()) {
        if (p.type == FootprintPrimitive::Pad && p.data["number"].toString() == "1") {
            const double dx = p.data["drill_size"].toDouble();
            const double dy = p.data["drill_size_y"].toDouble(dx);
            foundOvalSlot = (std::abs(dx - 0.8) < 1e-3 && std::abs(dy - 1.6) < 1e-3);
        }
        if (p.type == FootprintPrimitive::Line) {
            foundLineSci = (std::abs(std::abs(p.data["y1"].toDouble()) - 1e-5) < 1e-6);
        }
    }
    QVERIFY2(foundOvalSlot, "Expected oval drill slot (0.8 x 1.6) on pad 1");
    QVERIFY2(foundLineSci, "Expected scientific notation 1e-5 preserved on fp_line");

    QVERIFY(!imported.models3D().isEmpty());
    // Legacy (at (xyz ...)) is in inches and converted to mm (x 25.4) by importer
    QVERIFY(std::abs(imported.models3D().first().offset.x() - 2.54f) < 1e-2f);
    QVERIFY(std::abs(imported.models3D().first().offset.y() - 5.08f) < 1e-2f);
    QVERIFY(std::abs(imported.models3D().first().offset.z() - 7.62f) < 1e-2f);

    // Export via CLI footprint-export and re-import to verify round-trip fidelity
    const QString jsonPath = tmpDir.filePath("sample.json");
    const QString exportedPath = tmpDir.filePath("exported.kicad_mod");
    QFile jf(jsonPath);
    QVERIFY(jf.open(QIODevice::WriteOnly));
    jf.write(QJsonDocument(imported.toJson()).toJson());
    jf.close();

    int rc = -1;
    QByteArray out, err;
    QVERIFY(runViora({"footprint-export", jsonPath, exportedPath, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    QVERIFY(QFile::exists(exportedPath));

    FootprintDefinition reimported = KicadFootprintImporter::importFootprint(exportedPath);
    QVERIFY(reimported.isValid());
    QCOMPARE(reimported.name(), QString("Sample_K89"));
    int rePadCount = 0;
    for (const auto& p : reimported.primitives()) {
        if (p.type == FootprintPrimitive::Pad) ++rePadCount;
    }
    QCOMPARE(rePadCount, 2);
    QVERIFY(!reimported.models3D().isEmpty());
}

void TestFootprintEditorE2E::testFootprintDrcEngineRules() {
    // 1. Whitespace-only name -> Error
    {
        FootprintDefinition fp("   ");
        fp.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "1"));
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(countSeverity(v, FootprintViolation::Error) > 0);
    }

    // 2. Rotated pad overlap -> Error
    {
        FootprintDefinition fp("RotOverlap");
        FootprintPrimitive p1 = FootprintPrimitive::createPad(QPointF(0, 0), "1", "Rect", QSizeF(4.0, 0.5));
        p1.data["rotation"] = 90.0;
        FootprintPrimitive p2 = FootprintPrimitive::createPad(QPointF(0, 1.5), "2", "Rect", QSizeF(1.0, 1.0));
        fp.addPrimitive(p1);
        fp.addPrimitive(p2);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(countSeverity(v, FootprintViolation::Error) > 0);
    }

    // 3. Opposite-layer SMD pads -> NO overlap false positive
    {
        FootprintDefinition fp("OppositeLayers");
        FootprintPrimitive p1 = FootprintPrimitive::createPad(QPointF(0, 0), "1", "Rect", QSizeF(1.0, 1.0));
        p1.layer = FootprintPrimitive::Top_Copper;
        FootprintPrimitive p2 = FootprintPrimitive::createPad(QPointF(0, 0), "2", "Rect", QSizeF(1.0, 1.0));
        p2.layer = FootprintPrimitive::Bottom_Copper;
        fp.addPrimitive(p1);
        fp.addPrimitive(p2);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(!containsMessage(v, "overlap"));
    }

    // 4. PTH drill >= pad -> Critical
    {
        FootprintDefinition fp("DrillTooBig");
        FootprintPrimitive p = FootprintPrimitive::createPad(QPointF(0, 0), "1", "Circle", QSizeF(1.0, 1.0));
        p.data["drill_size"] = 1.2;
        fp.addPrimitive(p);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(countSeverity(v, FootprintViolation::Critical) > 0);
    }

    // 5. Thin annular ring -> Warning
    {
        FootprintDefinition fp("ThinAnnular");
        FootprintPrimitive p = FootprintPrimitive::createPad(QPointF(0, 0), "1", "Circle", QSizeF(1.0, 1.0));
        p.data["drill_size"] = 0.85; // annular ring = 0.075mm < 0.15mm typical
        fp.addPrimitive(p);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(containsMessage(v, "annular"));
    }

    // 6. NPTH empty pad number exempted
    {
        FootprintDefinition fp("NpthExempt");
        FootprintPrimitive p = FootprintPrimitive::createPad(QPointF(0, 0), "", "Circle", QSizeF(2.0, 2.0));
        p.data["pad_type"] = "NPTH";
        p.data["drill_size"] = 2.0;
        p.data["plated"] = false;
        fp.addPrimitive(p);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(!containsMessage(v, "missing pad number") && !containsMessage(v, "empty pad number"));
    }

    // 7. Silkscreen-over-pad -> Warning
    {
        FootprintDefinition fp("SilkOverPad");
        fp.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "1", "Rect", QSizeF(2.0, 2.0)));
        FootprintPrimitive line = FootprintPrimitive::createLine(QPointF(-3, 0), QPointF(3, 0), 0.15);
        line.layer = FootprintPrimitive::Top_Silkscreen;
        fp.addPrimitive(line);
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(containsMessage(v, "silkscreen"));
    }

    // 8. Missing courtyard -> Warning
    {
        FootprintDefinition fp("NoCourtyard");
        fp.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "1", "Rect", QSizeF(1.0, 1.0)));
        const auto v = FootprintEngine::checkFootprint(fp);
        QVERIFY(containsMessage(v, "courtyard"));
    }
}

void TestFootprintEditorE2E::testCliFootprintSubcommandsE2E() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString fpJson = tmpDir.filePath("qfn16.json");
    const QString fpPng = tmpDir.filePath("qfn16.png");
    const QString fpKicad = tmpDir.filePath("qfn16.kicad_mod");
    const QString importDir = tmpDir.filePath("imported");

    int rc = -1;
    QByteArray out, err;

    // 1. footprint-wizard QFN-16
    QVERIFY(runViora({"footprint-wizard", "QFN-16", fpJson, "--name", "QFN-16_CLI", "--render", fpPng}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    QVERIFY(QFile::exists(fpJson));
    QVERIFY(QFile::exists(fpPng));
    const QJsonObject wizObj = QJsonDocument::fromJson(out).object();
    QVERIFY(wizObj["ok"].toBool());
    QCOMPARE(wizObj["drcErrors"].toInt(-1), 0);
    QVERIFY(wizObj["padCount"].toInt() >= 16);

    // 2. footprint-validate
    QVERIFY(runViora({"footprint-validate", fpJson, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    const QJsonObject valObj = QJsonDocument::fromJson(out).object();
    QVERIFY(valObj["valid"].toBool());

    // 3. footprint-query
    QVERIFY(runViora({"footprint-query", fpJson, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    const QJsonObject qObj = QJsonDocument::fromJson(out).object();
    QCOMPARE(qObj["name"].toString(), QString("QFN-16_CLI"));
    QVERIFY(qObj["padCount"].toInt() >= 16);
    QVERIFY(qObj["pads"].toArray().size() == qObj["padCount"].toInt());

    // 4. footprint-render (verify valid non-empty PNG)
    const QString fpPng2 = tmpDir.filePath("qfn16_render.png");
    QVERIFY(runViora({"footprint-render", fpJson, fpPng2, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    QImage renderedImg(fpPng2);
    QVERIFY(!renderedImg.isNull());
    QVERIFY(renderedImg.width() > 0 && renderedImg.height() > 0);

    // 5. footprint-export
    QVERIFY(runViora({"footprint-export", fpJson, fpKicad, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    QVERIFY(QFile::exists(fpKicad));

    // 6. footprint-import
    QVERIFY(runViora({"footprint-import", fpKicad, importDir, "--json"}, &rc, &out, &err));
    QCOMPARE(rc, 0);
    const QJsonObject impObj = QJsonDocument::fromJson(out).object();
    QVERIFY(impObj["imported"].toInt() >= 1);

    // 7. deterministic footprint-list
    QByteArray listOut1, listOut2;
    QVERIFY(runViora({"footprint-list", "--limit", "5", "--json"}, &rc, &listOut1, &err));
    QCOMPARE(rc, 0);
    QVERIFY(runViora({"footprint-list", "--limit", "5", "--json"}, &rc, &listOut2, &err));
    QCOMPARE(rc, 0);
    QCOMPARE(listOut1, listOut2);
}

QTEST_MAIN(TestFootprintEditorE2E)
