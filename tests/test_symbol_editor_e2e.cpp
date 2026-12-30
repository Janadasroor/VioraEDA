/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "test_symbol_editor_e2e.h"

#include "symbols/models/symbol_definition.h"
#include "symbols/models/symbol_primitive.h"
#include "symbols/symbol_library.h"
#include "symbols/symbol_editor.h"
#include "symbols/symbol_editor_view.h"
#include "symbols/editor/symbol_canvas.h"
#include "symbols/editor/symbol_properties_panel.h"
#include "symbols/pin_table_dialog.h"

#include <QSignalSpy>
#include <QTemporaryDir>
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

QTEST_MAIN(TestSymbolEditorE2E)
