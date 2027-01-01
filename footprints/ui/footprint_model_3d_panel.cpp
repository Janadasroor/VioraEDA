/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_model_3d_panel.h"
#include "../footprint_editor.h"
#include "../footprint_commands.h"
#include "../footprint_library.h"
#include "../../core/visuals/theme_manager.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QFileDialog>
#include <QMessageBox>
#include <QFileInfo>
#include <QDialog>
#include <QDialogButtonBox>
#include <QSignalBlocker>
#include <QJsonDocument>
#include <QGroupBox>
#include <QUndoStack>
#include <algorithm>
#include <cmath>

namespace {
double parseDoubleOr(const QString& text, double fallback) {
    bool ok = false;
    const double v = text.trimmed().toDouble(&ok);
    return (ok && std::isfinite(v)) ? v : fallback;
}
} // namespace

FootprintModel3DPanel::FootprintModel3DPanel(FootprintEditor* editor, QWidget* parent)
    : QWidget(parent)
    , m_editor(editor)
{
    setupUI();
}

bool FootprintModel3DPanel::modelsEqual(const Footprint3DModel& a, const Footprint3DModel& b) const {
    return a.filename == b.filename &&
           a.offset == b.offset &&
           a.rotation == b.rotation &&
           a.scale == b.scale &&
           std::abs(a.opacity - b.opacity) < 1e-5f &&
           a.visible == b.visible;
}

Footprint3DModel FootprintModel3DPanel::readModelFromFields(const Footprint3DModel& fallback) const {
    Footprint3DModel model = fallback;
    model.filename = m_modelFileEdit->text().trimmed();
    model.offset = QVector3D(
        float(parseDoubleOr(m_modelOffsetX->text(), fallback.offset.x())),
        float(parseDoubleOr(m_modelOffsetY->text(), fallback.offset.y())),
        float(parseDoubleOr(m_modelOffsetZ->text(), fallback.offset.z())));
    model.rotation = QVector3D(
        float(parseDoubleOr(m_modelRotX->text(), fallback.rotation.x())),
        float(parseDoubleOr(m_modelRotY->text(), fallback.rotation.y())),
        float(parseDoubleOr(m_modelRotZ->text(), fallback.rotation.z())));
    const double sx = parseDoubleOr(m_modelScaleX->text(), fallback.scale.x() != 0.0f ? fallback.scale.x() : 1.0);
    const double sy = parseDoubleOr(m_modelScaleY->text(), fallback.scale.y() != 0.0f ? fallback.scale.y() : 1.0);
    const double sz = parseDoubleOr(m_modelScaleZ->text(), fallback.scale.z() != 0.0f ? fallback.scale.z() : 1.0);
    model.scale = QVector3D(float(sx), float(sy), float(sz));
    if (m_modelOpacitySpin) model.opacity = float(m_modelOpacitySpin->value());
    if (m_modelVisibleCheck) model.visible = m_modelVisibleCheck->isChecked();
    return model;
}

void FootprintModel3DPanel::commitModelsChange(const QList<Footprint3DModel>& newModels, const QString& label) {
    if (!m_editor) return;

    FootprintDefinition oldDef = m_editor->m_footprint.clone();
    oldDef.setModels3D(m_editor->m_models3D);
    if (!m_editor->m_models3D.isEmpty()) {
        oldDef.setModel3D(m_editor->m_models3D.first());
    }

    FootprintDefinition newDef = oldDef.clone();
    newDef.setModels3D(newModels);
    if (!newModels.isEmpty()) {
        newDef.setModel3D(newModels.first());
    }

    bool changed = (oldDef.models3D().size() != newModels.size());
    if (!changed) {
        for (int i = 0; i < newModels.size(); ++i) {
            if (!modelsEqual(oldDef.models3D()[i], newModels[i])) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) return;

    if (m_editor->undoStack()) {
        m_editor->undoStack()->push(new UpdateFootprintCommand(m_editor, oldDef, newDef, label));
    } else {
        m_editor->m_models3D = newModels;
        m_editor->m_footprint = newDef;
        refreshModelSelector();
        m_editor->updatePreview();
    }
}

void FootprintModel3DPanel::setupUI() {
    // 3D Model Group
    QGroupBox* modelGroup = new QGroupBox("3D Visualization", this);
    QFormLayout* modelForm = new QFormLayout(modelGroup);
    modelForm->setSpacing(5);
    modelForm->setContentsMargins(10, 20, 10, 10);

    m_modelSelector = new QComboBox();
    m_addModelButton = new QPushButton("+");
    m_removeModelButton = new QPushButton("-");
    m_addModelButton->setFixedWidth(28);
    m_removeModelButton->setFixedWidth(28);
    QHBoxLayout* modelSelectorLayout = new QHBoxLayout();
    modelSelectorLayout->addWidget(m_modelSelector, 1);
    modelSelectorLayout->addWidget(m_addModelButton);
    modelSelectorLayout->addWidget(m_removeModelButton);
    modelForm->addRow("Models", modelSelectorLayout);
    
    m_modelFileEdit = new QLineEdit();
    m_modelFileEdit->setPlaceholderText("Path to .step / .obj");
    QPushButton* browseBtn = new QPushButton("...");
    browseBtn->setFixedWidth(30);
    connect(browseBtn, &QPushButton::clicked, this, [this](){
        QString file = QFileDialog::getOpenFileName(this, "Select 3D Model", "", "3D Models (*.obj *.wrl *.step *.stp *.igs *.iges)");
        if (!file.isEmpty()) {
            m_modelFileEdit->setText(file);
            auto newModels = m_editor->m_models3D;
            if (m_currentModelIndex >= 0 && m_currentModelIndex < newModels.size()) {
                newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
                commitModelsChange(newModels, "Set 3D Model File");
            }
        }
    });
    
    QHBoxLayout* fileLayout = new QHBoxLayout();
    fileLayout->addWidget(m_modelFileEdit);
    fileLayout->addWidget(browseBtn);
    modelForm->addRow("File", fileLayout);
    
    auto createVec3Input = [&](const QString& label, QLineEdit*& x, QLineEdit*& y, QLineEdit*& z, double defVal) {
        x = new QLineEdit(QString::number(defVal)); y = new QLineEdit(QString::number(defVal)); z = new QLineEdit(QString::number(defVal));
        QHBoxLayout* l = new QHBoxLayout();
        l->setSpacing(2);
        x->setPlaceholderText("X"); y->setPlaceholderText("Y"); z->setPlaceholderText("Z");
        l->addWidget(x); l->addWidget(y); l->addWidget(z);
        modelForm->addRow(label, l);
    };
    
    createVec3Input("Offset", m_modelOffsetX, m_modelOffsetY, m_modelOffsetZ, 0.0);
    createVec3Input("Rotation", m_modelRotX, m_modelRotY, m_modelRotZ, 0.0);
    createVec3Input("Scale", m_modelScaleX, m_modelScaleY, m_modelScaleZ, 1.0);
    m_modelOpacitySpin = new QDoubleSpinBox(this);
    m_modelOpacitySpin->setRange(0.0, 1.0);
    m_modelOpacitySpin->setDecimals(2);
    m_modelOpacitySpin->setSingleStep(0.05);
    m_modelOpacitySpin->setValue(1.0);
    modelForm->addRow("Opacity", m_modelOpacitySpin);
    m_modelVisibleCheck = new QCheckBox("Show this model", this);
    m_modelVisibleCheck->setChecked(true);
    modelForm->addRow("Visible", m_modelVisibleCheck);

    auto bindModelField = [this](QLineEdit* edit) {
        connect(edit, &QLineEdit::editingFinished, this, [this]() {
            if (!m_editor || m_currentModelIndex < 0 || m_currentModelIndex >= m_editor->m_models3D.size()) return;
            auto newModels = m_editor->m_models3D;
            newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
            commitModelsChange(newModels, "Edit 3D Model");
        });
    };
    bindModelField(m_modelFileEdit);
    bindModelField(m_modelOffsetX);
    bindModelField(m_modelOffsetY);
    bindModelField(m_modelOffsetZ);
    bindModelField(m_modelRotX);
    bindModelField(m_modelRotY);
    bindModelField(m_modelRotZ);
    bindModelField(m_modelScaleX);
    bindModelField(m_modelScaleY);
    bindModelField(m_modelScaleZ);
    connect(m_modelOpacitySpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) {
        if (!m_editor || m_currentModelIndex < 0 || m_currentModelIndex >= m_editor->m_models3D.size()) return;
        auto newModels = m_editor->m_models3D;
        newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
        commitModelsChange(newModels, "Change 3D Model Opacity");
    });
    connect(m_modelVisibleCheck, &QCheckBox::toggled, this, [this](bool) {
        if (!m_editor || m_currentModelIndex < 0 || m_currentModelIndex >= m_editor->m_models3D.size()) return;
        auto newModels = m_editor->m_models3D;
        newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
        commitModelsChange(newModels, "Toggle 3D Model Visibility");
        if (m_editor->m_footprint3DWindow && m_editor->m_footprint3DWindow->isVisible()) onOpen3DPreview();
    });
    connect(m_modelSelector, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index == m_currentModelIndex) return;
        // Sync previous model's fields before switching to the new index
        if (m_editor && m_currentModelIndex >= 0 && m_currentModelIndex < m_editor->m_models3D.size()) {
            const Footprint3DModel updated = readModelFromFields(m_editor->m_models3D[m_currentModelIndex]);
            if (!modelsEqual(m_editor->m_models3D[m_currentModelIndex], updated)) {
                auto newModels = m_editor->m_models3D;
                newModels[m_currentModelIndex] = updated;
                m_currentModelIndex = index;
                commitModelsChange(newModels, "Edit 3D Model");
                return;
            }
        }
        m_currentModelIndex = index;
        loadModelToFields(index);
    });
    connect(m_addModelButton, &QPushButton::clicked, this, [this]() {
        if (!m_editor) return;
        auto newModels = m_editor->m_models3D;
        if (m_currentModelIndex >= 0 && m_currentModelIndex < newModels.size()) {
            newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
        }
        Footprint3DModel model;
        model.scale = QVector3D(1.0f, 1.0f, 1.0f);
        newModels.append(model);
        m_currentModelIndex = newModels.size() - 1;
        commitModelsChange(newModels, "Add 3D Model");
    });
    connect(m_removeModelButton, &QPushButton::clicked, this, [this]() {
        if (!m_editor) return;
        auto newModels = m_editor->m_models3D;
        const int idx = m_currentModelIndex;
        if (idx < 0 || idx >= newModels.size()) return;
        newModels.removeAt(idx);
        if (newModels.isEmpty()) {
            Footprint3DModel model;
            model.scale = QVector3D(1.0f, 1.0f, 1.0f);
            newModels.append(model);
        }
        m_currentModelIndex = std::min(idx, int(newModels.size()) - 1);
        commitModelsChange(newModels, "Remove 3D Model");
    });

    QPushButton* editTransformBtn = new QPushButton("Edit Transform...");
    connect(editTransformBtn, &QPushButton::clicked, this, [this]() {
        QDialog dlg(this);
        dlg.setWindowTitle("3D Model Transform");
        QVBoxLayout* layout = new QVBoxLayout(&dlg);
        QFormLayout* form = new QFormLayout();

        auto makeVecRow = [&](const QString& label, double dx, double dy, double dz,
                              QDoubleSpinBox*& sx, QDoubleSpinBox*& sy, QDoubleSpinBox*& sz) {
            sx = new QDoubleSpinBox(&dlg);
            sy = new QDoubleSpinBox(&dlg);
            sz = new QDoubleSpinBox(&dlg);
            for (QDoubleSpinBox* s : {sx, sy, sz}) {
                s->setRange(-10000.0, 10000.0);
                s->setDecimals(4);
                s->setSingleStep(0.1);
            }
            sx->setValue(dx);
            sy->setValue(dy);
            sz->setValue(dz);
            QWidget* row = new QWidget(&dlg);
            QHBoxLayout* h = new QHBoxLayout(row);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(4);
            h->addWidget(sx);
            h->addWidget(sy);
            h->addWidget(sz);
            form->addRow(label, row);
        };

        QDoubleSpinBox* offX = nullptr;
        QDoubleSpinBox* offY = nullptr;
        QDoubleSpinBox* offZ = nullptr;
        QDoubleSpinBox* rotX = nullptr;
        QDoubleSpinBox* rotY = nullptr;
        QDoubleSpinBox* rotZ = nullptr;
        QDoubleSpinBox* sclX = nullptr;
        QDoubleSpinBox* sclY = nullptr;
        QDoubleSpinBox* sclZ = nullptr;

        makeVecRow("Offset (mm)",
                   parseDoubleOr(m_modelOffsetX->text(), 0.0),
                   parseDoubleOr(m_modelOffsetY->text(), 0.0),
                   parseDoubleOr(m_modelOffsetZ->text(), 0.0),
                   offX, offY, offZ);
        makeVecRow("Rotation (deg)",
                   parseDoubleOr(m_modelRotX->text(), 0.0),
                   parseDoubleOr(m_modelRotY->text(), 0.0),
                   parseDoubleOr(m_modelRotZ->text(), 0.0),
                   rotX, rotY, rotZ);
        makeVecRow("Scale",
                   parseDoubleOr(m_modelScaleX->text(), 1.0),
                   parseDoubleOr(m_modelScaleY->text(), 1.0),
                   parseDoubleOr(m_modelScaleZ->text(), 1.0),
                   sclX, sclY, sclZ);

        layout->addLayout(form);

        QPushButton* resetBtn = new QPushButton("Reset", &dlg);
        connect(resetBtn, &QPushButton::clicked, &dlg, [offX, offY, offZ, rotX, rotY, rotZ, sclX, sclY, sclZ]() {
            offX->setValue(0.0); offY->setValue(0.0); offZ->setValue(0.0);
            rotX->setValue(0.0); rotY->setValue(0.0); rotZ->setValue(0.0);
            sclX->setValue(1.0); sclY->setValue(1.0); sclZ->setValue(1.0);
        });
        layout->addWidget(resetBtn);

        QDialogButtonBox* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        layout->addWidget(bb);

        if (dlg.exec() != QDialog::Accepted) return;

        const auto toText = [](double v) { return QString::number(v, 'f', 4); };
        m_modelOffsetX->setText(toText(offX->value()));
        m_modelOffsetY->setText(toText(offY->value()));
        m_modelOffsetZ->setText(toText(offZ->value()));
        m_modelRotX->setText(toText(rotX->value()));
        m_modelRotY->setText(toText(rotY->value()));
        m_modelRotZ->setText(toText(rotZ->value()));
        m_modelScaleX->setText(toText(sclX->value()));
        m_modelScaleY->setText(toText(sclY->value()));
        m_modelScaleZ->setText(toText(sclZ->value()));

        if (m_editor && m_currentModelIndex >= 0 && m_currentModelIndex < m_editor->m_models3D.size()) {
            auto newModels = m_editor->m_models3D;
            newModels[m_currentModelIndex] = readModelFromFields(newModels[m_currentModelIndex]);
            commitModelsChange(newModels, "Edit 3D Model Transform");
        }

        if (m_editor && m_editor->m_footprint3DWindow && m_editor->m_footprint3DWindow->isVisible()) onOpen3DPreview();
    });
    modelForm->addRow(editTransformBtn);

    QPushButton* open3DPreviewBtn = new QPushButton("Open 3D Preview");
    open3DPreviewBtn->setStyleSheet(
        "QPushButton { background-color: #0d9488; color: white; font-weight: bold; padding: 7px; border-radius: 4px; border: none; }"
        "QPushButton:hover { background-color: #0f766e; }"
        "QPushButton:pressed { background-color: #115e59; }");
    connect(open3DPreviewBtn, &QPushButton::clicked, this, &FootprintModel3DPanel::onOpen3DPreview);
    modelForm->addRow(open3DPreviewBtn);

    m_previewBottomCopperCheck = new QCheckBox("Show Bottom Copper in 3D");
    m_previewBottomCopperCheck->setChecked(false); // KiCad-like top view by default for footprint preview
    connect(m_previewBottomCopperCheck, &QCheckBox::toggled, this, [this](bool on) {
        if (const auto& fn = FootprintEditor::preview3DCallbacks().setShowBottomCopper) {
            fn(m_editor, on);
        }
    });
    modelForm->addRow(m_previewBottomCopperCheck);

    if (m_editor->m_models3D.isEmpty()) {
        Footprint3DModel model;
        model.scale = QVector3D(1.0f, 1.0f, 1.0f);
        m_editor->m_models3D.append(model);
    }
    m_currentModelIndex = 0;
    refreshModelSelector();
    loadModelToFields(0);

    QVBoxLayout* pageLayout = new QVBoxLayout(this);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->addWidget(modelGroup);
    pageLayout->addStretch();
}

void FootprintModel3DPanel::updatePanelFromModels() {
    if (!m_editor) return;
    if (m_editor->m_models3D.isEmpty()) {
        m_currentModelIndex = 0;
    } else {
        m_currentModelIndex = std::clamp(m_currentModelIndex, 0, int(m_editor->m_models3D.size()) - 1);
    }
    refreshModelSelector();
    loadModelToFields(m_currentModelIndex);
}

void FootprintModel3DPanel::refreshModelSelector() {
    if (!m_modelSelector || !m_editor) return;
    QSignalBlocker blocker(m_modelSelector);
    m_modelSelector->clear();
    for (int i = 0; i < m_editor->m_models3D.size(); ++i) {
        const QString filename = QFileInfo(m_editor->m_models3D[i].filename).fileName();
        const QString hiddenSuffix = m_editor->m_models3D[i].visible ? QString() : QString(" [Hidden]");
        const QString label = filename.isEmpty()
            ? QString("Model %1 (%2%)%3").arg(i + 1).arg(int(std::round(m_editor->m_models3D[i].opacity * 100.0f))).arg(hiddenSuffix)
            : QString("Model %1: %2 (%3%)%4").arg(i + 1).arg(filename).arg(int(std::round(m_editor->m_models3D[i].opacity * 100.0f))).arg(hiddenSuffix);
        m_modelSelector->addItem(label);
    }
    if (m_removeModelButton) m_removeModelButton->setEnabled(m_editor->m_models3D.size() > 1);
    if (!m_editor->m_models3D.isEmpty()) {
        const int idx = std::clamp(m_currentModelIndex, 0, int(m_editor->m_models3D.size()) - 1);
        m_currentModelIndex = idx;
        m_modelSelector->setCurrentIndex(idx);
    }
}

void FootprintModel3DPanel::loadModelToFields(int index) {
    if (!m_editor || index < 0 || index >= m_editor->m_models3D.size()) return;
    const Footprint3DModel& model = m_editor->m_models3D[index];
    m_modelFileEdit->setText(model.filename);
    m_modelOffsetX->setText(QString::number(model.offset.x()));
    m_modelOffsetY->setText(QString::number(model.offset.y()));
    m_modelOffsetZ->setText(QString::number(model.offset.z()));
    m_modelRotX->setText(QString::number(model.rotation.x()));
    m_modelRotY->setText(QString::number(model.rotation.y()));
    m_modelRotZ->setText(QString::number(model.rotation.z()));
    m_modelScaleX->setText(QString::number(model.scale.x()));
    m_modelScaleY->setText(QString::number(model.scale.y()));
    m_modelScaleZ->setText(QString::number(model.scale.z()));
    if (m_modelOpacitySpin) {
        QSignalBlocker blocker(m_modelOpacitySpin);
        m_modelOpacitySpin->setValue(model.opacity);
    }
    if (m_modelVisibleCheck) {
        QSignalBlocker blocker(m_modelVisibleCheck);
        m_modelVisibleCheck->setChecked(model.visible);
    }
}

void FootprintModel3DPanel::syncCurrentModelFromFields() {
    if (!m_editor || m_editor->m_models3D.isEmpty()) return;
    const int index = m_currentModelIndex;
    if (index < 0 || index >= m_editor->m_models3D.size()) return;
    m_editor->m_models3D[index] = readModelFromFields(m_editor->m_models3D[index]);
    m_editor->m_footprint.setModels3D(m_editor->m_models3D);
    if (!m_editor->m_models3D.isEmpty()) {
        m_editor->m_footprint.setModel3D(m_editor->m_models3D.first());
    }
}

void FootprintModel3DPanel::onOpen3DPreview() {
    if (!m_editor) return;

    // [S7-05] Build snapshot on a local copy instead of mutating live m_editor->m_footprint.
    FootprintDefinition snapshot = m_editor->m_footprint.clone();
    QString fpName = m_editor->m_nameEdit ? m_editor->m_nameEdit->text().trimmed() : snapshot.name().trimmed();
    if (fpName.isEmpty()) fpName = "FootprintPreview";
    snapshot.setName(fpName);
    if (m_editor->m_descriptionEdit) snapshot.setDescription(m_editor->m_descriptionEdit->text());
    if (m_editor->m_categoryCombo) snapshot.setCategory(m_editor->m_categoryCombo->currentText());
    if (m_editor->m_classificationCombo) snapshot.setClassification(m_editor->m_classificationCombo->currentText());
    if (m_editor->m_excludeBOMCheck) snapshot.setExcludeFromBOM(m_editor->m_excludeBOMCheck->isChecked());
    if (m_editor->m_excludePosCheck) snapshot.setExcludeFromPosFiles(m_editor->m_excludePosCheck->isChecked());
    if (m_editor->m_dnpCheck) snapshot.setDnp(m_editor->m_dnpCheck->isChecked());
    if (m_editor->m_netTieCheck) snapshot.setIsNetTie(m_editor->m_netTieCheck->isChecked());
    if (m_editor->m_keywordsEdit) {
        QStringList keywords;
        for (const QString& token : m_editor->m_keywordsEdit->text().split(',', Qt::SkipEmptyParts)) {
            const QString trimmed = token.trimmed();
            if (!trimmed.isEmpty()) keywords.append(trimmed);
        }
        snapshot.setKeywords(keywords);
    }

    QList<Footprint3DModel> previewModels = m_editor->m_models3D;
    if (m_currentModelIndex >= 0 && m_currentModelIndex < previewModels.size()) {
        previewModels[m_currentModelIndex] = readModelFromFields(previewModels[m_currentModelIndex]);
    }
    snapshot.setModels3D(previewModels);
    if (!previewModels.isEmpty()) {
        snapshot.setModel3D(previewModels.first());
    }

    // Keep a persistent preview scene/window while dialog is open.
    // Inject current footprint into a private preview library (in-memory), then delegate rendering.
    static const QString kPreviewLibraryName = "__FootprintPreview__";
    FootprintLibraryManager& fpMgr = FootprintLibraryManager::instance();
    FootprintLibrary* previewLib = fpMgr.findLibrary(kPreviewLibraryName);
    if (!previewLib) previewLib = fpMgr.createLibrary(kPreviewLibraryName);
    if (!previewLib) {
        QMessageBox::critical(this, "3D Preview", "Failed to initialize preview library.");
        return;
    }

    const QString previewName = "__preview__" + fpName;
    snapshot.setName(previewName);
    previewLib->addFootprint(snapshot);

    const auto& fn = FootprintEditor::preview3DCallbacks().openOrRefresh;
    if (!fn) {
        QMessageBox::information(this, "3D Preview", "3D preview host is not registered.");
        return;
    }
    const bool showBottom = m_previewBottomCopperCheck ? m_previewBottomCopperCheck->isChecked() : false;
    fn(m_editor, previewName, fpName, showBottom);
}

namespace {
FootprintEditor::Preview3DCallbacks g_footprintPreview3DCallbacks;
}

void FootprintEditor::setPreview3DCallbacks(Preview3DCallbacks callbacks) {
    g_footprintPreview3DCallbacks = std::move(callbacks);
}

const FootprintEditor::Preview3DCallbacks& FootprintEditor::preview3DCallbacks() {
    return g_footprintPreview3DCallbacks;
}
