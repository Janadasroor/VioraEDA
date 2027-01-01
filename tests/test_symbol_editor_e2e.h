/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TEST_SYMBOL_EDITOR_E2E_H
#define TEST_SYMBOL_EDITOR_E2E_H

#include <QObject>
#include <QtTest>

class TestSymbolEditorE2E : public QObject {
    Q_OBJECT

private slots:
    void testCyclicParentInheritanceNoOverflow();
    void testAlphanumericPinsAndBoundingRect();
    void testPinSignalDirectionKiCadTypes();
    void testSymbolLibraryAtomicSaveAndReload();
    void testSymbolPropertiesPanelFootprintRoundTrip();
    void testSnapToGridZeroGuard();
    void testSymbolEditorClearSceneAndBezierMove();
    void testPlaceInSchematicSingleEmission();
    void testPinTableDialogNullSafety();
    void testMultiUnitAndDeMorganSRC();
    void testKiCadSymbolExportAndRoundTrip();
    void testSymbolPreviewWidgetEngineeringTheme();
    void testPinArrayGeneratorAndMultiUnitSwitcher();
    void testPinAwareAlignAndDistribute();
    void testComplexMultiUnitBgaSymbolFullWorkflow();
    void testNoDuplicateActionShortcuts();
    void testMultiUnitPrimitiveIndexMapping();
    void testAlphanumericPinTableSurvival();
    void testWizardQuadTenPinsAndDualOddPins();
};

#endif // TEST_SYMBOL_EDITOR_E2E_H
