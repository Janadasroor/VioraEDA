/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_symbol_editor_e2e.h"
#include "symbols/editor/pin_array_dialog.h"
#include <QComboBox>
#include <QPushButton>
#include <QAction>

#include "symbols/models/symbol_definition.h"
#include "symbols/models/symbol_primitive.h"
#include "symbols/symbol_library.h"
#include "symbols/symbol_editor.h"
#include "symbols/symbol_editor_view.h"
#include "symbols/editor/symbol_canvas.h"
#include "symbols/editor/symbol_properties_panel.h"
#include "symbols/editor/symbol_wizard_panel.h"
#include "symbols/pin_table_dialog.h"
#include <QSpinBox>
#include <QTableWidget>
#include <QMap>
#include "symbols/analysis/symbol_engine.h"
#include "symbols/kicad_symbol_exporter.h"
#include "symbols/kicad_symbol_importer.h"
#include "symbols/ui/symbol_preview_widget.h"
#include "core/visuals/theme_manager.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>

using Flux::Model::SymbolDefinition;
using Flux::Model::SymbolPrimitive;

void TestSymbolEditorE2E::testCyclicParentInheritanceNoOverflow() {
    auto* lib = new SymbolLibrary("WaveAS_CycleTest");
    SymbolDefinition symA("SymA");
    symA.setParentName("SymB");
    symA.setParentLibrary("WaveAS_CycleTest");
    symA.setLibraryPath("WaveAS_CycleTest");
    symA.addPrimitive(SymbolPrimitive::createPin(QPointF(-20, 0), 1, "IN", "Right"));

    SymbolDefinition symB("SymB");
    symB.setParentName("SymA");
    symB.setParentLibrary("WaveAS_CycleTest");
    symB.setLibraryPath("WaveAS_CycleTest");
    symB.addPrimitive(SymbolPrimitive::createPin(QPointF(20, 0), 2, "OUT", "Left"));

    lib->addSymbol(symA);
    lib->addSymbol(symB);
    SymbolLibraryManager::instance().addLibrary(lib);

    // Must terminate cleanly without stack overflow
    const QList<SymbolPrimitive> prims = symA.effectivePrimitives();
    QVERIFY(prims.size() == 2);

    const SymbolPrimitive* found = symA.pinPrimitive("OUT");
    QVERIFY(found != nullptr);
    QCOMPARE(found->data.value("name").toString(), QString("OUT"));
    QVERIFY(symA.pinPrimitive("NONEXISTENT") == nullptr);
}

void TestSymbolEditorE2E::testAlphanumericPinsAndBoundingRect() {
    SymbolDefinition def("BGA_Test");
    SymbolPrimitive p1 = SymbolPrimitive::createPin(QPointF(-30, 0), 1, "VCC", "Right");
    p1.data["number"] = "A1";
    p1.data["num"] = "A1";
    def.addPrimitive(p1);

    SymbolPrimitive circle;
    circle.type = SymbolPrimitive::Circle;
    circle.data["centerX"] = 10.0;
    circle.data["centerY"] = 20.0;
    circle.data["radius"] = 15.0;
    def.addPrimitive(circle);

    SymbolPrimitive txt = SymbolPrimitive::createText("LABEL", QPointF(40, -10), 10);
    def.addPrimitive(txt);

    const SymbolPrimitive* byAlpha = def.pinPrimitive("A1");
    QVERIFY(byAlpha != nullptr);
    QCOMPARE(byAlpha->data.value("name").toString(), QString("VCC"));

    const QRectF bounds = def.boundingRect();
    QVERIFY(bounds.isValid());
    QVERIFY(bounds.left() <= -30.0);
    QVERIFY(bounds.right() >= 40.0);
    QVERIFY(bounds.bottom() >= 35.0);

    // Text-only symbol must not return inverted bounds
    SymbolDefinition textOnly("TextOnly");
    textOnly.addPrimitive(SymbolPrimitive::createText("HI", QPointF(5, 5), 10));
    const QRectF tb = textOnly.boundingRect();
    QVERIFY(tb.width() > 0 && tb.height() > 0);

    // fromJson must clamp unitCount >= 1 and clone() must preserve libraryPath/isStub
    QJsonObject j = def.toJson();
    j["unitCount"] = 0;
    SymbolDefinition parsed = SymbolDefinition::fromJson(j);
    QCOMPARE(parsed.unitCount(), 1);

    def.setStub(true);
    def.setLibraryPath("/tmp/test.sclib");
    SymbolDefinition cloned = def.clone();
    QCOMPARE(cloned.isStub(), true);
    QCOMPARE(cloned.libraryPath(), QString("/tmp/test.sclib"));
}

void TestSymbolEditorE2E::testPinSignalDirectionKiCadTypes() {
    SymbolDefinition def("KiCadTypes");
    auto addTypedPin = [&](int num, const QString& name, const QString& elec) {
        SymbolPrimitive p = SymbolPrimitive::createPin(QPointF(0, num * 15), num, name, "Right");
        p.data["electricalType"] = elec;
        def.addPrimitive(p);
    };
    addTypedPin(1, "VOUT", "Power Output");
    addTypedPin(2, "OC", "Open Collector");
    addTypedPin(3, "OE", "Open Emitter");
    addTypedPin(4, "IO", "Tri-state");
    addTypedPin(5, "VDD", "Power Input");

    QCOMPARE(def.pinSignalDirection("VOUT"), QString("output"));
    QCOMPARE(def.pinSignalDirection("OC"), QString("output"));
    QCOMPARE(def.pinSignalDirection("OE"), QString("output"));
    QCOMPARE(def.pinSignalDirection("IO"), QString("bidirectional"));
    QCOMPARE(def.pinSignalDirection("VDD"), QString("input"));
}

void TestSymbolEditorE2E::testSymbolLibraryAtomicSaveAndReload() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString path = tmp.filePath("wave_as_atomic.sclib");

    SymbolLibrary lib("WaveAS_Lib");
    SymbolDefinition sym("AtomicSym");
    sym.setCategory("IC");
    sym.setDefaultFootprint("Package_SO:SOIC-8");
    sym.addPrimitive(SymbolPrimitive::createRect(QRectF(-20, -20, 40, 40)));
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-40, 0), 1, "IN", "Right"));
    lib.addSymbol(sym);

    QVERIFY(lib.save(path));

    SymbolLibrary reloaded;
    QVERIFY(reloaded.load(path));
    SymbolDefinition* found = reloaded.findSymbol("AtomicSym");
    QVERIFY(found != nullptr);
    QCOMPARE(found->defaultFootprint(), QString("Package_SO:SOIC-8"));
    QCOMPARE(found->primitives().size(), 2);
    QCOMPARE(reloaded.symbolsInCategory("IC").size(), 1);
}

void TestSymbolEditorE2E::testSymbolPropertiesPanelFootprintRoundTrip() {
    SymbolDefinition def("FootprintTest");
    def.setCategory("Analog");
    def.setReferencePrefix("U");
    def.setDefaultFootprint("Package_QFP:LQFP-48");
    def.addPrimitive(SymbolPrimitive::createRect(QRectF(-10, -10, 20, 20)));

    SymbolEditor editor(def);
    SymbolDefinition roundTripped = editor.symbolDefinition();
    QCOMPARE(roundTripped.defaultFootprint(), QString("Package_QFP:LQFP-48"));
}

void TestSymbolEditorE2E::testSnapToGridZeroGuard() {
    SymbolEditorView view;
    view.setSnapToGrid(true);
    view.setGridSize(0.0);
    const QPointF p(12.34, -56.78);
    const QPointF snapped = view.snapToGrid(p);
    QVERIFY(!std::isnan(snapped.x()) && !std::isnan(snapped.y()));
    QCOMPARE(snapped, p);
}

void TestSymbolEditorE2E::testSymbolEditorClearSceneAndBezierMove() {
    SymbolDefinition def("BezierTest");
    SymbolPrimitive bez;
    bez.type = SymbolPrimitive::Bezier;
    bez.data["x1"] = 0.0;  bez.data["y1"] = 0.0;
    bez.data["x2"] = 10.0; bez.data["y2"] = 20.0;
    bez.data["x3"] = 30.0; bez.data["y3"] = 20.0;
    bez.data["x4"] = 40.0; bez.data["y4"] = 0.0;
    def.addPrimitive(bez);

    SymbolEditor editor(def);
    auto* canvas = editor.findChild<SymbolCanvas*>();
    QVERIFY(canvas != nullptr);

    // Clear scene and switch tools / rebuild — must not UAF
    canvas->clearScene();
    canvas->setCurrentTool(13);
    canvas->clearScene();
    canvas->setCurrentTool(0);
    QVERIFY(canvas->scene()->items().isEmpty());
}

void TestSymbolEditorE2E::testPlaceInSchematicSingleEmission() {
    SymbolDefinition def("PlaceOnce");
    def.addPrimitive(SymbolPrimitive::createRect(QRectF(-10, -10, 20, 20)));
    def.addPrimitive(SymbolPrimitive::createPin(QPointF(-30, 0), 1, "P1", "Right"));

    int callbackHits = 0;
    SymbolEditor::HostCallbacks cb;
    cb.placeInSchematic = [&](const SymbolDefinition&) {
        ++callbackHits;
        return true;
    };
    SymbolEditor::setHostCallbacks(std::move(cb));

    SymbolEditor editor(def);
    int signalHits = 0;
    connect(&editor, &SymbolEditor::placeInSchematicRequested, this, [&](const SymbolDefinition&) {
        ++signalHits;
    });

    // Trigger private/slot onPlaceInSchematic via metaObject
    QVERIFY(QMetaObject::invokeMethod(&editor, "onPlaceInSchematic", Qt::DirectConnection));
    QCOMPARE(signalHits, 1);
    QCOMPARE(callbackHits, 0); // Must NOT double-place via host callback when signal is connected

    // Reset host callbacks cleanly
    SymbolEditor::setHostCallbacks(SymbolEditor::HostCallbacks{});
}

void TestSymbolEditorE2E::testPinTableDialogNullSafety() {
    QList<SymbolPrimitive> pins;
    SymbolPrimitive p1 = SymbolPrimitive::createPin(QPointF(-20, 0), 1, "IN", "Right");
    p1.data["electricalType"] = "Input";
    p1.data["visible"] = true;
    pins.append(p1);

    PinTableDialog dlg(pins);
    const auto res = dlg.results();
    QCOMPARE(res.size(), 1);
    QCOMPARE(res.first().value("name").toString(), QString("IN"));
    QCOMPARE(res.first().value("visible").toBool(), true);
}

void TestSymbolEditorE2E::testMultiUnitAndDeMorganSRC() {
    SymbolDefinition def("DualOpAmp");
    def.setReferencePrefix("U");
    def.setUnitCount(2);

    // Same (x, y) in Unit 1 vs Unit 2 must NOT trigger false-positive overlap
    SymbolPrimitive u1In = SymbolPrimitive::createPin(QPointF(-30, -15), 2, "IN-", "Right");
    u1In.setUnit(1); u1In.setBodyStyle(1);
    SymbolPrimitive u2In = SymbolPrimitive::createPin(QPointF(-30, -15), 6, "IN-", "Right");
    u2In.setUnit(2); u2In.setBodyStyle(1);
    // Same (x, y) in Unit 1 Standard vs De Morgan must NOT trigger false-positive overlap
    SymbolPrimitive u1DeMorgan = SymbolPrimitive::createPin(QPointF(-30, -15), 2, "IN-", "Right");
    u1DeMorgan.setUnit(1); u1DeMorgan.setBodyStyle(2);

    // Alphanumeric pins A1 and B2 must NOT collide as 0
    SymbolPrimitive pA1 = SymbolPrimitive::createPin(QPointF(-30, 15), 1, "SDA", "Right");
    pA1.data["number"] = "A1"; pA1.data["num"] = "A1"; pA1.setUnit(1); pA1.setBodyStyle(1);
    SymbolPrimitive pB2 = SymbolPrimitive::createPin(QPointF(-30, 30), 2, "SCL", "Right");
    pB2.data["number"] = "B2"; pB2.data["num"] = "B2"; pB2.setUnit(1); pB2.setBodyStyle(1);

    def.addPrimitive(u1In);
    def.addPrimitive(u2In);
    def.addPrimitive(u1DeMorgan);
    def.addPrimitive(pA1);
    def.addPrimitive(pB2);

    const auto cleanViolations = Flux::Analysis::SymbolEngine::checkSymbol(def);
    for (const auto& v : cleanViolations) {
        QVERIFY2(v.severity != Flux::Analysis::SymbolViolation::Error,
                 qPrintable(QString("Unexpected SRC error: %1").arg(v.message)));
    }

    // Now add a real duplicate pin number inside Unit 1 Standard -> must be caught even when unitCount == 2!
    SymbolPrimitive dup = SymbolPrimitive::createPin(QPointF(30, 0), 2, "DUP", "Left");
    dup.setUnit(1); dup.setBodyStyle(1);
    def.addPrimitive(dup);

    const auto dupViolations = Flux::Analysis::SymbolEngine::checkSymbol(def);
    bool foundDup = false;
    for (const auto& v : dupViolations) {
        if (v.message.contains("Duplicate Pin Number")) foundDup = true;
    }
    QVERIFY2(foundDup, "Expected SRC to detect duplicate pin number in multi-unit symbol");
}

void TestSymbolEditorE2E::testKiCadSymbolExportAndRoundTrip() {
    SymbolDefinition sym("WaveAT_IC");
    sym.setReferencePrefix("U");
    sym.setDefaultFootprint("Package_SO:SOIC-8");
    sym.setDescription("Wave AT round-trip test IC");
    sym.addPrimitive(SymbolPrimitive::createRect(QRectF(-20, -20, 40, 40)));
    SymbolPrimitive p1 = SymbolPrimitive::createPin(QPointF(-40, -10), 1, "IN+", "Right");
    p1.data["number"] = "A1";
    p1.data["num"] = "A1";
    p1.data["electricalType"] = "Input";
    sym.addPrimitive(p1);
    SymbolPrimitive p2 = SymbolPrimitive::createPin(QPointF(40, 0), 2, "OUT", "Left");
    p2.data["electricalType"] = "Output";
    sym.addPrimitive(p2);

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString path = tmp.filePath("wave_at_test.kicad_sym");

    QString err;
    QVERIFY2(KicadSymbolExporter::exportSymbol(sym, path, &err), qPrintable(err));

    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString text = QString::fromUtf8(f.readAll());
    QVERIFY(text.contains("(kicad_symbol_lib"));
    QVERIFY(text.contains("(symbol \"WaveAT_IC\""));
    QVERIFY(text.contains("(number \"A1\""));
    QVERIFY(text.contains("(pin input line"));
    QVERIFY(text.contains("(pin output line"));

    // Re-import via KicadSymbolImporter
    const QMap<QString, SymbolDefinition> imported = KicadSymbolImporter::importLibrary(path);
    QVERIFY(imported.contains("WaveAT_IC"));
    const SymbolDefinition re = imported.value("WaveAT_IC");
    QCOMPARE(re.name(), QString("WaveAT_IC"));
    QVERIFY(re.pinPrimitive("A1") != nullptr);
    QVERIFY(re.pinPrimitive("OUT") != nullptr);
}

void TestSymbolEditorE2E::testSymbolPreviewWidgetEngineeringTheme() {
    ThemeManager::instance().setTheme(PCBTheme::Engineering);
    SymbolDefinition sym("PreviewEng");
    sym.addPrimitive(SymbolPrimitive::createRect(QRectF(-20, -20, 40, 40)));
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-40, 0), 1, "P1", "Right"));

    SymbolPreviewWidget preview;
    preview.resize(160, 120);
    preview.setSymbol(sym);
    QPixmap pm = preview.grab();
    QVERIFY(!pm.isNull());
    QImage img = pm.toImage();
    // Corner pixel should reflect Engineering canvasBackground (6, 11, 22), not hardcoded (30, 30, 35)
    const QColor corner = img.pixelColor(2, 2);
    QCOMPARE(corner, ThemeManager::theme()->canvasBackground());
    ThemeManager::instance().setTheme(PCBTheme::Dark);
}

void TestSymbolEditorE2E::testPinArrayGeneratorAndMultiUnitSwitcher() {
    // 1. Pattern with negative step (MSB-first bus D7..D0 on Right side, Unit B)
    PinArrayConfig busCfg;
    busCfg.namePattern = "D{i}";
    busCfg.count = 4;
    busCfg.startIndex = 7;
    busCfg.indexStep = -1;
    busCfg.startPinNumber = 10;
    busCfg.pinNumberStep = 2;
    busCfg.side = "Right";
    busCfg.electricalType = "Bidirectional";
    busCfg.pitch = 15.0;
    busCfg.startX = 80.0;
    busCfg.startY = -30.0;
    busCfg.unit = 2;

    const QList<SymbolPrimitive> busPins = PinArrayDialog::generatePins(busCfg);
    QCOMPARE(busPins.size(), 4);
    QCOMPARE(busPins[0].data["name"].toString(), QString("D7"));
    QCOMPARE(busPins[0].data["number"].toInt(), 10);
    QCOMPARE(busPins[0].data["orientation"].toString(), QString("Left"));
    QCOMPARE(busPins[0].data["electricalType"].toString(), QString("Bidirectional"));
    QCOMPARE(busPins[0].unit(), 2);
    QCOMPARE(busPins[3].data["name"].toString(), QString("D4"));
    QCOMPARE(busPins[3].data["number"].toInt(), 16);
    QCOMPARE(busPins[3].data["y"].toDouble(), 15.0);

    // 2. Comma-separated explicit interface list (SPI) on Top side
    PinArrayConfig spiCfg;
    spiCfg.namePattern = "SCK, MOSI, MISO, CS_N";
    spiCfg.count = 4;
    spiCfg.startPinNumber = 1;
    spiCfg.side = "Top";
    spiCfg.electricalType = "Input";
    spiCfg.pitch = 20.0;
    spiCfg.startX = -30.0;
    spiCfg.startY = -60.0;
    const QList<SymbolPrimitive> spiPins = PinArrayDialog::generatePins(spiCfg);
    QCOMPARE(spiPins.size(), 4);
    QCOMPARE(spiPins[0].data["name"].toString(), QString("SCK"));
    QCOMPARE(spiPins[1].data["name"].toString(), QString("MOSI"));
    QCOMPARE(spiPins[2].data["name"].toString(), QString("MISO"));
    QCOMPARE(spiPins[3].data["name"].toString(), QString("CS_N"));
    QCOMPARE(spiPins[0].data["orientation"].toString(), QString("Down"));
    QCOMPARE(spiPins[1].data["x"].toDouble(), -10.0);

    // 3. Multi-unit switcher pill + undoable Add Unit in SymbolEditor
    SymbolEditor editor;
    SymbolDefinition sym("DualAmp");
    sym.setUnitCount(1);
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-40, 0), 1, "IN", "Right"));
    editor.setSymbolDefinition(sym);

    auto* unitCombo = editor.findChild<QComboBox*>("hudUnitCombo");
    QVERIFY(unitCombo != nullptr);
    QCOMPARE(unitCombo->count(), 2); // All Units + Unit A
    QCOMPARE(editor.symbolDefinition().unitCount(), 1);

    auto* addUnitBtn = editor.findChild<QPushButton*>("hudAddUnitBtn");
    QVERIFY(addUnitBtn != nullptr);
    addUnitBtn->click();
    QCOMPARE(editor.symbolDefinition().unitCount(), 2);
    QCOMPARE(unitCombo->count(), 3); // All Units + Unit A + Unit B
    QCOMPARE(unitCombo->currentData().toInt(), 2);
}

void TestSymbolEditorE2E::testPinAwareAlignAndDistribute() {
    SymbolEditor editor;
    SymbolDefinition sym("AlignTest");
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-80, -30), 1, "A", "Right"));
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-65, -20), 2, "LONG_SIGNAL_NAME", "Right"));
    sym.addPrimitive(SymbolPrimitive::createPin(QPointF(-70,  30), 3, "B", "Right"));
    editor.setSymbolDefinition(sym);

    auto* actLeft = editor.findChild<QAction*>("actAlignLeft");
    auto* actDistV = editor.findChild<QAction*>("actDistributeV");
    QVERIFY(actLeft != nullptr);
    QVERIFY(actDistV != nullptr);
    QVERIFY(!actLeft->isEnabled());
    QVERIFY(!actDistV->isEnabled());

    // Select all 3 pins on canvas
    auto* view = editor.findChild<SymbolEditorView*>();
    QVERIFY(view != nullptr && view->scene() != nullptr);
    int selectedPins = 0;
    for (QGraphicsItem* it : view->scene()->items()) {
        if (!it->parentItem() && it->flags().testFlag(QGraphicsItem::ItemIsSelectable) && !it->data(0).isValid()) {
            it->setSelected(true);
            ++selectedPins;
        }
    }
    QCOMPARE(selectedPins, 3);
    QVERIFY(actLeft->isEnabled());
    QVERIFY(actDistV->isEnabled());

    // Trigger Align Left -> all 3 pin anchors should snap to x = -80 regardless of label length
    actLeft->trigger();
    SymbolDefinition afterAlign = editor.symbolDefinition();
    QCOMPARE(afterAlign.primitives().size(), 3);
    for (const auto& pr : afterAlign.primitives()) {
        QCOMPARE(pr.data["x"].toDouble(), -80.0);
    }

    // Trigger Distribute Vertically -> middle pin y should move from -20 to 0 (midpoint of -30 and +30)
    actDistV->trigger();
    SymbolDefinition afterDist = editor.symbolDefinition();
    QCOMPARE(afterDist.primitives()[0].data["y"].toDouble(), -30.0);
    QCOMPARE(afterDist.primitives()[1].data["y"].toDouble(),   0.0);
    QCOMPARE(afterDist.primitives()[2].data["y"].toDouble(),  30.0);
}


void TestSymbolEditorE2E::testComplexMultiUnitBgaSymbolFullWorkflow() {
    // Build a complex 3-unit BGA-48 Mixed-Signal PMIC + MCU SoC:
    //   Unit A (1): Power & Buck/LDO Regulators (BGA balls A1..A6, B1..B6, custom polygon/bezier, De Morgan alt)
    //   Unit B (2): High-Speed Digital / SPI / PWM Bus (BGA balls C1..C8, D1..D8, Clock/Inverted/Bidirectional/Tri-state)
    //   Unit C (3): Analog ADC/DAC & Differential Comparator (BGA balls E1..E6, op-amp triangle, arc/circle, embedded .subckt)
    SymbolDefinition soc("VIORA_PMIC_MCU_BGA48");
    soc.setReferencePrefix("U");
    soc.setCategory("Mixed-Signal SoC");
    soc.setDescription("3-Unit BGA-48 Power Management & MCU Controller SoC");
    soc.setDefaultValue("VIORA_PMIC_MCU_BGA48");
    soc.setDefaultFootprint("Package_BGA:TFBGA-48_6x6mm_Layout7x7_P0.8mm");
    soc.setDatasheet("https://vioraeda.dev/datasheets/VIORA_PMIC_MCU_BGA48.pdf");
    soc.setAliases({"PMIC_MCU_48", "VPM48"});
    soc.setFootprintFilters({"*BGA*48*", "*QFN*48*"});
    soc.setUnitCount(3);
    soc.setUnitsInterchangeable(false);
    soc.setModelSource("embedded");
    soc.setModelName("VIORA_PMIC_MCU_BGA48");
    soc.setSpiceModelName("VIORA_PMIC_MCU_BGA48");
    soc.setSpiceSubcircuitCode(
        ".subckt VIORA_PMIC_MCU_BGA48 VIN_5V VOUT_3V3 VOUT_1V8 GND\n"
        "E3V3 VOUT_3V3 GND VALUE={min(3.3, max(0, V(VIN_5V)-0.3))}\n"
        "E1V8 VOUT_1V8 GND VALUE={min(1.8, max(0, V(VIN_5V)-0.3))}\n"
        ".ends VIORA_PMIC_MCU_BGA48\n");
    soc.setCustomField("MPN", "VPM48-Q100");
    soc.setCustomField("Package", "TFBGA-48");
    soc.setCustomField("MaxTemp", "125C");

    // Unit A body + decorative Bezier + De Morgan alternate body
    SymbolPrimitive bodyA = SymbolPrimitive::createRect(QRectF(-75, -75, 150, 150), true);
    bodyA.setUnit(1); bodyA.setBodyStyle(1);
    soc.addPrimitive(bodyA);

    SymbolPrimitive bodyADeMorgan = SymbolPrimitive::createRect(QRectF(-75, -75, 150, 150), false);
    bodyADeMorgan.setUnit(1); bodyADeMorgan.setBodyStyle(2);
    soc.addPrimitive(bodyADeMorgan);

    SymbolPrimitive bez;
    bez.type = SymbolPrimitive::Bezier;
    bez.data["x1"] = -30.0; bez.data["y1"] = 0.0;
    bez.data["x2"] = -10.0; bez.data["y2"] = -25.0;
    bez.data["x3"] = 10.0;  bez.data["y3"] = 25.0;
    bez.data["x4"] = 30.0;  bez.data["y4"] = 0.0;
    bez.setUnit(1);
    soc.addPrimitive(bez);

    // Unit A BGA Power Inputs (A1..A6) and Power Outputs (B1..B6)
    PinArrayConfig bankA;
    bankA.namePattern = "VIN_5V, VIN_BUCK, AVDD, DVDD, VREF_IN, EN_N";
    bankA.count = 6; bankA.pinNumberPrefix = "A"; bankA.startPinNumber = 1;
    bankA.side = "Left"; bankA.electricalType = "Power Input";
    bankA.pitch = 15.0; bankA.startX = -95.0; bankA.startY = -45.0; bankA.unit = 1; bankA.bodyStyle = 1;
    for (const auto& p : PinArrayDialog::generatePins(bankA)) soc.addPrimitive(p);

    PinArrayConfig bankB;
    bankB.namePattern = "VOUT_3V3, VOUT_1V8, SW_BUCK, PG_N, LDO_OUT, GND";
    bankB.count = 6; bankB.pinNumberPrefix = "B"; bankB.startPinNumber = 1;
    bankB.side = "Right"; bankB.electricalType = "Power Output";
    bankB.pitch = 15.0; bankB.startX = 95.0; bankB.startY = -45.0; bankB.unit = 1; bankB.bodyStyle = 1;
    for (const auto& p : PinArrayDialog::generatePins(bankB)) soc.addPrimitive(p);

    // Unit B body + Digital Bus C1..C8 (Left, Clock/SPI) and D1..D8 (Right, Bidirectional GPIO/PWM)
    SymbolPrimitive bodyB = SymbolPrimitive::createRect(QRectF(-90, -90, 180, 180), true);
    bodyB.setUnit(2);
    soc.addPrimitive(bodyB);

    PinArrayConfig bankC;
    bankC.namePattern = "CLK_IN, RST_N, SPI_SCK, SPI_MOSI, SPI_MISO, SPI_CS_N, I2C_SCL, I2C_SDA";
    bankC.count = 8; bankC.pinNumberPrefix = "C"; bankC.startPinNumber = 1;
    bankC.side = "Left"; bankC.electricalType = "Input"; bankC.pinShape = "Clock";
    bankC.pitch = 15.0; bankC.startX = -110.0; bankC.startY = -60.0; bankC.unit = 2;
    for (const auto& p : PinArrayDialog::generatePins(bankC)) soc.addPrimitive(p);

    PinArrayConfig bankD;
    bankD.namePattern = "PWM{i}";
    bankD.count = 8; bankD.startIndex = 0; bankD.indexStep = 1;
    bankD.pinNumberPrefix = "D"; bankD.startPinNumber = 1;
    bankD.side = "Right"; bankD.electricalType = "Bidirectional";
    bankD.pitch = 15.0; bankD.startX = 110.0; bankD.startY = -60.0; bankD.unit = 2;
    for (const auto& p : PinArrayDialog::generatePins(bankD)) soc.addPrimitive(p);

    // Embedded PNG bitmap badge in Unit A + inductor/shield Arcs + chained Beziers
    QImage badgeImg(16, 16, QImage::Format_ARGB32);
    badgeImg.fill(QColor(14, 165, 233));
    QByteArray badgeBytes;
    QBuffer badgeBuf(&badgeBytes);
    badgeBuf.open(QIODevice::WriteOnly);
    QVERIFY(badgeImg.save(&badgeBuf, "PNG"));
    const QString badgeB64 = QString::fromLatin1(badgeBytes.toBase64());

    SymbolPrimitive imgPrim = SymbolPrimitive::createImage(badgeB64, QRectF(-20, -45, 40, 28));
    imgPrim.setUnit(1);
    imgPrim.setBodyStyle(1);
    soc.addPrimitive(imgPrim);

    SymbolPrimitive coilArc1 = SymbolPrimitive::createArc(QRectF(-24, 16, 16, 16), 0, 180 * 16);
    coilArc1.setUnit(1);
    coilArc1.setBodyStyle(1);
    soc.addPrimitive(coilArc1);

    SymbolPrimitive coilArc2 = SymbolPrimitive::createArc(QRectF(-8, 16, 16, 16), 0, 180 * 16);
    coilArc2.setUnit(1);
    coilArc2.setBodyStyle(1);
    soc.addPrimitive(coilArc2);

    // Unit C Analog triangle polygon + circle + arc + bezier + text + E1..E6 pins
    SymbolPrimitive tri = SymbolPrimitive::createPolygon({QPointF(-45, -45), QPointF(-45, 45), QPointF(45, 0)}, true);
    tri.setUnit(3);
    soc.addPrimitive(tri);

    SymbolPrimitive circ = SymbolPrimitive::createCircle(QPointF(-20, 0), 8.0, false);
    circ.setUnit(3);
    soc.addPrimitive(circ);

    SymbolPrimitive waveCurve = SymbolPrimitive::createBezier(QPointF(-35, 0), QPointF(-25, -18), QPointF(-10, 18), QPointF(0, 0));
    waveCurve.setUnit(3);
    soc.addPrimitive(waveCurve);

    SymbolPrimitive txt = SymbolPrimitive::createText("ADC/CMP", QPointF(-30, -55), 8.0);
    txt.setUnit(3);
    soc.addPrimitive(txt);

    PinArrayConfig bankE;
    bankE.namePattern = "ADC_IN{i}";
    bankE.count = 4; bankE.startIndex = 0; bankE.pinNumberPrefix = "E"; bankE.startPinNumber = 1;
    bankE.side = "Left"; bankE.electricalType = "Input";
    bankE.pitch = 15.0; bankE.startX = -65.0; bankE.startY = -30.0; bankE.unit = 3;
    for (const auto& p : PinArrayDialog::generatePins(bankE)) soc.addPrimitive(p);

    PinArrayConfig bankEOut;
    bankEOut.namePattern = "DAC_OUT, CMP_OUT";
    bankEOut.count = 2; bankEOut.pinNumberPrefix = "E"; bankEOut.startPinNumber = 5;
    bankEOut.side = "Right"; bankEOut.electricalType = "Output";
    bankEOut.pitch = 15.0; bankEOut.startX = 65.0; bankEOut.startY = -15.0; bankEOut.unit = 3;
    for (const auto& p : PinArrayDialog::generatePins(bankEOut)) soc.addPrimitive(p);

    // 1. Verify BGA alphanumeric pin generation & shapes
    const SymbolPrimitive* pA1 = soc.pinPrimitive("A1");
    const SymbolPrimitive* pC1 = soc.pinPrimitive("C1");
    const SymbolPrimitive* pD7 = soc.pinPrimitive("D8");
    const SymbolPrimitive* pE6 = soc.pinPrimitive("E6");
    QVERIFY(pA1 && pC1 && pD7 && pE6);
    QCOMPARE(pA1->data.value("name").toString(), QString("VIN_5V"));
    QCOMPARE(pC1->data.value("pinShape").toString(), QString("Clock"));
    QCOMPARE(pD7->data.value("name").toString(), QString("PWM7"));
    QCOMPARE(pE6->data.value("name").toString(), QString("CMP_OUT"));

    // 2. SRC check must pass with ZERO errors across all 3 units & 34 BGA pins
    const auto srcViolations = Flux::Analysis::SymbolEngine::checkSymbol(soc);
    for (const auto& v : srcViolations) {
        QVERIFY2(v.severity != Flux::Analysis::SymbolViolation::Error,
                 qPrintable(QString("Unexpected SRC error on complex SoC: %1").arg(v.message)));
    }

    // 3. Load into SymbolEditor UI, switch across all 3 units in HUD, verify round-trip
    SymbolEditor editor(soc);
    auto* unitCombo = editor.findChild<QComboBox*>("hudUnitCombo");
    QVERIFY(unitCombo != nullptr);
    QCOMPARE(unitCombo->count(), 4); // All Units + Unit A + Unit B + Unit C
    for (int idx = 1; idx <= 3; ++idx) {
        unitCombo->setCurrentIndex(idx);
        QCOMPARE(unitCombo->currentData().toInt(), idx);
    }
    SymbolDefinition fromEditor = editor.symbolDefinition();
    QCOMPARE(fromEditor.unitCount(), 3);
    QCOMPARE(fromEditor.defaultFootprint(), QString("Package_BGA:TFBGA-48_6x6mm_Layout7x7_P0.8mm"));
    QCOMPARE(fromEditor.customField("MPN"), QString("VPM48-Q100"));
    QVERIFY(fromEditor.spiceSubcircuitCode().contains(".subckt VIORA_PMIC_MCU_BGA48"));

    // 4. Atomic .sclib save/reload + .kicad_sym export/re-import round-trip
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString libPath = tmp.filePath("complex_soc.sclib");
    SymbolLibrary lib("ComplexSoC_Lib");
    lib.addSymbol(fromEditor);
    QVERIFY(lib.save(libPath));

    SymbolLibrary reloaded;
    QVERIFY(reloaded.load(libPath));
    SymbolDefinition* found = reloaded.findSymbol("VIORA_PMIC_MCU_BGA48");
    QVERIFY(found != nullptr);
    QCOMPARE(found->unitCount(), 3);
    QVERIFY(found->pinPrimitive("A1") != nullptr);
    QVERIFY(found->pinPrimitive("D8") != nullptr);
    QVERIFY(found->pinPrimitive("E6") != nullptr);
    int reloadedImages = 0, reloadedArcs = 0, reloadedBeziers = 0;
    for (const auto& pr : found->primitives()) {
        if (pr.type == SymbolPrimitive::Image && !pr.data.value("image").toString().isEmpty()) ++reloadedImages;
        if (pr.type == SymbolPrimitive::Arc) ++reloadedArcs;
        if (pr.type == SymbolPrimitive::Bezier) ++reloadedBeziers;
    }
    QVERIFY(reloadedImages >= 1);
    QVERIFY(reloadedArcs >= 2);
    QVERIFY(reloadedBeziers >= 2);

    const QString kicadPath = tmp.filePath("VIORA_PMIC_MCU_BGA48.kicad_sym");
    QString exportErr;
    QVERIFY2(KicadSymbolExporter::exportSymbol(*found, kicadPath, &exportErr), qPrintable(exportErr));
    const QMap<QString, SymbolDefinition> imported = KicadSymbolImporter::importLibrary(kicadPath);
    QVERIFY(imported.contains("VIORA_PMIC_MCU_BGA48"));
    const SymbolDefinition re = imported.value("VIORA_PMIC_MCU_BGA48");
    QVERIFY(re.pinPrimitive("A1") != nullptr);
    QVERIFY(re.pinPrimitive("C1") != nullptr);
    QVERIFY(re.pinPrimitive("D8") != nullptr);
    QVERIFY(re.pinPrimitive("E6") != nullptr);
}

void TestSymbolEditorE2E::testNoDuplicateActionShortcuts() {
    SymbolEditor editor;
    QMap<QString, QString> seenShortcuts;
    for (QAction* act : editor.findChildren<QAction*>()) {
        if (!act) continue;
        for (const QKeySequence& seq : act->shortcuts()) {
            const QString key = seq.toString(QKeySequence::PortableText);
            if (key.isEmpty()) continue;
            const QString label = act->text().isEmpty() ? act->objectName() : act->text();
            QVERIFY2(!seenShortcuts.contains(key),
                     qPrintable(QString("Duplicate shortcut '%1' between '%2' and '%3'")
                                .arg(key, seenShortcuts.value(key), label)));
            seenShortcuts.insert(key, label);
        }
    }
}

void TestSymbolEditorE2E::testMultiUnitPrimitiveIndexMapping() {
    SymbolDefinition def("MultiUnitMap");
    def.setUnitCount(2);

    SymbolPrimitive pUnit1 = SymbolPrimitive::createPin(QPointF(-30, 0), 1, "U1_IN", "Right");
    pUnit1.setUnit(1);
    def.addPrimitive(pUnit1);

    SymbolPrimitive pUnit2 = SymbolPrimitive::createPin(QPointF(-30, 0), 2, "U2_IN", "Right");
    pUnit2.setUnit(2);
    def.addPrimitive(pUnit2);

    SymbolEditor editor(def);
    auto* unitCombo = editor.findChild<QComboBox*>("hudUnitCombo");
    QVERIFY(unitCombo != nullptr);
    unitCombo->setCurrentIndex(2); // Unit B (unit == 2)

    auto* canvas = editor.findChild<SymbolCanvas*>();
    QVERIFY(canvas != nullptr);
    QVERIFY(canvas->scene() != nullptr);

    int mappedIdx = -1;
    for (QGraphicsItem* item : canvas->scene()->items()) {
        if (!item || item->parentItem()) continue;
        if (item->flags().testFlag(QGraphicsItem::ItemIsSelectable) && !item->data(0).isValid()) {
            mappedIdx = canvas->primitiveIndex(item);
            break;
        }
    }
    QCOMPARE(mappedIdx, 1); // Must map to Unit 2 pin at index 1, not Unit 1 pin at index 0
}

void TestSymbolEditorE2E::testAlphanumericPinTableSurvival() {
    QList<SymbolPrimitive> pins;
    SymbolPrimitive pA1 = SymbolPrimitive::createPin(QPointF(-30, -15), 0, "VCC", "Right");
    pA1.data["number"] = "A1";
    pA1.data["num"] = "A1";
    pins.append(pA1);

    SymbolPrimitive pB2 = SymbolPrimitive::createPin(QPointF(-30, 15), 0, "GND", "Right");
    pB2.data["number"] = "B2";
    pB2.data["num"] = "B2";
    pins.append(pB2);

    PinTableDialog dlg(pins);
    const auto res = dlg.results();
    QCOMPARE(res.size(), 2);
    QCOMPARE(res[0].value("number").toString(), QString("A1"));
    QCOMPARE(res[1].value("number").toString(), QString("B2"));
}

void TestSymbolEditorE2E::testWizardQuadTenPinsAndDualOddPins() {
    SymbolEditor editor;
    auto* wizardPtr = editor.findChild<SymbolWizardPanel*>();
    QVERIFY(wizardPtr != nullptr);
    SymbolWizardPanel& wizard = *wizardPtr;

    // Pick the style combo containing "Quad (QFP/QFN)"
    QComboBox* foundStyle = nullptr;
    for (QComboBox* cb : wizard.findChildren<QComboBox*>()) {
        if (cb->findText("Quad (QFP/QFN)") >= 0) {
            foundStyle = cb;
            break;
        }
    }
    QVERIFY(foundStyle != nullptr);

    // Find pin count spinbox (range includes 10 and 5)
    QSpinBox* pinSpin = nullptr;
    for (QSpinBox* sb : wizard.findChildren<QSpinBox*>()) {
        if (sb->maximum() >= 10 && sb->minimum() <= 5) {
            pinSpin = sb;
            break;
        }
    }
    QVERIFY(pinSpin != nullptr);

    QObject::disconnect(&wizard, &SymbolWizardPanel::symbolGenerated, &editor, nullptr);
    QSignalSpy genSpy(&wizard, &SymbolWizardPanel::symbolGenerated);

    // Quad with 10 pins must emit all 10 pins (not 8)
    foundStyle->setCurrentText("Quad (QFP/QFN)");
    pinSpin->setValue(10);
    QVERIFY(QMetaObject::invokeMethod(&wizard, "onWizardGenerate", Qt::DirectConnection));
    QCOMPARE(genSpy.count(), 1);
    const SymbolDefinition quadDef = qvariant_cast<SymbolDefinition>(genSpy.takeFirst().at(0));
    int quadPins = 0;
    for (const auto& pr : quadDef.primitives()) {
        if (pr.type == SymbolPrimitive::Pin) ++quadPins;
    }
    QCOMPARE(quadPins, 10);

    // Dual with 5 pins must keep all 5 pins strictly inside body vertical bounds
    foundStyle->setCurrentText("Dual (DIP/SOIC)");
    pinSpin->setValue(5);
    QVERIFY(QMetaObject::invokeMethod(&wizard, "onWizardGenerate", Qt::DirectConnection));
    QCOMPARE(genSpy.count(), 1);
    const SymbolDefinition dualDef = qvariant_cast<SymbolDefinition>(genSpy.takeFirst().at(0));
    QRectF bodyRect;
    int dualPins = 0;
    for (const auto& pr : dualDef.primitives()) {
        if (pr.type == SymbolPrimitive::Rect) {
            bodyRect = QRectF(pr.data["x"].toDouble(), pr.data["y"].toDouble(),
                              pr.data["w"].toDouble(), pr.data["h"].toDouble());
        } else if (pr.type == SymbolPrimitive::Pin) {
            ++dualPins;
        }
    }
    QCOMPARE(dualPins, 5);
    QVERIFY(bodyRect.isValid());
    for (const auto& pr : dualDef.primitives()) {
        if (pr.type != SymbolPrimitive::Pin) continue;
        const qreal py = pr.data["y"].toDouble();
        QVERIFY2(py > bodyRect.top() && py < bodyRect.bottom(),
                 qPrintable(QString("Dual odd pin y=%1 outside body [%2, %3]")
                            .arg(py).arg(bodyRect.top()).arg(bodyRect.bottom())));
    }
}

QTEST_MAIN(TestSymbolEditorE2E)
