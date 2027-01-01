/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TEST_FOOTPRINT_EDITOR_E2E_H
#define TEST_FOOTPRINT_EDITOR_E2E_H

#include <QObject>
#include <QtTest>

class TestFootprintEditorE2E : public QObject {
    Q_OBJECT

private slots:
    void testModelSerializationAndTransforms();
    void testEditorCanvasUndoAndLayerVisibility();
    void testWizardAllPackagesAndBgaJedec();
    void testKicad89ImportAndExportRoundTrip();
    void testFootprintDrcEngineRules();
    void testCliFootprintSubcommandsE2E();
};

#endif // TEST_FOOTPRINT_EDITOR_E2E_H
