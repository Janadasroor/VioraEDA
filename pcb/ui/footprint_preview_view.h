/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef FOOTPRINT_PREVIEW_VIEW_H
#define FOOTPRINT_PREVIEW_VIEW_H

#include <QGraphicsView>
#include <QGraphicsScene>
#include "../../footprints/models/footprint_definition.h"

using Flux::Model::FootprintDefinition;

class FootprintPreviewView : public QGraphicsView {
    Q_OBJECT
public:
    explicit FootprintPreviewView(QWidget* parent = nullptr);
    void setFootprint(const FootprintDefinition& def);
    void clear();
    void applyTheme();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void fitPreview();
    QGraphicsScene* m_scene;
};

#endif // FOOTPRINT_PREVIEW_VIEW_H
