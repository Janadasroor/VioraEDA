/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PIN_ARRAY_DIALOG_H
#define PIN_ARRAY_DIALOG_H

#include "../models/symbol_primitive.h"
#include <QDialog>
#include <QList>
#include <QString>

class QLineEdit;
class QSpinBox;
class QDoubleSpinBox;
class QComboBox;
class QPlainTextEdit;
class QLabel;

struct PinArrayConfig {
    QString namePattern = "PA{i}";
    int count = 8;
    int startIndex = 0;
    int indexStep = 1;
    QString pinNumberPrefix;           // Optional BGA/QFN alphanumeric prefix (e.g. "A", "B", "AA")
    int startPinNumber = 1;
    int pinNumberStep = 1;
    QString side = "Left";             // "Left", "Right", "Top", "Bottom"
    QString electricalType = "Bidirectional";
    QString pinShape = "Line";         // "Line", "Inverted", "Clock", "InvertedClock", "InputLow", "OutputLow"
    qreal length = 20.0;
    qreal pitch = 15.0;
    qreal startX = -90.0;
    qreal startY = -45.0;
    int unit = 0;                      // 0 = Shared, 1..N = Unit A..
    int bodyStyle = 0;                 // 0 = Shared, 1 = Standard, 2 = De Morgan
};

class PinArrayDialog : public QDialog {
    Q_OBJECT

public:
    explicit PinArrayDialog(int suggestedStartPin,
                            qreal gridPitch,
                            int unitCount,
                            int activeUnit,
                            QPointF suggestedAnchor,
                            QWidget* parent = nullptr);

    PinArrayConfig config() const;
    QList<Flux::Model::SymbolPrimitive> generatedPins() const;

    static QList<Flux::Model::SymbolPrimitive> generatePins(const PinArrayConfig& cfg);

private:
    void setupUI(int unitCount, int activeUnit);
    void applyTheme();
    void applyPreset(const QString& pattern, int count, int startIdx, int idxStep,
                     const QString& side, const QString& elecType);
    void updatePreview();

    int m_suggestedStartPin = 1;
    qreal m_gridPitch = 15.0;
    QPointF m_suggestedAnchor;

    QLineEdit* m_patternEdit = nullptr;
    QSpinBox* m_countSpin = nullptr;
    QSpinBox* m_startIdxSpin = nullptr;
    QSpinBox* m_idxStepSpin = nullptr;
    QLineEdit* m_pinPrefixEdit = nullptr;
    QSpinBox* m_startPinSpin = nullptr;
    QSpinBox* m_pinStepSpin = nullptr;
    QComboBox* m_sideCombo = nullptr;
    QComboBox* m_elecTypeCombo = nullptr;
    QComboBox* m_pinShapeCombo = nullptr;
    QDoubleSpinBox* m_lengthSpin = nullptr;
    QDoubleSpinBox* m_pitchSpin = nullptr;
    QDoubleSpinBox* m_startXSpin = nullptr;
    QDoubleSpinBox* m_startYSpin = nullptr;
    QComboBox* m_unitCombo = nullptr;
    QPlainTextEdit* m_previewBox = nullptr;
    QLabel* m_previewSummary = nullptr;
};

#endif // PIN_ARRAY_DIALOG_H
