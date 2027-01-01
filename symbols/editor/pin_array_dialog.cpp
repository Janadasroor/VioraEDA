/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pin_array_dialog.h"
#include "theme_manager.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

using Flux::Model::SymbolPrimitive;

PinArrayDialog::PinArrayDialog(int suggestedStartPin,
                               qreal gridPitch,
                               int unitCount,
                               int activeUnit,
                               QPointF suggestedAnchor,
                               QWidget* parent)
    : QDialog(parent)
    , m_suggestedStartPin(qMax(1, suggestedStartPin))
    , m_gridPitch(gridPitch > 0.0 ? gridPitch : 15.0)
    , m_suggestedAnchor(suggestedAnchor)
{
    setWindowTitle("Pin Array / Bus Generator");
    setMinimumWidth(480);
    setupUI(qMax(1, unitCount), activeUnit);
    applyTheme();
    updatePreview();
}

void PinArrayDialog::setupUI(int unitCount, int activeUnit) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(10);

    // Quick Presets Card
    auto* presetCard = new QFrame(this);
    presetCard->setObjectName("studioCard");
    auto* presetLay = new QVBoxLayout(presetCard);
    presetLay->setContentsMargins(10, 8, 10, 8);
    presetLay->setSpacing(6);

    auto* presetHdr = new QLabel("BUS & INTERFACE PRESETS", presetCard);
    presetHdr->setObjectName("studioCardHeader");
    presetLay->addWidget(presetHdr);

    auto* chipRow = new QHBoxLayout();
    chipRow->setSpacing(6);
    struct PresetDef {
        QString label;
        QString pattern;
        int count;
        int startIdx;
        int idxStep;
        QString side;
        QString elecType;
    };
    const QList<PresetDef> presets = {
        {"GPIO[0..7]", "PA{i}", 8, 0, 1, "Left", "Bidirectional"},
        {"DATA[7..0]", "D{i}", 8, 7, -1, "Right", "Bidirectional"},
        {"SPI (4)", "SCK, MOSI, MISO, CS_N", 4, 0, 1, "Left", "Input"},
        {"I2C (2)", "SCL, SDA", 2, 0, 1, "Left", "Bidirectional"},
        {"Power (2)", "VDD, VSS", 2, 0, 1, "Top", "Power Input"},
        {"Diff Pair", "DP_P, DP_N", 2, 0, 1, "Left", "Bidirectional"}
    };
    for (const auto& p : presets) {
        auto* btn = new QPushButton(p.label, presetCard);
        btn->setObjectName("presetChip");
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, p]() {
            applyPreset(p.pattern, p.count, p.startIdx, p.idxStep, p.side, p.elecType);
        });
        chipRow->addWidget(btn);
    }
    presetLay->addLayout(chipRow);
    root->addWidget(presetCard);

    // Parameters Card
    auto* cfgCard = new QFrame(this);
    cfgCard->setObjectName("studioCard");
    auto* cfgLay = new QVBoxLayout(cfgCard);
    cfgLay->setContentsMargins(10, 10, 10, 10);
    cfgLay->setSpacing(8);

    auto* cfgHdr = new QLabel("ARRAY PARAMETERS", cfgCard);
    cfgHdr->setObjectName("studioCardHeader");
    cfgLay->addWidget(cfgHdr);

    auto* grid = new QGridLayout();
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(7);

    m_patternEdit = new QLineEdit("PA{i}", cfgCard);
    m_patternEdit->setPlaceholderText("e.g. PA{i}, D{i}, or SCK, MOSI, MISO, CS_N");
    m_patternEdit->setToolTip("Use {i} for index substitution, or comma-separated explicit names.");

    m_countSpin = new QSpinBox(cfgCard);
    m_countSpin->setRange(1, 64);
    m_countSpin->setValue(8);

    m_startIdxSpin = new QSpinBox(cfgCard);
    m_startIdxSpin->setRange(0, 255);
    m_startIdxSpin->setValue(0);

    m_idxStepSpin = new QSpinBox(cfgCard);
    m_idxStepSpin->setRange(-16, 16);
    m_idxStepSpin->setValue(1);

    m_pinPrefixEdit = new QLineEdit(cfgCard);
    m_pinPrefixEdit->setPlaceholderText("Optional BGA prefix (e.g. A, B, AA)");
    m_pinPrefixEdit->setToolTip("Leave blank for numeric pins (1, 2, ...), or enter a letter prefix for BGA balls (A1, A2, ...).");

    m_startPinSpin = new QSpinBox(cfgCard);
    m_startPinSpin->setRange(1, 999);
    m_startPinSpin->setValue(m_suggestedStartPin);

    m_pinStepSpin = new QSpinBox(cfgCard);
    m_pinStepSpin->setRange(1, 32);
    m_pinStepSpin->setValue(1);

    m_sideCombo = new QComboBox(cfgCard);
    m_sideCombo->addItems({"Left", "Right", "Top", "Bottom"});

    m_elecTypeCombo = new QComboBox(cfgCard);
    m_elecTypeCombo->addItems({
        "Input", "Output", "Bidirectional", "Passive",
        "Power Input", "Power Output", "Tri-state",
        "Open Collector", "Open Emitter"
    });
    m_elecTypeCombo->setCurrentText("Bidirectional");

    m_pinShapeCombo = new QComboBox(cfgCard);
    m_pinShapeCombo->addItems({"Line", "Inverted", "Clock", "InvertedClock", "InputLow", "OutputLow"});

    m_lengthSpin = new QDoubleSpinBox(cfgCard);
    m_lengthSpin->setRange(5.0, 80.0);
    m_lengthSpin->setDecimals(1);
    m_lengthSpin->setSuffix(" u");
    m_lengthSpin->setValue(20.0);

    m_pitchSpin = new QDoubleSpinBox(cfgCard);
    m_pitchSpin->setRange(5.0, 100.0);
    m_pitchSpin->setDecimals(1);
    m_pitchSpin->setSuffix(" u");
    m_pitchSpin->setValue(m_gridPitch);

    m_startXSpin = new QDoubleSpinBox(cfgCard);
    m_startXSpin->setRange(-2000.0, 2000.0);
    m_startXSpin->setDecimals(1);
    m_startXSpin->setValue(m_suggestedAnchor.x());

    m_startYSpin = new QDoubleSpinBox(cfgCard);
    m_startYSpin->setRange(-2000.0, 2000.0);
    m_startYSpin->setDecimals(1);
    m_startYSpin->setValue(m_suggestedAnchor.y());

    m_unitCombo = new QComboBox(cfgCard);
    m_unitCombo->addItem("Shared (All Units)", 0);
    for (int u = 1; u <= unitCount; ++u) {
        m_unitCombo->addItem(QString("Unit %1").arg(QChar('A' + u - 1)), u);
    }
    int unitIdx = m_unitCombo->findData(unitCount > 1 ? activeUnit : 0);
    m_unitCombo->setCurrentIndex(unitIdx >= 0 ? unitIdx : 0);

    grid->addWidget(new QLabel("Name Pattern:", cfgCard), 0, 0);
    grid->addWidget(m_patternEdit, 0, 1, 1, 3);

    grid->addWidget(new QLabel("Pin Count:", cfgCard), 1, 0);
    grid->addWidget(m_countSpin, 1, 1);
    grid->addWidget(new QLabel("Side:", cfgCard), 1, 2);
    grid->addWidget(m_sideCombo, 1, 3);

    grid->addWidget(new QLabel("Start Index:", cfgCard), 2, 0);
    grid->addWidget(m_startIdxSpin, 2, 1);
    grid->addWidget(new QLabel("Index Step:", cfgCard), 2, 2);
    grid->addWidget(m_idxStepSpin, 2, 3);

    grid->addWidget(new QLabel("Start Pin #:", cfgCard), 3, 0);
    grid->addWidget(m_startPinSpin, 3, 1);
    grid->addWidget(new QLabel("Pin # Step:", cfgCard), 3, 2);
    grid->addWidget(m_pinStepSpin, 3, 3);

    grid->addWidget(new QLabel("Electrical:", cfgCard), 4, 0);
    grid->addWidget(m_elecTypeCombo, 4, 1);
    grid->addWidget(new QLabel("Assign Unit:", cfgCard), 4, 2);
    grid->addWidget(m_unitCombo, 4, 3);

    grid->addWidget(new QLabel("Pitch:", cfgCard), 5, 0);
    grid->addWidget(m_pitchSpin, 5, 1);
    grid->addWidget(new QLabel("Pin Length:", cfgCard), 5, 2);
    grid->addWidget(m_lengthSpin, 5, 3);

    grid->addWidget(new QLabel("Anchor X:", cfgCard), 6, 0);
    grid->addWidget(m_startXSpin, 6, 1);
    grid->addWidget(new QLabel("Anchor Y:", cfgCard), 6, 2);
    grid->addWidget(m_startYSpin, 6, 3);

    grid->addWidget(new QLabel("Pin # Prefix:", cfgCard), 7, 0);
    grid->addWidget(m_pinPrefixEdit, 7, 1);
    grid->addWidget(new QLabel("Pin Shape:", cfgCard), 7, 2);
    grid->addWidget(m_pinShapeCombo, 7, 3);

    cfgLay->addLayout(grid);
    root->addWidget(cfgCard);

    // Live Preview Card
    auto* prevCard = new QFrame(this);
    prevCard->setObjectName("studioCard");
    auto* prevLay = new QVBoxLayout(prevCard);
    prevLay->setContentsMargins(10, 8, 10, 8);
    prevLay->setSpacing(6);

    auto* prevHdrRow = new QHBoxLayout();
    auto* prevHdr = new QLabel("GENERATED PIN PREVIEW", prevCard);
    prevHdr->setObjectName("studioCardHeader");
    m_previewSummary = new QLabel("8 pins", prevCard);
    m_previewSummary->setObjectName("previewBadge");
    prevHdrRow->addWidget(prevHdr);
    prevHdrRow->addStretch();
    prevHdrRow->addWidget(m_previewSummary);
    prevLay->addLayout(prevHdrRow);

    m_previewBox = new QPlainTextEdit(prevCard);
    m_previewBox->setReadOnly(true);
    m_previewBox->setFixedHeight(96);
    m_previewBox->setObjectName("previewBox");
    prevLay->addWidget(m_previewBox);
    root->addWidget(prevCard);

    // Dialog buttons
    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch();
    auto* cancelBtn = new QPushButton("Cancel", this);
    cancelBtn->setCursor(Qt::PointingHandCursor);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    auto* genBtn = new QPushButton("Generate Pins", this);
    genBtn->setObjectName("primaryBtn");
    genBtn->setCursor(Qt::PointingHandCursor);
    genBtn->setDefault(true);
    connect(genBtn, &QPushButton::clicked, this, &QDialog::accept);

    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(genBtn);
    root->addLayout(btnRow);

    // Live preview updates
    connect(m_patternEdit, &QLineEdit::textChanged, this, &PinArrayDialog::updatePreview);
    connect(m_countSpin, qOverload<int>(&QSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_startIdxSpin, qOverload<int>(&QSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_idxStepSpin, qOverload<int>(&QSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_pinPrefixEdit, &QLineEdit::textChanged, this, &PinArrayDialog::updatePreview);
    connect(m_pinShapeCombo, &QComboBox::currentTextChanged, this, &PinArrayDialog::updatePreview);
    connect(m_startPinSpin, qOverload<int>(&QSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_pinStepSpin, qOverload<int>(&QSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_sideCombo, &QComboBox::currentTextChanged, this, &PinArrayDialog::updatePreview);
    connect(m_elecTypeCombo, &QComboBox::currentTextChanged, this, &PinArrayDialog::updatePreview);
    connect(m_lengthSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_pitchSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_startXSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_startYSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PinArrayDialog::updatePreview);
    connect(m_unitCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &PinArrayDialog::updatePreview);
}

void PinArrayDialog::applyTheme() {
    auto* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEng = theme && theme->type() == PCBTheme::Engineering;

    const QString bg = isLight ? "#f1f5f9" : (isEng ? "#0b1220" : "#16181d");
    const QString cardBg = isLight ? "#ffffff" : (isEng ? "#0f1a2e" : "#1c1f26");
    const QString fg = isLight ? "#0f172a" : "#e2e8f0";
    const QString muted = isLight ? "#475569" : "#94a3b8";
    const QString border = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString inputBg = isLight ? "#ffffff" : (isEng ? "#08101e" : "#111318");
    const QString accent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString accentHover = isEng ? "#0891b2" : (isLight ? "#1d4ed8" : "#2563eb");
    const QString btnBg = isLight ? "#f8fafc" : (isEng ? "#172554" : "#252a36");
    const QString btnHover = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#323a4c");

    QString css = QStringLiteral(
        "QDialog { background-color: @bg; color: @fg; }"
        "QFrame#studioCard { background-color: @cardBg; border: 1px solid @border; border-radius: 8px; }"
        "QLabel { background: transparent; color: @fg; font-size: 11px; }"
        "QLabel#studioCardHeader { color: @accent; font-size: 10px; font-weight: 700; letter-spacing: 0.7px; }"
        "QLabel#previewBadge { background-color: @btnBg; color: @accent; border: 1px solid @border; border-radius: 6px; padding: 1px 7px; font-size: 10px; font-weight: 700; }"
        "QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit#previewBox {"
        "  background-color: @inputBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 4px 7px; font-size: 11px;"
        "}"
        "QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: @accent; }"
        "QPlainTextEdit#previewBox { font-family: 'JetBrains Mono', 'Fira Code', monospace; font-size: 10px; color: @muted; }"
        "QPushButton { background-color: @btnBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 5px 12px; font-size: 11px; font-weight: 600; }"
        "QPushButton:hover { background-color: @btnHover; border-color: @accent; }"
        "QPushButton#presetChip { border-radius: 10px; padding: 3px 8px; font-size: 10px; font-weight: 600; }"
        "QPushButton#primaryBtn { background-color: @accent; color: #ffffff; border: none; border-radius: 6px; padding: 6px 16px; font-size: 12px; font-weight: 700; }"
        "QPushButton#primaryBtn:hover { background-color: @accentHover; }"
    );
    css.replace("@bg", bg).replace("@cardBg", cardBg).replace("@fg", fg)
       .replace("@muted", muted).replace("@border", border).replace("@inputBg", inputBg)
       .replace("@accentHover", accentHover).replace("@accent", accent)
       .replace("@btnHover", btnHover).replace("@btnBg", btnBg);
    setStyleSheet(css);
}

void PinArrayDialog::applyPreset(const QString& pattern, int count, int startIdx, int idxStep,
                                 const QString& side, const QString& elecType) {
    QSignalBlocker b1(m_patternEdit);
    QSignalBlocker b2(m_countSpin);
    QSignalBlocker b3(m_startIdxSpin);
    QSignalBlocker b4(m_idxStepSpin);
    QSignalBlocker b5(m_sideCombo);
    QSignalBlocker b6(m_elecTypeCombo);
    m_patternEdit->setText(pattern);
    m_countSpin->setValue(count);
    m_startIdxSpin->setValue(startIdx);
    m_idxStepSpin->setValue(idxStep);
    m_sideCombo->setCurrentText(side);
    m_elecTypeCombo->setCurrentText(elecType);
    updatePreview();
}

PinArrayConfig PinArrayDialog::config() const {
    PinArrayConfig cfg;
    cfg.namePattern = m_patternEdit->text().trimmed();
    cfg.count = m_countSpin->value();
    cfg.startIndex = m_startIdxSpin->value();
    cfg.indexStep = m_idxStepSpin->value();
    cfg.pinNumberPrefix = m_pinPrefixEdit ? m_pinPrefixEdit->text().trimmed() : QString();
    cfg.startPinNumber = m_startPinSpin->value();
    cfg.pinNumberStep = m_pinStepSpin->value();
    cfg.side = m_sideCombo->currentText();
    cfg.electricalType = m_elecTypeCombo->currentText();
    cfg.pinShape = m_pinShapeCombo ? m_pinShapeCombo->currentText() : QStringLiteral("Line");
    cfg.length = m_lengthSpin->value();
    cfg.pitch = m_pitchSpin->value();
    cfg.startX = m_startXSpin->value();
    cfg.startY = m_startYSpin->value();
    cfg.unit = m_unitCombo->currentData().toInt();
    return cfg;
}

QList<SymbolPrimitive> PinArrayDialog::generatedPins() const {
    return generatePins(config());
}

QList<SymbolPrimitive> PinArrayDialog::generatePins(const PinArrayConfig& cfg) {
    QList<SymbolPrimitive> out;
    const int n = qBound(1, cfg.count, 128);

    QString orientation = "Right";
    qreal stepX = 0.0;
    qreal stepY = cfg.pitch;
    if (cfg.side == "Right") {
        orientation = "Left";
        stepX = 0.0;
        stepY = cfg.pitch;
    } else if (cfg.side == "Top") {
        orientation = "Down";
        stepX = cfg.pitch;
        stepY = 0.0;
    } else if (cfg.side == "Bottom") {
        orientation = "Up";
        stepX = cfg.pitch;
        stepY = 0.0;
    }

    QStringList explicitNames;
    const bool isCommaList = !cfg.namePattern.contains("{i}") && cfg.namePattern.contains(',');
    if (isCommaList) {
        for (const QString& part : cfg.namePattern.split(',', Qt::SkipEmptyParts)) {
            explicitNames.append(part.trimmed());
        }
    }

    out.reserve(n);
    for (int k = 0; k < n; ++k) {
        const int idxVal = cfg.startIndex + k * cfg.indexStep;
        const int pinNum = cfg.startPinNumber + k * cfg.pinNumberStep;
        QString name;
        if (isCommaList && k < explicitNames.size()) {
            name = explicitNames[k];
        } else if (cfg.namePattern.contains("{i}")) {
            name = QString(cfg.namePattern).replace("{i}", QString::number(idxVal));
        } else if (!cfg.namePattern.isEmpty()) {
            name = QString("%1%2").arg(cfg.namePattern).arg(idxVal);
        } else {
            name = QString("P%1").arg(pinNum);
        }

        const QPointF pos(cfg.startX + k * stepX, cfg.startY + k * stepY);
        SymbolPrimitive pin = SymbolPrimitive::createPin(pos, pinNum, name, orientation, cfg.length);
        const QString prefix = cfg.pinNumberPrefix.trimmed();
        if (!prefix.isEmpty()) {
            const QString alphaNum = prefix + QString::number(pinNum);
            pin.data["number"] = alphaNum;
            pin.data["num"] = alphaNum;
        }
        pin.data["electricalType"] = cfg.electricalType.isEmpty() ? QString("Passive") : cfg.electricalType;
        if (!cfg.pinShape.isEmpty() && cfg.pinShape != QStringLiteral("Line")) {
            pin.data["pinShape"] = cfg.pinShape;
        }
        pin.setUnit(qMax(0, cfg.unit));
        pin.setBodyStyle(qMax(0, cfg.bodyStyle));
        out.append(pin);
    }
    return out;
}

void PinArrayDialog::updatePreview() {
    const PinArrayConfig cfg = config();
    const QList<SymbolPrimitive> pins = generatePins(cfg);
    if (m_previewSummary) {
        const QString unitStr = cfg.unit == 0 ? "Shared" : QString("Unit %1").arg(QChar('A' + cfg.unit - 1));
        m_previewSummary->setText(QString("%1 pins  •  %2  •  %3").arg(pins.size()).arg(cfg.side, unitStr));
    }
    QStringList lines;
    const int showMax = qMin(pins.size(), 6);
    for (int i = 0; i < showMax; ++i) {
        const auto& d = pins[i].data;
        lines.append(QString("#%1  %2  (%3)  @ (%4, %5)")
            .arg(d["number"].toVariant().toString(), -4)
            .arg(d["name"].toString(), -10)
            .arg(d["electricalType"].toString())
            .arg(d["x"].toDouble(), 0, 'f', 0)
            .arg(d["y"].toDouble(), 0, 'f', 0));
    }
    if (pins.size() > showMax) {
        const auto& last = pins.last().data;
        lines.append(QString("... (%1 more) ... #%2  %3  @ (%4, %5)")
            .arg(pins.size() - showMax)
            .arg(last["number"].toVariant().toString())
            .arg(last["name"].toString())
            .arg(last["x"].toDouble(), 0, 'f', 0)
            .arg(last["y"].toDouble(), 0, 'f', 0));
    }
    if (m_previewBox) {
        m_previewBox->setPlainText(lines.join('\n'));
    }
}
