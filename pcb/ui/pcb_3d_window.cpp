// File: pcb/ui/pcb_3d_window.cpp
// ============================================================================
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */
#include "pcb_3d_window.h"
#include "../dialogs/pcb_dialog_style.h"
#include "theme_manager.h"
#include "../drc/pcb_drc.h"
#include "../mcad/mcad_exporter.h"
#include "config_manager.h"
#include "../items/component_item.h"
#include "../items/pcb_item.h"

#include <QPointer>
#include <QAction>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

void styleColorButton(QPushButton* btn, const QColor& c) {
    if (!btn || !c.isValid()) return;
    const QString fg = (c.lightness() > 140) ? QStringLiteral("#0b1120") : QStringLiteral("#ffffff");
    btn->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: %2; font-weight: 600; "
        "border: 1px solid rgba(128,128,128,0.35); border-radius: 4px; padding: 3px 8px; }")
        .arg(c.name(), fg));
}

QLabel* makeSectionLabel(const QString& text, QWidget* parent) {
    QLabel* lbl = new QLabel(text.toUpper(), parent);
    lbl->setObjectName(QStringLiteral("studioSectionLabel"));
    return lbl;
}

} // namespace

PCB3DWindow::PCB3DWindow(QGraphicsScene* scene, QWidget* parent)
    : QMainWindow(parent)
    , m_scene(scene) {
    setWindowTitle(QStringLiteral("PCB 3D Studio - Viora EDA"));
    resize(1360, 840);
    setObjectName(QStringLiteral("PCB3DWindow"));

    m_view = new PCB3DView(this);
    m_view->setScene(scene);
    setCentralWidget(m_view);
    connect(m_view, &PCB3DView::componentPicked, this, &PCB3DWindow::componentPicked);

    ThemeManager::instance().registerThemeCallback(this, [this]() { applyTheme(); });
    statusBar()->showMessage(QStringLiteral("Drag: orbit · Right-drag: pan · Wheel: zoom · 1-9: load view · Ctrl+1-9: save · F: fit · R: reset"));
    connect(m_view, &PCB3DView::statusUpdated, this, [this](const QString& msg) {
        statusBar()->showMessage(msg, 6000);
    });

    // =========================================================================
    // Clean, non-overflowing primary top toolbar
    // =========================================================================
    QToolBar* toolbar = addToolBar(QStringLiteral("3D Controls"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setIconSize(QSize(16, 16));

    auto addViewBtn = [&](const QString& label, const QString& presetName) {
        QAction* act = toolbar->addAction(label);
        connect(act, &QAction::triggered, this, [this, presetName]() {
            m_view->setViewPreset(presetName);
        });
        return act;
    };
    addViewBtn(QStringLiteral("Iso"), QStringLiteral("Isometric"));
    addViewBtn(QStringLiteral("Top"), QStringLiteral("Top"));
    addViewBtn(QStringLiteral("Bottom"), QStringLiteral("Bottom"));
    addViewBtn(QStringLiteral("Flip"), QStringLiteral("Flip Board"));

    QAction* fitAct = toolbar->addAction(QStringLiteral("Fit"));
    fitAct->setProperty("themeIconPath", QStringLiteral(":/icons/view_zoom_components.svg"));
    fitAct->setToolTip(QStringLiteral("Fit board to viewport (F)"));
    connect(fitAct, &QAction::triggered, this, [this]() { m_view->fitBoard(); });

    QAction* resetAct = toolbar->addAction(QStringLiteral("Reset"));
    resetAct->setToolTip(QStringLiteral("Reset camera (R)"));
    connect(resetAct, &QAction::triggered, this, [this]() { m_view->resetCamera(); });

    toolbar->addSeparator();

    QComboBox* projection = new QComboBox(this);
    projection->addItems({QStringLiteral("Perspective"), QStringLiteral("Orthographic")});
    const QString savedProjection =
        ConfigManager::instance().toolProperty("PCB3DView", "ProjectionMode", "Perspective").toString();
    const QString initialProjection =
        (savedProjection.compare("Orthographic", Qt::CaseInsensitive) == 0) ? QStringLiteral("Orthographic")
                                                                            : QStringLiteral("Perspective");
    projection->setCurrentText(initialProjection);
    toolbar->addWidget(projection);
    connect(projection, &QComboBox::currentTextChanged, this, [this](const QString& mode) {
        ConfigManager::instance().setToolProperty("PCB3DView", "ProjectionMode", mode);
        m_view->setOrthographic(mode.compare("Orthographic", Qt::CaseInsensitive) == 0);
    });
    m_view->setOrthographic(initialProjection.compare("Orthographic", Qt::CaseInsensitive) == 0);

    QAction* spinAct = toolbar->addAction(QStringLiteral("Turntable"));
    spinAct->setCheckable(true);
    spinAct->setToolTip(QStringLiteral("Toggle smooth 360° turntable rotation"));
    connect(spinAct, &QAction::toggled, this, [this](bool on) {
        m_view->setViewPreset(on ? QStringLiteral("Spin CW") : QStringLiteral("Spin Stop"));
    });

    toolbar->addSeparator();

    QAction* measureToggle = toolbar->addAction(QStringLiteral("Measure"));
    measureToggle->setProperty("themeIconPath", QStringLiteral(":/icons/tool_measure.svg"));
    measureToggle->setCheckable(true);
    measureToggle->setToolTip(QStringLiteral("Measure distance on board plane (click two points)"));
    connect(measureToggle, &QAction::toggled, this, [this](bool on) {
        m_view->setMeasureMode(on);
        if (m_measureLabel) {
            m_measureLabel->setText(on ? QStringLiteral("Measure: pick first point")
                                       : QStringLiteral("Measure: off"));
        }
    });

    QAction* drcToggle = toolbar->addAction(QStringLiteral("DRC"));
    drcToggle->setProperty("themeIconPath", QStringLiteral(":/icons/tool_drc.svg"));
    drcToggle->setCheckable(true);
    drcToggle->setToolTip(QStringLiteral("Overlay 3D DRC violation markers"));
    QPointer<QGraphicsScene> safeScene(scene);
    connect(drcToggle, &QAction::toggled, this, [this, safeScene](bool on) {
        if (on && safeScene) {
            PCBDRC drc;
            drc.runQuickCheck(safeScene.data());
            m_view->setDrcViolations(drc.violations());
            m_view->setShowDrcMarkers(true);
        } else {
            m_view->setShowDrcMarkers(false);
        }
    });

    QAction* collisionCheck = toolbar->addAction(QStringLiteral("Collisions"));
    collisionCheck->setProperty("themeIconPath", QStringLiteral(":/icons/tool_check.svg"));
    collisionCheck->setToolTip(QStringLiteral("Check 3D component body overlaps"));
    connect(collisionCheck, &QAction::triggered, this, [this]() {
        const int pairs = m_view->detectComponentCollisions();
        if (m_collisionLabel) {
            if (pairs > 0) {
                m_collisionLabel->setText(QStringLiteral("Collisions: %1 pair(s)").arg(pairs));
                m_collisionLabel->setStyleSheet(
                    QStringLiteral("color: %1; font-weight: 700;").arg(PcbDialogStyle::statusErrorColor()));
                statusBar()->showMessage(
                    QStringLiteral("Component collision check: %1 overlapping pair(s) found").arg(pairs), 8000);
            } else {
                m_collisionLabel->setText(QStringLiteral("Collisions: none"));
                m_collisionLabel->setStyleSheet(
                    QStringLiteral("color: %1; font-weight: 700;").arg(PcbDialogStyle::statusSuccessColor()));
                statusBar()->showMessage(QStringLiteral("Component collision check: no overlaps"), 8000);
            }
        }
    });

    toolbar->addSeparator();

    QAction* shot = toolbar->addAction(QStringLiteral("Snapshot"));
    shot->setToolTip(QStringLiteral("Export high-resolution 3D PNG/JPG render"));
    connect(shot, &QAction::triggered, this, [this]() {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Export 3D Snapshot"));
        QFormLayout form(&dlg);
        QSpinBox* wSpin = new QSpinBox(&dlg);
        wSpin->setRange(320, 8192);
        wSpin->setValue(std::max(320, m_view->width() * 2));
        QSpinBox* hSpin = new QSpinBox(&dlg);
        hSpin->setRange(240, 8192);
        hSpin->setValue(std::max(240, m_view->height() * 2));
        QComboBox* fmtCombo = new QComboBox(&dlg);
        fmtCombo->addItem(QStringLiteral("PNG (*.png)"), QStringLiteral("PNG"));
        fmtCombo->addItem(QStringLiteral("JPG (*.jpg)"), QStringLiteral("JPG"));
        QCheckBox* transparentBg = new QCheckBox(QStringLiteral("Transparent background (PNG)"), &dlg);
        transparentBg->setChecked(false);
        connect(fmtCombo, &QComboBox::currentTextChanged, &dlg, [fmtCombo, transparentBg]() {
            const bool png = (fmtCombo->currentData().toString() == "PNG");
            transparentBg->setEnabled(png);
            if (!png) transparentBg->setChecked(false);
        });
        form.addRow(QStringLiteral("Width:"), wSpin);
        form.addRow(QStringLiteral("Height:"), hSpin);
        form.addRow(QStringLiteral("Format:"), fmtCombo);
        form.addRow(QString(), transparentBg);
        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form.addRow(bb);
        if (dlg.exec() != QDialog::Accepted) return;

        const QString fmt = fmtCombo->currentData().toString();
        const QString filter = (fmt == "PNG") ? QStringLiteral("PNG (*.png)") : QStringLiteral("JPG (*.jpg)");
        QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Save 3D Snapshot"), QString(), filter);
        if (path.isEmpty()) return;
        if (fmt == "PNG" && !path.endsWith(".png", Qt::CaseInsensitive)) path += QStringLiteral(".png");
        if (fmt == "JPG" && !path.endsWith(".jpg", Qt::CaseInsensitive) && !path.endsWith(".jpeg", Qt::CaseInsensitive)) {
            path += QStringLiteral(".jpg");
        }

        const bool wantTransparent = (fmt == "PNG" && transparentBg->isChecked());
        if (wantTransparent) m_view->setBackdropEnabled(false);
        QImage img = m_view->grabFramebuffer();
        if (wantTransparent) m_view->setBackdropEnabled(true);
        if (img.isNull()) return;
        const QSize targetSize(wSpin->value(), hSpin->value());
        if (img.size() != targetSize) {
            img = img.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        if (!img.save(path, fmt.toUtf8().constData())) {
            statusBar()->showMessage(QStringLiteral("Failed to save snapshot: ") + path, 6000);
            return;
        }
        statusBar()->showMessage(QStringLiteral("Snapshot saved: ") + path, 6000);
    });

    QAction* exportMCAD = toolbar->addAction(QStringLiteral("Export MCAD"));
    exportMCAD->setToolTip(QStringLiteral("Export STEP or VRML 3D assembly"));
    connect(exportMCAD, &QAction::triggered, this, [this]() {
        QDialog dlg(this);
        dlg.setWindowTitle(QStringLiteral("Export MCAD"));
        QFormLayout form(&dlg);
        QComboBox* fmt = new QComboBox(&dlg);
        fmt->addItem(QStringLiteral("STEP Wireframe (*.step)"), QStringLiteral("STEP"));
        fmt->addItem(QStringLiteral("VRML Assembly (*.wrl)"), QStringLiteral("VRML"));
        form.addRow(QStringLiteral("Format:"), fmt);
        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form.addRow(bb);
        if (dlg.exec() != QDialog::Accepted) return;
        const QString kind = fmt->currentData().toString();
        const QString filter = (kind == "STEP") ? QStringLiteral("STEP Files (*.step *.stp)")
                                                : QStringLiteral("VRML Files (*.wrl)");
        QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export MCAD"), QStringLiteral("Board"), filter);
        if (path.isEmpty()) return;
        if (kind == "STEP" && !path.endsWith(".step", Qt::CaseInsensitive) && !path.endsWith(".stp", Qt::CaseInsensitive)) {
            path += QStringLiteral(".step");
        } else if (kind == "VRML" && !path.endsWith(".wrl", Qt::CaseInsensitive)) {
            path += QStringLiteral(".wrl");
        }
        QString err;
        const bool ok = (kind == "STEP")
            ? MCADExporter::exportSTEPWireframe(m_scene, path, &err)
            : MCADExporter::exportVRMLAssembly(m_scene, path, &err);
        if (!ok) {
            QDialog errDlg(this);
            errDlg.setWindowTitle(QStringLiteral("MCAD Export Failed"));
            QVBoxLayout lay(&errDlg);
            lay.addWidget(new QLabel(err.isEmpty() ? QStringLiteral("Failed to export MCAD file.") : err, &errDlg));
            QDialogButtonBox* okBtn = new QDialogButtonBox(QDialogButtonBox::Ok, &errDlg);
            connect(okBtn, &QDialogButtonBox::accepted, &errDlg, &QDialog::accept);
            lay.addWidget(okBtn);
            errDlg.exec();
            return;
        }
        statusBar()->showMessage(QStringLiteral("MCAD exported: ") + path, 6000);
    });

    // =========================================================================
    // Left Dock: 3D Component Explorer
    // =========================================================================
    QDockWidget* compDock = new QDockWidget(QStringLiteral("Components"), this);
    compDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    QWidget* compPanel = new QWidget(compDock);
    compPanel->setMinimumWidth(210);
    compPanel->setMaximumWidth(280);
    QVBoxLayout* compLay = new QVBoxLayout(compPanel);
    compLay->setContentsMargins(8, 8, 8, 8);
    compLay->setSpacing(6);

    m_compSearch = new QLineEdit(compPanel);
    m_compSearch->setPlaceholderText(QStringLiteral("Filter components..."));
    m_compSearch->setClearButtonEnabled(true);
    compLay->addWidget(m_compSearch);
    connect(m_compSearch, &QLineEdit::textChanged, this, &PCB3DWindow::filterComponentTree);

    m_compTree = new QTreeWidget(compPanel);
    m_compTree->setHeaderLabels({QStringLiteral("Ref"), QStringLiteral("Package"), QStringLiteral("Side")});
    m_compTree->setRootIsDecorated(false);
    m_compTree->setAlternatingRowColors(false);
    m_compTree->setUniformRowHeights(true);
    m_compTree->header()->setStretchLastSection(false);
    m_compTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_compTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_compTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    compLay->addWidget(m_compTree, 1);

    connect(m_compTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item) return;
        const QUuid id = item->data(0, Qt::UserRole).toUuid();
        if (!id.isNull()) {
            m_view->setSelectedComponent(id);
            m_view->focusComponent(id);
            emit componentPicked(id);
        }
    });

    QHBoxLayout* compFooter = new QHBoxLayout();
    compFooter->setContentsMargins(0, 0, 0, 0);
    m_compCountLabel = new QLabel(QStringLiteral("0 parts"), compPanel);
    QPushButton* fitAllBtn = new QPushButton(QStringLiteral("Fit Board"), compPanel);
    connect(fitAllBtn, &QPushButton::clicked, this, [this]() { m_view->fitBoard(); });
    compFooter->addWidget(m_compCountLabel, 1);
    compFooter->addWidget(fitAllBtn);
    compLay->addLayout(compFooter);

    compDock->setWidget(compPanel);
    addDockWidget(Qt::LeftDockWidgetArea, compDock);

    // =========================================================================
    // Right Dock: Tabbed 3D Studio Panel (Finish | Stage | Inspect)
    // =========================================================================
    QDockWidget* studioDock = new QDockWidget(QStringLiteral("3D Studio"), this);
    studioDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    QTabWidget* tabs = new QTabWidget(studioDock);
    tabs->setMinimumWidth(260);
    tabs->setMaximumWidth(320);

    auto makeTabScroll = [&](QWidget*& innerOut, QVBoxLayout*& layOut) {
        QScrollArea* scroll = new QScrollArea(tabs);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        innerOut = new QWidget(scroll);
        layOut = new QVBoxLayout(innerOut);
        layOut->setContentsMargins(10, 10, 10, 10);
        layOut->setSpacing(8);
        scroll->setWidget(innerOut);
        return scroll;
    };

    // --- Tab 1: Finish & Layers ---
    QWidget* finishPage = nullptr;
    QVBoxLayout* fv = nullptr;
    QScrollArea* finishScroll = makeTabScroll(finishPage, fv);

    fv->addWidget(makeSectionLabel(QStringLiteral("Board Finish Presets"), finishPage));
    QGridLayout* presetGrid = new QGridLayout();
    presetGrid->setSpacing(5);
    struct FinishPresetDef { const char* name; const char* shortLabel; QColor swatch; };
    const FinishPresetDef presets[] = {
        {"Classic Green (ENIG)",  "Green ENIG",   QColor(32, 116, 68)},
        {"Matte Black (ENIG)",    "Matte Black",  QColor(28, 31, 36)},
        {"Royal Blue (HASL)",     "Royal Blue",   QColor(24, 72, 142)},
        {"Crimson Red (ENIG)",    "Crimson Red",  QColor(156, 30, 38)},
        {"Arctic White (HASL)",   "Arctic White", QColor(232, 236, 240)},
        {"OSHPark Purple (ENIG)", "Purple ENIG",  QColor(74, 38, 118)},
        {"Polyimide Flex (Gold)", "Flex Gold",    QColor(186, 122, 28)},
    };
    for (int i = 0; i < int(std::size(presets)); ++i) {
        QPushButton* btn = new QPushButton(QString::fromLatin1(presets[i].shortLabel), finishPage);
        styleColorButton(btn, presets[i].swatch);
        btn->setCursor(Qt::PointingHandCursor);
        const QString fullName = QString::fromLatin1(presets[i].name);
        connect(btn, &QPushButton::clicked, this, [this, fullName]() {
            m_view->applyBoardFinishPreset(fullName);
            syncMaterialSwatches();
        });
        presetGrid->addWidget(btn, i / 2, i % 2);
    }
    fv->addLayout(presetGrid);

    fv->addWidget(makeSectionLabel(QStringLiteral("Surface Plating"), finishPage));
    m_finishCombo = new QComboBox(finishPage);
    m_finishCombo->addItems({
        QStringLiteral("ENIG Gold"),
        QStringLiteral("HASL Silver"),
        QStringLiteral("OSP Copper"),
        QStringLiteral("Immersion Tin")
    });
    fv->addWidget(m_finishCombo);
    connect(m_finishCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        switch (idx) {
        case 1: m_view->setSurfaceFinish(PCB3DView::SurfaceFinish::HASLSilver); break;
        case 2: m_view->setSurfaceFinish(PCB3DView::SurfaceFinish::OSPCopper); break;
        case 3: m_view->setSurfaceFinish(PCB3DView::SurfaceFinish::ImmersionTin); break;
        default: m_view->setSurfaceFinish(PCB3DView::SurfaceFinish::ENIGGold); break;
        }
    });

    fv->addWidget(makeSectionLabel(QStringLiteral("Layer Visibility"), finishPage));
    QGridLayout* layerGrid = new QGridLayout();
    layerGrid->setSpacing(4);
    auto addLayerCheck = [&](int r, int c, const QString& text, bool checked, auto slot) {
        QCheckBox* cb = new QCheckBox(text, finishPage);
        cb->setChecked(checked);
        connect(cb, &QCheckBox::toggled, this, slot);
        layerGrid->addWidget(cb, r, c);
        return cb;
    };
    addLayerCheck(0, 0, QStringLiteral("Board"), true, [this](bool on) { m_view->setShowSubstrate(on); });
    addLayerCheck(0, 1, QStringLiteral("Components"), true, [this](bool on) { m_view->setShowComponents(on); });
    addLayerCheck(1, 0, QStringLiteral("Top Copper"), true, [this](bool on) { m_view->setShowTopCopper(on); });
    addLayerCheck(1, 1, QStringLiteral("Bot Copper"), true, [this](bool on) { m_view->setShowBottomCopper(on); });
    addLayerCheck(2, 0, QStringLiteral("Silkscreen"), true, [this](bool on) { m_view->setShowSilkscreen(on); });
    addLayerCheck(2, 1, QStringLiteral("Grid"), false, [this](bool on) { m_view->setShowGrid(on); });
    fv->addLayout(layerGrid);

    fv->addWidget(makeSectionLabel(QStringLiteral("Opacity & X-Ray"), finishPage));
    auto addPercentSlider = [&](QVBoxLayout* targetLay, QWidget* host, const QString& title,
                                int minV, int maxV, int initV, auto onChange) {
        QHBoxLayout* hdr = new QHBoxLayout();
        hdr->setContentsMargins(0, 0, 0, 0);
        QLabel* nameLbl = new QLabel(title, host);
        QLabel* valLbl = new QLabel(QStringLiteral("%1%").arg(initV), host);
        valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hdr->addWidget(nameLbl);
        hdr->addWidget(valLbl);
        targetLay->addLayout(hdr);
        QSlider* sl = new QSlider(Qt::Horizontal, host);
        sl->setRange(minV, maxV);
        sl->setValue(initV);
        targetLay->addWidget(sl);
        connect(sl, &QSlider::valueChanged, this, [valLbl, onChange](int v) {
            valLbl->setText(QStringLiteral("%1%").arg(v));
            onChange(v);
        });
        return sl;
    };

    const int savedMaskAlpha = std::clamp(
        ConfigManager::instance().toolProperty("PCB3DView", "MaskAlpha", 100).toInt(), 5, 100);
    addPercentSlider(fv, finishPage, QStringLiteral("Soldermask"), 5, 100, savedMaskAlpha, [this](int v) {
        ConfigManager::instance().setToolProperty("PCB3DView", "MaskAlpha", v);
        m_view->setSoldermaskAlpha(float(v) / 100.0f);
    });
    m_view->setSoldermaskAlpha(float(savedMaskAlpha) / 100.0f);

    addPercentSlider(fv, finishPage, QStringLiteral("Board X-Ray"), 5, 100, 100, [this](int v) {
        m_view->setSubstrateAlpha(float(v) / 100.0f);
    });
    addPercentSlider(fv, finishPage, QStringLiteral("Components"), 10, 100, 100, [this](int v) {
        m_view->setComponentAlpha(float(v) / 100.0f);
    });

    fv->addWidget(makeSectionLabel(QStringLiteral("Custom Colors"), finishPage));
    auto addColorRow = [&](const QString& label, const QColor& initial, auto applyFn) -> QPushButton* {
        QHBoxLayout* rh = new QHBoxLayout();
        rh->setContentsMargins(0, 0, 0, 0);
        QLabel* l = new QLabel(label, finishPage);
        QPushButton* b = new QPushButton(initial.name().toUpper(), finishPage);
        b->setMinimumWidth(78);
        styleColorButton(b, initial);
        connect(b, &QPushButton::clicked, this, [this, b, applyFn]() {
            const QColor c = QColorDialog::getColor(Qt::white, this, QStringLiteral("Select Color"));
            if (!c.isValid()) return;
            b->setText(c.name().toUpper());
            styleColorButton(b, c);
            applyFn(c);
        });
        rh->addWidget(l);
        rh->addStretch();
        rh->addWidget(b);
        fv->addLayout(rh);
        return b;
    };
    m_maskColorBtn = addColorRow(QStringLiteral("Soldermask"), m_view->soldermaskColor(),
                                 [this](const QColor& c) { m_view->setSoldermaskColor(c); });
    m_silkColorBtn = addColorRow(QStringLiteral("Silkscreen"), m_view->silkscreenColor(),
                                 [this](const QColor& c) { m_view->setSilkscreenColor(c); });
    m_cuTopColorBtn = addColorRow(QStringLiteral("Copper Top"), m_view->copperTopColor(),
                                  [this](const QColor& c) { m_view->setCopperTopColor(c); });
    m_cuBotColorBtn = addColorRow(QStringLiteral("Copper Bottom"), m_view->copperBottomColor(),
                                  [this](const QColor& c) { m_view->setCopperBottomColor(c); });
    m_compColorBtn = addColorRow(QStringLiteral("Component Body"), m_view->componentColor(),
                                 [this](const QColor& c) { m_view->setComponentColor(c); });
    fv->addStretch();
    tabs->addTab(finishScroll, QStringLiteral("Finish"));

    // --- Tab 2: Stage & Lighting ---
    QWidget* stagePage = nullptr;
    QVBoxLayout* sv = nullptr;
    QScrollArea* stageScroll = makeTabScroll(stagePage, sv);

    sv->addWidget(makeSectionLabel(QStringLiteral("Studio Environment"), stagePage));
    m_envCombo = new QComboBox(stagePage);
    m_envCombo->addItems({
        QStringLiteral("Studio Dark"),
        QStringLiteral("Clean Light"),
        QStringLiteral("Blueprint"),
        QStringLiteral("Warm Bench"),
        QStringLiteral("Darkroom")
    });
    sv->addWidget(m_envCombo);
    connect(m_envCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        m_userPickedEnv = true;
        m_view->setEnvironmentPreset(static_cast<PCB3DView::EnvironmentPreset>(idx));
    });

    QCheckBox* pbrCheck = new QCheckBox(QStringLiteral("Enhanced PBR + ACES Tone Map"), stagePage);
    pbrCheck->setChecked(true);
    sv->addWidget(pbrCheck);
    connect(pbrCheck, &QCheckBox::toggled, this, [this](bool on) { m_view->setEnhancedLighting(on); });

    sv->addWidget(makeSectionLabel(QStringLiteral("Key Light Rig"), stagePage));
    auto addUnitSlider = [&](const QString& title, int minV, int maxV, int initV,
                             const QString& suffix, auto onChange) {
        QHBoxLayout* hdr = new QHBoxLayout();
        hdr->setContentsMargins(0, 0, 0, 0);
        QLabel* nameLbl = new QLabel(title, stagePage);
        QLabel* valLbl = new QLabel(QString::number(initV) + suffix, stagePage);
        valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hdr->addWidget(nameLbl);
        hdr->addWidget(valLbl);
        sv->addLayout(hdr);
        QSlider* sl = new QSlider(Qt::Horizontal, stagePage);
        sl->setRange(minV, maxV);
        sl->setValue(initV);
        sv->addWidget(sl);
        connect(sl, &QSlider::valueChanged, this, [valLbl, suffix, onChange](int v) {
            valLbl->setText(QString::number(v) + suffix);
            onChange(v);
        });
        return sl;
    };
    addUnitSlider(QStringLiteral("Light Azimuth"), 0, 360, 325, QStringLiteral("°"), [this](int v) {
        m_view->setLightAzimuth(float(v));
    });
    addUnitSlider(QStringLiteral("Light Elevation"), 15, 85, 55, QStringLiteral("°"), [this](int v) {
        m_view->setLightElevation(float(v));
    });
    {
        QHBoxLayout* hdr = new QHBoxLayout();
        hdr->setContentsMargins(0, 0, 0, 0);
        QLabel* nameLbl = new QLabel(QStringLiteral("Exposure"), stagePage);
        QLabel* valLbl = new QLabel(QStringLiteral("1.08×"), stagePage);
        valLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        hdr->addWidget(nameLbl);
        hdr->addWidget(valLbl);
        sv->addLayout(hdr);
        QSlider* expSl = new QSlider(Qt::Horizontal, stagePage);
        expSl->setRange(50, 200);
        expSl->setValue(108);
        sv->addWidget(expSl);
        connect(expSl, &QSlider::valueChanged, this, [this, valLbl](int v) {
            const float f = float(v) / 100.0f;
            valLbl->setText(QStringLiteral("%1×").arg(f, 0, 'f', 2));
            m_view->setExposure(f);
        });
    }

    sv->addWidget(makeSectionLabel(QStringLiteral("Viewport Options"), stagePage));
    auto addStageCheck = [&](const QString& label, bool checked, auto slot) {
        QCheckBox* cb = new QCheckBox(label, stagePage);
        cb->setChecked(checked);
        sv->addWidget(cb);
        connect(cb, &QCheckBox::toggled, this, slot);
        return cb;
    };
    addStageCheck(QStringLiteral("Frustum Culling"), true, [this](bool on) { m_view->setFrustumCullingEnabled(on); });
    addStageCheck(QStringLiteral("Hover Component Info"), true, [this](bool on) { m_view->setHoverInfoEnabled(on); });
    addStageCheck(QStringLiteral("Performance Stats HUD"), false, [this](bool on) { m_view->setShowStats(on); });
    addStageCheck(QStringLiteral("Selected Items Only"), false, [this](bool on) { m_view->setSelectedOnly(on); });

    const bool savedSpaceMouse = ConfigManager::instance()
                                     .toolProperty("PCB3DView", "SpaceMouseEnabled", false)
                                     .toBool();
    QCheckBox* spaceMouseCb = addStageCheck(QStringLiteral("SpaceMouse 3D Controller"), savedSpaceMouse, [this](bool on) {
        ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", on);
        if (!m_view->setSpaceMouseEnabled(on) && on) {
            ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", false);
        }
    });
    if (!m_view->setSpaceMouseEnabled(savedSpaceMouse) && savedSpaceMouse) {
        spaceMouseCb->blockSignals(true);
        spaceMouseCb->setChecked(false);
        spaceMouseCb->blockSignals(false);
        ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", false);
    }
    sv->addStretch();
    tabs->addTab(stageScroll, QStringLiteral("Stage"));

    // --- Tab 3: Inspect & Cut ---
    QWidget* inspectPage = nullptr;
    QVBoxLayout* iv = nullptr;
    QScrollArea* inspectScroll = makeTabScroll(inspectPage, iv);

    iv->addWidget(makeSectionLabel(QStringLiteral("Exploded Stackup"), inspectPage));
    const int savedExplodePct = std::clamp(
        ConfigManager::instance().toolProperty("PCB3DView", "ExplodePercent", 0).toInt(), 0, 100);
    QSlider* explodeSl = addPercentSlider(iv, inspectPage, QStringLiteral("Layer Separation"), 0, 100, savedExplodePct,
                                          [this](int v) {
                                              ConfigManager::instance().setToolProperty("PCB3DView", "ExplodePercent", v);
                                              m_view->setExplodeAmount(float(v) * 0.30f);
                                          });
    m_view->setExplodeAmount(float(savedExplodePct) * 0.30f);
    {
        QHBoxLayout* expBtns = new QHBoxLayout();
        for (int pct : {0, 35, 70, 100}) {
            QPushButton* b = new QPushButton(QStringLiteral("%1%").arg(pct), inspectPage);
            connect(b, &QPushButton::clicked, explodeSl, [explodeSl, pct]() { explodeSl->setValue(pct); });
            expBtns->addWidget(b);
        }
        iv->addLayout(expBtns);
    }

    iv->addWidget(makeSectionLabel(QStringLiteral("Cross-Section Clip Plane"), inspectPage));
    QHBoxLayout* clipRow = new QHBoxLayout();
    QComboBox* clipAxisBox = new QComboBox(inspectPage);
    clipAxisBox->addItems({QStringLiteral("Off"), QStringLiteral("X Axis"), QStringLiteral("Y Axis"), QStringLiteral("Z Axis")});
    QCheckBox* clipInvert = new QCheckBox(QStringLiteral("Invert"), inspectPage);
    clipInvert->setEnabled(false);
    clipRow->addWidget(clipAxisBox, 1);
    clipRow->addWidget(clipInvert);
    iv->addLayout(clipRow);

    QSlider* clipSlider = new QSlider(Qt::Horizontal, inspectPage);
    clipSlider->setRange(0, 100);
    clipSlider->setValue(50);
    clipSlider->setEnabled(false);
    iv->addWidget(clipSlider);

    auto applyClip = [this, clipAxisBox, clipSlider, clipInvert]() {
        const int idx = clipAxisBox->currentIndex();
        clipSlider->setEnabled(idx > 0);
        clipInvert->setEnabled(idx > 0);
        m_view->setClipPlane(idx, float(clipSlider->value()) / 100.0f, clipInvert->isChecked());
    };
    connect(clipAxisBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [applyClip](int) { applyClip(); });
    connect(clipSlider, &QSlider::valueChanged, this, [applyClip](int) { applyClip(); });
    connect(clipInvert, &QCheckBox::toggled, this, [applyClip](bool) { applyClip(); });

    iv->addWidget(makeSectionLabel(QStringLiteral("Net Isolation"), inspectPage));
    m_netCombo = new QComboBox(inspectPage);
    iv->addWidget(m_netCombo);
    connect(m_netCombo, &QComboBox::currentTextChanged, this, [this](const QString& n) {
        m_view->setNetFilter(n == "All Nets" ? QString() : n);
    });

    iv->addWidget(makeSectionLabel(QStringLiteral("Camera Bookmarks"), inspectPage));
    QGridLayout* bmGrid = new QGridLayout();
    bmGrid->setSpacing(4);
    for (int slot = 1; slot <= 6; ++slot) {
        QPushButton* loadBtn = new QPushButton(QStringLiteral("View %1").arg(slot), inspectPage);
        loadBtn->setToolTip(QStringLiteral("Load camera bookmark %1 (key %1)").arg(slot));
        connect(loadBtn, &QPushButton::clicked, this, [this, slot]() { m_view->loadViewBookmark(slot); });
        QPushButton* saveBtn = new QPushButton(QStringLiteral("Save"), inspectPage);
        saveBtn->setFixedWidth(48);
        saveBtn->setToolTip(QStringLiteral("Save current camera to slot %1 (Ctrl+%1)").arg(slot));
        connect(saveBtn, &QPushButton::clicked, this, [this, slot]() { m_view->saveViewBookmark(slot); });
        bmGrid->addWidget(loadBtn, (slot - 1) / 2, ((slot - 1) % 2) * 2);
        bmGrid->addWidget(saveBtn, (slot - 1) / 2, ((slot - 1) % 2) * 2 + 1);
    }
    iv->addLayout(bmGrid);

    iv->addWidget(makeSectionLabel(QStringLiteral("Inspection Status"), inspectPage));
    m_collisionLabel = new QLabel(QStringLiteral("Collisions: not checked"), inspectPage);
    m_measureLabel = new QLabel(QStringLiteral("Measure: off"), inspectPage);
    QPushButton* clearMeasureBtn = new QPushButton(QStringLiteral("Clear Measurement"), inspectPage);
    connect(clearMeasureBtn, &QPushButton::clicked, this, [this]() {
        m_view->clearMeasurement();
        if (m_measureLabel) m_measureLabel->setText(QStringLiteral("Measure: cleared"));
    });
    iv->addWidget(m_collisionLabel);
    iv->addWidget(m_measureLabel);
    iv->addWidget(clearMeasureBtn);
    iv->addStretch();
    tabs->addTab(inspectScroll, QStringLiteral("Inspect"));

    studioDock->setWidget(tabs);
    addDockWidget(Qt::RightDockWidgetArea, studioDock);

    // Add dock visibility toggles to toolbar
    toolbar->addSeparator();
    QAction* toggleCompDock = compDock->toggleViewAction();
    toggleCompDock->setText(QStringLiteral("Parts"));
    toolbar->addAction(toggleCompDock);
    QAction* toggleStudioDock = studioDock->toggleViewAction();
    toggleStudioDock->setText(QStringLiteral("Studio"));
    toolbar->addAction(toggleStudioDock);

    connect(m_view, &PCB3DView::measurementUpdated, this, [this](double mm) {
        if (!m_measureLabel) return;
        if (mm < 0.0) m_measureLabel->setText(QStringLiteral("Measure: pick second point"));
        else m_measureLabel->setText(QStringLiteral("Measure: %1 mm").arg(mm, 0, 'f', 3));
    });

    refreshNetList();
    refreshComponentList();
    m_sceneRefreshTimer = new QTimer(this);
    m_sceneRefreshTimer->setSingleShot(true);
    m_sceneRefreshTimer->setInterval(200);
    connect(m_sceneRefreshTimer, &QTimer::timeout, this, [this]() {
        refreshNetList();
        refreshComponentList();
    });
    if (m_scene) {
        connect(m_scene, &QGraphicsScene::changed, this, [this](const QList<QRectF>&) {
            if (m_sceneRefreshTimer && !m_sceneRefreshTimer->isActive()) {
                m_sceneRefreshTimer->start();
            }
        });
    }

    applyTheme();
}

PCB3DWindow::~PCB3DWindow() {
    ThemeManager::instance().unregisterThemeCallback(this);
}

void PCB3DWindow::syncMaterialSwatches() {
    if (!m_view) return;
    if (m_maskColorBtn) {
        m_maskColorBtn->setText(m_view->soldermaskColor().name().toUpper());
        styleColorButton(m_maskColorBtn, m_view->soldermaskColor());
    }
    if (m_silkColorBtn) {
        m_silkColorBtn->setText(m_view->silkscreenColor().name().toUpper());
        styleColorButton(m_silkColorBtn, m_view->silkscreenColor());
    }
    if (m_finishCombo) {
        m_finishCombo->blockSignals(true);
        m_finishCombo->setCurrentIndex(int(m_view->surfaceFinish()));
        m_finishCombo->blockSignals(false);
    }
}

void PCB3DWindow::updateView() {
    refreshNetList();
    refreshComponentList();
    if (m_view) m_view->updateScene();
}

void PCB3DWindow::setSubstrateAlpha(float alpha) {
    if (m_view) m_view->setSubstrateAlpha(alpha);
}

void PCB3DWindow::setComponentAlpha(float alpha) {
    if (m_view) m_view->setComponentAlpha(alpha);
}

void PCB3DWindow::setShowCopper(bool enabled) {
    if (m_view) m_view->setShowCopper(enabled);
}

void PCB3DWindow::setShowBottomCopper(bool enabled) {
    if (m_view) m_view->setShowBottomCopper(enabled);
}

void PCB3DWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    updateView();
    if (m_view) {
        m_view->fitBoard();
    }
}

void PCB3DWindow::closeEvent(QCloseEvent* event) {
    QMainWindow::closeEvent(event);
}

void PCB3DWindow::refreshNetList() {
    if (!m_scene || !m_netCombo) return;
    const QString current = m_netCombo->currentText();
    QSet<QString> nets;
    for (QGraphicsItem* item : m_scene->items()) {
        PCBItem* pcb = dynamic_cast<PCBItem*>(item);
        if (!pcb) continue;
        const QString net = pcb->netName();
        if (!net.isEmpty() && net != "No Net") nets.insert(net);
    }
    QStringList list = nets.values();
    std::sort(list.begin(), list.end(), [](const QString& a, const QString& b) {
        return a.localeAwareCompare(b) < 0;
    });
    m_netCombo->blockSignals(true);
    m_netCombo->clear();
    m_netCombo->addItem(QStringLiteral("All Nets"));
    m_netCombo->addItems(list);
    int idx = m_netCombo->findText(current);
    if (idx < 0) idx = 0;
    m_netCombo->setCurrentIndex(idx);
    m_netCombo->blockSignals(false);
}

void PCB3DWindow::refreshComponentList() {
    if (!m_scene || !m_compTree) return;
    struct CompRow { QString ref; QString pkg; QString side; QUuid id; };
    QList<CompRow> comps;
    for (QGraphicsItem* item : m_scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            const QString pkg = comp->componentType().isEmpty() ? comp->value() : comp->componentType();
            const QString side = (comp->layer() == 1)
                                     ? QStringLiteral("Bot")
                                     : QStringLiteral("Top");
            comps.append({comp->name(), pkg, side, comp->id()});
        }
    }
    std::sort(comps.begin(), comps.end(), [](const CompRow& a, const CompRow& b) {
        return a.ref.localeAwareCompare(b.ref) < 0;
    });

    m_compTree->blockSignals(true);
    m_compTree->clear();
    for (const auto& c : comps) {
        QTreeWidgetItem* row = new QTreeWidgetItem(m_compTree);
        row->setText(0, c.ref);
        row->setText(1, c.pkg);
        row->setText(2, c.side);
        row->setData(0, Qt::UserRole, QVariant::fromValue(c.id));
    }
    m_compTree->blockSignals(false);
    if (m_compCountLabel) {
        m_compCountLabel->setText(QStringLiteral("%1 parts").arg(comps.size()));
    }
    if (m_compSearch && !m_compSearch->text().isEmpty()) {
        filterComponentTree(m_compSearch->text());
    }
}

void PCB3DWindow::filterComponentTree(const QString& text) {
    if (!m_compTree) return;
    const QString needle = text.trimmed();
    for (int i = 0; i < m_compTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_compTree->topLevelItem(i);
        const bool match = needle.isEmpty()
            || item->text(0).contains(needle, Qt::CaseInsensitive)
            || item->text(1).contains(needle, Qt::CaseInsensitive)
            || item->text(2).contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void PCB3DWindow::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEng = theme && theme->type() == PCBTheme::Engineering;
    const QString winBg = theme ? theme->windowBackground().name() : QStringLiteral("#10151b");
    const QString panelBg = theme ? theme->panelBackground().name() : QStringLiteral("#151b22");
    const QString border = theme ? theme->panelBorder().name() : QStringLiteral("#2c3642");
    const QString text = theme ? theme->textColor().name() : QStringLiteral("#d0d7de");
    const QString textSec = theme ? theme->textSecondary().name() : QStringLiteral("#9fb0c0");
    const QString accent = theme ? theme->accentColor().name() : QStringLiteral("#2563eb");
    const QString accentFg = PcbDialogStyle::accentForeground(theme);
    const QString btnBg = isLight ? QStringLiteral("#ffffff")
                                  : (theme ? theme->panelBackground().lighter(120).name() : QStringLiteral("#1f2933"));
    const QString btnHover = isLight ? QStringLiteral("#f1f5f9")
                                     : (theme ? theme->panelBorder().lighter(120).name() : QStringLiteral("#2a3542"));
    const QString inputBg = isLight ? QStringLiteral("#ffffff") : winBg;

    setStyleSheet(QStringLiteral(
        "QMainWindow#PCB3DWindow { background: %1; color: %4; }"
        "QMainWindow#PCB3DWindow QToolBar { background: %2; border-bottom: 1px solid %3; spacing: 5px; padding: 5px 8px; }"
        "QMainWindow#PCB3DWindow QToolButton { color: %4; background: %6; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; font-weight: 500; }"
        "QMainWindow#PCB3DWindow QToolButton:hover { background: %7; border-color: %5; }"
        "QMainWindow#PCB3DWindow QToolButton:checked { background: %5; color: %8; border-color: %5; }"
        "QMainWindow#PCB3DWindow QDockWidget { color: %4; titlebar-close-icon: none; }"
        "QMainWindow#PCB3DWindow QDockWidget::title { background: %2; color: %4; padding: 6px 10px; border-bottom: 1px solid %3; font-weight: 600; }"
        "QMainWindow#PCB3DWindow QTabWidget::pane { background: %2; border: 1px solid %3; border-top: none; }"
        "QMainWindow#PCB3DWindow QTabBar::tab { background: %1; color: %9; border: 1px solid %3; padding: 6px 12px; margin-right: 2px; border-top-left-radius: 4px; border-top-right-radius: 4px; }"
        "QMainWindow#PCB3DWindow QTabBar::tab:selected { background: %2; color: %4; border-bottom-color: %2; font-weight: 600; }"
        "QMainWindow#PCB3DWindow QScrollArea, QMainWindow#PCB3DWindow QScrollArea > QWidget > QWidget { background: %2; color: %4; }"
        "QMainWindow#PCB3DWindow QLabel#studioSectionLabel { color: %9; font-size: 10px; font-weight: 700; letter-spacing: 0.6px; margin-top: 4px; }"
        "QMainWindow#PCB3DWindow QLineEdit, QMainWindow#PCB3DWindow QComboBox { background: %10; color: %4; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
        "QMainWindow#PCB3DWindow QTreeWidget { background: %10; color: %4; border: 1px solid %3; border-radius: 4px; }"
        "QMainWindow#PCB3DWindow QHeaderView::section { background: %2; color: %9; border: none; border-bottom: 1px solid %3; padding: 4px 6px; font-size: 11px; font-weight: 600; }"
        "QMainWindow#PCB3DWindow QPushButton { background: %6; color: %4; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
        "QMainWindow#PCB3DWindow QPushButton:hover { background: %7; border-color: %5; }"
        "QMainWindow#PCB3DWindow QCheckBox { color: %4; spacing: 6px; }"
    ).arg(winBg, panelBg, border, text, accent, btnBg, btnHover, accentFg, textSec, inputBg));

    // Sync default 3D studio environment with app theme until user manually picks one
    if (!m_userPickedEnv && m_view) {
        const PCB3DView::EnvironmentPreset autoEnv =
            isLight ? PCB3DView::EnvironmentPreset::CleanLight
                    : (isEng ? PCB3DView::EnvironmentPreset::Blueprint
                             : PCB3DView::EnvironmentPreset::StudioDark);
        m_view->setEnvironmentPreset(autoEnv);
        if (m_envCombo) {
            m_envCombo->blockSignals(true);
            m_envCombo->setCurrentIndex(int(autoEnv));
            m_envCombo->blockSignals(false);
        }
    }

    const QColor iconCol = theme ? theme->textColor() : QColor("#d0d7de");
    for (QAction* act : findChildren<QAction*>()) {
        const QString iconPath = act->property("themeIconPath").toString();
        if (!iconPath.isEmpty()) {
            act->setIcon(PcbDialogStyle::tintedIcon(iconPath, iconCol, 16));
        }
    }

    if (statusBar()) {
        statusBar()->setStyleSheet(
            QStringLiteral("QStatusBar { background: %1; color: %2; border-top: 1px solid %3; font-size: 11px; }")
                .arg(panelBg, textSec, border));
    }
}
