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

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QSlider>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>

#include "../items/pcb_item.h"

PCB3DWindow::PCB3DWindow(QGraphicsScene* scene, QWidget* parent)
    : QMainWindow(parent)
    , m_scene(scene) {
    setWindowTitle("PCB 3D Preview - Viora EDA");
    resize(1120, 760);

    m_view = new PCB3DView(this);
    m_view->setScene(scene);
    setCentralWidget(m_view);
    connect(m_view, &PCB3DView::componentPicked, this, &PCB3DWindow::componentPicked);

    setObjectName("PCB3DWindow");
    ThemeManager::instance().registerThemeCallback(this, [this]() { applyTheme(); });
    statusBar()->showMessage(QStringLiteral("1-9 load view · Ctrl+1-9 save view · F fit · R reset"));
    connect(m_view, &PCB3DView::statusUpdated, this, [this](const QString& msg) {
        statusBar()->showMessage(msg, 6000);
    });

    QToolBar* toolbar = addToolBar("3D Controls");
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setIconSize(QSize(16, 16));

    auto addToggle = [&](const QString& name, bool checked, auto slot) {
        QAction* a = toolbar->addAction(name);
        a->setCheckable(true);
        a->setChecked(checked);
        connect(a, &QAction::toggled, this, slot);
        return a;
    };

    toolbar->addWidget(new QLabel("Layers"));
    addToggle("Board", true, [this](bool on) { m_view->setShowSubstrate(on); });
    addToggle("Copper", true, [this](bool on) { m_view->setShowCopper(on); });
    addToggle("Silk", true, [this](bool on) { m_view->setShowSilkscreen(on); });
    addToggle("Grid", false, [this](bool on) { m_view->setShowGrid(on); });
    addToggle("Components", true, [this](bool on) { m_view->setShowComponents(on); });
    addToggle("Enhanced Light", false, [this](bool on) { m_view->setEnhancedLighting(on); });
    addToggle("Stats", false, [this](bool on) { m_view->setShowStats(on); });
    addToggle("Cull", true, [this](bool on) { m_view->setFrustumCullingEnabled(on); });
    addToggle("Hover Info", true, [this](bool on) { m_view->setHoverInfoEnabled(on); });
    toolbar->addSeparator();
    addToggle("Selected Only", false, [this](bool on) { m_view->setSelectedOnly(on); });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Projection"));
    QComboBox* projection = new QComboBox(this);
    projection->addItems({"Perspective", "Orthographic"});
    const QString savedProjection =
        ConfigManager::instance().toolProperty("PCB3DView", "ProjectionMode", "Perspective").toString();
    const QString initialProjection =
        (savedProjection.compare("Orthographic", Qt::CaseInsensitive) == 0) ? "Orthographic" : "Perspective";
    projection->setCurrentText(initialProjection);
    toolbar->addWidget(projection);
    connect(projection, &QComboBox::currentTextChanged, this, [this](const QString& mode) {
        ConfigManager::instance().setToolProperty("PCB3DView", "ProjectionMode", mode);
        m_view->setOrthographic(mode.compare("Orthographic", Qt::CaseInsensitive) == 0);
    });
    m_view->setOrthographic(initialProjection.compare("Orthographic", Qt::CaseInsensitive) == 0);

    const bool savedSpaceMouse = ConfigManager::instance()
                                     .toolProperty("PCB3DView", "SpaceMouseEnabled", false)
                                     .toBool();
    QAction* spaceMouse = addToggle("SpaceMouse", savedSpaceMouse, [this](bool on) {
        ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", on);
        if (!m_view->setSpaceMouseEnabled(on) && on) {
            ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", false);
        }
    });
    if (!m_view->setSpaceMouseEnabled(savedSpaceMouse) && savedSpaceMouse) {
        spaceMouse->blockSignals(true);
        spaceMouse->setChecked(false);
        spaceMouse->blockSignals(false);
        ConfigManager::instance().setToolProperty("PCB3DView", "SpaceMouseEnabled", false);
    }
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("View"));
    QComboBox* preset = new QComboBox(this);
    preset->addItems({"Isometric", "Top", "Bottom", "Front", "Back", "Flip Board", "Spin CW", "Spin CCW", "Spin Stop"});
    preset->setCurrentText("Isometric");
    toolbar->addWidget(preset);
    connect(preset, &QComboBox::currentTextChanged, this, [this](const QString& p) {
        m_view->setViewPreset(p);
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Net"));
    m_netCombo = new QComboBox(this);
    m_netCombo->setMinimumWidth(170);
    toolbar->addWidget(m_netCombo);
    connect(m_netCombo, &QComboBox::currentTextChanged, this, [this](const QString& n) {
        m_view->setNetFilter(n == "All Nets" ? QString() : n);
    });

    toolbar->addWidget(new QLabel("Focus"));
    m_focusCombo = new QComboBox(this);
    m_focusCombo->setMinimumWidth(120);
    toolbar->addWidget(m_focusCombo);
    connect(m_focusCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        const QUuid id = m_focusCombo->itemData(idx).toUuid();
        if (!id.isNull()) m_view->focusComponent(id);
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Mask"));
    QSlider* maskAlpha = new QSlider(Qt::Horizontal, this);
    maskAlpha->setRange(5, 100);
    const int savedMaskAlpha = ConfigManager::instance()
                                   .toolProperty("PCB3DView", "MaskAlpha", 100)
                                   .toInt();
    maskAlpha->setValue(std::clamp(savedMaskAlpha, 5, 100));
    maskAlpha->setFixedWidth(110);
    toolbar->addWidget(maskAlpha);
    m_view->setSoldermaskAlpha(float(maskAlpha->value()) / 100.0f);
    connect(maskAlpha, &QSlider::valueChanged, this, [this](int v) {
        const int clamped = std::clamp(v, 5, 100);
        ConfigManager::instance().setToolProperty("PCB3DView", "MaskAlpha", clamped);
        m_view->setSoldermaskAlpha(float(clamped) / 100.0f);
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("X-Ray"));
    QSlider* xray = new QSlider(Qt::Horizontal, this);
    xray->setRange(5, 100);
    xray->setValue(100);
    xray->setFixedWidth(110);
    toolbar->addWidget(xray);
    connect(xray, &QSlider::valueChanged, this, [this](int v) {
        m_view->setSubstrateAlpha(float(v) / 100.0f);
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Explode"));
    QSlider* explode = new QSlider(Qt::Horizontal, this);
    explode->setRange(0, 100);
    const int savedExplodePct = ConfigManager::instance()
                                    .toolProperty("PCB3DView", "ExplodePercent", 0)
                                    .toInt();
    explode->setValue(std::clamp(savedExplodePct, 0, 100));
    explode->setFixedWidth(110);
    toolbar->addWidget(explode);
    m_view->setExplodeAmount(float(explode->value()) * 0.30f);
    connect(explode, &QSlider::valueChanged, this, [this](int v) {
        const int pct = std::clamp(v, 0, 100);
        ConfigManager::instance().setToolProperty("PCB3DView", "ExplodePercent", pct);
        m_view->setExplodeAmount(float(pct) * 0.30f);
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Clip"));
    QComboBox* clipAxisBox = new QComboBox(this);
    clipAxisBox->addItems({"Off", "X", "Y", "Z"});
    clipAxisBox->setFixedWidth(56);
    toolbar->addWidget(clipAxisBox);
    QSlider* clipSlider = new QSlider(Qt::Horizontal, this);
    clipSlider->setRange(0, 100);
    clipSlider->setValue(50);
    clipSlider->setFixedWidth(90);
    clipSlider->setEnabled(false);
    toolbar->addWidget(clipSlider);
    connect(clipAxisBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, clipSlider](int idx) {
        clipSlider->setEnabled(idx > 0);
        m_view->setClipPlane(idx, float(clipSlider->value()) / 100.0f);
    });
    connect(clipSlider, &QSlider::valueChanged, this, [this, clipAxisBox](int v) {
        m_view->setClipPlane(clipAxisBox->currentIndex(), float(v) / 100.0f);
    });

    QAction* drcToggle = toolbar->addAction("DRC");
    drcToggle->setProperty("themeIconPath", QStringLiteral(":/icons/tool_drc.svg"));
    drcToggle->setCheckable(true);
    connect(drcToggle, &QAction::toggled, this, [this, scene](bool on) {
        if (on && scene) {
            PCBDRC drc;
            drc.runQuickCheck(scene);
            m_view->setDrcViolations(drc.violations());
            m_view->setShowDrcMarkers(true);
        } else {
            m_view->setShowDrcMarkers(false);
        }
    });
    toolbar->addSeparator();

    toolbar->addWidget(new QLabel("Zoom"));
    QSlider* zoomSlider = new QSlider(Qt::Horizontal, this);
    zoomSlider->setRange(20, 2000);
    zoomSlider->setValue(int(m_view->zoomDistance()));
    zoomSlider->setFixedWidth(130);
    toolbar->addWidget(zoomSlider);
    connect(zoomSlider, &QSlider::valueChanged, this, [this](int v) {
        m_view->setZoomDistance(float(v));
    });
    connect(m_view, &PCB3DView::zoomDistanceChanged, this, [zoomSlider](float distance) {
        const int value = int(std::lround(distance));
        if (zoomSlider->value() == value) return;
        zoomSlider->blockSignals(true);
        zoomSlider->setValue(value);
        zoomSlider->blockSignals(false);
    });
    toolbar->addSeparator();

    QAction* reset = toolbar->addAction("Reset Camera");
    connect(reset, &QAction::triggered, this, [this]() { m_view->resetCamera(); });
    QAction* fit = toolbar->addAction("Fit Board");
    fit->setProperty("themeIconPath", QStringLiteral(":/icons/view_zoom_components.svg"));
    connect(fit, &QAction::triggered, this, [this]() { m_view->fitBoard(); });

    QAction* measureToggle = toolbar->addAction("Measure");
    measureToggle->setProperty("themeIconPath", QStringLiteral(":/icons/tool_measure.svg"));
    measureToggle->setCheckable(true);
    measureToggle->setToolTip("Measure distance on board plane (click two points)");
    connect(measureToggle, &QAction::toggled, this, [this](bool on) {
        m_view->setMeasureMode(on);
        if (m_measureLabel)
            m_measureLabel->setText(on ? "Measure: pick first point" : "Measure: off");
    });
    QAction* clearMeasure = toolbar->addAction("Clear Measure");
    connect(clearMeasure, &QAction::triggered, this, [this]() {
        m_view->clearMeasurement();
        if (m_measureLabel) m_measureLabel->setText("Measure: cleared");
    });

    QAction* shot = toolbar->addAction("Save Image");
    connect(shot, &QAction::triggered, this, [this]() {
        QDialog dlg(this);
        dlg.setWindowTitle("Export 3D Snapshot");
        QFormLayout form(&dlg);
        QSpinBox* wSpin = new QSpinBox(&dlg);
        wSpin->setRange(320, 8192);
        wSpin->setValue(std::max(320, m_view->width()));
        QSpinBox* hSpin = new QSpinBox(&dlg);
        hSpin->setRange(240, 8192);
        hSpin->setValue(std::max(240, m_view->height()));
        QComboBox* fmtCombo = new QComboBox(&dlg);
        fmtCombo->addItem("PNG (*.png)", "PNG");
        fmtCombo->addItem("JPG (*.jpg)", "JPG");
        QCheckBox* transparentBg = new QCheckBox("Transparent background (PNG)", &dlg);
        transparentBg->setChecked(true);
        connect(fmtCombo, &QComboBox::currentTextChanged, &dlg, [fmtCombo, transparentBg]() {
            const bool png = (fmtCombo->currentData().toString() == "PNG");
            transparentBg->setEnabled(png);
            if (!png) transparentBg->setChecked(false);
        });
        form.addRow("Width:", wSpin);
        form.addRow("Height:", hSpin);
        form.addRow("Format:", fmtCombo);
        form.addRow("", transparentBg);
        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form.addRow(bb);
        if (dlg.exec() != QDialog::Accepted) return;
        const QString fmt = fmtCombo->currentData().toString();
        QString filter = (fmt == "PNG") ? "PNG (*.png)" : "JPG (*.jpg)";
        QString path = QFileDialog::getSaveFileName(this, "Save 3D Snapshot", QString(), filter);
        if (path.isEmpty()) return;
        if (fmt == "PNG" && !path.endsWith(".png", Qt::CaseInsensitive)) path += ".png";
        if (fmt == "JPG" && !path.endsWith(".jpg", Qt::CaseInsensitive) && !path.endsWith(".jpeg", Qt::CaseInsensitive))
            path += ".jpg";
        QImage img = m_view->grabFramebuffer();
        if (img.isNull()) return;
        const QSize targetSize(wSpin->value(), hSpin->value());
        if (img.size() != targetSize)
            img = img.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (fmt == "PNG" && transparentBg->isChecked()) {
            const QColor keyColor = QColor::fromRgbF(0.11, 0.14, 0.18, 1.0);
            QImage rgba = img.convertToFormat(QImage::Format_RGBA8888);
            for (int y = 0; y < rgba.height(); ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(rgba.scanLine(y));
                for (int x = 0; x < rgba.width(); ++x) {
                    const QColor c(line[x]);
                    const int dr = std::abs(c.red() - keyColor.red());
                    const int dg = std::abs(c.green() - keyColor.green());
                    const int db = std::abs(c.blue() - keyColor.blue());
                    if (dr <= 8 && dg <= 8 && db <= 8)
                        line[x] = qRgba(c.red(), c.green(), c.blue(), 0);
                }
            }
            rgba.save(path, "PNG");
            statusBar()->showMessage("Snapshot saved: " + path, 6000);
            return;
        }
        img.save(path, fmt.toUtf8().constData());
        statusBar()->showMessage("Snapshot saved: " + path, 6000);
    });

    QAction* exportMCAD = toolbar->addAction("Export MCAD");
    connect(exportMCAD, &QAction::triggered, this, [this]() {
        QDialog dlg(this);
        dlg.setWindowTitle("Export MCAD");
        QFormLayout form(&dlg);
        QComboBox* fmt = new QComboBox(&dlg);
        fmt->addItem("STEP Wireframe (*.step)", "STEP");
        fmt->addItem("VRML Assembly (*.wrl)", "VRML");
        form.addRow("Format:", fmt);
        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form.addRow(bb);
        if (dlg.exec() != QDialog::Accepted) return;
        const QString kind = fmt->currentData().toString();
        QString filter = (kind == "STEP") ? "STEP Files (*.step *.stp)" : "VRML Files (*.wrl)";
        QString path = QFileDialog::getSaveFileName(this, "Export MCAD", "Board", filter);
        if (path.isEmpty()) return;
        if (kind == "STEP" && !path.endsWith(".step", Qt::CaseInsensitive) && !path.endsWith(".stp", Qt::CaseInsensitive)) {
            path += ".step";
        } else if (kind == "VRML" && !path.endsWith(".wrl", Qt::CaseInsensitive)) {
            path += ".wrl";
        }
        QString err;
        bool ok = false;
        if (kind == "STEP") ok = MCADExporter::exportSTEPWireframe(m_scene, path, &err);
        else ok = MCADExporter::exportVRMLAssembly(m_scene, path, &err);
        if (!ok) {
            QDialog errDlg(this);
            errDlg.setWindowTitle("MCAD Export Failed");
            QVBoxLayout lay(&errDlg);
            lay.addWidget(new QLabel(err.isEmpty() ? "Failed to export MCAD file." : err, &errDlg));
            QDialogButtonBox* okBtn = new QDialogButtonBox(QDialogButtonBox::Ok, &errDlg);
            connect(okBtn, &QDialogButtonBox::accepted, &errDlg, &QDialog::accept);
            lay.addWidget(okBtn);
            errDlg.exec();
            return;
        }
        statusBar()->showMessage("MCAD exported: " + path, 6000);
    });
    toolbar->addSeparator();

    QAction* collisionCheck = toolbar->addAction("Check Collisions");
    collisionCheck->setProperty("themeIconPath", QStringLiteral(":/icons/tool_check.svg"));
    connect(collisionCheck, &QAction::triggered, this, [this]() {
        const int pairs = m_view->detectComponentCollisions();
        if (m_collisionLabel) {
            if (pairs > 0) {
                m_collisionLabel->setText(QString("Collisions: %1 pair(s)").arg(pairs));
                m_collisionLabel->setStyleSheet(QString("color: %1; font-weight: 700;").arg(PcbDialogStyle::statusErrorColor()));
                statusBar()->showMessage(QString("Component collision check: %1 overlapping pair(s) found").arg(pairs), 8000);
            } else {
                m_collisionLabel->setText("Collisions: none");
                m_collisionLabel->setStyleSheet(QString("color: %1; font-weight: 700;").arg(PcbDialogStyle::statusSuccessColor()));
                statusBar()->showMessage("Component collision check: no overlaps", 8000);
            }
        }
    });
    m_collisionLabel = new QLabel("Collisions: -");
    toolbar->addWidget(m_collisionLabel);
    m_measureLabel = new QLabel("Measure: off");
    toolbar->addWidget(m_measureLabel);
    connect(m_view, &PCB3DView::measurementUpdated, this, [this](double mm) {
        if (!m_measureLabel) return;
        if (mm < 0.0) m_measureLabel->setText("Measure: pick second point");
        else m_measureLabel->setText(QString("Measure: %1 mm").arg(mm, 0, 'f', 3));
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

    // Appearance controls sidebar
    QDockWidget* appearanceDock = new QDockWidget("Appearance", this);
    appearanceDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    QWidget* appearance = new QWidget(appearanceDock);
    QVBoxLayout* av = new QVBoxLayout(appearance);
    av->setContentsMargins(8, 8, 8, 8);
    av->setSpacing(8);

    auto mkToggle = [&](const QString& text, bool checked, auto slot) {
        QCheckBox* cb = new QCheckBox(text, appearance);
        cb->setChecked(checked);
        QObject::connect(cb, &QCheckBox::toggled, this, slot);
        av->addWidget(cb);
    };
    mkToggle("Board", true, [this](bool on) { m_view->setShowSubstrate(on); });
    mkToggle("Copper", true, [this](bool on) { m_view->setShowCopper(on); });
    mkToggle("Silkscreen", true, [this](bool on) { m_view->setShowSilkscreen(on); });
    mkToggle("Components", true, [this](bool on) { m_view->setShowComponents(on); });
    mkToggle("Grid", false, [this](bool on) { m_view->setShowGrid(on); });

    auto mkColorRow = [&](const QString& label, const QColor& initial, auto apply) {
        QWidget* row = new QWidget(appearance);
        QHBoxLayout* rh = new QHBoxLayout(row);
        rh->setContentsMargins(0, 0, 0, 0);
        QLabel* l = new QLabel(label, row);
        QPushButton* b = new QPushButton("Color", row);
        b->setMinimumWidth(72);
        auto setBtnColor = [b](const QColor& c) {
            const QString fg = (c.lightness() > 140) ? QStringLiteral("#0b1120") : QStringLiteral("#ffffff");
            b->setStyleSheet(QString("QPushButton { background-color: %1; color: %2; font-weight: 600; border-radius: 4px; padding: 3px 8px; }")
                                 .arg(c.name(), fg));
        };
        setBtnColor(initial);
        QObject::connect(b, &QPushButton::clicked, this, [this, b, setBtnColor, apply]() {
            QColor c = QColorDialog::getColor(Qt::white, this, "Select Color");
            if (!c.isValid()) return;
            setBtnColor(c);
            apply(c);
        });
        rh->addWidget(l);
        rh->addStretch();
        rh->addWidget(b);
        av->addWidget(row);
    };
    mkColorRow("Soldermask", QColor(38, 132, 76), [this](const QColor& c) { m_view->setSoldermaskColor(c); });
    mkColorRow("Copper Top", QColor(212, 71, 51), [this](const QColor& c) { m_view->setCopperTopColor(c); });
    mkColorRow("Copper Bottom", QColor(46, 107, 219), [this](const QColor& c) { m_view->setCopperBottomColor(c); });
    mkColorRow("Components", QColor(82, 86, 96), [this](const QColor& c) { m_view->setComponentColor(c); });
    av->addStretch();
    appearanceDock->setWidget(appearance);
    addDockWidget(Qt::RightDockWidgetArea, appearanceDock);
    applyTheme();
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
    m_netCombo->addItem("All Nets");
    m_netCombo->addItems(list);
    int idx = m_netCombo->findText(current);
    if (idx < 0) idx = 0;
    m_netCombo->setCurrentIndex(idx);
    m_netCombo->blockSignals(false);
}

void PCB3DWindow::refreshComponentList() {
    if (!m_scene || !m_focusCombo) return;
    const QUuid current = m_focusCombo->currentData().toUuid();
    QList<QPair<QString, QUuid>> comps;
    for (QGraphicsItem* item : m_scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item))
            comps.append({comp->name(), comp->id()});
    }
    std::sort(comps.begin(), comps.end(), [](const QPair<QString, QUuid>& a, const QPair<QString, QUuid>& b) {
        return a.first.localeAwareCompare(b.first) < 0;
    });
    m_focusCombo->blockSignals(true);
    m_focusCombo->clear();
    m_focusCombo->addItem(QStringLiteral("(none)"), QVariant::fromValue(QUuid()));
    for (const auto& c : comps)
        m_focusCombo->addItem(c.first, QVariant::fromValue(c.second));
    int idx = 0;
    for (int i = 0; i < m_focusCombo->count(); ++i) {
        if (m_focusCombo->itemData(i).toUuid() == current) {
            idx = i;
            break;
        }
    }
    m_focusCombo->setCurrentIndex(idx);
    m_focusCombo->blockSignals(false);
}
PCB3DWindow::~PCB3DWindow() {
    ThemeManager::instance().unregisterThemeCallback(this);
}

void PCB3DWindow::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString winBg = theme ? theme->windowBackground().name() : "#10151b";
    const QString panelBg = theme ? theme->panelBackground().name() : "#151b22";
    const QString border = theme ? theme->panelBorder().name() : "#2c3642";
    const QString text = theme ? theme->textColor().name() : "#d0d7de";
    const QString textSec = theme ? theme->textSecondary().name() : "#9fb0c0";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString accentFg = PcbDialogStyle::accentForeground(theme);
    const QString btnBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(120).name() : "#1f2933");
    const QString btnHover = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(120).name() : "#2a3542");

    setStyleSheet(QString(
        "QMainWindow#PCB3DWindow { background: %1; color: %4; }"
        "QMainWindow#PCB3DWindow QToolBar { background: %2; border-bottom: 1px solid %3; spacing: 6px; padding: 6px; }"
        "QMainWindow#PCB3DWindow QToolButton { color: %4; background: %6; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
        "QMainWindow#PCB3DWindow QToolButton:hover { background: %7; border-color: %5; }"
        "QMainWindow#PCB3DWindow QToolButton:checked { background: %5; color: %8; border-color: %5; }"
    ).arg(winBg, panelBg, border, text, accent, btnBg, btnHover, accentFg));

    const QColor iconCol = theme ? theme->textColor() : QColor("#d0d7de");
    for (QAction* act : findChildren<QAction*>()) {
        const QString iconPath = act->property("themeIconPath").toString();
        if (!iconPath.isEmpty()) {
            act->setIcon(PcbDialogStyle::tintedIcon(iconPath, iconCol, 16));
        }
    }

    if (statusBar()) {
        statusBar()->setStyleSheet(QString("QStatusBar { background: %1; color: %2; border-top: 1px solid %3; font-size: 11px; }")
            .arg(panelBg, textSec, border));
    }
}
