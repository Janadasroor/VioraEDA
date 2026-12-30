/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_pcb_system.h"
#include "pcb/editor/mainwindow.h"
#include "pcb/dialogs/pcb_diff_viewer.h"
#include "pcb/ui/pcb_3d_window.h"
#include "pcb/dialogs/layer_stackup_dialog.h"
#include "pcb/ui/pcb_components_widget.h"
#include "pcb/ui/footprint_preview_view.h"
#include "pcb/drc/pcb_design_rules_editor.h"
#include "pcb/drc/pcb_drc_panel.h"
#include "pcb/ui/pcb_property_editor.h"
#include "core/ui/selection_filter_widget.h"
#include "pcb/layers/pcb_layer_panel.h"
#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QToolBar>
#include "../pcb/editor/pcb_view.h"
#include "../pcb/items/ratsnest_item.h"
#include "../pcb/layers/pcb_layer.h"
#include "../pcb/items/trace_item.h"
#include "../pcb/items/shape_item.h"
#include "../pcb/items/via_item.h"
#include "../pcb/items/pad_item.h"
#include "../pcb/items/component_item.h"
#include "../pcb/items/copper_pour_item.h"
#include "../pcb/items/ratsnest_item.h"
#include "../pcb/import/kicad_pcb_importer.h"
#include "../pcb/export/kicad_pcb_exporter.h"
#include "../pcb/gerber/gerber_exporter.h"
#include "../pcb/gerber/nc_drill_exporter.h"
#include "../pcb/gerber/gerber_parser.h"
#include "../pcb/analysis/drc_engine.h"
#include "../pcb/analysis/pcb_ratsnest_manager.h"
#include "../pcb/analysis/pcb_tracks_cleaner.h"
#include "../pcb/import/netlist_importer.h"
#include "../pcb/editor/pcb_eco_resolver.h"
#include "../footprints/footprint_library.h"
#include "../pcb/drc/pcb_drc.h"
#include "../pcb/ui/pcb_3d_view.h"
#include "../pcb/analysis/pcb_auto_router.h"
#include "../pcb/dialogs/auto_router_dialog.h"
#include <QUndoStack>
#include "../pcb/analysis/design_report_generator.h"
#include "../pcb/manufacturing/manufacturing_exporter.h"
#include "../pcb/editor/pcb_export_manager.h"
#include "../pcb/mcad/mcad_exporter.h"
#include "../pcb/tools/pcb_diff_pair_tool.h"
#include "../pcb/tools/pcb_length_tuning_tool.h"
#include "../pcb/analysis/pcb_teardrop_generator.h"
#include "../pcb/analysis/signal_integrity_engine.h"
#include "../pcb/analysis/length_match_manager.h"
#include "../pcb/dialogs/layer_stackup_dialog.h"
#include "../pcb/layers/pcb_layer_panel.h"
#include <QMouseEvent>
#include <QKeyEvent>
#include "../pcb/tools/pcb_via_tool.h"
#include "../pcb/tools/pcb_erase_tool.h"
#include "../pcb/tools/pcb_rect_tool.h"
#include "../pcb/tools/pcb_pour_tool.h"
#include "../pcb/tools/pcb_trace_tool.h"
#include "../pcb/ui/pcb_property_editor.h"
#include "../pcb/dialogs/fanout_wizard_dialog.h"
#include "../pcb/items/teardrop_item.h"
#include "../core/design_rules/net_class.h"

#include <QTemporaryFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <cmath>
#include <limits>
#include <QTemporaryDir>
#include <QTextStream>
#include <QGraphicsTextItem>
#include <QFile>

void TestPCBSystem::initTestCase() {
    // Global test initialization
}

void TestPCBSystem::cleanupTestCase() {
    // Cleanup
}

void TestPCBSystem::testLayerManagerLayerOrder() {
    PCBLayerManager& mgr = PCBLayerManager::instance();

    // Verify top copper layer (0) and bottom copper layer (1)
    PCBLayer* top = mgr.layer(PCBLayerManager::TopCopper);
    PCBLayer* bottom = mgr.layer(PCBLayerManager::BottomCopper);

    QVERIFY(top != nullptr);
    QVERIFY(bottom != nullptr);
    QCOMPARE(top->id(), PCBLayerManager::TopCopper);
    QCOMPARE(bottom->id(), PCBLayerManager::BottomCopper);

    // Verify inner layer dynamic registration (In1.Cu .. In30.Cu)
    PCBLayer* in1 = mgr.layer(101); // In1.Cu
    PCBLayer* in2 = mgr.layer(102); // In2.Cu

    QVERIFY(in1 != nullptr);
    QVERIFY(in2 != nullptr);
    QCOMPARE(in1->name(), QString("In1.Cu"));
    QCOMPARE(in2->name(), QString("In2.Cu"));
}

void TestPCBSystem::testInnerLayerColors() {
    PCBLayerManager& mgr = PCBLayerManager::instance();

    // Verify standard color palette for inner layers
    PCBLayer* in1 = mgr.layer(101);
    QVERIFY(in1 != nullptr);
    QVERIFY(in1->color().isValid());
    QCOMPARE(in1->color(), QColor(200, 200, 50));
}

void TestPCBSystem::testTraceItemGeometry() {
    QPointF start(0.0, 0.0);
    QPointF end(10.0, 10.0);

    TraceItem trace(start, end);
    trace.setWidth(0.25);
    trace.setLayer(PCBLayerManager::TopCopper);

    QCOMPARE(trace.startPoint(), start);
    QCOMPARE(trace.endPoint(), end);
    QCOMPARE(trace.width(), 0.25);
    QCOMPARE(trace.layer(), PCBLayerManager::TopCopper);
}

void TestPCBSystem::testViaItemLayerRange() {
    QPointF pos(5.0, 5.0);
    ViaItem via(pos, 0.6);
    via.setDrillSize(0.3);

    via.setStartLayer(PCBLayerManager::TopCopper); // L1
    via.setEndLayer(101);                           // In1.Cu (L2)

    QCOMPARE(via.pos(), pos);
    QCOMPARE(via.diameter(), 0.6);
    QCOMPARE(via.drillSize(), 0.3);
    QCOMPARE(via.startLayer(), PCBLayerManager::TopCopper);
    QCOMPARE(via.endLayer(), 101);
    QCOMPARE(via.viaType(), QString("Blind"));
}

void TestPCBSystem::testPadRotationMatrix() {
    QGraphicsScene scene;
    ComponentItem* comp = new ComponentItem(QPointF(10.0, 20.0), "R_0805");
    comp->setRotation(90.0);
    scene.addItem(comp);

    Flux::Model::PadModel model;
    model.setPos(QPointF(2.0, 0.0));
    model.setSize(QSizeF(1.0, 2.0));
    model.setShape("Rect");

    PadItem* pad = new PadItem(&model, comp);
    QCOMPARE(pad->pos(), QPointF(2.0, 0.0));

    // Rotating parent component +90 deg maps local (2, 0) -> (0, 2) around (10, 20)
    const QPointF sp = pad->scenePos();
    QVERIFY(std::abs(sp.x() - 10.0) < 1e-4);
    QVERIFY(std::abs(sp.y() - 22.0) < 1e-4);

    // 1x2 rectangle rotated 90 deg becomes 2x1 in scene coordinates
    const QRectF sceneRect = pad->sceneTransform().map(pad->shape()).boundingRect();
    QVERIFY(std::abs(sceneRect.width() - 2.0) < 1e-3);
    QVERIFY(std::abs(sceneRect.height() - 1.0) < 1e-3);
}

void TestPCBSystem::testCopperPourItemPolygon() {
    CopperPourItem pour;
    QPolygonF poly;
    poly << QPointF(0, 0) << QPointF(10, 0) << QPointF(10, 10) << QPointF(0, 10);

    pour.setPolygon(poly);
    pour.setNetName("GND");
    pour.setLayer(PCBLayerManager::BottomCopper);

    QCOMPARE(pour.polygon(), poly);
    QCOMPARE(pour.netName(), QString("GND"));
    QCOMPARE(pour.layer(), PCBLayerManager::BottomCopper);
}

void TestPCBSystem::testKiCadImporterElements() {
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QTextStream out(&tempFile);
    out << "(kicad_pcb (version 20240108) (generator pcbnew)\n"
        << "  (net 0 \"\")\n"
        << "  (net 1 \"VCC\")\n"
        << "  (segment (start 0 0) (end 10 10) (width 0.25) (layer \"F.Cu\") (net 1))\n"
        << "  (via (at 5 5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        << "  (gr_line (start 0 0) (end 100 0) (layer \"Edge.Cuts\") (width 0.15))\n"
        << ")\n";
    out.flush();

    QGraphicsScene scene;
    KiCadPCBImporter::ImportStats stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);

    QCOMPARE(stats.tracesCount, 1);
    QCOMPARE(stats.viasCount, 1);
    QCOMPARE(stats.edgeCutsCount, 1);
}

void TestPCBSystem::testKiCadImporterViaTypes() {
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QTextStream out(&tempFile);
    out << "(kicad_pcb (version 20240108)\n"
        << "  (via (at 10 10) (size 0.4) (drill 0.2) (layers \"In1.Cu\" \"In2.Cu\") (type buried) (net 0))\n"
        << ")\n";
    out.flush();

    QGraphicsScene scene;
    KiCadPCBImporter::ImportStats stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);

    QCOMPARE(stats.viasCount, 1);
}

void TestPCBSystem::testKiCadImporterGraphicTextAndDimensions() {
    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QTextStream out(&tempFile);
    out << "(kicad_pcb (version 20240108)\n"
        << "  (gr_text \"ANTMICRO AGX THOR\" (at 50 50 0) (layer \"F.SilkS\"))\n"
        << "  (dimension (type aligned) (layer \"Dwgs.User\") (pts (xy 0 0) (xy 100 0)) (gr_text \"100 mm\" (at 50 -5 0)))\n"
        << ")\n";
    out.flush();

    QGraphicsScene scene;
    KiCadPCBImporter::ImportStats stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);

    QVERIFY(stats.success);
    QVERIFY(scene.items().size() >= 2);
}

void TestPCBSystem::testDRCClearanceViolations() {
    QGraphicsScene scene;

    // Two traces on Net 1 and Net 2 placed too close (0.05 mm apart, min clearance = 0.2 mm)
    TraceItem* t1 = new TraceItem(QPointF(0, 0), QPointF(10, 0));
    t1->setWidth(0.2);
    t1->setNetName("NET1");
    t1->setLayer(PCBLayerManager::TopCopper);

    TraceItem* t2 = new TraceItem(QPointF(0, 0.1), QPointF(10, 0.1));
    t2->setWidth(0.2);
    t2->setNetName("NET2");
    t2->setLayer(PCBLayerManager::TopCopper);

    scene.addItem(t1);
    scene.addItem(t2);

    PCBDRC drc;
    drc.rules().setMinClearance(0.2); // 0.2 mm
    drc.checkClearances(&scene);

    QVERIFY(drc.violations().size() > 0);
}

void TestPCBSystem::testDRCTraceWidthViolations() {
    QGraphicsScene scene;

    // Trace width 0.1 mm, min width = 0.15 mm
    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(10, 0));
    t->setWidth(0.1);
    t->setNetName("NET1");
    t->setLayer(PCBLayerManager::TopCopper);

    scene.addItem(t);

    PCBDRC drc;
    drc.rules().setMinTraceWidth(0.15);
    drc.checkTraceWidths(&scene);

    QVERIFY(drc.violations().size() > 0);
}

void TestPCBSystem::testDRCAcuteAnglesAndStubs() {
    QGraphicsScene scene;

    // Sharp acute angle (30 deg) between two connected trace segments
    TraceItem* t1 = new TraceItem(QPointF(0, 0), QPointF(10, 0));
    t1->setWidth(0.2);
    t1->setNetName("NET1");
    t1->setLayer(PCBLayerManager::TopCopper);

    TraceItem* t2 = new TraceItem(QPointF(10, 0), QPointF(1, 1));
    t2->setWidth(0.2);
    t2->setNetName("NET1");
    t2->setLayer(PCBLayerManager::TopCopper);

    scene.addItem(t1);
    scene.addItem(t2);

    PCBDRC drc;
    drc.checkAcuteAngles(&scene);

    QVERIFY(drc.violations().size() > 0);
}

void TestPCBSystem::testDRCUnconnectedNets() {
    QGraphicsScene scene;

    Flux::Model::PadModel m1;
    m1.setPos(QPointF(0, 0));
    m1.setNetName("NET_UNROUTED");

    PadItem* p1 = new PadItem(&m1);
    RatsnestItem* rats = new RatsnestItem(QPointF(-5, -5), QPointF(5, 5));

    scene.addItem(p1);
    scene.addItem(rats);

    PCBDRC drc;
    drc.checkUnconnectedNets(&scene);

    QVERIFY(drc.violations().size() > 0);
}

void TestPCBSystem::testDesignReportCollector() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(10, 0));
    t->setWidth(0.25);
    t->setNetName("VDD");
    scene.addItem(t);

    ViaItem* v = new ViaItem(QPointF(5, 0), 0.6);
    v->setNetName("VDD");
    scene.addItem(v);

    DesignReportData data = DesignReportGenerator::collectData(&scene);

    QCOMPARE(data.totalTraceSegments, 1);
    QCOMPARE(data.totalVias, 1);
    QVERIFY(data.totalTraceLength >= 10.0);
}

void TestPCBSystem::testDesignReportHTMLGeneration() {
    DesignReportData data;
    data.boardName = "Viora Test Board";
    data.totalTraceSegments = 42;
    data.totalVias = 8;
    data.copperLayerCount = 4;

    DesignReportGenerator::ReportOptions opts;
    opts.format = DesignReportGenerator::HTML;

    QString html = DesignReportGenerator::generateHTML(data, opts);

    QVERIFY(!html.isEmpty());
    QVERIFY(html.contains("Viora Test Board"));
    QVERIFY(html.contains("42"));
}

void TestPCBSystem::testManufacturingIPC2581Export() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(20, 0));
    t->setWidth(0.2);
    t->setNetName("SIG_IPC");
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = ManufacturingExporter::exportIPC2581(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));

    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString xmlContent = QString::fromUtf8(file.readAll());

    QVERIFY(xmlContent.contains("IPC-2581"));
    QVERIFY(xmlContent.contains("SIG_IPC"));
}

void TestPCBSystem::testManufacturingODBppExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(20, 0));
    t->setWidth(0.2);
    t->setNetName("SIG_ODB");
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    QString err;
    bool success = ManufacturingExporter::exportODBppPackage(&scene, tempDir.path(), &err);

    QVERIFY2(success, qPrintable(err));
    QVERIFY(QFile(tempDir.path() + "/odbpp_job/matrix").exists());
}

void TestPCBSystem::testManufacturingPickPlaceCSVExport() {
    QGraphicsScene scene;

    ComponentItem* comp = new ComponentItem();
    comp->setName("U1");
    comp->setComponentType("QFN-32");
    comp->setPos(QPointF(15.0, 25.0));
    comp->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(comp);

    ManufacturingExporter::PickPlaceOptions opts;
    opts.format = ManufacturingExporter::CSV;
    opts.useMillimeters = true;

    QString err;
    QString csv = ManufacturingExporter::generatePickPlaceContent(&scene, opts, &err);

    QVERIFY2(!csv.isEmpty(), qPrintable(err));
    QVERIFY(csv.contains("RefDes") || csv.contains("U1"));
    QVERIFY(csv.contains("15") || csv.contains("QFN-32"));
}

void TestPCBSystem::testHeadlessPDFExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(20, 20));
    t->setWidth(0.3);
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    PCBExportManager::PdfExportOptions opts;
    opts.outputDirectory = tempDir.path();
    opts.combinedPdf = true;
    opts.layerIds << PCBLayerManager::TopCopper << PCBLayerManager::BottomCopper;

    QStringList genFiles;
    QString err;
    bool success = PCBExportManager::exportPDFHeadless(&scene, opts, &genFiles, &err);

    QVERIFY2(success, qPrintable(err));
    QVERIFY(genFiles.size() > 0);
}

void TestPCBSystem::testMCADSTEPWireframeExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(50, 50));
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = MCADExporter::exportSTEPWireframe(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));
    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString stepContent = QString::fromUtf8(file.readAll());
    QVERIFY(stepContent.contains("ISO-10303-21") || stepContent.contains("HEADER"));
}

void TestPCBSystem::testMCADIGESExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(50, 50));
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = MCADExporter::exportIGESWireframe(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));
    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString igesContent = QString::fromUtf8(file.readAll());
    const QStringList lines = igesContent.split('\n', Qt::SkipEmptyParts);
    QVERIFY(lines.size() >= 6);
    bool hasS = false, hasG = false, hasD = false, hasP = false, hasT = false;
    for (const QString& rawLine : lines) {
        QString line = rawLine;
        if (line.endsWith('\r')) line.chop(1);
        QCOMPARE(line.length(), 80);
        const QChar sec = line.at(72);
        if (sec == 'S') hasS = true;
        else if (sec == 'G') hasG = true;
        else if (sec == 'D') hasD = true;
        else if (sec == 'P') hasP = true;
        else if (sec == 'T') hasT = true;
    }
    QVERIFY(hasS && hasG && hasD && hasP && hasT);
}

void TestPCBSystem::testMCADSTL3DExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(50, 0));
    t->setWidth(1.0);
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = MCADExporter::exportSTL3D(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));
    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString stlContent = QString::fromUtf8(file.readAll());
    QVERIFY(stlContent.contains("solid") || stlContent.contains("facet"));
}

void TestPCBSystem::testMCADOBJ3DExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(50, 0));
    t->setWidth(1.0);
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = MCADExporter::exportOBJ3D(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));
    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString objContent = QString::fromUtf8(file.readAll());
    QVERIFY(objContent.contains("v ") || objContent.contains("f "));
}

void TestPCBSystem::testMCADglTF3DExport() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(50, 0));
    t->setWidth(1.0);
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());

    QString err;
    bool success = MCADExporter::exportGLTF3D(&scene, tempFile.fileName(), &err);

    QVERIFY2(success, qPrintable(err));
    QFile file(tempFile.fileName());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QString gltfContent = QString::fromUtf8(file.readAll());
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(gltfContent.toUtf8(), &parseErr);
    QVERIFY2(parseErr.error == QJsonParseError::NoError, qPrintable(parseErr.errorString()));
    QVERIFY(doc.isObject());
    const QJsonObject root = doc.object();
    QCOMPARE(root["asset"].toObject()["version"].toString(), QString("2.0"));
    QVERIFY(root["meshes"].toArray().size() >= 1);
    QVERIFY(root["buffers"].toArray().size() >= 1);
    QVERIFY(root["accessors"].toArray().size() >= 3);
}

void TestPCBSystem::testTeardropFilletGeneration() {
    QGraphicsScene scene;

    TraceItem* t = new TraceItem(QPointF(0, 0), QPointF(20, 0));
    t->setWidth(0.4);
    t->setNetName("TEARDROP_NET");
    t->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(t);

    ViaItem* v = new ViaItem(QPointF(20, 0), 0.8);
    v->setNetName("TEARDROP_NET");
    scene.addItem(v);

    PCBTeardropGenerator::Options opts;
    opts.includeVias = true;
    opts.includePads = true;
    PCBTeardropGenerator::Report rep = PCBTeardropGenerator::addTeardrops(&scene, opts);

    QVERIFY(rep.viaTeardropsAdded >= 1);
    QVERIFY(rep.totalTeardropsAdded() >= 1);

    int teardropItems = 0;
    for (auto* item : scene.items()) {
        if (dynamic_cast<TeardropItem*>(item)) teardropItems++;
    }
    QVERIFY(teardropItems >= 1);

    int removed = PCBTeardropGenerator::removeTeardrops(&scene);
    QCOMPARE(removed, teardropItems);
}

void TestPCBSystem::testDifferentialPairRoutingGap() {
    PCBDiffPairTool tool;
    tool.setGap(0.15);
    QCOMPARE(tool.gap(), 0.15);

    // Verify property map round-trip used by Tool Properties panel
    QMap<QString, QVariant> props = tool.toolProperties();
    QVERIFY(props.contains("Pair Gap") || props.contains("Gap") || !props.isEmpty());
    for (auto it = props.cbegin(); it != props.cend(); ++it) {
        if (it.key().contains("Gap", Qt::CaseInsensitive)) {
            QCOMPARE(it.value().toDouble(), 0.15);
            tool.setToolProperty(it.key(), 0.25);
            QCOMPARE(tool.gap(), 0.25);
        }
    }
}

void TestPCBSystem::testLengthTuningMeanderGenerator() {
    PCBLengthTuningTool tool;
    tool.setTargetLength(45.0);
    tool.setAmplitude(1.2);
    QCOMPARE(tool.targetLength(), 45.0);
    QCOMPARE(tool.amplitude(), 1.2);

    // Verify real LengthMatchManager measurement and serpentine auto-tuning on a scene
    QGraphicsScene scene;
    TraceItem* shortTrace = new TraceItem(QPointF(0, 0), QPointF(20, 0));
    shortTrace->setWidth(0.2);
    shortTrace->setNetName("DDR_D0");
    shortTrace->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(shortTrace);

    TraceItem* longTrace = new TraceItem(QPointF(0, 10), QPointF(30, 10));
    longTrace->setWidth(0.2);
    longTrace->setNetName("DDR_D1");
    longTrace->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(longTrace);

    auto& mgr = LengthMatchManager::instance();
    mgr.clear();
    const QString gid = mgr.createGroup("DDR_BUS");
    mgr.addNetToGroup(gid, "DDR_D0");
    mgr.addNetToGroup(gid, "DDR_D1");
    mgr.setGroupTolerance(gid, 0.5);
    mgr.measureAll(&scene);

    auto* grp = mgr.getGroup(gid);
    QVERIFY(grp != nullptr);
    QCOMPARE(grp->entries.size(), 2);
    QVERIFY(!grp->allWithinTolerance);

    int tuned = mgr.autoTuneGroup(gid, &scene);
    QVERIFY(tuned >= 1);
    mgr.measureAll(&scene);
    double d0Len = 0.0;
    for (const auto& e : grp->entries) {
        if (e.netName == "DDR_D0") d0Len = e.length;
    }
    QVERIFY(d0Len > 20.5);
    mgr.clear();
}

void TestPCBSystem::testECOSuggestFootprints() {
    ECOPackage pkg;
    ECOComponent r;
    r.reference = "R1";
    r.value = "1k";
    r.typeName = "Resistor";
    pkg.components.append(r);

    ECOComponent c;
    c.reference = "C1";
    c.value = "1u";
    c.typeName = "Capacitor";
    pkg.components.append(c);

    ECOComponent v;
    v.reference = "V1";
    v.value = "5";
    v.typeName = "Voltage_Source_DC";
    pkg.components.append(v);

    QStringList footprints;
    auto& fpLibMgr = FootprintLibraryManager::instance();
    for (auto* lib : fpLibMgr.libraries()) {
        footprints.append(lib->getFootprintNames());
    }
    QVERIFY(!footprints.isEmpty());

    PCBNetlistImporter::suggestFootprints(pkg, footprints);

    QVERIFY(!pkg.components[0].footprint.isEmpty());
    QVERIFY(!pkg.components[1].footprint.isEmpty());
}

void TestPCBSystem::testECOPlacementInsideBoard() {
    QGraphicsScene scene;
    PCBLayerManager::instance().setCopperLayerCount(2);

    TraceItem* top = new TraceItem(QPointF(0, 0), QPointF(50, 0));
    top->setLayer(PCBLayerManager::EdgeCuts);
    TraceItem* bottom = new TraceItem(QPointF(50, 30), QPointF(0, 30));
    bottom->setLayer(PCBLayerManager::EdgeCuts);
    TraceItem* left = new TraceItem(QPointF(0, 30), QPointF(0, 0));
    left->setLayer(PCBLayerManager::EdgeCuts);
    TraceItem* right = new TraceItem(QPointF(50, 0), QPointF(50, 30));
    right->setLayer(PCBLayerManager::EdgeCuts);
    scene.addItem(top);
    scene.addItem(bottom);
    scene.addItem(left);
    scene.addItem(right);

    ECOPackage pkg;
    QStringList libs;
    auto& fpLibMgr = FootprintLibraryManager::instance();
    for (auto* lib : fpLibMgr.libraries()) {
        libs.append(lib->getFootprintNames());
    }
    for (int i = 0; i < 4; ++i) {
        ECOComponent c;
        c.reference = QString("R%1").arg(i + 1);
        c.value = "1k";
        c.typeName = "Resistor";
        pkg.components.append(c);
    }
    PCBNetlistImporter::suggestFootprints(pkg, libs);
    PCBECOResolver::applyECO(pkg, &scene, nullptr, nullptr);

    const QRectF board(0, 0, 50, 30);
    int found = 0;
    for (auto* item : scene.items()) {
        if (ComponentItem* comp = dynamic_cast<ComponentItem*>(item)) {
            QPointF pos = comp->scenePos();
            QVERIFY2(pos.x() >= 0.0 && pos.x() <= 50.0,
                     qPrintable(QString("Component %1 x=%2 outside board").arg(comp->name()).arg(pos.x())));
            QVERIFY2(pos.y() >= 0.0 && pos.y() <= 30.0,
                     qPrintable(QString("Component %1 y=%2 outside board").arg(comp->name()).arg(pos.y())));
            QVERIFY2(!comp->componentType().isEmpty(),
                     qPrintable(QString("Component %1 has no footprint assigned").arg(comp->name())));
            found++;
        }
    }
    QCOMPARE(found, 4);
}

void TestPCBSystem::testCopperPourLocalSceneRotationAndViaSpan() {
    QGraphicsScene scene;

    // 1. Copper pour with non-zero scene offset (local poly [0,0..20,20] placed at scene (10,10))
    CopperPourItem* pour = new CopperPourItem();
    QPolygonF poly;
    poly << QPointF(0, 0) << QPointF(20, 0) << QPointF(20, 20) << QPointF(0, 20);
    pour->setPolygon(poly);
    pour->setPos(QPointF(10, 10));
    pour->setNetName("GND");
    pour->setLayer(PCBLayerManager::TopCopper);
    pour->setClearance(0.5);
    scene.addItem(pour);

    // 2. Rotated rectangular pad (1mm x 4mm rotated 90 deg -> 4mm x 1mm) at scene (20, 20) = local (10, 10)
    Flux::Model::PadModel padModel;
    padModel.setPos(QPointF(20, 20));
    padModel.setSize(QSizeF(1.0, 4.0));
    padModel.setShape("Rect");
    padModel.setNetName("SIG_A");
    padModel.setLayer(PCBLayerManager::TopCopper);
    PadItem* pad = new PadItem(&padModel);
    pad->setRotation(90.0);
    scene.addItem(pad);

    // 3. Buried via spanning In1.Cu..In2.Cu (does NOT span TopCopper!) at scene (15, 15) = local (5, 5)
    ViaItem* buriedVia = new ViaItem(QPointF(15, 15), 1.0);
    buriedVia->setStartLayer(101);
    buriedVia->setEndLayer(102);
    buriedVia->setNetName("SIG_B");
    scene.addItem(buriedVia);

    pour->rebuild();
    const QPainterPath pourShape = pour->shape();

    // Local (10, 10) corresponds to scene (20, 20) -> must be cleared out by rotated pad!
    // Rotated pad extends +/-2.0mm in X (plus 0.5mm clearance) -> local (11.8, 10.0) must be cleared!
    QVERIFY(!pourShape.contains(QPointF(10.0, 10.0)));
    QVERIFY(!pourShape.contains(QPointF(11.8, 10.0)));
    // And +/-0.5mm in Y (plus 0.5mm clearance = 1.0mm) -> local (10.0, 11.8) must remain solid copper!
    QVERIFY(pourShape.contains(QPointF(10.0, 11.8)));

    // Local (5, 5) corresponds to scene (15, 15) -> buried via does NOT span TopCopper, so pour must stay solid!
    QVERIFY(pourShape.contains(QPointF(5.0, 5.0)));
}

void TestPCBSystem::testDRCNonRectangularEdgeMaxWidthAndCustomClearance() {
    // 1. L-shaped Edge.Cuts polygon: (0,0)-(40,0)-(40,20)-(20,20)-(20,40)-(0,40)-(0,0)
    //    Notch region x in (20,40), y in (20,40) is inside boundingRect but OUTSIDE the actual board!
    {
        QGraphicsScene scene;
        auto addEdge = [&](QPointF a, QPointF b) {
            TraceItem* e = new TraceItem(a, b);
            e->setWidth(0.1);
            e->setLayer(PCBLayerManager::EdgeCuts);
            scene.addItem(e);
        };
        addEdge(QPointF(0, 0), QPointF(40, 0));
        addEdge(QPointF(40, 0), QPointF(40, 20));
        addEdge(QPointF(40, 20), QPointF(20, 20));
        addEdge(QPointF(20, 20), QPointF(20, 40));
        addEdge(QPointF(20, 40), QPointF(0, 40));
        addEdge(QPointF(0, 40), QPointF(0, 0));

        // Via placed inside the notch (30, 30) -> must be flagged as outside board!
        ViaItem* notchVia = new ViaItem(QPointF(30, 30), 0.8);
        notchVia->setNetName("NET_OUT");
        scene.addItem(notchVia);

        PCBDRC drc;
        drc.checkBoardEdge(&scene);
        bool foundOutside = false;
        for (const auto& v : drc.violations()) {
            if (v.type() == DRCViolation::BoardEdgeClearance && v.message().contains("outside")) {
                foundOutside = true;
            }
        }
        QVERIFY(foundOutside);
    }

    // 2. maxTraceWidth enforcement
    {
        QGraphicsScene scene;
        TraceItem* wide = new TraceItem(QPointF(0, 0), QPointF(10, 0));
        wide->setWidth(12.5);
        wide->setNetName("PWR");
        wide->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(wide);

        PCBDRC drc;
        drc.rules().setMaxTraceWidth(10.0);
        drc.checkTraceWidths(&scene);
        bool foundMaxWidth = false;
        for (const auto& v : drc.violations()) {
            if (v.message().contains("exceeds maximum")) foundMaxWidth = true;
        }
        QVERIFY(foundMaxWidth);
    }

    // 3. Custom clearance rule larger than default NetClass clearance
    {
        auto& ncm = NetClassManager::instance();
        const auto savedRules = ncm.clearanceRules();
        ClearanceRule hvRule;
        hvRule.lhs = "HV_BUS";
        hvRule.rhs = "GND_LV";
        hvRule.clearance = 2.0; // Much larger than 0.2mm default
        ncm.setClearanceRules({hvRule});

        QGraphicsScene scene;
        TraceItem* t1 = new TraceItem(QPointF(0, 0), QPointF(10, 0));
        t1->setWidth(0.2);
        t1->setNetName("HV_BUS");
        t1->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(t1);

        // Edge-to-edge distance = 1.0mm (< 2.0mm custom rule, > 0.2mm default)
        TraceItem* t2 = new TraceItem(QPointF(0, 1.2), QPointF(10, 1.2));
        t2->setWidth(0.2);
        t2->setNetName("GND_LV");
        t2->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(t2);

        PCBDRC drc;
        drc.rules().setMinClearance(0.15);
        drc.checkClearances(&scene);
        ncm.setClearanceRules(savedRules);

        QVERIFY(!drc.violations().isEmpty());
    }

    // 4. Large mounting hole drill-to-drill clearance (radius > 1.0mm)
    {
        QGraphicsScene scene;
        Flux::Model::PadModel m1;
        m1.setPos(QPointF(0, 0));
        m1.setSize(QSizeF(5.0, 5.0));
        m1.setDrillSize(3.2); // radius 1.6mm
        PadItem* hole1 = new PadItem(&m1);
        scene.addItem(hole1);

        Flux::Model::PadModel m2;
        m2.setPos(QPointF(3.3, 0)); // edge-to-edge drill gap = 3.3 - 3.2 = 0.1mm (< 0.25mm)
        m2.setSize(QSizeF(5.0, 5.0));
        m2.setDrillSize(3.2); // radius 1.6mm
        PadItem* hole2 = new PadItem(&m2);
        scene.addItem(hole2);

        PCBDRC drc;
        drc.checkDrillClearance(&scene);
        QVERIFY(!drc.violations().isEmpty());
    }
}

void TestPCBSystem::testSignalIntegrityWideTraceStriplineAndNaNGuards() {
    using Flux::Analysis::SignalIntegrityEngine;

    // 1. Wide microstrip monotonicity: Z0 must strictly decrease as w/h grows from 0.5 -> 2.0 -> 10.0
    const double zNarrow = SignalIntegrityEngine::calculateCharacteristicImpedance(0.1, 0.2, 4.2, 0.035);
    const double zMed    = SignalIntegrityEngine::calculateCharacteristicImpedance(0.4, 0.2, 4.2, 0.035);
    const double zWide   = SignalIntegrityEngine::calculateCharacteristicImpedance(2.0, 0.2, 4.2, 0.035);
    QVERIFY(std::isfinite(zNarrow) && std::isfinite(zMed) && std::isfinite(zWide));
    QVERIFY(zNarrow > zMed && zMed > zWide && zWide > 0.0);

    // 2. Stripline impedance: positive, finite, and monotonically decreasing with width
    const double zs1 = SignalIntegrityEngine::calculateStriplineImpedance(0.15, 0.6, 4.2, 0.035);
    const double zs2 = SignalIntegrityEngine::calculateStriplineImpedance(1.0, 0.6, 4.2, 0.035);
    QVERIFY(std::isfinite(zs1) && std::isfinite(zs2));
    QVERIFY(zs1 > zs2 && zs2 > 0.0);

    // 3. NaN / zero / invalid input guards
    const double qnan = std::numeric_limits<double>::quiet_NaN();
    QCOMPARE(SignalIntegrityEngine::calculateCharacteristicImpedance(0.0, 0.2, 4.2, 0.035), 0.0);
    QCOMPARE(SignalIntegrityEngine::calculateCharacteristicImpedance(qnan, 0.2, 4.2, 0.035), 0.0);
    QCOMPARE(SignalIntegrityEngine::calculateStriplineImpedance(0.2, 0.01, 4.2, 0.035), 0.0);

    PCBLayerManager::BoardStackup stackup;
    stackup.stack.append({PCBLayerManager::TopCopper, "F.Cu", "Copper", 0.035, 1.0, "Cu", 1.0});
    stackup.stack.append({-1, "Prepreg1", "Prepreg", 0.200, 4.3, "FR4", 0.0});
    stackup.stack.append({101, "In1.Cu", "Copper", 0.035, 1.0, "Cu", 1.0});
    stackup.stack.append({-1, "Core", "Core", 1.000, 4.5, "FR4", 0.0});
    stackup.stack.append({PCBLayerManager::BottomCopper, "B.Cu", "Copper", 0.035, 1.0, "Cu", 1.0});

    // Zero width -> valid=false, no NaN
    auto badRes = SignalIntegrityEngine::analyzeLive(nullptr, QPointF(0, 0), 0.0, PCBLayerManager::TopCopper, stackup, "NET1");
    QVERIFY(!badRes.valid);
    QVERIFY(std::isfinite(badRes.characteristicImpedance));

    // Inner layer -> stripline, BottomCopper -> microstrip referencing Core above (not default 0.2mm)
    auto innerRes = SignalIntegrityEngine::analyzeLive(nullptr, QPointF(0, 0), 0.2, 101, stackup, "NET1");
    auto botRes   = SignalIntegrityEngine::analyzeLive(nullptr, QPointF(0, 0), 0.2, PCBLayerManager::BottomCopper, stackup, "NET1");
    QVERIFY(innerRes.valid && std::isfinite(innerRes.characteristicImpedance) && innerRes.characteristicImpedance > 0.0);
    QVERIFY(botRes.valid && std::isfinite(botRes.characteristicImpedance) && botRes.characteristicImpedance > 90.0);
}

void TestPCBSystem::testLayerStackupDialogBoardStackupConversion() {
    LayerStackupDialog dlg;
    QCOMPARE(dlg.copperLayerCount(), 4);
    PCBLayerManager::BoardStackup bs = dlg.toBoardStackup();
    QVERIFY(bs.finishThickness > 1.0);
    QVERIFY(bs.stack.size() >= 7);

    // Verify canonical copper layer IDs (Top=0, In1=101, In2=102, Bottom=1)
    QList<int> cuIds;
    for (const auto& sl : bs.stack) {
        if (sl.type == "Copper") cuIds.append(sl.layerId);
    }
    QCOMPARE(cuIds, (QList<int>{PCBLayerManager::TopCopper, 101, 102, PCBLayerManager::BottomCopper}));
}

void TestPCBSystem::testKiCad9PropertiesPadNetsAndLayers() {
    const QString kicad9 = R"KICAD(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (net 0 "")
  (net 1 "VBUS")
  (net 2 "GND")
  (gr_line (start 0 0) (end 50 0) (stroke (width 0.15)) (layer "Edge.Cuts"))
  (gr_line (start 50 0) (end 50 40) (stroke (width 0.15)) (layer "Edge.Cuts"))
  (gr_line (start 50 40) (end 0 40) (stroke (width 0.15)) (layer "Edge.Cuts"))
  (gr_line (start 0 40) (end 0 0) (stroke (width 0.15)) (layer "Edge.Cuts"))
  (gr_line (start 100 0) (end 150 0) (stroke (width 0.15)) (layer "Dwgs.User"))
  (gr_text "MOTOR CTRL" (at 10 10 0) (layer "F.SilkS") (effects (font (size 1.5 1.5) (thickness 0.2))))
  (footprint "Resistor_SMD:R_0603"
    (layer "F.Cu")
    (at 20 20 0)
    (property "Reference" "R42" (at 0 -1.5 0) (layer "F.SilkS"))
    (property "Value" "10k" (at 0 1.5 0) (layer "F.Fab"))
    (pad "1" smd roundrect (at -0.8 0) (size 0.9 0.9) (layers "F.Cu" "F.Mask" "F.Paste") (net 1 "VBUS"))
    (pad "2" smd rect (at 0.8 0) (size 0.9 0.9) (layers "F.Cu" "F.Mask" "F.Paste") (net 2 "GND"))
  )
  (zone (net 2) (net_name "GND") (layer "B.Cu")
    (filled_polygon (layer "B.Cu") (pts (xy 1 1) (xy 49 1) (xy 49 39) (xy 1 39)))
  )
)
)KICAD";

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    tempFile.write(kicad9.toUtf8());
    tempFile.flush();

    QGraphicsScene scene;
    auto stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);
    QVERIFY2(stats.success, qPrintable(stats.error));
    QCOMPARE(stats.footprintsCount, 1);
    QCOMPARE(stats.zonesCount, 1);

    ComponentItem* foundComp = nullptr;
    int topCopperLines = 0;
    int userDwgsLines = 0;
    QGraphicsTextItem* foundText = nullptr;
    CopperPourItem* foundPour = nullptr;
    for (QGraphicsItem* g : scene.items()) {
        if (auto* c = dynamic_cast<ComponentItem*>(g)) foundComp = c;
        else if (auto* t = dynamic_cast<TraceItem*>(g)) {
            if (t->layer() == PCBLayerManager::TopCopper) ++topCopperLines;
            if (t->layer() == PCBLayerManager::UserDrawings) ++userDwgsLines;
        } else if (auto* txt = dynamic_cast<QGraphicsTextItem*>(g)) {
            if (!txt->parentItem()) foundText = txt;
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(g)) {
            foundPour = pour;
        }
    }

    QVERIFY(foundComp != nullptr);
    QCOMPARE(foundComp->name(), QString("R42"));
    QCOMPARE(topCopperLines, 0);
    QCOMPARE(userDwgsLines, 1);
    QVERIFY(foundPour != nullptr);
    QCOMPARE(foundPour->netName(), QString("GND"));
    QCOMPARE(foundPour->layer(), PCBLayerManager::BottomCopper);

    QMap<QString, QString> padNets;
    for (QGraphicsItem* ch : foundComp->childItems()) {
        if (auto* pad = dynamic_cast<PadItem*>(ch)) {
            padNets[pad->model()->number()] = pad->netName();
        }
    }
    QCOMPARE(padNets.value("1"), QString("VBUS"));
    QCOMPARE(padNets.value("2"), QString("GND"));

    QVERIFY(foundText != nullptr);
    QCOMPARE(foundText->toPlainText(), QString("MOTOR CTRL"));
    QVERIFY2(foundText->sceneBoundingRect().height() < 3.5,
             qPrintable(QString("Scaled text height too large: %1").arg(foundText->sceneBoundingRect().height())));
}

void TestPCBSystem::testMCADEdgeCutsAndComponentOnlyExport() {
    QGraphicsScene scene;
    auto addEdge = [&](QPointF a, QPointF b) {
        TraceItem* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        scene.addItem(e);
    };
    addEdge({0, 0}, {50, 0});
    addEdge({50, 0}, {50, 40});
    addEdge({50, 40}, {0, 40});
    addEdge({0, 40}, {0, 0});

    TraceItem* offBoard = new TraceItem(QPointF(200, 0), QPointF(250, 40));
    offBoard->setLayer(PCBLayerManager::UserDrawings);
    scene.addItem(offBoard);

    ComponentItem* c = new ComponentItem(QPointF(25, 20), "U1");
    c->setName("U1");
    c->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(c);

    TraceItem* tr = new TraceItem(QPointF(5, 5), QPointF(45, 5));
    tr->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(tr);

    QTemporaryFile tempObj;
    QVERIFY(tempObj.open());
    QString err;
    QVERIFY2(MCADExporter::exportOBJ3D(&scene, tempObj.fileName(), &err), qPrintable(err));

    QFile f(tempObj.fileName());
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString obj = QString::fromUtf8(f.readAll());
    QVERIFY(obj.contains("o Board_Substrate"));
    QVERIFY(obj.contains("o Comp_1"));
    QVERIFY(!obj.contains("o Comp_2"));
    QVERIFY(!obj.contains("250.000000"));
}

void TestPCBSystem::testKiCad9RotatedAsymmetricFootprintPlacement() {
    const QString kicad9 = R"KICAD(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (net 0 "")
  (net 1 "SIG1")
  (net 2 "SIG38")
  (footprint "Connector_PinSocket_2.54mm:PinSocket_2x19_P2.54mm_Vertical"
    (layer "B.Cu")
    (at 59.055 53.34 -90)
    (property "Reference" "J9" (at 0 0 90) (layer "B.SilkS"))
    (property "Value" "Conn_02x19" (at 0 0 90) (layer "B.Fab"))
    (pad "1" thru_hole rect (at 0 0 270) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "SIG1"))
    (pad "2" thru_hole oval (at -2.54 0 270) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask"))
    (pad "38" thru_hole oval (at -2.54 -45.72 270) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "SIG38"))
  )
)
)KICAD";

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    tempFile.write(kicad9.toUtf8());
    tempFile.flush();

    QGraphicsScene scene;
    auto stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);
    QVERIFY2(stats.success, qPrintable(stats.error));
    QCOMPARE(stats.footprintsCount, 1);

    ComponentItem* j9 = nullptr;
    for (QGraphicsItem* g : scene.items()) {
        if (auto* c = dynamic_cast<ComponentItem*>(g)) j9 = c;
    }
    QVERIFY(j9 != nullptr);
    QCOMPARE(j9->name(), QString("J9"));
    // KiCad CCW -90 deg == Qt CW +90 deg
    QVERIFY(std::abs(j9->rotation() - 90.0) < 1e-3);
    // Local unrotated size: narrow X (~4.44mm), long Y (~47.62mm)
    QVERIFY2(j9->size().width() > 3.5 && j9->size().width() < 5.5,
             qPrintable(QString("Unexpected local width: %1").arg(j9->size().width())));
    QVERIFY2(j9->size().height() > 46.0 && j9->size().height() < 49.0,
             qPrintable(QString("Unexpected local height: %1").arg(j9->size().height())));
    // Centered world position: (59.055 + 22.86, 53.34 - 1.27) = (81.915, 52.07)
    QVERIFY(std::abs(j9->scenePos().x() - 81.915) < 1e-2);
    QVERIFY(std::abs(j9->scenePos().y() - 52.07) < 1e-2);

    // Verify exact world pad coordinates match KiCad CCW transform
    bool sawPad1 = false, sawPad38 = false;
    for (QGraphicsItem* ch : j9->childItems()) {
        if (auto* pad = dynamic_cast<PadItem*>(ch)) {
            const QPointF sp = pad->mapToScene(0, 0);
            if (pad->model()->number() == "1") {
                sawPad1 = true;
                QVERIFY(std::abs(sp.x() - 59.055) < 1e-2);
                QVERIFY(std::abs(sp.y() - 53.34) < 1e-2);
            } else if (pad->model()->number() == "38") {
                sawPad38 = true;
                QVERIFY(std::abs(sp.x() - 104.775) < 1e-2);
                QVERIFY(std::abs(sp.y() - 50.80) < 1e-2);
            }
        }
    }
    QVERIFY(sawPad1);
    QVERIFY(sawPad38);

    // Verify KiCad omitted pad angle defaults to absolute 0 deg (not inheriting compRot=90 deg)
    {
        const QString rotFp = R"KICAD(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (footprint "Test:USON_Rot90" (layer "F.Cu") (at 50 50 90)
    (property "Reference" "U16" (at 0 0) (layer "F.SilkS"))
    (pad "9" smd roundrect (at 0.385 -0.5) (size 0.25 0.55) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "A"))
    (pad "10" smd roundrect (at 0.385 -1.0) (size 0.25 0.55) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "B"))
  )
)
)KICAD";
        QTemporaryFile tf;
        QVERIFY(tf.open());
        tf.write(rotFp.toUtf8());
        tf.flush();

        QGraphicsScene rotScene;
        const auto rStats = KiCadPCBImporter::importKiCadPCB(tf.fileName(), &rotScene);
        QVERIFY(rStats.success);

        PCBDRC drc;
        drc.rules().setMinClearance(0.12);
        drc.runQuickCheck(&rotScene);
        int shorts = 0;
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error && v.type() == DRCViolation::ShortCircuit) shorts++;
        }
        QCOMPARE(shorts, 0);
    }
}


void TestPCBSystem::testKiCadModelParsingAnd3DLoader() {
    // 1. Verify KiCad (model ...) parsing + asymmetric footprint re-centering offset adjustment
    const QString kicad = R"KICAD(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (net 0 "")
  (net 1 "VCC")
  (footprint "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical"
    (layer "F.Cu")
    (at 20.0 30.0 0)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))
    (property "Value" "Conn_01x02" (at 0 0 0) (layer "F.Fab"))
    (pad "1" thru_hole rect (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "VCC"))
    (pad "2" thru_hole oval (at 0 2.54) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask"))
    (model "${KICAD8_3DMODEL_DIR}/Connector_PinHeader_2.54mm.3dshapes/PinHeader_1x02_P2.54mm_Vertical.wrl"
      (offset (xyz 1.0 -0.5 0.25))
      (scale (xyz 1.0 1.5 2.0))
      (rotate (xyz 0 0 90))
    )
  )
)
)KICAD";

    QTemporaryFile tempFile;
    QVERIFY(tempFile.open());
    tempFile.write(kicad.toUtf8());
    tempFile.flush();

    QGraphicsScene scene;
    auto stats = KiCadPCBImporter::importKiCadPCB(tempFile.fileName(), &scene);
    QVERIFY2(stats.success, qPrintable(stats.error));
    ComponentItem* j1 = nullptr;
    for (QGraphicsItem* g : scene.items()) {
        if (auto* c = dynamic_cast<ComponentItem*>(g)) j1 = c;
    }
    QVERIFY(j1 != nullptr);
    QVERIFY(j1->modelPath().endsWith("PinHeader_1x02_P2.54mm_Vertical.wrl"));
    // Pads at Y=0 and Y=2.54 => local center cy = +1.27 => offset.y adjusted by -1.27 (-0.5 - 1.27 = -1.77)
    QVERIFY(std::abs(j1->modelOffset().x() - 1.0f) < 1e-3f);
    QVERIFY(std::abs(j1->modelOffset().y() - (-1.77f)) < 1e-3f);
    QVERIFY(std::abs(j1->modelOffset().z() - 0.25f) < 1e-3f);
    QVERIFY(std::abs(j1->modelScale3D().y() - 1.5f) < 1e-3f);
    QVERIFY(std::abs(j1->modelScale3D().z() - 2.0f) < 1e-3f);
    QVERIFY(std::abs(j1->modelRotation().z() - 90.0f) < 1e-3f);

    // 2. Verify multi-shape VRML 2.0 parser with KiCad 2.54 mm unit scaling
    PCB3DView view;
    const QString vrml = R"WRL(#VRML V2.0 utf8
Shape {
  geometry IndexedFaceSet {
    coord Coordinate { point [ 0 0 0, 1 0 0, 1 1 0, 0 1 0 ] }
    coordIndex [ 0, 1, 2, 3, -1 ]
  }
}
Shape {
  geometry IndexedFaceSet {
    coord Coordinate { point [ 0 0 1, 1 0 1, 0 1 1 ] }
    coordIndex [ 0, 1, 2, -1 ]
  }
}
)WRL";
    const PCB3DView::ObjMesh wrlMesh = view.loadVrmlMeshFromText(vrml);
    // Shape 1 quad = 2 tris (6 verts), Shape 2 tri = 1 tri (3 verts) => 9 vertices total
    QCOMPARE(wrlMesh.vertices.size(), 9);
    bool foundScaled = false;
    for (const auto& v : wrlMesh.vertices) {
        if (std::abs(v.pos.z() - 2.54f) < 1e-3f) foundScaled = true;
    }
    QVERIFY2(foundScaled, "Expected VRML coordinates scaled by 2.54 mm");

    // 3. Verify binary STL parser (1 triangle)
    QByteArray binStl(84 + 50, '\0');
    uint32_t triCount = 1;
    std::memcpy(binStl.data() + 80, &triCount, 4);
    float triData[12] = {
        0.f, 0.f, 1.f,   // normal
        0.f, 0.f, 0.f,   // v0
        2.f, 0.f, 0.f,   // v1
        0.f, 3.f, 0.f    // v2
    };
    std::memcpy(binStl.data() + 84, triData, sizeof(triData));
    const PCB3DView::ObjMesh stlMesh = view.loadStlMeshFromBytes(binStl);
    QCOMPARE(stlMesh.vertices.size(), 3);
    QVERIFY(std::abs(stlMesh.vertices[1].pos.x() - 2.0f) < 1e-4f);
    QVERIFY(std::abs(stlMesh.vertices[2].pos.y() - 3.0f) < 1e-4f);

    // 4. Verify zero-rebuild clip plane & DRC overlay setters
    view.setClipPlane(1, 0.45f, true);
    QCOMPARE(view.clipAxis(), 1);
    QVERIFY(std::abs(view.clipPosition() - 0.45f) < 1e-4f);
    QCOMPARE(view.m_clipInvert, true);
    QList<DRCViolation> drc;
    drc.append(DRCViolation(DRCViolation::ClearanceViolation, DRCViolation::Error, "Clearance", QPointF(10, 10)));
    view.setDrcViolations(drc);
    view.setShowDrcMarkers(true);
    QCOMPARE(view.m_showDrcMarkers, true);
}


void TestPCBSystem::testAutoRouterDeduplicationConnectivityAndMST() {
    QGraphicsScene scene;

    // Create two ComponentItems with child PadItems to verify no double-counting
    auto* c1 = new ComponentItem();
    c1->setPos(5.0, 5.0);
    auto* p1 = new PadItem(QPointF(0.0, 0.0), 1.0, c1);
    p1->setDrillSize(0.0);
    p1->setLayer(PCBLayerManager::TopCopper);
    p1->setNetName("NET_BUS");
    auto* p2 = new PadItem(QPointF(5.0, 0.0), 1.0, c1);
    p2->setDrillSize(0.0);
    p2->setLayer(PCBLayerManager::TopCopper);
    p2->setNetName("NET_BUS");
    scene.addItem(c1);

    auto* c2 = new ComponentItem();
    c2->setPos(15.0, 12.0);
    auto* p3 = new PadItem(QPointF(0.0, 0.0), 1.0, c2);
    p3->setDrillSize(0.0);
    p3->setLayer(PCBLayerManager::TopCopper);
    p3->setNetName("NET_BUS");
    auto* p4 = new PadItem(QPointF(5.0, 0.0), 1.0, c2);
    p4->setDrillSize(0.0);
    p4->setLayer(PCBLayerManager::TopCopper);
    p4->setNetName("NET_BUS");
    scene.addItem(c2);

    // Pre-route two disconnected islands: {p1, p2} and {p3, p4}
    auto* pre1 = new TraceItem(p1->scenePos(), p2->scenePos());
    pre1->setLayer(PCBLayerManager::TopCopper);
    pre1->setWidth(0.25);
    pre1->setNetName("NET_BUS");
    scene.addItem(pre1);

    auto* pre2 = new TraceItem(p3->scenePos(), p4->scenePos());
    pre2->setLayer(PCBLayerManager::TopCopper);
    pre2->setWidth(0.25);
    pre2->setNetName("NET_BUS");
    scene.addItem(pre2);

    PCBAutoRouter router(&scene);
    PCBAutoRouter::RouterConfig cfg;
    cfg.gridSpacing = 0.5;
    cfg.clearance = 0.2;
    cfg.reportProgress = false;

    // 1. Pad deduplication: 4 pads total, NOT 8
    const auto grouped = router.groupPadsByNet();
    QCOMPARE(grouped.values("NET_BUS").size(), 4);

    // 2. Real DSU connectivity: islands connected internally, NOT across islands
    QVERIFY(router.arePadsConnected(p1->scenePos(), p2->scenePos(), "NET_BUS"));
    QVERIFY(router.arePadsConnected(p3->scenePos(), p4->scenePos(), "NET_BUS"));
    QVERIFY(!router.arePadsConnected(p2->scenePos(), p3->scenePos(), "NET_BUS"));

    // 3. Route: should discover exactly 1 MST bridge connection and preserve pre-existing traces
    const auto stats = router.routeAll(cfg);
    QCOMPARE(stats.totalConnections, 1);
    QCOMPARE(stats.routedConnections, 1);
    QCOMPARE(stats.failedConnections, 0);
    QVERIFY(stats.failedNets.isEmpty());
    QVERIFY(pre1->scene() == &scene);
    QVERIFY(pre2->scene() == &scene);
    QVERIFY(router.arePadsConnected(p1->scenePos(), p4->scenePos(), "NET_BUS"));
}

void TestPCBSystem::testAutoRouterClearanceEdgeCutsMaxViasAndDRC() {
    QGraphicsScene scene;

    // Closed Edge.Cuts board outline: 30mm x 20mm
    auto addEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        scene.addItem(e);
    };
    addEdge(QPointF(0, 0), QPointF(30, 0));
    addEdge(QPointF(30, 0), QPointF(30, 20));
    addEdge(QPointF(30, 20), QPointF(0, 20));
    addEdge(QPointF(0, 20), QPointF(0, 0));

    auto addSmdPad = [&](QPointF pos, const QString& net, int layer = PCBLayerManager::TopCopper) {
        auto* p = new PadItem(pos, 1.2);
        p->setDrillSize(0.0);
        p->setLayer(layer);
        p->setNetName(net);
        scene.addItem(p);
        return p;
    };

    // Crossing nets + parallel net + un-netted NPTH obstacle in the center
    addSmdPad(QPointF(4.0, 5.0), "NET_A");
    addSmdPad(QPointF(26.0, 15.0), "NET_A");

    addSmdPad(QPointF(4.0, 15.0), "NET_B");
    addSmdPad(QPointF(26.0, 5.0), "NET_B");

    addSmdPad(QPointF(8.0, 3.0), "NET_C");
    addSmdPad(QPointF(22.0, 3.0), "NET_C");

    // Anonymous un-netted NPTH mounting hole right in the middle
    auto* npth = new PadItem(QPointF(15.0, 10.0), 2.0);
    npth->setDrillSize(1.5);
    npth->setLayer(PCBLayerManager::TopCopper);
    npth->setNetName("");
    scene.addItem(npth);

    PCBAutoRouter router(&scene);
    PCBAutoRouter::RouterConfig cfg;
    cfg.gridSpacing = 0.25;
    cfg.clearance = 0.25;
    cfg.viaClearance = 0.30;
    cfg.maxViasPerNet = 2;
    cfg.maxRipUpRounds = 2;
    cfg.reportProgress = false;

    const auto stats = router.routeAll(cfg);
    QCOMPARE(stats.totalConnections, 3);
    QCOMPARE(stats.routedConnections, 3);
    QCOMPARE(stats.failedConnections, 0);
    QVERIFY(stats.failedNets.isEmpty());

    // Verify all routed traces stay strictly inside Edge.Cuts [0, 30] x [0, 20]
    QMap<QString, int> viasPerNet;
    for (auto* item : scene.items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue;
            const QPointF s = trace->mapToScene(trace->startPoint());
            const QPointF e = trace->mapToScene(trace->endPoint());
            QVERIFY2(s.x() >= 0.0 && s.x() <= 30.0 && s.y() >= 0.0 && s.y() <= 20.0,
                     "Trace start went outside Edge.Cuts");
            QVERIFY2(e.x() >= 0.0 && e.x() <= 30.0 && e.y() >= 0.0 && e.y() <= 20.0,
                     "Trace end went outside Edge.Cuts");
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            viasPerNet[via->netName()]++;
        }
    }
    for (auto it = viasPerNet.cbegin(); it != viasPerNet.cend(); ++it) {
        QVERIFY2(it.value() <= cfg.maxViasPerNet, "Exceeded maxViasPerNet limit");
    }

    // Verify with PCBDRC: 0 clearance, 0 short-circuit, 0 board-edge, 0 unconnected-net errors
    PCBDRC drc;
    drc.rules().setMinClearance(0.20);
    drc.rules().setCopperToEdge(0.25);
    drc.runQuickCheck(&scene);
    int severeErrors = 0;
    for (const auto& v : drc.violations()) {
        if (v.type() == DRCViolation::ClearanceViolation ||
            v.type() == DRCViolation::ShortCircuit ||
            v.type() == DRCViolation::BoardEdgeClearance ||
            v.type() == DRCViolation::UnconnectedNet) {
            severeErrors++;
            qWarning() << "AutoRouter DRC violation:" << v.message() << v.location();
        }
    }
    QCOMPARE(severeErrors, 0);
}


void TestPCBSystem::testAutoRouterDialogUndoAndDRCResults() {
    QGraphicsScene scene;
    QUndoStack undoStack;

    // Closed Edge.Cuts outline (must survive --ripup)
    auto addEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        scene.addItem(e);
    };
    addEdge(QPointF(0, 0), QPointF(25, 0));
    addEdge(QPointF(25, 0), QPointF(25, 15));
    addEdge(QPointF(25, 15), QPointF(0, 15));
    addEdge(QPointF(0, 15), QPointF(0, 0));

    auto* p1 = new PadItem(QPointF(4.0, 7.5), 1.2);
    p1->setDrillSize(0.0);
    p1->setLayer(PCBLayerManager::TopCopper);
    p1->setNetName("SIG1");
    scene.addItem(p1);

    auto* p2 = new PadItem(QPointF(20.0, 7.5), 1.2);
    p2->setDrillSize(0.0);
    p2->setLayer(PCBLayerManager::TopCopper);
    p2->setNetName("SIG1");
    scene.addItem(p2);

    // Pre-existing copper trace to be ripped up under --ripup and restored on Undo
    auto* preTrace = new TraceItem(QPointF(4.0, 4.0), QPointF(10.0, 4.0));
    preTrace->setLayer(PCBLayerManager::TopCopper);
    preTrace->setWidth(0.25);
    preTrace->setNetName("OLD_NET");
    scene.addItem(preTrace);

    AutoRouterDialog dlg(&scene, nullptr, &undoStack);

    // Verify Fast / Balanced / Thorough presets and manual Custom transition
    QVERIFY(dlg.m_routingPresetCombo != nullptr);
    QVERIFY(dlg.m_heuristicWeightSpin != nullptr);
    QVERIFY(dlg.m_maxRipUpCountSpin != nullptr);
    QCOMPARE(dlg.m_routingPresetCombo->currentIndex(), 1); // Balanced default
    {
        const auto cfgBal = dlg.collectConfig();
        QVERIFY(std::abs(cfgBal.heuristicWeight - 1.25) < 1e-4);
        QCOMPARE(cfgBal.maxIterations, 30000);
        QCOMPARE(cfgBal.maxRipUpRounds, 2);
        QCOMPARE(cfgBal.maxRipUpCount, 250);
    }
    dlg.m_routingPresetCombo->setCurrentIndex(0); // Fast
    {
        const auto cfgFast = dlg.collectConfig();
        QVERIFY(std::abs(cfgFast.heuristicWeight - 1.60) < 1e-4);
        QCOMPARE(cfgFast.maxIterations, 15000);
        QCOMPARE(cfgFast.maxRipUpRounds, 1);
        QCOMPARE(cfgFast.maxRipUpCount, 150);
    }
    dlg.m_routingPresetCombo->setCurrentIndex(2); // Thorough
    {
        const auto cfgThor = dlg.collectConfig();
        QVERIFY(std::abs(cfgThor.heuristicWeight - 1.60) < 1e-4);
        QCOMPARE(cfgThor.maxIterations, 50000);
        QCOMPARE(cfgThor.maxRipUpRounds, 3);
        QCOMPARE(cfgThor.maxRipUpCount, 400);
    }
    dlg.m_heuristicWeightSpin->setValue(1.40);
    QCOMPARE(dlg.m_routingPresetCombo->currentIndex(), 3); // Custom
    QVERIFY(std::abs(dlg.collectConfig().heuristicWeight - 1.40) < 1e-4);

    dlg.m_ripUpCheck->setChecked(true);
    dlg.m_gridSpacingSpin->setValue(0.5);
    dlg.m_clearanceSpin->setValue(0.2);

    dlg.onStartRouting();

    // 1. Edge.Cuts must be preserved (4 segments)
    int edgeCount = 0;
    int copperTraceCount = 0;
    for (auto* item : scene.items()) {
        if (auto* t = dynamic_cast<TraceItem*>(item)) {
            if (t->layer() == PCBLayerManager::EdgeCuts) edgeCount++;
            else copperTraceCount++;
        }
    }
    QCOMPARE(edgeCount, 4);
    QVERIFY(copperTraceCount >= 1);
    QVERIFY(preTrace->scene() == nullptr); // Ripped up

    // 2. Single QUndoStack macro wraps rip-up + routing; Undo restores preTrace cleanly
    QCOMPARE(undoStack.count(), 1);
    undoStack.undo();
    QVERIFY(preTrace->scene() == &scene);
    int afterUndoCopper = 0;
    for (auto* item : scene.items()) {
        if (auto* t = dynamic_cast<TraceItem*>(item)) {
            if (t->layer() != PCBLayerManager::EdgeCuts) afterUndoCopper++;
        }
    }
    QCOMPARE(afterUndoCopper, 1);

    // 3. Redo reapplies rip-up + autorouted traces
    undoStack.redo();
    QVERIFY(preTrace->scene() == nullptr);

    // 4. Real DRC result line is populated in Results tab
    const QString resultText = dlg.m_resultsEdit->toPlainText();
    QVERIFY2(resultText.contains("DRC Check"), "Results tab missing real DRC Check row");
    QVERIFY2(resultText.contains("0 errors"), qPrintable("Expected 0 DRC errors in Results tab, got: " + resultText));
}


void TestPCBSystem::testAutoRouterThinToBoldAndComplexEdges() {
    QGraphicsScene scene;

    // Configure NetClasses: bold 1.2mm power net vs thin 0.20mm signal nets
    auto& ncm = NetClassManager::instance();
    const QJsonObject savedNcm = ncm.toJson();
    ncm.clear();
    ncm.addClass(NetClass("PowerBold", 1.20, 0.25, 0.90, 0.45));
    ncm.addClass(NetClass("SignalThin", 0.20, 0.20, 0.60, 0.30));
    ncm.assignNetToClass("PWR_BOLD", "PowerBold");
    ncm.assignNetToClass("SIG_THIN_1", "SignalThin");
    ncm.assignNetToClass("SIG_THIN_2", "SignalThin");
    ncm.assignNetToClass("SIG_NEAR_BOLD", "SignalThin");

    // Complex Edge.Cuts outline (40x26 mm):
    // - L-notch in top-right: (28,0) -> (28,8) -> (40,8)
    // - Rounded bottom-left corner (PCBShapeItem::Arc, r=4mm centered at (4,22))
    auto addEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        scene.addItem(e);
    };
    addEdge(QPointF(0, 0), QPointF(28, 0));
    addEdge(QPointF(28, 0), QPointF(28, 8));
    addEdge(QPointF(28, 8), QPointF(40, 8));
    addEdge(QPointF(40, 8), QPointF(40, 26));
    addEdge(QPointF(40, 26), QPointF(4, 26));
    addEdge(QPointF(0, 22), QPointF(0, 0));

    auto* cornerArc = new PCBShapeItem(PCBShapeItem::ShapeKind::Arc, QSizeF(8.0, 8.0));
    cornerArc->setPos(QPointF(4.0, 22.0));
    cornerArc->setStartAngleDeg(180.0);
    cornerArc->setSpanAngleDeg(90.0);
    cornerArc->setStrokeWidth(0.15);
    cornerArc->setLayer(PCBLayerManager::EdgeCuts);
    scene.addItem(cornerArc);

    // Internal circular cutout (diameter 6mm centered at (20, 14))
    auto* cutout = new PCBShapeItem(PCBShapeItem::ShapeKind::Circle, QSizeF(6.0, 6.0));
    cutout->setPos(QPointF(20.0, 14.0));
    cutout->setStrokeWidth(0.15);
    cutout->setLayer(PCBLayerManager::EdgeCuts);
    scene.addItem(cutout);

    // Open internal milled slot (8mm horizontal line from (10,7) to (18,7))
    auto* slot = new PCBShapeItem(PCBShapeItem::ShapeKind::Line, QSizeF(8.0, 0.2));
    slot->setPos(QPointF(14.0, 7.0));
    slot->setStrokeWidth(0.15);
    slot->setLayer(PCBLayerManager::EdgeCuts);
    scene.addItem(slot);

    auto addSmdPad = [&](QPointF pos, double size, const QString& net) {
        auto* p = new PadItem(pos, size);
        p->setDrillSize(0.0);
        p->setLayer(PCBLayerManager::TopCopper);
        p->setNetName(net);
        scene.addItem(p);
        return p;
    };

    // Bold 1.2mm power net from large 2.0mm pad to fine-pitch 0.50mm pad
    // flanked at 1.05mm pitch by thin signal pads (requires pad-entry neck-down!)
    addSmdPad(QPointF(4.0, 4.0), 2.0, "PWR_BOLD");
    addSmdPad(QPointF(34.0, 15.00), 0.50, "PWR_BOLD");

    addSmdPad(QPointF(6.0, 13.0), 1.0, "SIG_THIN_1");
    addSmdPad(QPointF(34.0, 13.95), 0.50, "SIG_THIN_1");

    // SIG_THIN_2 starts above the milled slot (14, 3.5) and ends below/right (34, 16.05)
    addSmdPad(QPointF(14.0, 3.5), 1.0, "SIG_THIN_2");
    addSmdPad(QPointF(34.0, 16.05), 0.50, "SIG_THIN_2");

    // Pre-existing manually widened bold trace (1.4mm) + thin net routed nearby
    auto* preBold = new TraceItem(QPointF(8.0, 21.0), QPointF(18.0, 21.0));
    preBold->setLayer(PCBLayerManager::TopCopper);
    preBold->setWidth(1.40);
    preBold->setNetName("PWR_MANUAL");
    scene.addItem(preBold);

    addSmdPad(QPointF(6.0, 19.0), 0.8, "SIG_NEAR_BOLD");
    addSmdPad(QPointF(24.0, 22.0), 0.8, "SIG_NEAR_BOLD");

    PCBAutoRouter router(&scene);
    PCBAutoRouter::RouterConfig cfg;
    cfg.gridSpacing = 0.25;
    cfg.clearance = 0.20;
    cfg.edgeClearance = 0.35;
    cfg.enablePadNeckDown = true;
    cfg.minNeckDownWidth = 0.20;
    cfg.maxRipUpRounds = 4;

    const auto stats = router.routeAll(cfg);

    // Restore NetClassManager before assertions so later tests aren't affected
    ncm.fromJson(savedNcm);

    QCOMPARE(stats.totalConnections, 4);
    QCOMPARE(stats.routedConnections, 4);
    QCOMPARE(stats.failedConnections, 0);

    // Verify PWR_BOLD has both necked-down (< 0.70mm) and full-bold (>= 1.15mm) segments,
    // and no trace enters the L-notch, circular cutout, or crosses the open milled slot.
    bool sawBoldFull = false;
    bool sawBoldNeck = false;
    auto segCrossesSlot = [](const QPointF& a, const QPointF& b) -> bool {
        // Horizontal slot from (10, 7) to (18, 7)
        const double y0 = 7.0;
        if ((a.y() - y0) * (b.y() - y0) > 0.0) return false;
        if (std::abs(b.y() - a.y()) < 1e-6) {
            return std::abs(a.y() - y0) < 0.2 &&
                   std::max(a.x(), b.x()) >= 10.0 && std::min(a.x(), b.x()) <= 18.0;
        }
        const double t = (y0 - a.y()) / (b.y() - a.y());
        if (t < 0.0 || t > 1.0) return false;
        const double xHit = a.x() + t * (b.x() - a.x());
        return xHit >= 9.95 && xHit <= 18.05;
    };

    for (auto* item : scene.items()) {
        auto* tr = dynamic_cast<TraceItem*>(item);
        if (!tr || tr->layer() == PCBLayerManager::EdgeCuts) continue;
        const QPointF s = tr->mapToScene(tr->startPoint());
        const QPointF e = tr->mapToScene(tr->endPoint());
        const QPointF mid = 0.5 * (s + e);

        if (tr->netName() == "PWR_BOLD") {
            if (tr->width() >= 1.15) sawBoldFull = true;
            if (tr->width() <= 0.65) sawBoldNeck = true;
        }

        // Must not enter L-notch (x > 28 && y < 8)
        QVERIFY2(!(mid.x() > 28.0 && mid.y() < 8.0), "Trace entered L-notch cutout");
        // Must not enter internal circular cutout centered at (20, 14), r=3mm
        QVERIFY2(QLineF(mid, QPointF(20.0, 14.0)).length() > 3.0,
                 "Trace entered internal circular cutout");
        // Must not cross open milled slot (10,7)-(18,7)
        QVERIFY2(!segCrossesSlot(s, e), "Trace sliced across open internal milled slot");
    }

    QVERIFY2(sawBoldFull, "Expected full-width (>=1.15mm) bold trace segment on PWR_BOLD");
    QVERIFY2(sawBoldNeck, "Expected automatic pad-entry neck-down (<=0.65mm) on PWR_BOLD");

    // Verify with PCBDRC: 0 clearance, 0 short-circuit, 0 board-edge, 0 unconnected-net errors
    PCBDRC drc;
    drc.rules().setMinClearance(0.20);
    drc.rules().setCopperToEdge(0.30);
    drc.runQuickCheck(&scene);
    int severeErrors = 0;
    for (const auto& v : drc.violations()) {
        if (v.type() == DRCViolation::ClearanceViolation ||
            v.type() == DRCViolation::ShortCircuit ||
            v.type() == DRCViolation::BoardEdgeClearance ||
            v.type() == DRCViolation::UnconnectedNet) {
            severeErrors++;
            qWarning() << "Wave Q DRC violation:" << v.message() << v.location();
        }
    }
    QCOMPARE(severeErrors, 0);
}


void TestPCBSystem::testAutoRouter8LayerStackupAndBlindBuriedVias() {
    auto& lm = PCBLayerManager::instance();
    const int savedLayerCount = lm.copperLayerCount();
    // Start from 2 layers to prove targetLayerCount=8 auto-expands stackup
    lm.setCopperLayerCount(2);

    QGraphicsScene scene;
    auto addEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        scene.addItem(e);
    };
    addEdge(QPointF(0, 0), QPointF(34, 0));
    addEdge(QPointF(34, 0), QPointF(34, 26));
    addEdge(QPointF(34, 26), QPointF(0, 26));
    addEdge(QPointF(0, 26), QPointF(0, 0));

    auto addSmdPad = [&](QPointF pos, double size, const QString& net, int layer = PCBLayerManager::TopCopper) {
        auto* p = new PadItem(pos, size);
        p->setDrillSize(0.0);
        p->setLayer(layer);
        p->setNetName(net);
        scene.addItem(p);
    };

    // 8-net horizontal crossing bus (left -> right) + 6-net vertical crossing bus (top -> bottom)
    // Plus a top-layer copper keepout strip down the center so inner layers In1..In6 are actively used.
    auto* keepout = new TraceItem(QPointF(17.0, 2.0), QPointF(17.0, 24.0));
    keepout->setLayer(PCBLayerManager::TopCopper);
    keepout->setWidth(1.2);
    keepout->setNetName("SHIELD_TOP");
    scene.addItem(keepout);

    for (int i = 0; i < 8; ++i) {
        const double y = 4.0 + i * 2.5;
        const QString net = QString("H_BUS_%1").arg(i);
        addSmdPad(QPointF(4.0, y), 0.8, net, PCBLayerManager::TopCopper);
        addSmdPad(QPointF(30.0, y), 0.8, net, PCBLayerManager::TopCopper);
    }
    for (int i = 0; i < 6; ++i) {
        const double x = 8.0 + i * 3.6;
        const QString net = QString("V_BUS_%1").arg(i);
        addSmdPad(QPointF(x, 3.0), 0.8, net, PCBLayerManager::TopCopper);
        addSmdPad(QPointF(x, 23.0), 0.8, net, PCBLayerManager::TopCopper);
    }

    PCBAutoRouter router(&scene);
    PCBAutoRouter::RouterConfig cfg;
    cfg.targetLayerCount = 8;
    cfg.allowBlindBuriedVias = false;
    cfg.gridSpacing = 0.25;
    cfg.clearance = 0.20;
    cfg.viaClearance = 0.25;
    cfg.edgeClearance = 0.30;
    cfg.maxRipUpRounds = 3;
    cfg.maxViasPerNet = 4;
    cfg.reportProgress = false;

    const auto stats = router.routeAll(cfg);

    QCOMPARE(stats.activeLayerCount, 8);
    QCOMPARE(lm.copperLayerCount(), 8);
    QCOMPARE(stats.totalConnections, 14);
    QCOMPARE(stats.routedConnections, 14);
    QCOMPARE(stats.failedConnections, 0);

    // Verify inner layers (101..106) are genuinely utilized
    int innerLayerTraces = 0;
    int distinctLayersUsed = 0;
    for (auto it = stats.tracesPerLayer.cbegin(); it != stats.tracesPerLayer.cend(); ++it) {
        if (it.value() > 0) {
            distinctLayersUsed++;
            if (it.key() >= 101 && it.key() <= 106) {
                innerLayerTraces += it.value();
            }
        }
    }
    QVERIFY2(innerLayerTraces > 0, "Expected traces routed on inner copper layers In1.Cu..In6.Cu");
    QVERIFY2(distinctLayersUsed >= 4, qPrintable(QString("Expected >=4 copper layers utilized, got %1").arg(distinctLayersUsed)));

    // Verify all vias are standard through-hole (TopCopper..BottomCopper) when allowBlindBuriedVias=false
    for (auto* item : scene.items()) {
        if (auto* via = dynamic_cast<ViaItem*>(item)) {
            QCOMPARE(via->startLayer(), PCBLayerManager::TopCopper);
            QCOMPARE(via->endLayer(), PCBLayerManager::BottomCopper);
        }
    }

    // Verify with PCBDRC across all 8 copper layers: 0 severe errors
    PCBDRC drc;
    drc.rules().setMinClearance(0.20);
    drc.rules().setCopperToEdge(0.25);
    drc.runQuickCheck(&scene);
    int severeErrors = 0;
    for (const auto& v : drc.violations()) {
        if (v.type() == DRCViolation::ClearanceViolation ||
            v.type() == DRCViolation::ShortCircuit ||
            v.type() == DRCViolation::BoardEdgeClearance ||
            v.type() == DRCViolation::UnconnectedNet) {
            severeErrors++;
            qWarning() << "8-Layer DRC violation:" << v.message() << v.location();
        }
    }
    QCOMPARE(severeErrors, 0);

    // Part 2: Verify AutoRouterDialog 8-layer stackup preset & HDI blind/buried via option
    QGraphicsScene dlgScene;
    auto addDlgEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setLayer(PCBLayerManager::EdgeCuts);
        e->setWidth(0.15);
        dlgScene.addItem(e);
    };
    addDlgEdge(QPointF(0, 0), QPointF(24, 0));
    addDlgEdge(QPointF(24, 0), QPointF(24, 16));
    addDlgEdge(QPointF(24, 16), QPointF(0, 16));
    addDlgEdge(QPointF(0, 16), QPointF(0, 0));

    auto* dp1 = new PadItem(QPointF(4, 8), 0.9);
    dp1->setDrillSize(0.0);
    dp1->setLayer(PCBLayerManager::TopCopper);
    dp1->setNetName("HDI_NET");
    dlgScene.addItem(dp1);

    auto* dp2 = new PadItem(QPointF(20, 8), 0.9);
    dp2->setDrillSize(0.0);
    dp2->setLayer(PCBLayerManager::BottomCopper);
    dp2->setNetName("HDI_NET");
    dlgScene.addItem(dp2);

    lm.setCopperLayerCount(2);
    QUndoStack undoStack;
    AutoRouterDialog dlg(&dlgScene, nullptr, &undoStack);
    const int idx8 = dlg.m_layerCountCombo->findData(8);
    QVERIFY(idx8 >= 0);
    dlg.m_layerCountCombo->setCurrentIndex(idx8);
    QCOMPARE(dlg.m_layerChecks.size(), 8);
    dlg.m_blindBuriedViasCheck->setChecked(true);
    dlg.m_gridSpacingSpin->setValue(0.5);
    dlg.onStartRouting();

    const QString res = dlg.m_resultsEdit->toPlainText();
    QVERIFY2(res.contains("Active Layers (8)"), qPrintable("Expected Active Layers (8) in Results, got: " + res));
    QVERIFY2(res.contains("0 errors"), qPrintable("Expected 0 DRC errors in 8-layer HDI Results, got: " + res));

    // Restore original stackup count
    lm.setCopperLayerCount(savedLayerCount);
}


void TestPCBSystem::testAutoRouterFinePitchEscapeAndNonCopperPads() {
    // 1. Verify KiCad importer skips non-copper paste/mask apertures & np_thru_hole mechanical holes
    {
        QTemporaryFile kFile;
        QVERIFY(kFile.open());
        const QByteArray kicadPcb = R"KICAD(
(kicad_pcb (version 20240108) (generator pcbnew)
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG_A")
  (footprint "Test:QFN_With_Paste" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1" (at 0 0) (layer "F.SilkS"))
    (pad "1" smd roundrect (at -1.8 0) (size 0.5 0.25) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "SIG_A"))
    (pad "EP" smd rect (at 0 0) (size 2.0 2.0) (layers "F.Cu" "F.Mask") (net 1 "GND"))
    (pad "" smd custom (at -0.4 -0.4) (size 0.6 0.6) (layers "F.Paste"))
    (pad "" smd custom (at 0.4 0.4) (size 0.6 0.6) (layers "F.Paste"))
    (pad "" np_thru_hole circle (at 3.0 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu" "*.Mask"))
  )
)
)KICAD";
        kFile.write(kicadPcb);
        kFile.flush();

        QGraphicsScene impScene;
        const auto imp = KiCadPCBImporter::importKiCadPCB(kFile.fileName(), &impScene);
        QVERIFY(imp.success);

        int padCount = 0;
        for (auto* it : impScene.items()) {
            if (dynamic_cast<PadItem*>(it)) padCount++;
        }
        // Only the 2 real copper pads ("1" and "EP") should be imported; 2 paste-only + 1 np_thru_hole skipped
        QCOMPARE(padCount, 2);

        PCBDRC drc;
        drc.rules().setMinClearance(0.12);
        drc.runQuickCheck(&impScene);
        int shorts = 0;
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error && v.type() == DRCViolation::ShortCircuit) shorts++;
        }
        QCOMPARE(shorts, 0);
    }

    // 2. Verify fine-pitch 0.45mm IC row escapes cleanly without snap-stub shorts on 0.25mm grid
    {
        QGraphicsScene scene;
        auto addEdge = [&](QPointF a, QPointF b) {
            auto* tr = new TraceItem(a, b, 0.1); tr->setLayer(PCBLayerManager::EdgeCuts);
            scene.addItem(tr);
        };
        addEdge({0, 0}, {24, 0});
        addEdge({24, 0}, {24, 18});
        addEdge({24, 18}, {0, 18});
        addEdge({0, 18}, {0, 0});

        auto addSmdPad = [&](QPointF pos, QSizeF sz, const QString& net, int layer) {
            auto* pm = new Flux::Model::PadModel();
            pm->setPos(pos);
            pm->setSize(sz);
            pm->setShape("Rect");
            auto* pad = new PadItem(pm);
            pad->setOwned(true);
            pad->setLayer(layer);
            pad->setNetName(net);
            scene.addItem(pad);
            return pad;
        };

        // 5-pin fine-pitch row at 0.45mm pitch (0.20mm pad width, 0.25mm gap)
        for (int i = 0; i < 5; ++i) {
            const QString net = QString("FP_%1").arg(i);
            addSmdPad(QPointF(6.0 + i * 0.45, 9.0), QSizeF(0.20, 0.65), net, PCBLayerManager::TopCopper);
            addSmdPad(QPointF(14.0 + i * 1.5, 4.0 + i * 2.5), QSizeF(0.60, 0.60), net, PCBLayerManager::TopCopper);
        }

        PCBAutoRouter router(&scene);
        PCBAutoRouter::RouterConfig cfg;
        cfg.targetLayerCount = 4;
        cfg.allowBlindBuriedVias = true;
        cfg.gridSpacing = 0.25;
        cfg.clearance = 0.12;
        cfg.viaClearance = 0.15;
        cfg.edgeClearance = 0.25;
        cfg.viaRadius = 0.20;
        cfg.viaToViaSpacing = 0.45;
        cfg.viaDrillKeepoutRadius = 0.15;
        cfg.enablePadNeckDown = true;
        cfg.minNeckDownWidth = 0.12;
        cfg.allowDiagonals = true;
        cfg.maxRipUpRounds = 2;
        cfg.maxIterations = 8000;
        cfg.reportProgress = false;

        const auto stats = router.routeAll(cfg);
        QVERIFY2(stats.routedConnections >= 4, qPrintable(QString("Expected >=4/5 fine-pitch nets routed, got %1").arg(stats.routedConnections)));

        PCBDRC drc;
        drc.rules().setMinClearance(0.12);
        drc.rules().setCopperToEdge(0.25);
        drc.runQuickCheck(&scene);
        int shorts = 0;
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error && v.type() == DRCViolation::ShortCircuit) shorts++;
        }
        QCOMPARE(shorts, 0);
    }
}

void TestPCBSystem::testAutoRouterPathFinderAndVippo() {
    // Part 1: Trapped center SMD pad in a dense 3x3 ring escapes cleanly via HDI VIPPO microvia
    {
        QGraphicsScene scene;
        PCBLayerManager::instance().setCopperLayerCount(4);

        // 20x20 mm board outline
        auto addEdge = [&](QPointF a, QPointF b) {
            auto* e = new TraceItem(a, b, 0.15);
            e->setLayer(PCBLayerManager::EdgeCuts);
            scene.addItem(e);
        };
        addEdge({0, 0}, {20, 0});
        addEdge({20, 0}, {20, 20});
        addEdge({20, 20}, {0, 20});
        addEdge({0, 20}, {0, 0});

        // 3x3 fine-pitch BGA-like SMD pad ring centered at (6.0, 6.0), pitch 0.75 mm, pad 0.40x0.40 mm
        // Outer 8 pads belong to GND_RING; center pad at (6.0, 6.0) belongs to TRAPPED_SIG
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                auto* p = new PadItem(QPointF(6.0 + dx * 0.75, 6.0 + dy * 0.75), 0.40);
                p->setDrillSize(0.0);
                p->setLayer(PCBLayerManager::TopCopper);
                p->setNetName((dx == 0 && dy == 0) ? "TRAPPED_SIG" : "GND_RING");
                scene.addItem(p);
            }
        }
        // Destination pad for TRAPPED_SIG on F.Cu at (14.0, 6.0)
        auto* dst = new PadItem(QPointF(14.0, 6.0), 0.60);
        dst->setDrillSize(0.0);
        dst->setLayer(PCBLayerManager::TopCopper);
        dst->setNetName("TRAPPED_SIG");
        scene.addItem(dst);

        PCBAutoRouter router(&scene);
        PCBAutoRouter::RouterConfig cfg;
        cfg.targetLayerCount = 4;
        cfg.allowViaInPad = true;
        cfg.viaRadius = 0.13;
        cfg.viaToViaSpacing = 0.35;
        cfg.gridSpacing = 0.25;
        cfg.clearance = 0.12;
        cfg.viaClearance = 0.12;
        cfg.edgeClearance = 0.25;
        cfg.enablePadNeckDown = true;
        cfg.minNeckDownWidth = 0.12;
        cfg.allowDiagonals = true;
        cfg.maxIterations = 12000;
        cfg.reportProgress = false;

        const bool ok = router.routeNet("TRAPPED_SIG", cfg);
        QVERIFY2(ok, "VIPPO should escape trapped center SMD pad onto inner layer");

        // Verify created microvia honors configured viaRadius (diameter <= 0.26 mm)
        int microviaCount = 0;
        for (auto* item : scene.items()) {
            if (auto* via = dynamic_cast<ViaItem*>(item)) {
                QVERIFY2(via->diameter() <= 0.27, qPrintable(QString("Expected microvia <= 0.26mm, got %1").arg(via->diameter())));
                microviaCount++;
            }
        }
        QVERIFY2(microviaCount >= 1, "Expected at least one HDI microvia for VIPPO escape");

        PCBDRC drc;
        drc.rules().setMinClearance(0.12);
        drc.rules().setCopperToEdge(0.25);
        drc.runQuickCheck(&scene);
        int shorts = 0;
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error && v.type() == DRCViolation::ShortCircuit) shorts++;
        }
        QCOMPARE(shorts, 0);
    }

    // Part 2: PathFinder negotiated congestion + strict final legalization guarantees 0 DRC shorts
    {
        QGraphicsScene scene;
        PCBLayerManager::instance().setCopperLayerCount(2);

        auto addEdge = [&](QPointF a, QPointF b) {
            auto* e = new TraceItem(a, b, 0.15);
            e->setLayer(PCBLayerManager::EdgeCuts);
            scene.addItem(e);
        };
        addEdge({0, 0}, {30, 0});
        addEdge({30, 0}, {30, 14});
        addEdge({30, 14}, {0, 14});
        addEdge({0, 14}, {0, 0});

        // 4 crossing nets in a narrow corridor
        for (int i = 0; i < 4; ++i) {
            const QString net = QString("PF_NET_%1").arg(i);
            auto* p1 = new PadItem(QPointF(3.0, 3.0 + i * 2.5), 0.8);
            p1->setDrillSize(0.0);
            p1->setLayer(PCBLayerManager::TopCopper);
            p1->setNetName(net);
            scene.addItem(p1);

            auto* p2 = new PadItem(QPointF(27.0, 3.0 + (3 - i) * 2.5), 0.8);
            p2->setDrillSize(0.0);
            p2->setLayer(PCBLayerManager::TopCopper);
            p2->setNetName(net);
            scene.addItem(p2);
        }

        PCBAutoRouter router(&scene);
        PCBAutoRouter::RouterConfig cfg;
        cfg.targetLayerCount = 2;
        cfg.gridSpacing = 0.5;
        cfg.clearance = 0.20;
        cfg.viaClearance = 0.20;
        cfg.edgeClearance = 0.30;
        cfg.enableNegotiatedCongestion = true;
        cfg.maxNegotiationRounds = 3;
        cfg.maxRipUpRounds = 2;
        cfg.heuristicWeight = 1.25;
        cfg.maxIterations = 10000;
        cfg.reportProgress = false;

        const auto stats = router.routeAll(cfg);
        QCOMPARE(stats.routedConnections, 4);
        QCOMPARE(stats.failedConnections, 0);

        PCBDRC drc;
        drc.rules().setMinClearance(0.20);
        drc.rules().setCopperToEdge(0.30);
        drc.runQuickCheck(&scene);
        int shorts = 0, clErrors = 0;
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error) {
                if (v.type() == DRCViolation::ShortCircuit) shorts++;
                if (v.type() == DRCViolation::ClearanceViolation) clErrors++;
            }
        }
        QCOMPARE(shorts, 0);
        QCOMPARE(clErrors, 0);
    }

    // Part 3: AutoRouterDialog exposes VIPPO & PathFinder checkboxes cleanly
    {
        QGraphicsScene scene;
        AutoRouterDialog dlg(&scene);
        QVERIFY(dlg.m_viaInPadCheck != nullptr);
        QVERIFY(dlg.m_negotiatedCongestionCheck != nullptr);
        QVERIFY(!dlg.m_viaInPadCheck->isChecked());
        QVERIFY(!dlg.m_negotiatedCongestionCheck->isChecked());

        dlg.m_viaInPadCheck->setChecked(true);
        QVERIFY(dlg.m_blindBuriedViasCheck->isChecked());
        dlg.m_negotiatedCongestionCheck->setChecked(true);

        const auto cfg = dlg.collectConfig();
        QVERIFY(cfg.allowViaInPad);
        QVERIFY(cfg.allowBlindBuriedVias);
        QVERIFY(qAbs(cfg.viaRadius - 0.13) < 1e-4);
        QVERIFY(cfg.enableNegotiatedCongestion);
    }
}

void TestPCBSystem::testBoardAreaThemeColorsOpacityAndDimming() {
    auto& layerMgr = PCBLayerManager::instance();
    const PCBTheme::ThemeType origThemeType = ThemeManager::theme() ? ThemeManager::theme()->type() : PCBTheme::Dark;

    // 1. Dark vs Light theme sync on PCBLayerManager
    ThemeManager::instance().setTheme(PCBTheme::Dark);
    layerMgr.syncColorsFromTheme(ThemeManager::theme());
    QCOMPARE(layerMgr.layer(PCBLayerManager::TopSilkscreen)->color(), ThemeManager::theme()->topSilkscreen());
    QCOMPARE(layerMgr.layer(PCBLayerManager::EdgeCuts)->color(), ThemeManager::theme()->edgeCuts());

    ThemeManager::instance().setTheme(PCBTheme::Light);
    layerMgr.syncColorsFromTheme(ThemeManager::theme());
    QCOMPARE(layerMgr.layer(PCBLayerManager::TopSilkscreen)->color(), QColor(40, 40, 40));
    QCOMPARE(layerMgr.layer(PCBLayerManager::EdgeCuts)->color(), QColor(255, 120, 0));

    // 2. Layer opacity + active-layer dimming (Edge.Cuts stays undimmed)
    layerMgr.setActiveLayer(PCBLayerManager::TopCopper);
    layerMgr.layer(PCBLayerManager::BottomCopper)->setOpacity(0.8);
    layerMgr.setDimInactiveLayers(false);
    QVERIFY(qAbs(layerMgr.effectiveLayerOpacity(PCBLayerManager::BottomCopper) - 0.8) < 1e-4);

    layerMgr.setDimInactiveLayers(true);
    QVERIFY(qAbs(layerMgr.effectiveLayerOpacity(PCBLayerManager::TopCopper) - 1.0) < 1e-4);
    QVERIFY(qAbs(layerMgr.effectiveLayerOpacity(PCBLayerManager::EdgeCuts) - 1.0) < 1e-4);
    QVERIFY(layerMgr.effectiveLayerOpacity(PCBLayerManager::BottomCopper) < 0.30);

    // Restore defaults
    layerMgr.setDimInactiveLayers(false);
    layerMgr.layer(PCBLayerManager::BottomCopper)->setOpacity(1.0);

    // 3. PCBView::drawBackground obeys active PCBTheme canvasBackground (Dark vs Light)
    QGraphicsScene scene;
    scene.setSceneRect(-50, -50, 100, 100);
    auto* comp = new ComponentItem(QPointF(5, 5), "R_0603");
    scene.addItem(comp);
    auto* thPad = new PadItem(QPointF(10, 5), 1.4);
    thPad->setDrillSize(0.7);
    scene.addItem(thPad);
    auto* hdiVia = new ViaItem(QPointF(15, 5), 0.30);
    hdiVia->setDrillSize(0.15);
    hdiVia->setStartLayer(PCBLayerManager::TopCopper);
    hdiVia->setEndLayer(101);
    hdiVia->setMicrovia(true);
    scene.addItem(hdiVia);
    auto* rat = new RatsnestItem(QPointF(10, 5), QPointF(15, 5));
    scene.addItem(rat);

    PCBView view;
    view.setScene(&scene);
    view.resize(240, 180);

    ThemeManager::instance().setTheme(PCBTheme::Light);
    layerMgr.syncColorsFromTheme(ThemeManager::theme());
    view.resetCachedContent();
    comp->refreshTheme();
    QImage lightImg(240, 180, QImage::Format_ARGB32);
    lightImg.fill(Qt::transparent);
    {
        QPainter p(&lightImg);
        view.render(&p);
    }
    const QColor lightCorner = lightImg.pixelColor(2, 2);
    QVERIFY2(lightCorner.red() > 240 && lightCorner.green() > 240 && lightCorner.blue() > 240,
             qPrintable(QString("Expected Light theme canvas near white, got %1").arg(lightCorner.name())));

    ThemeManager::instance().setTheme(PCBTheme::Dark);
    layerMgr.syncColorsFromTheme(ThemeManager::theme());
    view.resetCachedContent();
    comp->refreshTheme();
    QImage darkImg(240, 180, QImage::Format_ARGB32);
    darkImg.fill(Qt::transparent);
    {
        QPainter p(&darkImg);
        view.render(&p);
    }
    const QColor darkCorner = darkImg.pixelColor(2, 2);
    QVERIFY2(darkCorner.red() < 25 && darkCorner.green() < 25 && darkCorner.blue() < 25,
             qPrintable(QString("Expected Dark theme canvas near #0a0a0c, got %1").arg(darkCorner.name())));

    // 4. DeviceCoordinateCache invalidation on TraceItem when toggling High-Contrast dimming
    auto* bcuTrace = new TraceItem(QPointF(-8, 0), QPointF(8, 0), 2.0);
    bcuTrace->setLayer(PCBLayerManager::BottomCopper);
    scene.addItem(bcuTrace);
    layerMgr.setActiveLayer(PCBLayerManager::TopCopper);
    layerMgr.setDimInactiveLayers(false);
    view.show();
    QCoreApplication::processEvents();
    view.fitInView(QRectF(-12, -8, 24, 16), Qt::KeepAspectRatio);

    QImage undimmedImg(240, 180, QImage::Format_ARGB32);
    undimmedImg.fill(Qt::transparent);
    { QPainter p(&undimmedImg); view.render(&p); }
    const QColor undimmedPx = undimmedImg.pixelColor(120, 90);

    layerMgr.setDimInactiveLayers(true);
    for (QGraphicsItem* item : scene.items()) {
        if (item->cacheMode() != QGraphicsItem::NoCache) {
            const auto mode = item->cacheMode();
            item->setCacheMode(QGraphicsItem::NoCache);
            item->setCacheMode(mode);
        }
        item->update();
    }
    QImage dimmedImg(240, 180, QImage::Format_ARGB32);
    dimmedImg.fill(Qt::transparent);
    { QPainter p(&dimmedImg); view.render(&p); }
    const QColor dimmedPx = dimmedImg.pixelColor(120, 90);
    QVERIFY2(dimmedPx.blue() < undimmedPx.blue(),
             qPrintable(QString("Expected B.Cu trace pixel to dim after cache invalidation: undimmed=%1 dimmed=%2")
                            .arg(undimmedPx.name(), dimmedPx.name())));
    layerMgr.setDimInactiveLayers(false);

    // 5. MainWindow exposes High-Contrast toggle in View menu and toolbar and toggles dimming
    MainWindow win;
    QAction* hcAct = win.findChild<QAction*>("actionHighContrastMode");
    QVERIFY(hcAct != nullptr);
    QVERIFY(hcAct->isCheckable());
    QVERIFY(!hcAct->isChecked());
    bool inViewMenu = false;
    for (QAction* menuAct : win.menuBar()->actions()) {
        if (QMenu* m = menuAct->menu()) {
            if (m->actions().contains(hcAct)) inViewMenu = true;
        }
    }
    bool inToolbar = false;
    for (QToolBar* tb : win.findChildren<QToolBar*>()) {
        if (tb->actions().contains(hcAct)) inToolbar = true;
    }
    QVERIFY(inViewMenu);
    QVERIFY(inToolbar);
    hcAct->setChecked(true);
    QVERIFY(layerMgr.dimInactiveLayers());
    hcAct->setChecked(false);
    QVERIFY(!layerMgr.dimInactiveLayers());

    // Restore original theme
    ThemeManager::instance().setTheme(origThemeType);
    layerMgr.syncColorsFromTheme(ThemeManager::theme());
}


void TestPCBSystem::testWaveWThemeDocksChromeAndDialogs() {
    const PCBTheme::ThemeType origType = ThemeManager::theme() ? ThemeManager::theme()->type() : PCBTheme::Dark;

    // 1. Dark, Light, and Engineering themes produce distinct chrome stylesheets
    PCBTheme darkTheme(PCBTheme::Dark);
    PCBTheme lightTheme(PCBTheme::Light);
    PCBTheme engTheme(PCBTheme::Engineering);
    QVERIFY(darkTheme.widgetStylesheet() != lightTheme.widgetStylesheet());
    QVERIFY(darkTheme.widgetStylesheet() != engTheme.widgetStylesheet());
    QVERIFY(darkTheme.dockStylesheet() != engTheme.dockStylesheet());
    QVERIFY(darkTheme.statusBarStylesheet() != lightTheme.statusBarStylesheet());

    // 2. MainWindow + all 6 docks in Light theme contain no hardcoded dark #121212/#1a1a1a/#18181b overrides
    ThemeManager::instance().setTheme(PCBTheme::Light);
    MainWindow win;
    const QString lightBg = lightTheme.panelBackground().name();

    auto* layerPanel = win.findChild<PCBLayerPanel*>();
    auto* selFilter  = win.findChild<SelectionFilterWidget*>();
    auto* propEd     = win.findChild<Flux::PCBPropertyEditor*>();
    auto* drcPanel   = win.findChild<PCBDRCPanel*>();
    DRCRules testRules;
    Flux::PCBDesignRulesEditor rulesEd(testRules);
    auto* compWidget = win.findChild<PCBComponentsWidget*>();
    QVERIFY(layerPanel && selFilter && propEd && drcPanel && compWidget);

    for (QWidget* dockWidget : QList<QWidget*>{layerPanel, selFilter, propEd, drcPanel, &rulesEd, compWidget}) {
        const QString qss = dockWidget->styleSheet();
        QVERIFY2(qss.contains(lightBg, Qt::CaseInsensitive),
                 qPrintable(QString("Dock %1 missing Light panelBackground %2").arg(dockWidget->objectName(), lightBg)));
        QVERIFY2(!qss.contains("#121212") && !qss.contains("#1a1a1a") && !qss.contains("#18181b"),
                 qPrintable(QString("Dock %1 still has hardcoded dark QSS in Light theme").arg(dockWidget->objectName())));
    }

    // FootprintPreviewView uses Light canvasBackground() even when empty
    auto* previewView = compWidget->findChild<FootprintPreviewView*>();
    QVERIFY(previewView != nullptr);
    QCOMPARE(previewView->backgroundBrush().color(), lightTheme.canvasBackground());

    // Sidebar toolbar icons load from resources.qrc and tint dark in Light mode, then light in Dark mode
    QAction* selectAct = nullptr;
    for (QAction* a : win.findChildren<QAction*>()) {
        if (a->text() == "Select" && a->property("themeIconPath").toString() == ":/icons/tool_select.svg") {
            selectAct = a;
            break;
        }
    }
    QVERIFY(selectAct != nullptr);
    QImage lightIconImg = selectAct->icon().pixmap(24, 24).toImage();
    QVERIFY(!lightIconImg.isNull());
    int lightOpaqueCount = 0;
    int lightDarkPixels = 0;
    for (int y = 0; y < lightIconImg.height(); ++y) {
        for (int x = 0; x < lightIconImg.width(); ++x) {
            const QColor c = lightIconImg.pixelColor(x, y);
            if (c.alpha() > 128) {
                ++lightOpaqueCount;
                if (c.lightness() < 128) ++lightDarkPixels;
            }
        }
    }
    QVERIFY2(lightOpaqueCount > 10 && lightDarkPixels == lightOpaqueCount,
             "Expected Select sidebar icon to be non-empty and dark-tinted in Light theme");

    // Status bar uses Light-safe hover and accent colors
    const QString sbQss = win.statusBar()->styleSheet();
    QVERIFY(sbQss.contains("#e2e8f0"));
    QVERIFY(!sbQss.contains("#2d2d30"));

    // 3. LayerStackupDialog follows Light theme cleanly
    LayerStackupDialog stackDlg;
    QVERIFY(stackDlg.styleSheet().contains(lightBg, Qt::CaseInsensitive));
    QVERIFY(!stackDlg.styleSheet().contains("#18181b"));

    // 4. PCB3DWindow follows Light theme and live-switches to Dark via ThemeManager callback
    QGraphicsScene dummyScene;
    PCB3DWindow win3d(&dummyScene);
    QVERIFY(win3d.styleSheet().contains(lightBg, Qt::CaseInsensitive));
    ThemeManager::instance().setTheme(PCBTheme::Dark);
    QVERIFY(win3d.styleSheet().contains(darkTheme.panelBackground().name(), Qt::CaseInsensitive));
    compWidget->applyTheme();
    QCOMPARE(previewView->backgroundBrush().color(), darkTheme.canvasBackground());
    win.applyTheme();
    QImage darkIconImg = selectAct->icon().pixmap(24, 24).toImage();
    int darkOpaqueCount = 0;
    int darkLightPixels = 0;
    for (int y = 0; y < darkIconImg.height(); ++y) {
        for (int x = 0; x < darkIconImg.width(); ++x) {
            const QColor c = darkIconImg.pixelColor(x, y);
            if (c.alpha() > 128) {
                ++darkOpaqueCount;
                if (c.lightness() > 128) ++darkLightPixels;
            }
        }
    }
    QVERIFY2(darkOpaqueCount > 10 && darkLightPixels == darkOpaqueCount,
             "Expected Select sidebar icon to re-tint light after live switch to Dark theme");

    // 5. PCBDiffViewer uses dark text on warning banner when boards differ
    DiffReport diffRep;
    diffRep.identical = false;
    PCBDiffViewer diffDlg(diffRep, &dummyScene, nullptr);
    bool foundAccessibleBanner = false;
    for (QLabel* lbl : diffDlg.findChildren<QLabel*>()) {
        if (lbl->styleSheet().contains("#f59e0b") && lbl->styleSheet().contains("#1e293b")) {
            foundAccessibleBanner = true;
        }
    }
    QVERIFY(foundAccessibleBanner);

    // Restore original theme
    ThemeManager::instance().setTheme(origType);
    PCBLayerManager::instance().syncColorsFromTheme(ThemeManager::theme());
}


void TestPCBSystem::testWaveABDRCConnectivityStubsAndEngine() {
    // 1. PCBDRC::checkUnconnectedNets catches disconnected pads even with 0 RatsnestItems
    {
        QGraphicsScene scene;
        auto* m1 = new Flux::Model::PadModel();
        m1->setPos(QPointF(0, 0));
        m1->setSize(QSizeF(1.0, 1.0));
        m1->setNetName("SIG_OPEN");
        auto* p1 = new PadItem(m1);
        p1->setOwned(true);
        p1->setLayer(PCBLayerManager::TopCopper);

        auto* m2 = new Flux::Model::PadModel();
        m2->setPos(QPointF(10, 0));
        m2->setSize(QSizeF(1.0, 1.0));
        m2->setNetName("SIG_OPEN");
        auto* p2 = new PadItem(m2);
        p2->setOwned(true);
        p2->setLayer(PCBLayerManager::TopCopper);

        scene.addItem(p1);
        scene.addItem(p2);

        PCBDRC drc;
        drc.checkUnconnectedNets(&scene);
        int unconn = 0;
        for (const auto& v : drc.violations()) {
            if (v.type() == DRCViolation::UnconnectedNet) ++unconn;
        }
        QCOMPARE(unconn, 1);

        // Route the net -> 0 unconnected violations
        auto* bridge = new TraceItem(QPointF(0, 0), QPointF(10, 0));
        bridge->setWidth(0.25);
        bridge->setLayer(PCBLayerManager::TopCopper);
        bridge->setNetName("SIG_OPEN");
        scene.addItem(bridge);

        PCBDRC drc2;
        drc2.checkUnconnectedNets(&scene);
        int unconnAfter = 0;
        for (const auto& v : drc2.violations()) {
            if (v.type() == DRCViolation::UnconnectedNet) ++unconnAfter;
        }
        QCOMPARE(unconnAfter, 0);
    }

    // 2. PCBDRC::checkStubs rejects cross-net touches and accepts filled same-net copper pours
    {
        QGraphicsScene scene;
        auto* mOther = new Flux::Model::PadModel();
        mOther->setPos(QPointF(10, 0));
        mOther->setSize(QSizeF(1.5, 1.5));
        mOther->setNetName("NET_B");
        auto* pOther = new PadItem(mOther);
        pOther->setOwned(true);
        pOther->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(pOther);

        auto* stubTrace = new TraceItem(QPointF(0, 0), QPointF(10, 0));
        stubTrace->setWidth(0.25);
        stubTrace->setLayer(PCBLayerManager::TopCopper);
        stubTrace->setNetName("NET_A");
        scene.addItem(stubTrace);

        PCBDRC drc;
        drc.checkStubs(&scene);
        int stubCount = 0;
        for (const auto& v : drc.violations()) {
            if (v.type() == DRCViolation::StubTrace) ++stubCount;
        }
        // Both endpoints are unconnected on NET_A (right end only touches NET_B)
        QCOMPARE(stubCount, 2);

        // Same-net trace terminating inside a filled CopperPourItem on same layer -> 0 stubs
        QGraphicsScene pourScene;
        auto* pour = new CopperPourItem();
        pour->setLayer(PCBLayerManager::TopCopper);
        pour->setNetName("GND");
        pour->setFilled(true);
        pour->setPolygon(QPolygonF({QPointF(-5, -5), QPointF(15, -5), QPointF(15, 5), QPointF(-5, 5)}));
        pourScene.addItem(pour);
        pour->rebuild();

        auto* gndTrace = new TraceItem(QPointF(0, 0), QPointF(10, 0));
        gndTrace->setWidth(0.25);
        gndTrace->setLayer(PCBLayerManager::TopCopper);
        gndTrace->setNetName("GND");
        pourScene.addItem(gndTrace);

        PCBDRC drcPour;
        drcPour.checkStubs(&pourScene);
        int pourStubs = 0;
        for (const auto& v : drcPour.violations()) {
            if (v.type() == DRCViolation::StubTrace) ++pourStubs;
        }
        QCOMPARE(pourStubs, 0);
    }

    // 3. Headless DRCEngine: null guard, mid-segment trace-via, trace-trace, layer filtering, pad-trace
    {
        DRCRules rules;
        rules.setMinClearance(0.2);

        auto nullRes = Flux::Analysis::DRCEngine::runFullCheck(nullptr, rules);
        QCOMPARE(nullRes.errorCount, 0);

        Flux::Model::BoardModel board;
        auto* t1 = new Flux::Model::TraceModel();
        t1->setStart(QPointF(0, 0));
        t1->setEnd(QPointF(20, 0));
        t1->setWidth(0.2);
        t1->setLayer(PCBLayerManager::TopCopper);
        t1->setNetName("NET1");
        board.addTrace(t1);

        // Via at midpoint (10, 0.3) -> distance 0.3 < (0.2 + 0.6)/2 + 0.2 = 0.6
        auto* vMid = new Flux::Model::ViaModel();
        vMid->setPos(QPointF(10, 0.3));
        vMid->setDiameter(0.6);
        vMid->setDrillSize(0.3);
        vMid->setStartLayer(PCBLayerManager::TopCopper);
        vMid->setEndLayer(PCBLayerManager::BottomCopper);
        vMid->setNetName("NET2");
        board.addVia(vMid);

        // Parallel trace on same layer violating clearance
        auto* t2 = new Flux::Model::TraceModel();
        t2->setStart(QPointF(0, 0.3));
        t2->setEnd(QPointF(20, 0.3));
        t2->setWidth(0.2);
        t2->setLayer(PCBLayerManager::TopCopper);
        t2->setNetName("NET3");
        board.addTrace(t2);

        // Trace on BottomCopper directly below t1 -> should NOT violate against TopCopper t1/t2
        auto* tBot = new Flux::Model::TraceModel();
        tBot->setStart(QPointF(0, 0));
        tBot->setEnd(QPointF(20, 0));
        tBot->setWidth(0.2);
        tBot->setLayer(PCBLayerManager::BottomCopper);
        tBot->setNetName("NET4");
        board.addTrace(tBot);

        auto res = Flux::Analysis::DRCEngine::runFullCheck(&board, rules);
        int clrViolations = 0;
        for (const auto& v : res.violations) {
            if (v.type() == DRCViolation::ClearanceViolation) ++clrViolations;
        }
        // Expect: (t1, vMid), (t2, vMid), (tBot, vMid), (t1, t2) = 4 clearance violations
        QVERIFY2(clrViolations >= 4, qPrintable(QString("Expected >=4 clearance violations, got %1").arg(clrViolations)));
    }
}

void TestPCBSystem::testWaveABCopperPourNetKeepoutsLayerAndHatch() {
    QGraphicsScene scene;

    // 1. Virtual PCBItem::netName() dispatch + empty-net keepout (no empty-net short)
    auto* pour = new CopperPourItem();
    pour->setLayer(PCBLayerManager::TopCopper);
    pour->setClearance(0.3);
    pour->setPolygon(QPolygonF({QPointF(0, 0), QPointF(20, 0), QPointF(20, 20), QPointF(0, 20)}));
    scene.addItem(pour);

    auto* emptyTrace = new TraceItem(QPointF(2, 5), QPointF(18, 5));
    emptyTrace->setWidth(0.4);
    emptyTrace->setLayer(PCBLayerManager::TopCopper);
    // Both pour and trace have empty netName -> must still carve keepout!
    scene.addItem(emptyTrace);
    pour->rebuild();

    QVERIFY2(!pour->shape().contains(QPointF(10, 5)),
             "Empty-net copper pour must carve keepout around empty-net trace");

    // Virtual netName() through PCBItem* base pointer
    pour->setNetName("GND");
    PCBItem* basePtr = pour;
    QCOMPARE(basePtr->netName(), QString("GND"));

    // 2. Rectangular TH pad keeps rectangular keepout corners (not forced ellipse)
    auto* thModel = new Flux::Model::PadModel();
    thModel->setPos(QPointF(10, 14));
    thModel->setSize(QSizeF(2.0, 2.0));
    thModel->setShape("Rect");
    thModel->setDrillSize(0.8);
    thModel->setNetName("VCC");
    auto* thPad = new PadItem(thModel);
    thPad->setOwned(true);
    thPad->setLayer(PCBLayerManager::TopCopper);
    scene.addItem(thPad);
    pour->rebuild();

    // Corner of expanded rect keepout: half-size = 1.0 + 0.3 = 1.3; (1.2, 1.2) is inside rect
    // (|x|,|y| < 1.3) but outside circle of radius 1.3 (hypot(1.2,1.2)=1.697 > 1.3).
    QVERIFY2(!pour->shape().contains(QPointF(11.2, 15.2)),
             "Rectangular TH pad must carve rectangular keepout corners");

    // 3. setLayer() triggers rebuild() so TopCopper trace keepout disappears on BottomCopper
    pour->setLayer(PCBLayerManager::BottomCopper);
    QVERIFY2(pour->shape().contains(QPointF(10, 5)),
             "Moving pour to BottomCopper must rebuild and remove TopCopper trace keepout");

    // 4. Hatch pour renders clipped hatch strokes without losing geometry
    pour->setSolid(false);
    pour->setHatchWidth(0.3);
    QImage img(64, 64, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.scale(3.0, 3.0);
    QStyleOptionGraphicsItem opt;
    pour->paint(&p, &opt, nullptr);
    p.end();
    int nonTransparent = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            if (qAlpha(img.pixel(x, y)) > 0) ++nonTransparent;
        }
    }
    QVERIFY2(nonTransparent > 50, "Hatch pour should paint visible copper/hatch pixels");
}

void TestPCBSystem::testWaveACGerberExcellonAndKiCadRoundTrip() {
    auto& lm = PCBLayerManager::instance();
    const int savedCopperCount = lm.copperLayerCount();
    lm.setCopperLayerCount(4);

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // Build a 4-layer test board with multi-segment Edge.Cuts, via, rotated component, and pour
    QGraphicsScene scene;
    auto addEdge = [&](QPointF a, QPointF b) {
        auto* e = new TraceItem(a, b);
        e->setWidth(0.15);
        e->setLayer(PCBLayerManager::EdgeCuts);
        scene.addItem(e);
    };
    addEdge(QPointF(0, 0), QPointF(20, 0));
    addEdge(QPointF(20, 0), QPointF(20, 10));
    addEdge(QPointF(20, 10), QPointF(0, 10));
    addEdge(QPointF(0, 10), QPointF(0, 0));

    auto* innerTrace = new TraceItem(QPointF(2, 2), QPointF(18, 2));
    innerTrace->setWidth(0.25);
    innerTrace->setLayer(101); // In1.Cu
    innerTrace->setNetName("SIG_IN1");
    scene.addItem(innerTrace);

    auto* via = new ViaItem(QPointF(10, 5), 0.8);
    via->setDrillSize(0.4);
    via->setNetName("SIG_IN1");
    scene.addItem(via);

    auto* comp = new ComponentItem();
    comp->setName("U1");
    comp->setValue("TEST_IC");
    comp->setPos(QPointF(6, 6));
    comp->setRotation(90.0); // Qt CW +90 == KiCad CCW -90
    comp->setLayer(PCBLayerManager::TopCopper);
    auto* pm = new Flux::Model::PadModel();
    pm->setPos(QPointF(1.0, 0.0));
    pm->setSize(QSizeF(1.2, 0.6));
    pm->setShape("RoundRect");
    pm->setNumber("1");
    pm->setNetName("SIG_IN1");
    auto* pad = new PadItem(pm);
    pad->setOwned(true);
    pad->setLayer(PCBLayerManager::TopCopper);
    pad->setParentItem(comp);
    scene.addItem(comp);

    auto* pour = new CopperPourItem();
    pour->setLayer(PCBLayerManager::BottomCopper);
    pour->setNetName("GND");
    pour->setClearance(0.42);
    pour->setMinWidth(0.28);
    pour->setPolygon(QPolygonF({QPointF(1, 1), QPointF(19, 1), QPointF(19, 9), QPointF(1, 9)}));
    scene.addItem(pour);

    // 1. Gerber X2 inner & bottom layer FileFunction + G01* + multi-segment .gbrjob
    const QString in1Path = tmpDir.filePath("board-In1_Cu.gbr");
    const QString botPath = tmpDir.filePath("board-B_Cu.gbr");
    GerberExportSettings gSettings;
    QVERIFY(GerberExporter::exportLayer(&scene, 101, in1Path, gSettings));
    QVERIFY(GerberExporter::exportLayer(&scene, PCBLayerManager::BottomCopper, botPath, gSettings));

    QFile in1File(in1Path);
    QVERIFY(in1File.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString in1Text = QString::fromUtf8(in1File.readAll());
    QVERIFY(in1Text.contains("G01*"));
    QVERIFY(in1Text.contains("%TF.FileFunction,Copper,L2,Inr*%"));

    QFile botFile(botPath);
    QVERIFY(botFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString botText = QString::fromUtf8(botFile.readAll());
    QVERIFY(botText.contains("%TF.FileFunction,Copper,L4,Bot*%"));

    QVERIFY(GerberExporter::exportGerberJobFile(&scene, tmpDir.path(), "board"));
    QFile jobFile(tmpDir.filePath("board.gbrjob"));
    QVERIFY(jobFile.open(QIODevice::ReadOnly));
    const QJsonObject jobRoot = QJsonDocument::fromJson(jobFile.readAll()).object();
    const QJsonObject genSpecs = jobRoot["GeneralSpecs"].toObject();
    QCOMPARE(genSpecs["LayerNumber"].toInt(), 4);
    const QJsonObject jobSize = genSpecs["Size"].toObject();
    QVERIFY2(std::abs(jobSize["X"].toDouble() - 20.0) < 0.5, "Expected full unioned Edge.Cuts X width ~20mm");
    QVERIFY2(std::abs(jobSize["Y"].toDouble() - 10.0) < 0.5, "Expected full unioned Edge.Cuts Y height ~10mm");

    // 2. NCDrillExporter M48 first-line + GerberParser Excellon METRIC,LZ coordinate round-trip
    NCDrillExporter::DrillOptions drillOpts;
    auto drillRes = NCDrillExporter::exportDrills(&scene, tmpDir.path(), drillOpts);
    QVERIFY(drillRes.success);
    QFile drlFile(drillRes.pthFilePath);
    QVERIFY(drlFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString drlText = QString::fromUtf8(drlFile.readAll());
    QVERIFY2(drlText.startsWith("M48\n"), "Excellon drill file must start with M48");
    QVERIFY2(!drlText.trimmed().endsWith("%"), "Excellon drill file must not emit trailing % after M30");

    std::unique_ptr<GerberLayer> parsedDrill(GerberParser::parse(drillRes.pthFilePath));
    QVERIFY(parsedDrill != nullptr);
    QCOMPARE(parsedDrill->primitives().size(), 1);
    const QPointF parsedPos = parsedDrill->primitives().first().center;
    QVERIFY2(std::abs(parsedPos.x() - 10.0) < 0.01 && std::abs(parsedPos.y() - (-5.0)) < 0.01,
             qPrintable(QString("Expected parsed drill at (10,-5), got (%1,%2)").arg(parsedPos.x()).arg(parsedPos.y())));

    // 3. KiCad export: CCW rotation, roundrect, gr_line for Edge.Cuts, actual pour clearance
    const QString kicadOut = tmpDir.filePath("roundtrip.kicad_pcb");
    auto expStats = KiCadPCBExporter::exportKiCadPCB(kicadOut, &scene);
    QVERIFY(expStats.success);
    QFile kFile(kicadOut);
    QVERIFY(kFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString kText = QString::fromUtf8(kFile.readAll());
    QVERIFY(kText.contains("(gr_line"));
    QVERIFY(!kText.contains("(segment (start 0.0000 0.0000) (end 20.0000 0.0000) (width 0.1500) (layer \"Edge.Cuts\")"));
    QVERIFY(kText.contains("(at 6.0000 6.0000 -90.0)"));
    QVERIFY(kText.contains("roundrect"));
    QVERIFY(kText.contains("(clearance 0.4200)"));

    // 4. KiCad import: escaped quotes, closed gr_poly, and gr_circle on Edge.Cuts
    QTemporaryFile kIn;
    QVERIFY(kIn.open());
    kIn.write(R"((kicad_pcb (version 20240108)
      (net 0 "")
      (gr_text "1/4\" Pitch" (at 5 5 0) (layer "F.SilkS"))
      (gr_poly (pts (xy 0 0) (xy 10 0) (xy 5 8)) (layer "Edge.Cuts"))
      (gr_circle (center 20 20) (end 25 20) (width 0.15) (layer "Edge.Cuts"))
    ))");
    kIn.flush();

    QGraphicsScene impScene;
    auto impStats = KiCadPCBImporter::importKiCadPCB(kIn.fileName(), &impScene);
    QVERIFY(impStats.success);
    // 3 closed gr_poly edges + 32 gr_circle edges = 35 Edge.Cuts segments
    QCOMPARE(impStats.edgeCutsCount, 35);
    bool foundEscapedText = false;
    for (QGraphicsItem* gi : impScene.items()) {
        if (auto* ti = dynamic_cast<QGraphicsTextItem*>(gi)) {
            if (ti->toPlainText() == "1/4\" Pitch") foundEscapedText = true;
        }
    }
    QVERIFY2(foundEscapedText, "KiCad S-expression parser should unescape \\\" inside quoted strings");

    lm.setCopperLayerCount(savedCopperCount);
}


void TestPCBSystem::testWaveADManufacturingMCADAndAnalysis() {
    auto& lm = PCBLayerManager::instance();
    const int savedCopper = lm.copperLayerCount();
    const auto savedStackup = lm.stackup();
    lm.setCopperLayerCount(4);

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // 1. Manufacturing: CSV escaping for comma values + multi-layer inner copper in exportManufacturingPackage
    {
        QGraphicsScene scene;
        auto* comp = new ComponentItem();
        comp->setName("R1");
        comp->setValue("10k, 1%");
        comp->setPos(QPointF(5, 5));
        comp->setLayer(PCBLayerManager::BottomCopper);
        scene.addItem(comp);

        ManufacturingExporter::PickPlaceOptions pnpOpts;
        QString err;
        const QString csv = ManufacturingExporter::generatePickPlaceContent(&scene, pnpOpts, &err);
        QVERIFY2(csv.contains("\"10k, 1%\""), "Pick-and-Place CSV must quote values containing commas");

        ManufacturingExporter::ManufacturingPackageOptions pkgOpts;
        pkgOpts.zipPackage = false;
        const QString pkgDir = tmpDir.filePath("mfg_pkg");
        QVERIFY(ManufacturingExporter::exportManufacturingPackage(&scene, pkgDir, pkgOpts, &err));
        QVERIFY2(QFile::exists(pkgDir + "/In1.Cu.gbr"), "4-layer manufacturing package must export In1.Cu.gbr");
        QVERIFY2(QFile::exists(pkgDir + "/In2.Cu.gbr"), "4-layer manufacturing package must export In2.Cu.gbr");
    }

    // 2. MCAD: VRML places BottomCopper component on -Z side + STL outward right-handed winding
    {
        QGraphicsScene scene;
        auto* botComp = new ComponentItem();
        botComp->setName("U_BOT");
        botComp->setPos(QPointF(5, 5));
        botComp->setSize(QSizeF(4, 4));
        botComp->setHeight(2.0);
        botComp->setLayer(PCBLayerManager::BottomCopper);
        scene.addItem(botComp);

        QString err;
        const QString vrmlPath = tmpDir.filePath("board.wrl");
        QVERIFY(MCADExporter::exportVRMLAssembly(&scene, vrmlPath, &err));
        QFile vf(vrmlPath);
        QVERIFY(vf.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString vrml = QString::fromUtf8(vf.readAll());
        // Bottom component Z center = -(boardThick/2 + h/2) < 0
        QVERIFY2(vrml.contains("translation 5.000000 -5.000000 -"),
                 "VRML must place BottomCopper component on negative-Z bottom side");

        const QString stlPath = tmpDir.filePath("board.stl");
        QVERIFY(MCADExporter::exportSTL3D(&scene, stlPath, &err));
        QFile sf(stlPath);
        QVERIFY(sf.open(QIODevice::ReadOnly | QIODevice::Text));
        const QStringList stlLines = QString::fromUtf8(sf.readAll()).split('\n');
        int facetsChecked = 0;
        for (int i = 0; i + 5 < stlLines.size(); ++i) {
            const QString ln = stlLines[i].trimmed();
            if (!ln.startsWith("facet normal ")) continue;
            const QStringList np = ln.mid(13).split(' ', Qt::SkipEmptyParts);
            auto parseV = [&](int idx) -> QVector3D {
                const QStringList vp = stlLines[idx].trimmed().mid(7).split(' ', Qt::SkipEmptyParts);
                return QVector3D(vp[0].toFloat(), vp[1].toFloat(), vp[2].toFloat());
            };
            const QVector3D n(np[0].toFloat(), np[1].toFloat(), np[2].toFloat());
            const QVector3D a = parseV(i + 2);
            const QVector3D b = parseV(i + 3);
            const QVector3D c = parseV(i + 4);
            const QVector3D cross = QVector3D::crossProduct(b - a, c - a);
            QVERIFY2(QVector3D::dotProduct(cross, n) > 0.0f,
                     "STL facet winding must match declared outward facet normal");
            ++facetsChecked;
        }
        QVERIFY(facetsChecked >= 24);
    }

    // 3. PCBRatsnestManager sets netName on airwires & recognizes filled same-net copper pours
    {
        QGraphicsScene scene;
        auto* pm1 = new Flux::Model::PadModel();
        pm1->setPos(QPointF(0, 0));
        pm1->setNetName("NET_RN");
        auto* p1 = new PadItem(pm1);
        p1->setOwned(true);
        p1->setLayer(PCBLayerManager::TopCopper);

        auto* pm2 = new Flux::Model::PadModel();
        pm2->setPos(QPointF(10, 0));
        pm2->setNetName("NET_RN");
        auto* p2 = new PadItem(pm2);
        p2->setOwned(true);
        p2->setLayer(PCBLayerManager::TopCopper);

        scene.addItem(p1);
        scene.addItem(p2);

        auto& rm = PCBRatsnestManager::instance();
        rm.setScene(&scene);
        rm.update();
        RatsnestItem* foundRats = nullptr;
        for (QGraphicsItem* gi : scene.items()) {
            if (auto* r = dynamic_cast<RatsnestItem*>(gi)) foundRats = r;
        }
        QVERIFY(foundRats != nullptr);
        QCOMPARE(foundRats->netName(), QString("NET_RN"));

        // Connect via filled same-net copper pour -> 0 airwires
        auto* pour = new CopperPourItem();
        pour->setLayer(PCBLayerManager::TopCopper);
        pour->setNetName("NET_RN");
        pour->setFilled(true);
        pour->setPolygon(QPolygonF({QPointF(-2, -2), QPointF(12, -2), QPointF(12, 2), QPointF(-2, 2)}));
        scene.addItem(pour);
        pour->rebuild();

        rm.update();
        int ratsAfterPour = 0;
        for (QGraphicsItem* gi : scene.items()) {
            if (dynamic_cast<RatsnestItem*>(gi)) ++ratsAfterPour;
        }
        QCOMPARE(ratsAfterPour, 0);
        rm.setScene(nullptr);
    }

    // 4. PCBTracksCleaner: preserves undo stack on collinear merge and respects net/pour connections
    {
        QGraphicsScene scene;
        QUndoStack undoStack;

        auto* t1 = new TraceItem(QPointF(0, 0), QPointF(5, 0), 0.25);
        t1->setLayer(PCBLayerManager::TopCopper);
        t1->setNetName("SIG");
        auto* t2 = new TraceItem(QPointF(5, 0), QPointF(10, 0), 0.25);
        t2->setLayer(PCBLayerManager::TopCopper);
        t2->setNetName("SIG");
        scene.addItem(t1);
        scene.addItem(t2);

        PCBTracksCleaner::Options opts;
        opts.deleteDanglingTraces = false;
        opts.deleteDanglingVias = false;
        opts.mergeCollinearTraces = true;
        auto rep = PCBTracksCleaner::cleanBoard(&scene, opts, &undoStack);
        QCOMPARE(rep.collinearTracesMerged, 1);

        int tracesAfterMerge = 0;
        for (auto* gi : scene.items()) {
            if (dynamic_cast<TraceItem*>(gi)) ++tracesAfterMerge;
        }
        QCOMPARE(tracesAfterMerge, 1);

        // Undo restores both original segments cleanly!
        undoStack.undo();
        int tracesAfterUndo = 0;
        for (auto* gi : scene.items()) {
            if (dynamic_cast<TraceItem*>(gi)) ++tracesAfterUndo;
        }
        QCOMPARE(tracesAfterUndo, 2);
    }

    lm.setCopperLayerCount(savedCopper);
    lm.setStackup(savedStackup);
}

void TestPCBSystem::testWaveAEEditorDialogsAndLayerPanel() {
    auto& lm = PCBLayerManager::instance();
    const int savedCopper = lm.copperLayerCount();
    const auto savedStackup = lm.stackup();

    // 1. LayerStackupDialog 6-layer generation produces exactly 6 copper layers (not 7)
    {
        LayerStackupDialog dlg;
        auto combos = dlg.findChildren<QComboBox*>();
        // Find the copper layer count combo (contains "6 Layers")
        QComboBox* countCombo = nullptr;
        for (QComboBox* cb : combos) {
            if (cb->findText("6 Layers") >= 0) {
                countCombo = cb;
                break;
            }
        }
        QVERIFY(countCombo != nullptr);
        countCombo->setCurrentIndex(countCombo->findText("6 Layers"));
        QCOMPARE(dlg.copperLayerCount(), 6);

        // 8-layer generation produces exactly 8 copper layers
        countCombo->setCurrentIndex(countCombo->findText("8 Layers"));
        QCOMPARE(dlg.copperLayerCount(), 8);
    }

    // 2. FanoutWizardDialog default includeUnconnected matches FanoutOptions default (true)
    {
        FanoutWizardDialog dlg(nullptr);
        QCOMPARE(dlg.options().includeUnconnected, true);
    }

    // 3. PCBPropertyEditor layer combo reflects active 2-layer PCBLayerManager (no forced In1..In4)
    {
        lm.setCopperLayerCount(2);
        QGraphicsScene scene;
        auto* trace = new TraceItem(QPointF(0, 0), QPointF(10, 0), 0.25);
        trace->setLayer(PCBLayerManager::TopCopper);
        scene.addItem(trace);

        Flux::PCBPropertyEditor propEditor;
        propEditor.setPCBItems({trace});

        QComboBox* layerCombo = nullptr;
        for (QComboBox* cb : propEditor.findChildren<QComboBox*>()) {
            if (cb->findText("Top Copper") >= 0 || cb->findText("F.Cu", Qt::MatchContains) >= 0) {
                layerCombo = cb;
                break;
            }
        }
        QVERIFY(layerCombo != nullptr);
        QCOMPARE(layerCombo->findText("In1.Cu", Qt::MatchContains), -1);
    }

    // 4. PCBLayerPanel syncs automatically when PCBLayerManager emits layerListChanged
    {
        lm.setCopperLayerCount(2);
        PCBLayerPanel panel;
        auto* tree = panel.findChild<QTreeWidget*>();
        QVERIFY(tree != nullptr);

        auto countLayers = [tree]() {
            int total = tree->topLevelItemCount();
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                total += tree->topLevelItem(i)->childCount();
            }
            return total;
        };
        const int before = countLayers();
        lm.setCopperLayerCount(4);
        const int after = countLayers();
        QVERIFY2(after > before, qPrintable(QString("Expected layer panel count to grow on 2->4 layers: before=%1 after=%2").arg(before).arg(after)));
    }

    lm.setCopperLayerCount(savedCopper);
    lm.setStackup(savedStackup);
}

void TestPCBSystem::testWaveAFToolStateMachinesSnapAndVia() {
    auto& lm = PCBLayerManager::instance();
    const int savedCopper = lm.copperLayerCount();
    lm.setCopperLayerCount(4);

    // 1. PCBTraceTool ESC ignores when idle
    {
        QGraphicsScene scene;
        PCBView view;
        view.setScene(&scene);
        PCBTraceTool tool;
        tool.activate(&view);

        QKeyEvent escIdle(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        escIdle.accept();
        tool.keyPressEvent(&escIdle);
        QCOMPARE(escIdle.isAccepted(), false);
        tool.deactivate();
    }

    // 2. PCBPourTool & PCBRectTool & PCBEraseTool ESC ignores when idle
    {
        QGraphicsScene scene;
        PCBView view;
        view.setScene(&scene);

        PCBPourTool pourTool;
        pourTool.activate(&view);
        QKeyEvent esc1(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        esc1.accept();
        pourTool.keyPressEvent(&esc1);
        QCOMPARE(esc1.isAccepted(), false);
        pourTool.deactivate();

        PCBRectTool rectTool;
        rectTool.activate(&view);
        QKeyEvent esc2(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        esc2.accept();
        rectTool.keyPressEvent(&esc2);
        QCOMPARE(esc2.isAccepted(), false);
        rectTool.deactivate();

        PCBEraseTool eraseTool;
        eraseTool.activate(&view);
        QKeyEvent esc3(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        esc3.accept();
        eraseTool.keyPressEvent(&esc3);
        QCOMPARE(esc3.isAccepted(), false);
        eraseTool.deactivate();
    }

    // 3. PCBViaTool microvia mode enforces 0.35/0.15 cap over NetClass and clamps invalid startLayer
    {
        QGraphicsScene scene;
        PCBView view;
        view.setScene(&scene);
        view.resize(400, 400);
        view.setSceneRect(-50, -50, 100, 100);
        view.centerOn(0, 0);

        // Register a NetClass with large via (1.2 / 0.6 mm) and assign net "PWR_HV"
        auto& ncm = NetClassManager::instance();
        ncm.addClass(NetClass("HV_WAVE_AF", 0.5, 0.3, 1.2, 0.6));
        ncm.assignNetToClass("PWR_HV", "HV_WAVE_AF");

        auto* trace = new TraceItem(QPointF(-10, 0), QPointF(10, 0), 0.5);
        trace->setLayer(PCBLayerManager::TopCopper);
        trace->setNetName("PWR_HV");
        scene.addItem(trace);

        PCBViaTool viaTool;
        viaTool.activate(&view);
        viaTool.setToolProperty("Microvia", true);
        viaTool.setToolProperty("Start Layer", 999); // invalid copper layer

        QPoint vp = view.mapFromScene(QPointF(0, 0));
        QMouseEvent click(QEvent::MouseButtonPress, QPointF(vp), QPointF(vp), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        viaTool.mousePressEvent(&click);

        ViaItem* placed = nullptr;
        for (QGraphicsItem* gi : scene.items()) {
            if (auto* v = dynamic_cast<ViaItem*>(gi)) {
                if (v->flags() & QGraphicsItem::ItemIsSelectable) {
                    placed = v;
                    break;
                }
            }
        }
        QVERIFY(placed != nullptr);
        QVERIFY2(placed->diameter() <= 0.35 + 1e-6, qPrintable(QString("Expected microvia dia <= 0.35, got %1").arg(placed->diameter())));
        QVERIFY2(placed->drillSize() <= 0.15 + 1e-6, qPrintable(QString("Expected microvia drill <= 0.15, got %1").arg(placed->drillSize())));
        QCOMPARE(placed->startLayer(), static_cast<int>(PCBLayerManager::TopCopper));
        QCOMPARE(placed->endLayer(), 101); // adjacent inner layer In1.Cu on 4-layer board

        viaTool.deactivate();
        ncm.removeClass("HV_WAVE_AF");
    }

    lm.setCopperLayerCount(savedCopper);
}


void TestPCBSystem::testMechanicalLayersE2E() {
    auto& lm = PCBLayerManager::instance();

    // 1. Standard mechanical & user layers registered with distinct colors and aliases
    for (int id : {PCBLayerManager::Mechanical1, PCBLayerManager::Mechanical2,
                   PCBLayerManager::Mechanical3, PCBLayerManager::Mechanical4}) {
        PCBLayer* l = lm.layer(id);
        QVERIFY2(l != nullptr, qPrintable(QString("Missing mechanical layer %1").arg(id)));
        QVERIFY(l->isMechanicalLayer());
        QVERIFY(!l->isCopperLayer());
    }
    QVERIFY(lm.layer("Mechanical 1") == lm.layer(PCBLayerManager::Mechanical1));
    QVERIFY(lm.layer("gm2") == lm.layer(PCBLayerManager::Mechanical2));
    QVERIFY(lm.layer("User.3") == lm.layer(PCBLayerManager::Mechanical3));
    QVERIFY(lm.layer("M4") == lm.layer(PCBLayerManager::Mechanical4));
    QVERIFY(lm.layer(PCBLayerManager::UserDrawings) != nullptr);
    QVERIFY(lm.layer(PCBLayerManager::UserComments) != nullptr);
    QVERIFY(lm.layer(PCBLayerManager::UserEco1) != nullptr);
    QVERIFY(lm.layer(PCBLayerManager::UserEco2) != nullptr);

    // Theme color sync updates mechanical layers cleanly
    ThemeManager::instance().setTheme(PCBTheme::Light);
    lm.syncColorsFromTheme(ThemeManager::theme());
    const QColor m1Light = lm.layer(PCBLayerManager::Mechanical1)->color();
    ThemeManager::instance().setTheme(PCBTheme::Dark);
    lm.syncColorsFromTheme(ThemeManager::theme());
    const QColor m1Dark = lm.layer(PCBLayerManager::Mechanical1)->color();
    QVERIFY(m1Light != m1Dark);

    // 2. Build a scene with mechanical shapes & lines across Mech.1..Mech.4
    QGraphicsScene scene;
    auto* m1Rect = new PCBShapeItem(PCBShapeItem::ShapeKind::Circle, QSizeF(12.0, 12.0));
    m1Rect->setPos(20.0, 12.5);
    m1Rect->setLayer(PCBLayerManager::Mechanical1);
    m1Rect->setStrokeWidth(0.2);
    scene.addItem(m1Rect);

    auto* m2Line = new TraceItem(QPointF(2, 2), QPointF(38, 23), 0.15);
    m2Line->setLayer(PCBLayerManager::Mechanical2);
    scene.addItem(m2Line);

    auto* m2Cross = new TraceItem(QPointF(2, 23), QPointF(38, 2), 0.15);
    m2Cross->setLayer(PCBLayerManager::Mechanical2);
    scene.addItem(m2Cross);

    auto* m3Rect = new PCBShapeItem(PCBShapeItem::ShapeKind::Arc, QSizeF(10.0, 10.0));
    m3Rect->setPos(10.0, 10.0);
    m3Rect->setLayer(PCBLayerManager::Mechanical3);
    m3Rect->setStrokeWidth(0.15);
    scene.addItem(m3Rect);

    auto* m4Line = new TraceItem(QPointF(20, 4), QPointF(35, 4), 0.15);
    m4Line->setLayer(PCBLayerManager::Mechanical4);
    scene.addItem(m4Line);

    // 3. DRC must NOT emit copper short-circuit or clearance errors for overlapping mechanical items
    PCBDRC drc;
    drc.runQuickCheck(&scene);
    for (const DRCViolation& v : drc.violations()) {
        QVERIFY2(v.type() != DRCViolation::ShortCircuit && v.type() != DRCViolation::ClearanceViolation,
                 qPrintable(QString("Unexpected copper DRC error on mechanical layer: %1").arg(v.message())));
    }

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());

    // 4. KiCad .kicad_pcb export + re-import round-trip preserves Mech.1..Mech.4
    const QString kicadPath = tmp.filePath("mech_roundtrip.kicad_pcb");
    const auto expStats = KiCadPCBExporter::exportKiCadPCB(kicadPath, &scene);
    QVERIFY2(expStats.success, qPrintable(expStats.error));

    QFile kf(kicadPath);
    QVERIFY(kf.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString kicadText = QString::fromUtf8(kf.readAll());
    QVERIFY(kicadText.contains("\"User.1\""));
    QVERIFY(kicadText.contains("\"User.2\""));
    QVERIFY(kicadText.contains("\"User.3\""));
    QVERIFY(kicadText.contains("\"User.4\""));

    QGraphicsScene reimported;
    const auto impStats = KiCadPCBImporter::importKiCadPCB(kicadPath, &reimported);
    QVERIFY(impStats.success);
    QSet<int> reimportedMechLayers;
    for (QGraphicsItem* gi : reimported.items()) {
        if (auto* pi = dynamic_cast<PCBItem*>(gi)) {
            if (PCBLayerManager::isMechanicalLayerId(pi->layer())) {
                reimportedMechLayers.insert(pi->layer());
            }
        }
    }
    QVERIFY(reimportedMechLayers.contains(PCBLayerManager::Mechanical1));
    QVERIFY(reimportedMechLayers.contains(PCBLayerManager::Mechanical2));
    QVERIFY(reimportedMechLayers.contains(PCBLayerManager::Mechanical3));
    QVERIFY(reimportedMechLayers.contains(PCBLayerManager::Mechanical4));

    // 5. Gerber export generates valid X2 Mechanical L1..L4 files with geometry
    for (int i = 0; i < 4; ++i) {
        const int lid = PCBLayerManager::Mechanical1 + i;
        const QString gbrPath = tmp.filePath(QString("board.gm%1").arg(i + 1));
        QVERIFY(GerberExporter::exportLayer(&scene, lid, gbrPath, GerberExportSettings()));
        QFile gf(gbrPath);
        QVERIFY(gf.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString gbrText = QString::fromUtf8(gf.readAll());
        QVERIFY(gbrText.contains(QString("%TF.FileFunction,Mechanical,L%1*%").arg(i + 1)));
        QVERIFY(gbrText.contains("D01*"));
    }
}

QTEST_MAIN(TestPCBSystem)


