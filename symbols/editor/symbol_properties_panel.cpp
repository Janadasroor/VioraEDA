/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_properties_panel.h"
#include "../symbol_editor.h"
#include "theme_manager.h"
#include <QFileDialog>
#include <QScrollArea>
#include <QFrame>
#include <QGridLayout>
#include <QLabel>

namespace {
QString runThemedOpenFileDialog(QWidget* parent, const QString& title, const QString& filter) {
    QFileDialog dlg(parent, title);
    dlg.setFileMode(QFileDialog::ExistingFile);
    dlg.setNameFilter(filter);
    dlg.setOption(QFileDialog::DontUseNativeDialog, true);
    if (auto* theme = ThemeManager::theme(); theme && theme->type() == PCBTheme::Light) {
        dlg.setStyleSheet(
            "QWidget { selection-background-color: #e2e8f0; selection-color: #111111; }"
            "QLineEdit, QComboBox { background-color: #ffffff; color: #1f2937; border: 1px solid #cbd5e1; border-radius: 4px; padding: 4px 6px; }"
        );
    }
    if (dlg.exec() != QDialog::Accepted) return QString();
    return dlg.selectedFiles().value(0);
}
}

SymbolPropertiesPanel::SymbolPropertiesPanel(SymbolEditor* editor, QWidget* parent)
    : QWidget(parent)
    , m_editor(editor)
{
    setupUI();
}

void SymbolPropertiesPanel::setupUI() {
    // 1. Tab Widget (East vertical rail, crisp non-truncated labels)
    m_propsTabWidget = new QTabWidget(this);
    m_propsTabWidget->setTabPosition(QTabWidget::East);
    m_propsTabWidget->setDocumentMode(true);
    m_propsTabWidget->tabBar()->setExpanding(false);
    m_propsTabWidget->tabBar()->setUsesScrollButtons(true);
    m_propsTabWidget->tabBar()->setElideMode(Qt::ElideNone);
    m_propsTabWidget->tabBar()->setFixedWidth(32);

    // Tab 1: Selection Properties
    m_propertyEditor = new PropertyEditor();
    connect(m_propertyEditor, &PropertyEditor::propertyChanged, m_editor, &SymbolEditor::onPropertyChanged);
    m_propsTabWidget->addTab(m_propertyEditor, "Inspect");

    // Tab 2: Metadata (editable info container with studio cards)
    auto* infoContainer = new QWidget();
    auto* infoLayout = new QVBoxLayout(infoContainer);
    infoLayout->setContentsMargins(8, 8, 8, 10);
    infoLayout->setSpacing(10);

    auto makeCard = [](const QString& title, QWidget* parentW) -> std::pair<QFrame*, QVBoxLayout*> {
        auto* card = new QFrame(parentW);
        card->setObjectName("studioCard");
        auto* lay = new QVBoxLayout(card);
        lay->setContentsMargins(10, 10, 10, 10);
        lay->setSpacing(8);
        auto* hdr = new QLabel(title.toUpper(), card);
        hdr->setObjectName("studioCardHeader");
        lay->addWidget(hdr);
        return {card, lay};
    };

    // Identity card
    auto [infoCard, infoCardLayout] = makeCard("Identity", infoContainer);
    auto* infoForm = new QFormLayout();
    infoForm->setSpacing(6);

    m_nameEdit        = new QLineEdit();
    m_prefixEdit      = new QLineEdit("U");
    m_categoryCombo   = new QComboBox();
    m_footprintEdit   = new QLineEdit();
    m_descriptionEdit = new QLineEdit();

    m_nameEdit->setPlaceholderText("Enter symbol name");
    m_descriptionEdit->setPlaceholderText("Short description");
    m_categoryCombo->setEditable(true);
    m_categoryCombo->addItems({"Passives", "Semiconductors",
                               "Integrated Circuits", "Connectors",
                               "Power", "Other"});
    m_prefixEdit->setMaximumWidth(64);
    m_footprintEdit->setPlaceholderText("Associated footprint");

    infoForm->addRow("Name:", m_nameEdit);
    infoForm->addRow("Prefix:", m_prefixEdit);
    infoForm->addRow("Category:", m_categoryCombo);

    auto* fpLayout = new QHBoxLayout();
    fpLayout->setContentsMargins(0, 0, 0, 0);
    fpLayout->setSpacing(4);
    auto* fpBrowse = new QPushButton("...");
    fpBrowse->setFixedWidth(30);
    fpLayout->addWidget(m_footprintEdit);
    fpLayout->addWidget(fpBrowse);
    infoForm->addRow("Footprint:", fpLayout);
    connect(fpBrowse, &QPushButton::clicked, m_editor, &SymbolEditor::onBrowseFootprint);

    infoForm->addRow("Desc:", m_descriptionEdit);
    infoCardLayout->addLayout(infoForm);
    infoLayout->addWidget(infoCard);

    // Model Binding card
    auto [modelCard, modelCardLayout] = makeCard("SPICE Model Binding", infoContainer);
    auto* modelForm = new QFormLayout();
    modelForm->setSpacing(6);

    m_modelSourceCombo = new QComboBox();
    m_modelSourceCombo->addItem("None", "none");
    m_modelSourceCombo->addItem("Library Root (sym/sub/cmp/lib)", "library");
    m_modelSourceCombo->addItem("Project Relative", "project");
    m_modelSourceCombo->addItem("Absolute File", "absolute");
    m_modelSourceCombo->addItem("Embedded Subcircuit", "embedded");

    m_modelPathEdit = new QLineEdit();
    m_modelPathEdit->setPlaceholderText("e.g. sub/my_model.lib");
    m_modelNameEdit = new QLineEdit();
    m_modelNameEdit->setPlaceholderText("Model/Subckt name");

    m_spiceSubcircuitEdit = new QPlainTextEdit();
    m_spiceSubcircuitEdit->setPlaceholderText(
        "Paste SPICE .subckt definition here...\n\n"
        "Example:\n"
        ".subckt MY_AMP IN OUT VCC VEE\n"
        "Q1 OUT IN VCC NPN\n"
        ".ends MY_AMP");
    m_spiceSubcircuitEdit->setMinimumHeight(140);

    modelForm->addRow("Source:", m_modelSourceCombo);

    m_modelFileRow = new QWidget(modelCard);
    auto* modelPathLayout = new QHBoxLayout(m_modelFileRow);
    modelPathLayout->setContentsMargins(0, 0, 0, 0);
    modelPathLayout->setSpacing(4);
    auto* modelBrowse = new QPushButton("...");
    modelBrowse->setFixedWidth(30);
    modelPathLayout->addWidget(m_modelPathEdit);
    modelPathLayout->addWidget(modelBrowse);
    modelForm->addRow("File:", m_modelFileRow);

    m_modelNameRow = new QWidget(modelCard);
    auto* modelNameLayout = new QHBoxLayout(m_modelNameRow);
    modelNameLayout->setContentsMargins(0, 0, 0, 0);
    modelNameLayout->setSpacing(4);
    auto* pickSubckt = new QPushButton("Pick");
    pickSubckt->setFixedWidth(48);
    modelNameLayout->addWidget(m_modelNameEdit);
    modelNameLayout->addWidget(pickSubckt);
    modelForm->addRow("Model:", m_modelNameRow);

    m_embeddedCodeWidget = new QWidget();
    auto* embeddedLayout = new QVBoxLayout(m_embeddedCodeWidget);
    embeddedLayout->setContentsMargins(0, 0, 0, 0);
    embeddedLayout->addWidget(m_spiceSubcircuitEdit);
    modelForm->addRow("Code:", m_embeddedCodeWidget);

    modelCardLayout->addLayout(modelForm);
    infoLayout->addWidget(modelCard);

    connect(modelBrowse, &QPushButton::clicked, this, [this]() {
        QString path = runThemedOpenFileDialog(this, "Select Model File", "SPICE Models (*.lib *.sub *.cmp *.cir *.sp *.txt);;All Files (*)");
        if (!path.isEmpty()) {
            m_modelPathEdit->setText(path);
            m_editor->tryAutoDetectModelName();
        }
    });
    connect(pickSubckt, &QPushButton::clicked, m_editor, &SymbolEditor::openSubcircuitPicker);
    connect(m_modelSourceCombo, &QComboBox::currentIndexChanged, this, &SymbolPropertiesPanel::updateModelPathState);

    // Component Actions card
    auto [actionCard, actionCardLayout] = makeCard("Component Actions", infoContainer);

    auto* placeBtn = new QPushButton("Place in Schematic", actionCard);
    placeBtn->setObjectName("primaryBtn");
    placeBtn->setCursor(Qt::PointingHandCursor);
    placeBtn->setMinimumHeight(32);
    actionCardLayout->addWidget(placeBtn);

    auto* actGrid = new QGridLayout();
    actGrid->setSpacing(6);
    auto* importSubcktBtn = new QPushButton("Import SPICE", actionCard);
    auto* imgBtn = new QPushButton("Import Image", actionCard);
    auto* fieldsBtn = new QPushButton("Custom Fields", actionCard);
    importSubcktBtn->setCursor(Qt::PointingHandCursor);
    imgBtn->setCursor(Qt::PointingHandCursor);
    fieldsBtn->setCursor(Qt::PointingHandCursor);

    actGrid->addWidget(importSubcktBtn, 0, 0);
    actGrid->addWidget(imgBtn,          0, 1);
    actGrid->addWidget(fieldsBtn,       1, 0, 1, 2);
    actionCardLayout->addLayout(actGrid);
    infoLayout->addWidget(actionCard);

    infoLayout->addStretch();
    auto* infoScroll = new QScrollArea();
    infoScroll->setWidgetResizable(true);
    infoScroll->setFrameShape(QFrame::NoFrame);
    infoScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    infoScroll->setWidget(infoContainer);
    m_propsTabWidget->addTab(infoScroll, "Metadata");

    connect(placeBtn, &QPushButton::clicked, m_editor, &SymbolEditor::onPlaceInSchematic);
    connect(importSubcktBtn, &QPushButton::clicked, m_editor, &SymbolEditor::onImportSpiceSubcircuit);
    connect(imgBtn, &QPushButton::clicked, m_editor, &SymbolEditor::onImportImage);
    connect(fieldsBtn, &QPushButton::clicked, m_editor, &SymbolEditor::onManageCustomFields);

    // Connections for text updates
    connect(m_nameEdit, &QLineEdit::textChanged, m_editor->m_canvas, &SymbolCanvas::updateOverlayLabels);
    connect(m_prefixEdit, &QLineEdit::textChanged, m_editor->m_canvas, &SymbolCanvas::updateOverlayLabels);
    connect(m_nameEdit, &QLineEdit::textChanged, m_editor, &SymbolEditor::updateCodePreview);
    connect(m_prefixEdit, &QLineEdit::textChanged, m_editor, &SymbolEditor::updateCodePreview);
    connect(m_descriptionEdit, &QLineEdit::textChanged, m_editor, &SymbolEditor::updateCodePreview);
    connect(m_categoryCombo, &QComboBox::currentTextChanged, m_editor, &SymbolEditor::updateCodePreview);
    connect(m_modelNameEdit, &QLineEdit::textChanged, m_editor, &SymbolEditor::refreshSubcktMappingStatus);
    connect(m_spiceSubcircuitEdit, &QPlainTextEdit::textChanged, m_editor, &SymbolEditor::onSpiceSubcircuitCodeChanged);

    // Tab 3: Gemini AI
    auto* aiWidget = new QWidget();
    auto* aiLayout = new QVBoxLayout(aiWidget);
    aiLayout->setContentsMargins(0, 0, 0, 0);
    m_aiPanel = new GeminiPanel(m_editor->m_canvas->scene(), m_editor);
    m_aiPanel->setMode("symbol");
    connect(m_aiPanel, &GeminiPanel::symbolJsonGenerated, m_editor, &SymbolEditor::onAiSymbolGenerated);
    aiLayout->addWidget(m_aiPanel);
    m_propsTabWidget->addTab(aiWidget, "AI");

    // Tab 4: Live Preview
    m_livePreview = new SymbolPreviewWidget();
    m_propsTabWidget->addTab(m_livePreview, "Preview");

    // Layout
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(m_propsTabWidget);

    updateModelPathState();
    applyTheme();
}

void SymbolPropertiesPanel::updateModelPathState() {
    const QString src = m_modelSourceCombo->currentData().toString();
    const bool isEmbedded = (src == "embedded");
    const bool isNone = (src == "none");
    if (m_modelFileRow) m_modelFileRow->setVisible(!isEmbedded && !isNone);
    if (m_modelNameRow) m_modelNameRow->setVisible(!isEmbedded);
    if (m_embeddedCodeWidget) m_embeddedCodeWidget->setVisible(isEmbedded);
    if (m_modelPathEdit) m_modelPathEdit->setEnabled(!isNone && !isEmbedded);
}

void SymbolPropertiesPanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;

    const bool isLightTheme = (theme->type() == PCBTheme::Light);
    const bool isEngTheme = (theme->type() == PCBTheme::Engineering);
    const QString paneBg = isLightTheme ? "#ffffff" : (isEngTheme ? "#0b1220" : "#16181d");
    const QString tabBg = isLightTheme ? "#f1f5f9" : (isEngTheme ? "#0f172a" : "#1e2128");
    const QString tabBorder = isLightTheme ? "#cbd5e1" : (isEngTheme ? "#1e3a5f" : "#2e3340");
    const QString tabSelFg = isLightTheme ? "#0f172a" : "#f8fafc";
    const QString tabIdleFg = isLightTheme ? "#64748b" : "#94a3b8";
    const QString tabHover = isLightTheme ? "#e2e8f0" : (isEngTheme ? "#1e293b" : "#282c36");
    const QString tabAccent = isEngTheme ? "#06b6d4" : (isLightTheme ? "#2563eb" : "#3b82f6");

    const QString tabStyle = QString(
        "QTabWidget::pane { border: 1px solid %1; border-right: none; background-color: %2; }"
        "QTabBar::tab { background-color: %3; color: %4; border: 1px solid %1; border-left: none;"
        "  border-top-right-radius: 6px; border-bottom-right-radius: 6px; padding: 4px 2px;"
        "  min-width: 28px; min-height: 76px; font-size: 11px; font-weight: 600; margin: 2px 0; }"
        "QTabBar::tab:selected { background-color: %2; color: %5; border-right: 3px solid %6; font-weight: 700; }"
        "QTabBar::tab:hover:!selected { background-color: %7; color: %5; }"
    ).arg(tabBorder, paneBg, tabBg, tabIdleFg, tabSelFg, tabAccent, tabHover);
    m_propsTabWidget->setStyleSheet(tabStyle);

    const QString bg = theme->windowBackground().name();
    const QString cardBg = isLightTheme ? "#f8fafc" : (isEngTheme ? "#0f1a2e" : "#1c1f26");
    const QString fg = theme->textColor().name();
    const QString border = tabBorder;
    const QString accent = tabAccent;
    const QString accentHover = isEngTheme ? "#0891b2" : (isLightTheme ? "#1d4ed8" : "#2563eb");
    const QString inputBg = isLightTheme ? "#ffffff" : (isEngTheme ? "#0b1220" : "#111318");
    const QString btnBg = isLightTheme ? "#f8fafc" : (isEngTheme ? "#172554" : "#252a36");
    const QString btnHover = isLightTheme ? "#e2e8f0" : (isEngTheme ? "#1e3a5f" : "#323a4c");
    const QString selBg = isLightTheme ? "#dbeafe" : (isEngTheme ? "#0e7490" : "#2563eb");
    const QString selText = isLightTheme ? "#0f172a" : "#ffffff";
    const QString btnPressed = isLightTheme ? "#cbd5e1" : (isEngTheme ? "#0f172a" : "#1d2028");

    const QString propStyle = QString(
        "QWidget { selection-background-color: %10; selection-color: %11; }"
        "QFrame#studioCard { background-color: %2; border: 1px solid %5; border-radius: 8px; }"
        "QLabel#studioCardHeader { background: transparent; color: %6; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; }"
        "QLineEdit, QComboBox, QPlainTextEdit { background-color: %7; border: 1px solid %5; padding: 5px 8px; color: %3; border-radius: 5px; }"
        "QLineEdit:focus, QComboBox:focus, QPlainTextEdit:focus { border-color: %6; }"
        "QLineEdit::selection, QComboBox::selection, QPlainTextEdit::selection { background: %10; color: %11; }"
        "QComboBox QAbstractItemView { background: %7; color: %3; selection-background-color: %10; selection-color: %11; }"
        "QPushButton { background-color: %8; border: 1px solid %5; padding: 6px 10px; color: %3; border-radius: 5px; font-weight: 600; }"
        "QPushButton:hover { background-color: %9; border-color: %6; }"
        "QPushButton:pressed { background-color: %12; }"
        "QPushButton#primaryBtn { background-color: %6; color: #ffffff; border: none; border-radius: 6px; padding: 7px 14px; font-size: 12px; font-weight: 700; }"
        "QPushButton#primaryBtn:hover { background-color: %13; }"
    ).arg(bg, cardBg, fg, tabIdleFg, border, accent, inputBg, btnBg, btnHover)
     .replace("%10", selBg).replace("%11", selText)
     .replace("%12", btnPressed).replace("%13", accentHover);
    setStyleSheet(propStyle);

    if (m_livePreview) {
        m_livePreview->update();
    }
}

void SymbolPropertiesPanel::loadFromDefinition(const SymbolDefinition& def) {
    m_nameEdit->setText(def.name());
    m_descriptionEdit->setText(def.description());
    m_categoryCombo->setCurrentText(def.category());
    m_prefixEdit->setText(def.referencePrefix());
    m_footprintEdit->setText(def.defaultFootprint());
    {
        const QString src = def.modelSource().isEmpty() ? "none" : def.modelSource().toLower();
        int srcIdx = m_modelSourceCombo->findData(src);
        if (srcIdx < 0) srcIdx = m_modelSourceCombo->findData("none");
        m_modelSourceCombo->setCurrentIndex(srcIdx >= 0 ? srcIdx : 0);
    }
    m_modelPathEdit->setText(def.modelPath());
    m_modelNameEdit->setText(def.modelName());
    if (m_spiceSubcircuitEdit)
        m_spiceSubcircuitEdit->setPlainText(def.spiceSubcircuitCode());
    updateModelPathState();
}

void SymbolPropertiesPanel::saveToDefinition(SymbolDefinition& def) const {
    def.setName(m_nameEdit->text());
    def.setDescription(m_descriptionEdit->text());
    def.setCategory(m_categoryCombo->currentText());
    def.setReferencePrefix(m_prefixEdit->text());
    if (m_footprintEdit) def.setDefaultFootprint(m_footprintEdit->text());
    def.setModelSource(m_modelSourceCombo->currentData().toString());
    def.setModelPath(m_modelPathEdit->text());
    def.setModelName(m_modelNameEdit->text());
    if (m_spiceSubcircuitEdit)
        def.setSpiceSubcircuitCode(m_spiceSubcircuitEdit->toPlainText().trimmed());
}

void SymbolPropertiesPanel::blockAllSignals(bool block) {
    m_nameEdit->blockSignals(block);
    m_descriptionEdit->blockSignals(block);
    if (m_categoryCombo) m_categoryCombo->blockSignals(block);
    m_prefixEdit->blockSignals(block);
    m_footprintEdit->blockSignals(block);
    m_modelSourceCombo->blockSignals(block);
    m_modelPathEdit->blockSignals(block);
    m_modelNameEdit->blockSignals(block);
    if (m_spiceSubcircuitEdit) m_spiceSubcircuitEdit->blockSignals(block);
}
