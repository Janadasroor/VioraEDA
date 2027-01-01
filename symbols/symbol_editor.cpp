#include <QMenuBar>
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_editor.h"
#include "editor/symbol_properties_panel.h"
#include "editor/pin_array_dialog.h"
#include "editor/symbol_pin_table_panel.h"
#include "editor/symbol_wizard_panel.h"
#include "editor/symbol_library_browser_panel.h"
#include "../core/project/config_manager.h"
#include "symbol_library.h"
#include "kicad_symbol_importer.h"
#include "ltspice_symbol_importer.h"
#include "../core/project/library_index.h"
#include "../ui/property_editor.h"
#include <QGraphicsTextItem>
#include <QGraphicsDropShadowEffect>
#include "theme_manager.h"
#include "symbol_commands.h"
#include "pin_table_dialog.h"
#include "pin_modes_dialog.h"
#include "ui/ai_datasheet_import_dialog.h"
#include "../core/visuals/text_resolver.h"
#include "ui/text_properties_dialog.h"

#include <QGraphicsDropShadowEffect>
#include <QPlainTextEdit>
#include <QFileDialog>
#include <QFile>
#include <QSaveFile>
#include <QStyleOptionGraphicsItem>
#include <QPainterPathStroker>
#include <QTabWidget>
#include <QFormLayout>
#include <QLineEdit>
#include <QSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QTableWidget>
#include <QHeaderView>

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

QString runThemedSaveFileDialog(QWidget* parent, const QString& title, const QString& filter, const QString& suggested) {
    QFileDialog dlg(parent, title);
    dlg.setAcceptMode(QFileDialog::AcceptSave);
    dlg.setNameFilter(filter);
    if (!suggested.isEmpty()) dlg.selectFile(suggested);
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
static SymbolDefinition buildImportedSubcktSymbolForEditor(const SymbolEditor::ImportedSubcircuit& res) {
    SymbolDefinition def(res.subcktName);
    def.setDescription(QString("Auto-generated symbol for .subckt %1").arg(res.subcktName));
    def.setCategory("Integrated Circuits");
    def.setReferencePrefix("U");
    def.setDefaultValue(res.subcktName);
    def.setModelSource("library");
    def.setModelPath(res.relativeIncludePath);
    def.setModelName(res.subcktName);
    def.setSpiceModelName(res.subcktName);

    QMap<int, QString> mapping;
    QList<SymbolEditor::ImportedSubcircuit::PinMapping> pinMappings = res.pinMappings;
    if (pinMappings.isEmpty()) {
        for (int i = 0; i < res.pins.size(); ++i) {
            SymbolEditor::ImportedSubcircuit::PinMapping mappingEntry;
            mappingEntry.subcktPin = res.pins.at(i);
            mappingEntry.symbolPinName = res.pins.at(i);
            mappingEntry.symbolPinNumber = i + 1;
            pinMappings.append(mappingEntry);
        }
    }

    std::sort(pinMappings.begin(), pinMappings.end(), [](const auto& a, const auto& b) {
        return a.symbolPinNumber < b.symbolPinNumber;
    });

    const int pinCount = pinMappings.size();
    const int leftCount = (pinCount + 1) / 2;
    const int rightCount = pinCount - leftCount;
    const int pinsPerSide = qMax(leftCount, rightCount);
    const qreal bodyWidth = 120.0;
    const qreal pinSpacing = 25.0;
    const qreal pinLength = 20.0;
    const qreal bodyHalfHeight = qMax<qreal>(40.0, pinsPerSide * pinSpacing * 0.5);

    def.addPrimitive(SymbolPrimitive::createRect(QRectF(-bodyWidth / 2.0, -bodyHalfHeight, bodyWidth, bodyHalfHeight * 2.0), false));
    def.addPrimitive(SymbolPrimitive::createText(res.subcktName, QPointF(-30.0, -bodyHalfHeight - 18.0), 10));

    for (int i = 0; i < pinCount; ++i) {
        const auto& pinMapping = pinMappings.at(i);
        const bool leftSide = (i < leftCount);
        const int sideIndex = leftSide ? i : (i - leftCount);
        const int countOnSide = leftSide ? leftCount : (pinCount - leftCount);
        const int displayIndex = leftSide ? sideIndex : (countOnSide - 1 - sideIndex);
        const qreal y = ((countOnSide - 1) * pinSpacing * -0.5) + (displayIndex * pinSpacing);
        const QPointF pos(leftSide ? (-bodyWidth / 2.0 - pinLength) : (bodyWidth / 2.0 + pinLength), y);
        const QString orientation = leftSide ? "Right" : "Left";
        const int symbolPinNumber = pinMapping.symbolPinNumber;
        const QString subcktPinName = pinMapping.subcktPin;
        const QString symbolPinName = pinMapping.symbolPinName.isEmpty() ? subcktPinName : pinMapping.symbolPinName;

        SymbolPrimitive pin = SymbolPrimitive::createPin(pos, symbolPinNumber, symbolPinName, orientation, pinLength);
        def.addPrimitive(pin);
        mapping.insert(symbolPinNumber, subcktPinName);
    }

    def.setSpiceNodeMapping(mapping);
    return def;
}

} // namespace

#include <QGraphicsItem>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QSet>
#include <QDir>
#include <algorithm>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QSplitter>
#include <QMessageBox>
#include <QInputDialog>
#include <QFileDialog>
#include <QActionGroup>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QTimer>
#include <QScrollArea>
#include <QScrollBar>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <QSvgRenderer>
#include <QKeyEvent>
#include <QDebug>
#include <QUndoStack>
#include <QUndoCommand>
#include <QTreeWidget>
#include <QRegularExpression>
#include "config_manager.h"

namespace {
QString resolveModelPathForEditor(const QString& rawPath, const QString& source, const QString& projectKey = QString()) {
    const QString trimmed = rawPath.trimmed();
    if (trimmed.isEmpty()) return QString();

    QFileInfo fi(trimmed);
    if (fi.isAbsolute()) {
        return fi.exists() ? fi.absoluteFilePath() : QString();
    }

    if (source == "project") {
        if (projectKey.trimmed().isEmpty()) return QString();
        QString candidate = QDir(projectKey).filePath(trimmed);
        if (QFileInfo::exists(candidate)) return QFileInfo(candidate).absoluteFilePath();
        return QString();
    }

    QStringList roots = ConfigManager::instance().libraryRoots();
    for (const QString& root : roots) {
        if (root.trimmed().isEmpty()) continue;
        QString candidate = QDir(root).filePath(trimmed);
        if (QFileInfo::exists(candidate)) return candidate;
    }

    QString baseName = QFileInfo(trimmed).fileName();
    QStringList modelDirs = ConfigManager::instance().modelPaths();
    for (const QString& dir : modelDirs) {
        QString candidate = QDir(dir).filePath(trimmed);
        if (QFileInfo::exists(candidate)) return candidate;
        if (!baseName.isEmpty()) {
            candidate = QDir(dir).filePath(baseName);
            if (QFileInfo::exists(candidate)) return candidate;
        }
    }

    return QString();
}

QString detectModelNameFromFile(const QString& filePath, const QString& prefix) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return QString();

    QRegularExpression subcktRe("^\\s*\\.subckt\\s+([^\\s]+)", QRegularExpression::CaseInsensitiveOption);
    QRegularExpression modelRe("^\\s*\\.model\\s+([^\\s]+)", QRegularExpression::CaseInsensitiveOption);

    QString foundSubckt;
    QString foundModel;
    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        if (foundSubckt.isEmpty()) {
            auto m = subcktRe.match(line);
            if (m.hasMatch()) foundSubckt = m.captured(1).trimmed();
        }
        if (foundModel.isEmpty()) {
            auto m = modelRe.match(line);
            if (m.hasMatch()) foundModel = m.captured(1).trimmed();
        }
        if (!foundSubckt.isEmpty() && !foundModel.isEmpty()) break;
    }

    const QString base = QFileInfo(filePath).completeBaseName();
    if (!base.isEmpty()) {
        if (foundSubckt.compare(base, Qt::CaseInsensitive) == 0) return foundSubckt;
        if (foundModel.compare(base, Qt::CaseInsensitive) == 0) return foundModel;
    }

    const QString p = prefix.trimmed().toUpper();
    const bool preferSubckt = (p == "X");
    const bool preferModel = (p == "D" || p == "Q" || p == "M" || p == "J");

    if (preferSubckt && !foundSubckt.isEmpty()) return foundSubckt;
    if (preferModel && !foundModel.isEmpty()) return foundModel;

    if (!foundSubckt.isEmpty()) return foundSubckt;
    if (!foundModel.isEmpty()) return foundModel;
    return QString();
}

QPair<QString, QString> classifyModelBindingPath(const QString& absolutePath, const QString& projectKey) {
    const QString cleanPath = QDir::cleanPath(QDir::fromNativeSeparators(absolutePath));
    if (cleanPath.isEmpty()) return {QString("none"), QString()};

    if (!projectKey.trimmed().isEmpty()) {
        const QString cleanProject = QDir::cleanPath(QDir::fromNativeSeparators(projectKey));
        const QString relativeProjectPath = QDir(cleanProject).relativeFilePath(cleanPath);
        if (!relativeProjectPath.startsWith("../") && relativeProjectPath != "..") {
            return {QString("project"), QDir::fromNativeSeparators(relativeProjectPath)};
        }
    }

    const QStringList roots = ConfigManager::instance().libraryRoots();
    for (const QString& root : roots) {
        if (root.trimmed().isEmpty()) continue;
        const QString cleanRoot = QDir::cleanPath(QDir::fromNativeSeparators(root));
        const QString relativeRootPath = QDir(cleanRoot).relativeFilePath(cleanPath);
        if (!relativeRootPath.startsWith("../") && relativeRootPath != "..") {
            return {QString("library"), QDir::fromNativeSeparators(relativeRootPath)};
        }
    }

    return {QString("absolute"), cleanPath};
}

QString normalizePinNameForStatus(QString text) {
    text = text.trimmed().toLower();
    text.replace(QRegularExpression("[^a-z0-9]+"), "");
    if (text == "plus" || text == "noninv" || text == "noninverting" || text == "inp" || text == "inplus") return "inplus";
    if (text == "minus" || text == "inv" || text == "inverting" || text == "inn" || text == "inminus") return "inminus";
    if (text == "vdd" || text == "vcc" || text == "vp" || text == "vplus" || text == "supplyplus") return "vplus";
    if (text == "vss" || text == "vee" || text == "vn" || text == "vminus" || text == "supplyminus") return "vminus";
    if (text == "gnd" || text == "ground" || text == "vss0") return "gnd";
    if (text == "out" || text == "output") return "out";
    return text;
}

struct MappingStatusInfo {
    QString label;
    QString detail;
    QColor color;
};
}
#include <QTableWidget>
#include <QListWidget>
#include <QTextEdit>
#include <QJsonDocument>
#include <QTreeWidgetItem>
#include <QFont>
#include <QPointer>
#include <QGuiApplication>
#include <QScreen>
#include <QShowEvent>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include "config_manager.h"

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Construction
// ─────────────────────────────────────────────────────────────────────────────

namespace {
QString symbolEditorStateKey(const QString& projectKey) {
    const QString trimmed = projectKey.trimmed();
    if (trimmed.isEmpty()) return QStringLiteral("SymbolEditor");
    const QByteArray hash = QCryptographicHash::hash(trimmed.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("SymbolEditor_") + QString::fromLatin1(hash);
}

void translatePrimitive(SymbolPrimitive& prim, qreal dx, qreal dy) {
    switch (prim.type) {
    case SymbolPrimitive::Line:
        prim.data["x1"] = prim.data.value("x1").toDouble() + dx;
        prim.data["y1"] = prim.data.value("y1").toDouble() + dy;
        prim.data["x2"] = prim.data.value("x2").toDouble() + dx;
        prim.data["y2"] = prim.data.value("y2").toDouble() + dy;
        break;
    case SymbolPrimitive::Bezier:
        prim.data["x1"] = prim.data.value("x1").toDouble() + dx;
        prim.data["y1"] = prim.data.value("y1").toDouble() + dy;
        prim.data["x2"] = prim.data.value("x2").toDouble() + dx;
        prim.data["y2"] = prim.data.value("y2").toDouble() + dy;
        prim.data["x3"] = prim.data.value("x3").toDouble() + dx;
        prim.data["y3"] = prim.data.value("y3").toDouble() + dy;
        prim.data["x4"] = prim.data.value("x4").toDouble() + dx;
        prim.data["y4"] = prim.data.value("y4").toDouble() + dy;
        break;
    case SymbolPrimitive::Rect:
    case SymbolPrimitive::Arc:
    case SymbolPrimitive::Text:
    case SymbolPrimitive::Pin:
    case SymbolPrimitive::Image:
        prim.data["x"] = prim.data.value("x").toDouble() + dx;
        prim.data["y"] = prim.data.value("y").toDouble() + dy;
        break;
    case SymbolPrimitive::Circle: {
        const bool hasCenterX = prim.data.contains("centerX");
        const bool hasCenterY = prim.data.contains("centerY");
        const bool hasCx = prim.data.contains("cx");
        const bool hasCy = prim.data.contains("cy");
        if (hasCenterX) prim.data["centerX"] = prim.data.value("centerX").toDouble() + dx;
        if (hasCenterY) prim.data["centerY"] = prim.data.value("centerY").toDouble() + dy;
        if (hasCx) prim.data["cx"] = prim.data.value("cx").toDouble() + dx;
        if (hasCy) prim.data["cy"] = prim.data.value("cy").toDouble() + dy;
        break;
    }
    case SymbolPrimitive::Polygon: {
        QJsonArray points = prim.data.value("points").toArray();
        for (int i = 0; i < points.size(); ++i) {
            QJsonObject p = points[i].toObject();
            p["x"] = p.value("x").toDouble() + dx;
            p["y"] = p.value("y").toDouble() + dy;
            points[i] = p;
        }
        prim.data["points"] = points;
        break;
    }
    default:
        break;
    }
}
}

namespace {
SymbolEditor::HostCallbacks g_symbolEditorHostCallbacks;
}

void SymbolEditor::setHostCallbacks(HostCallbacks callbacks) {
    g_symbolEditorHostCallbacks = std::move(callbacks);
}

const SymbolEditor::HostCallbacks& SymbolEditor::hostCallbacks() {
    return g_symbolEditorHostCallbacks;
}

SymbolEditor::SymbolEditor(QWidget* parent)
    : QMainWindow(parent)
    , m_undoStack(new QUndoStack(this)) {
    setObjectName("SymbolEditor");
    setupUI();
    m_symbol.setReferencePrefix(m_prefixEdit->text());
    m_undoStack->setClean();
    setProjectKey(QString());
    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &SymbolEditor::applyTheme);
}

SymbolEditor::SymbolEditor(const SymbolDefinition& symbol, QWidget* parent)
    : QMainWindow(parent)
    , m_symbol(symbol)
    , m_undoStack(new QUndoStack(this)) {
    setObjectName("SymbolEditor");
    setupUI();
    setProjectKey(QString());
    setSymbolDefinition(symbol);
    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &SymbolEditor::applyTheme);
}

SymbolEditor::~SymbolEditor() {
    if (m_canvas && m_canvas->scene()) m_canvas->scene()->disconnect(this);
    if (m_canvas) m_canvas->removeOverlayItems();
    // Clear undo stack while m_canvas->scene() is still alive, so command destructors
    // can safely check scene() on their visuals without use-after-free.
    if (m_undoStack) {
        m_undoStack->clear();
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Scene helpers
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;
    
    theme->applyToWidget(this);

    // Override the palette Highlight to neutral so dialogs (QInputDialog, QMessageBox)
    // don't get blue buttons inherited from m_accentColor.
    {
        QPalette p = palette();
        p.setColor(QPalette::Highlight, QColor("#52525b"));
        p.setColor(QPalette::HighlightedText, Qt::white);
        setPalette(p);
    }

    QString bg = theme->windowBackground().name();
    QString panelBg = theme->panelBackground().name();
    QString fg = theme->textColor().name();
    QString textSec = theme->textSecondary().name();
    QString border = theme->panelBorder().name();
    QString accent = theme->accentColor().name();
    const bool isLight = (theme->type() == PCBTheme::Light);
    const bool isEng = (theme->type() == PCBTheme::Engineering);
    QString focusColor = isEng ? accent : (isLight ? "#64748b" : "#52525b");
    QString inputBg = isLight ? "#ffffff" : (isEng ? "#0b1220" : "#121212");
    QString btnBg = isLight ? "#f8fafc" : (isEng ? "#1e293b" : "#2d2d30");
    QString btnHover = isLight ? "#e2e8f0" : (isEng ? "#334155" : "#3c3c3c");
    QString selBg = isLight ? "#dbeafe" : (isEng ? "#0e7490" : "#3c3c3c");
    QString selText = isLight ? "#0f172a" : "#ffffff";
    QString btnPressed = isLight ? "#cbd5e1" : (isEng ? "#0f172a" : "#3f3f46");

    if (theme->type() == PCBTheme::Light) {
        QPalette pal = palette();
        pal.setColor(QPalette::Button, QColor(inputBg));
        pal.setColor(QPalette::ButtonText, QColor(fg));
        pal.setColor(QPalette::Highlight, QColor(selBg));
        pal.setColor(QPalette::HighlightedText, QColor(selText));
        setPalette(pal);

        const QString comboStyle = QString(
            "QComboBox { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 4px 22px 4px 8px; }"
            "QComboBox::drop-down { border: none; width: 20px; background: transparent; }"
            "QComboBox::down-arrow { image: url(:/icons/arrow_down_dark.svg); width: 10px; height: 10px; }"
            "QComboBox QAbstractItemView { background: %1; color: %2; selection-background-color: %4; selection-color: %5; }"
        ).arg(inputBg, fg, border, selBg, selText);

        const QString spinStyle = QString(
            "QSpinBox, QDoubleSpinBox { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
            "QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { border: none; }"
        ).arg(inputBg, fg, border);

        for (auto* cb : findChildren<QComboBox*>()) {
            cb->setStyleSheet(comboStyle);
            QPalette p = cb->palette();
            p.setColor(QPalette::Button, QColor(inputBg));
            p.setColor(QPalette::Base, QColor(inputBg));
            p.setColor(QPalette::Window, QColor(inputBg));
            p.setColor(QPalette::Text, QColor(fg));
            p.setColor(QPalette::ButtonText, QColor(fg));
            p.setColor(QPalette::Highlight, QColor(selBg));
            p.setColor(QPalette::HighlightedText, QColor(selText));
            cb->setPalette(p);
        }
        for (auto* sb : findChildren<QSpinBox*>()) {
            sb->setStyleSheet(spinStyle);
            QPalette p = sb->palette();
            p.setColor(QPalette::Button, QColor(inputBg));
            p.setColor(QPalette::Base, QColor(inputBg));
            p.setColor(QPalette::Window, QColor(inputBg));
            p.setColor(QPalette::Text, QColor(fg));
            p.setColor(QPalette::ButtonText, QColor(fg));
            p.setColor(QPalette::Highlight, QColor(selBg));
            p.setColor(QPalette::HighlightedText, QColor(selText));
            sb->setPalette(p);
        }
        for (auto* dsb : findChildren<QDoubleSpinBox*>()) {
            dsb->setStyleSheet(spinStyle);
            QPalette p = dsb->palette();
            p.setColor(QPalette::Button, QColor(inputBg));
            p.setColor(QPalette::Base, QColor(inputBg));
            p.setColor(QPalette::Window, QColor(inputBg));
            p.setColor(QPalette::Text, QColor(fg));
            p.setColor(QPalette::ButtonText, QColor(fg));
            p.setColor(QPalette::Highlight, QColor(selBg));
            p.setColor(QPalette::HighlightedText, QColor(selText));
            dsb->setPalette(p);
        }
    } else {
        // Clear any sticky Light-theme inline stylesheets when switching back to Dark/Engineering
        for (auto* cb : findChildren<QComboBox*>()) cb->setStyleSheet(QString());
        for (auto* sb : findChildren<QSpinBox*>()) sb->setStyleSheet(QString());
        for (auto* dsb : findChildren<QDoubleSpinBox*>()) dsb->setStyleSheet(QString());
    }

    const QString mainStyle = QString(
        "QWidget { selection-background-color: %10; selection-color: %11; }"
        "QMainWindow { background-color: %1; }"
        "QMenuBar { background-color: %2; color: %3; border-bottom: 1px solid %5; }"
        "QMenuBar::item:selected { background-color: %9; }"
        "QMenu { background-color: %2; color: %3; border: 1px solid %5; }"
        "QMenu::item:selected { background-color: %10; color: %11; }"
        "QMainWindow::separator { background-color: %5; width: 1px; height: 1px; }"
        "QMainWindow::separator:hover { background-color: %6; }"
        "QDockWidget { color: %3; font-weight: 700; font-size: 10px; }"
        "QDockWidget::title { background-color: %2; padding: 5px 8px; border-bottom: 1px solid %5; text-align: left; }"
        "QWidget#studioDockTitle { background-color: %2; border-bottom: 1px solid %5; }"
        "QLabel#studioDockTitleLabel { background: transparent; color: %4; font-size: 10px; font-weight: 700; letter-spacing: 0.9px; }"
        "QToolButton#studioDockCloseBtn { background: transparent; color: %4; border: none; border-radius: 3px; font-size: 12px; font-weight: 600; padding: 0px; min-width: 18px; max-width: 18px; min-height: 18px; max-height: 18px; }"
        "QToolButton#studioDockCloseBtn:hover { background-color: %9; color: %3; }"
        "QTabBar::tab { background-color: %2; color: %4; border: none; border-bottom: 1px solid %5; padding: 5px 9px; font-size: 10px; font-weight: 600; border-radius: 0px; margin: 0px; }"
        "QTabBar::tab:left, QTabBar::tab:right { min-width: 22px; min-height: 66px; padding: 6px 2px; border: none; border-bottom: 1px solid %5; }"
        "QTabBar::tab:selected { background-color: %1; color: %3; font-weight: 700; }"
        "QTabBar::tab:left:selected { border-left: 2px solid %6; }"
        "QTabBar::tab:right:selected { border-right: 2px solid %6; }"
        "QTabBar::tab:hover:!selected { background-color: %9; color: %3; }"
        "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }"
        "QScrollBar::handle:vertical { background: %5; min-height: 28px; border-radius: 4px; }"
        "QScrollBar::handle:vertical:hover { background: %6; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
        "QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; }"
        "QScrollBar::handle:horizontal { background: %5; min-width: 28px; border-radius: 4px; }"
        "QScrollBar::handle:horizontal:hover { background: %6; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }"
        "QGroupBox { border: 1px solid %5; margin-top: 14px; padding-top: 14px; color: %13; font-size: 11px; font-weight: 700; border-radius: 8px; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 5px; }"
        "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background-color: %7; border: 1px solid %5; padding: 4px 8px; color: %3; border-radius: 3px; }"
        "QLineEdit:focus, QComboBox:focus { border-color: %13; }"
        "QLineEdit::selection, QComboBox::selection, QSpinBox::selection, QDoubleSpinBox::selection { background: %10; color: %11; }"
        "QComboBox::drop-down { border: none; width: 20px; background: transparent; }"
        "QComboBox::down-arrow { image: url(%14); width: 10px; height: 10px; }"
        "QComboBox QAbstractItemView { background: %7; color: %3; selection-background-color: %10; selection-color: %11; }"
        "QTreeWidget { border: none; background-color: transparent; }"
        "QPushButton { background-color: %8; border: 1px solid %5; padding: 6px 12px; color: %3; border-radius: 4px; }"
        "QPushButton:hover { background-color: %9; border-color: %13; }"
        "QPushButton:pressed { background-color: %12; color: %3; border-color: %5; }"
        "QPushButton:default { background-color: %8; border-color: %5; }"
        "QPushButton:default:pressed { background-color: %12; border-color: %5; }"
        "QScrollArea { border: none; background-color: %1; }"
    );
    const QString arrowIcon = isLight ? ":/icons/arrow_down_dark.svg" : ":/icons/arrow_down.svg";
    setStyleSheet(mainStyle.arg(bg, panelBg, fg, textSec, border, accent, inputBg, btnBg, btnHover)
                           .replace("%10", selBg).replace("%11", selText)
                           .replace("%12", btnPressed).replace("%13", focusColor)
                           .replace("%14", arrowIcon));
    if (menuBar()) {
        menuBar()->setStyleSheet(QString(
            "QMenuBar { background-color: %1; color: %2; border-bottom: 1px solid %3; }"
            "QMenuBar::item:selected { background-color: %4; }"
            "QMenu { background-color: %1; color: %2; border: 1px solid %3; }"
            "QMenu::item:selected { background-color: %5; color: %6; }"
        ).arg(panelBg, fg, border, btnHover, selBg, selText));
    }

    QString toolbarStyle = theme->toolbarStylesheet();
    if (theme->type() == PCBTheme::Light) {
        QString toolBtnHover = "#f1f5f9";
        QString toolBtnChecked = "#e2e8f0";
        toolbarStyle = QString(
            "QToolBar {"
            "   background: %1;"
            "   border: none;"
            "   border-bottom: 1px solid %2;"
            "   padding: 6px;"
            "   spacing: 6px;"
            "}"
            "QToolButton {"
            "   background-color: transparent;"
            "   border: 1px solid transparent;"
            "   border-radius: 6px;"
            "   padding: 6px;"
            "   color: %6;"
            "}"
            "QToolButton:hover {"
            "   background-color: %3;"
            "   border-color: %2;"
            "}"
            "QToolButton:checked, QToolButton:pressed {"
            "   background-color: %4;"
            "   border: 1px solid %2;"
            "}"
            "QToolBar QComboBox {"
            "   background-color: %5;"
            "   color: %6;"
            "   border: 1px solid %2;"
            "   border-radius: 4px;"
            "   padding: 3px 8px;"
            "}"
            "QToolBar QComboBox QAbstractItemView {"
            "   background: %5;"
            "   color: %6;"
            "   selection-background-color: %4;"
            "   selection-color: %6;"
            "}"
        ).arg(bg, border, toolBtnHover, toolBtnChecked, inputBg, textSec);
    } else {
        toolbarStyle += QString(
            "QToolBar#TopToolbar QToolButton:checked, QToolBar#TopToolbar QToolButton:pressed, "
            "QToolBar#LeftToolBar QToolButton:checked {"
            "  border: 1px solid %1;"
            "}"
        ).arg(focusColor);
    }
    toolbarStyle += QString(
        "QToolBar#TopToolbar { spacing: 2px; padding: 3px 8px; }"
        "QToolBar#TopToolbar QToolButton { color: %1; min-width: 24px; min-height: 24px; padding: 4px; border-radius: 4px; }"
        "QToolBar#LeftToolBar { spacing: 3px; padding: 5px 3px; }"
        "QToolBar#LeftToolBar QToolButton { color: %1; min-width: 28px; min-height: 28px; padding: 5px; border-radius: 5px; }"
        "QToolButton:checked { color: %1; }"
    ).arg(theme->type() == PCBTheme::Light ? textSec : fg);
    {
        const QString tbPillBg = isLight ? "#f1f5f9" : (isEng ? "#0f1a2e" : "#1e2128");
        const QString tbPillHover = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#282c36");
        const QString tbPillAccent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
        const QString tbCheckedBg = isLight ? "rgba(37,99,235,0.12)" : (isEng ? "rgba(6,182,212,0.16)" : "rgba(59,130,246,0.16)");
        toolbarStyle += QString(
            "QPushButton#tbPillBtn { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px 8px; font-size: 11px; font-weight: 600; min-height: 20px; }"
            "QPushButton#tbPillBtn:hover { background-color: %4; border-color: %5; }"
            "QPushButton#tbPillBtn:checked { background-color: %6; color: %5; border-color: %5; }"
            "QComboBox#tbPillCombo { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 2px 7px; font-size: 11px; font-weight: 600; min-height: 20px; min-width: 42px; }"
        ).arg(tbPillBg, fg, border, tbPillHover, tbPillAccent, tbCheckedBg);
    }
    if (m_toolbar) m_toolbar->setStyleSheet(toolbarStyle);
    if (m_leftToolbar) m_leftToolbar->setStyleSheet(toolbarStyle);
    auto makePanelIcon = [](const QString& type) -> QIcon {
        auto drawState = [&](const QColor& strokeCol, const QColor& accentCol, qreal opacity) {
            QPixmap px(64, 64);
            px.fill(Qt::transparent);
            px.setDevicePixelRatio(2.0);
            QPainter p(&px);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setOpacity(opacity);

            QColor fillBg = strokeCol;
            fillBg.setAlpha(22);
            p.setPen(QPen(strokeCol, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(fillBg);
            p.drawRoundedRect(QRectF(5.5, 7.5, 21.0, 17.0), 3.0, 3.0);

            QColor paneFill = accentCol;
            paneFill.setAlpha(95);
            p.setPen(QPen(accentCol, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(paneFill);
            if (type == "left") {
                p.drawRoundedRect(QRectF(5.5, 7.5, 6.5, 17.0), 2.5, 2.5);
            } else if (type == "bottom") {
                p.drawRoundedRect(QRectF(5.5, 18.0, 21.0, 6.5), 2.5, 2.5);
            } else if (type == "right") {
                p.drawRoundedRect(QRectF(20.0, 7.5, 6.5, 17.0), 2.5, 2.5);
            }
            p.end();
            return px;
        };
        QColor normalColor = ThemeManager::theme() ? ThemeManager::theme()->textColor() : Qt::white;
        QColor accentColor = ThemeManager::theme() ? ThemeManager::theme()->accentColor() : QColor("#38bdf8");
        QIcon ic;
        ic.addPixmap(drawState(normalColor, accentColor, 1.0), QIcon::Normal, QIcon::Off);
        ic.addPixmap(drawState(normalColor, accentColor, 0.35), QIcon::Disabled, QIcon::Off);
        return ic;
    };
    auto retintActionList = [this, &makePanelIcon](const QList<QAction*>& actions) {
        for (QAction* action : actions) {
            if (!action) continue;
            const QString iconPath = action->property("iconPath").toString();
            if (!iconPath.isEmpty()) {
                action->setIcon(getThemeIcon(iconPath));
            } else {
                const QString panelType = action->property("panelIconType").toString();
                if (!panelType.isEmpty()) {
                    action->setIcon(makePanelIcon(panelType));
                }
            }
            if (QMenu* sub = action->menu()) {
                for (QAction* subAct : sub->actions()) {
                    if (!subAct) continue;
                    const QString subPath = subAct->property("iconPath").toString();
                    if (!subPath.isEmpty()) subAct->setIcon(getThemeIcon(subPath));
                }
            }
        }
    };
    if (m_toolbar) retintActionList(m_toolbar->actions());
    if (m_leftToolbar) retintActionList(m_leftToolbar->actions());
    if (menuBar()) retintActionList(menuBar()->actions());
    retintActionList(m_alignActions);
    retintActionList(m_distributeActions);
    
    if (m_statusBar) {
        const QString statusBg = isLight ? "#f8fafc" : (isEng ? "#080f1d" : "#12141a");
        const QString statusAccent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#60a5fa");
        m_statusBar->setStyleSheet(QString(
            "QStatusBar { background-color: %1; color: %2; border-top: 1px solid %3; font-size: 10px; min-height: 24px; max-height: 24px; padding: 0 8px; }"
            "QStatusBar::item { border: none; }"
            "QStatusBar QLabel { background: transparent; color: %2; font-size: 10px; padding: 0 4px; }"
            "QStatusBar QLabel#statusPill { background: transparent; color: %2; border: none; border-left: 1px solid %3; padding: 0 8px; font-family: 'JetBrains Mono', 'Monospace'; font-size: 10px; font-weight: 500; }"
            "QStatusBar QLabel#statusAccentPill { background: transparent; color: %4; border: none; border-left: 1px solid %3; padding: 0 8px; font-family: 'JetBrains Mono', 'Monospace'; font-size: 10px; font-weight: 700; }"
            "QStatusBar QComboBox { background: %5; color: %2; border: 1px solid %3; border-radius: 3px; font-family: 'JetBrains Mono', 'Monospace'; font-size: 10px; font-weight: 600; padding: 0px 5px; min-height: 16px; max-height: 18px; }"
            "QStatusBar QComboBox:focus { border-color: %4; }"
        ).arg(statusBg, fg, border, statusAccent, inputBg));
    }
    
    {
        // Dock stylesheet must include QPushButton rules because setting
        // a stylesheet on a QDockWidget blocks inheritance from parent.
        QString dockBase = theme->dockStylesheet();
        QString dockSS = dockBase + QString(
            "QPushButton { background-color: %1; border: 1px solid %2; padding: 6px 12px; color: %3; border-radius: 4px; }"
            "QPushButton:hover { background-color: %4; border-color: %5; }"
            "QPushButton:pressed { background-color: %6; color: %3; border-color: %2; }"
            "QPushButton:default { background-color: %1; border-color: %2; }"
            "QPushButton:default:pressed { background-color: %6; border-color: %2; }"
        ).arg(btnBg, border, fg, btnHover, focusColor, btnPressed);
        for (auto dock : findChildren<QDockWidget*>()) {
            dock->setStyleSheet(dockSS);
        }
    }

    if (m_libraryBrowser) {
        m_libraryBrowser->applyTheme();
    }

    if (m_pinTablePanel) {
        m_pinTablePanel->applyTheme();
    }

    const QString codeBg = isLight ? "#f8fafc" : (isEng ? "#060b16" : "#0d1117");
    if (m_codePreview) {
        m_codePreview->setStyleSheet(QString("background-color: %1; color: %2; border: none;").arg(
            codeBg, isLight ? "#334155" : "#d1d5db"
        ));
    }
    
    if (m_wizardPanel) {
        m_wizardPanel->applyTheme();
    }

    if (m_srcList) {
        m_srcList->setStyleSheet(QString(
            "QListWidget { background-color: %1; color: %2; font-size: 11px; border: none; padding: 6px; }"
            "QListWidget::item { padding: 6px 8px; border-radius: 5px; margin-bottom: 2px; }"
            "QListWidget::item:selected { background-color: %3; color: %4; }"
        ).arg(codeBg, fg, selBg, selText));
    }

    if (m_canvas) {
        QPalette vp = m_canvas->palette();
        vp.setColor(QPalette::Highlight, QColor("#90caf9"));
        m_canvas->setPalette(vp);
        m_canvas->viewport()->setPalette(vp);
        m_canvas->viewport()->update();
    }
    if (m_propertiesPanel) {
        m_propertiesPanel->applyTheme();
    }
    if (m_canvasHudTop && m_canvasHudBottom) {
        const QString hudBg = isLight ? "rgba(255, 255, 255, 232)" : (isEng ? "rgba(11, 18, 32, 224)" : "rgba(22, 24, 29, 224)");
        const QString hudBorder = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
        const QString hudAccent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
        const QString hudHover = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#323a4c");
        const QString unitPillBg = isLight ? "#f1f5f9" : (isEng ? "#172554" : "#252a36");
        QString topHudCss = QStringLiteral(
            "QFrame#canvasHudTop { background-color: @hudBg; border: 1px solid @hudBorder; border-radius: 8px; }"
            "QLabel#hudSymTitle { background: transparent; color: @fg; font-size: 11px; font-weight: 700; }"
            "QLabel#hudSymMeta { background: transparent; color: @textSec; font-size: 10px; font-weight: 600; }"
            "QComboBox#hudUnitCombo { background-color: @unitBg; color: @fg; border: 1px solid @hudBorder; border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; min-height: 18px; }"
            "QComboBox#hudUnitCombo:hover { border-color: @hudAccent; }"
            "QComboBox#hudUnitCombo::drop-down { border: none; width: 16px; background: transparent; }"
            "QComboBox#hudUnitCombo::down-arrow { image: url(@arrowIcon); width: 9px; height: 9px; }"
            "QComboBox#hudUnitCombo QAbstractItemView { background-color: @unitBg; color: @fg; selection-background-color: @hudAccent; selection-color: #ffffff; border: 1px solid @hudBorder; }"
            "QPushButton#hudAddUnitBtn { background-color: @unitBg; color: @hudAccent; border: 1px solid @hudBorder; border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; min-width: 18px; min-height: 18px; }"
            "QPushButton#hudAddUnitBtn:hover { background-color: @hudHover; border-color: @hudAccent; }"
            "QLabel#hudSrcOk { background-color: rgba(16,185,129,0.16); color: #10b981; border: 1px solid rgba(16,185,129,0.45); border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; }"
            "QLabel#hudSrcWarn { background-color: rgba(245,158,11,0.18); color: #f59e0b; border: 1px solid rgba(245,158,11,0.5); border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; }"
        );
        topHudCss.replace("@hudBg", hudBg).replace("@hudBorder", hudBorder)
                 .replace("@fg", fg).replace("@textSec", textSec)
                 .replace("@unitBg", unitPillBg).replace("@hudAccent", hudAccent)
                 .replace("@hudHover", hudHover).replace("@arrowIcon", arrowIcon);
        m_canvasHudTop->setStyleSheet(topHudCss);

        m_canvasHudBottom->setStyleSheet(QString(
            "QFrame#canvasHudBottom { background-color: %1; border: 1px solid %2; border-radius: 8px; }"
            "QPushButton { background: transparent; color: %3; border: none; border-radius: 5px; padding: 3px 8px; font-size: 11px; font-weight: 600; min-height: 20px; }"
            "QPushButton#hudZoomBtn { font-family: 'JetBrains Mono', 'Monospace'; font-size: 11px; font-weight: 700; min-width: 44px; padding: 3px 6px; }"
            "QPushButton:hover { background-color: %4; color: %5; }"
        ).arg(hudBg, hudBorder, fg, hudHover, hudAccent));
        const QColor shadowColor = isLight ? QColor(15, 23, 42, 34) : QColor(0, 0, 0, 88);
        for (QWidget* hud : {static_cast<QWidget*>(m_canvasHudTop), static_cast<QWidget*>(m_canvasHudBottom), static_cast<QWidget*>(m_canvasHudAlign)}) {
            if (hud) {
                if (auto* fx = qobject_cast<QGraphicsDropShadowEffect*>(hud->graphicsEffect())) {
                    fx->setColor(shadowColor);
                }
            }
        }
        if (m_canvasHudAlign) {
            m_canvasHudAlign->setStyleSheet(QString(
                "QFrame#canvasHudAlign { background-color: %1; border: 1px solid %2; border-radius: 8px; }"
                "QToolButton { background: transparent; border: none; border-radius: 5px; padding: 3px; min-width: 24px; min-height: 24px; }"
                "QToolButton:hover:enabled { background-color: %3; }"
                "QToolButton:disabled { opacity: 0.45; }"
            ).arg(hudBg, hudBorder, hudHover));
        }
        repositionCanvasHud();
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – setSymbolDefinition / applySymbolDefinition
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::setSymbolDefinition(const SymbolDefinition& def) {
    m_undoStack->clear();
    applySymbolDefinition(def);
    markSubcktMappingSynchronized();
}

void SymbolEditor::applySymbolDefinition(const SymbolDefinition& def) {
    if (m_livePreview) m_livePreview->setSymbol(def);
    if (m_statsLabel) {
        int pinCount = 0;
        for (const auto& pr : def.primitives()) {
            if (pr.type == SymbolPrimitive::Pin) ++pinCount;
        }
        m_statsLabel->setText(QString("%1 Pin%2  •  %3 Item%4")
            .arg(pinCount).arg(pinCount == 1 ? "" : "s")
            .arg(def.primitives().size()).arg(def.primitives().size() == 1 ? "" : "s"));
    }
    updateCanvasHudInfo();
    // 1. Capture current selection indices
    QList<int> selectedIndices;
    for (QGraphicsItem* item : m_canvas->scene()->selectedItems()) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx != -1) selectedIndices.append(idx);
    }

    // 2. Clear and rebuild scene
    m_canvas->clearScene();
    m_symbol = def;

    // Sync UI metadata — block signals to prevent reentrant updateCodePreview/
    // updateOverlayLabels while the scene is in an inconsistent state.
    if (m_propertiesPanel) {
        m_propertiesPanel->blockAllSignals(true);
        m_propertiesPanel->loadFromDefinition(def);
        m_propertiesPanel->blockAllSignals(false);
    }

    // Update Unit Selector if needed
    if (m_unitCombo) {
        m_unitCombo->blockSignals(true);
        int prevUnit = m_currentUnit;
        m_unitCombo->clear();
        m_unitCombo->addItem("All Units", 0);
        for (int u = 1; u <= def.unitCount(); ++u) {
            m_unitCombo->addItem(QString("Unit %1").arg(QChar('A' + u - 1)), u);
        }
        int idx = m_unitCombo->findData(prevUnit);
        m_unitCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        m_currentUnit = m_unitCombo->currentData().toInt();
        m_unitCombo->blockSignals(false);
    }

    // Rebuild primitive visuals
    QList<SymbolPrimitive> effective = def.effectivePrimitives();
    QList<SymbolPrimitive> local = def.primitives();
    
    m_canvas->m_drawnItems.reserve(effective.size());
    for (int i = 0; i < effective.size(); ++i) {
        // Filter by unit
        if (m_currentUnit != 0 && effective[i].unit() != 0 && effective[i].unit() != m_currentUnit) {
            continue;
        }
        
        // Filter by style
        if (m_currentStyle != 0 && effective[i].bodyStyle() != 0 && effective[i].bodyStyle() != m_currentStyle) {
            continue;
        }

        // Is this primitive local or inherited?
        bool isInherited = (i < (effective.size() - local.size()));
        
        QGraphicsItem* visual = m_canvas->buildVisual(effective[i], i);
        if (visual) {
            if (isInherited) {
                visual->setOpacity(0.5);
                visual->setFlag(QGraphicsItem::ItemIsSelectable, false);
                visual->setFlag(QGraphicsItem::ItemIsMovable, false);
                visual->setData(10, "inherited"); // Tag for logic
            }
            m_canvas->scene()->addItem(visual);
            m_canvas->m_drawnItems.append(visual);
            
            // 3. Restore selection (only for local items)
            if (!isInherited && selectedIndices.contains(i - (effective.size() - local.size()))) {
                visual->setSelected(true);
            }
        }
    }

    m_canvas->updateOverlayLabels();
    updateCodePreview();
    if (m_pinTablePanel) {
        m_pinTablePanel->updatePinTable();
    }
    updateSubcktMappingTable();
    m_canvas->updateGuideAnchors();
    m_canvas->updateResizeHandles();
}

SymbolDefinition SymbolEditor::symbolDefinition() const {
    SymbolDefinition def = m_symbol;
    if (m_propertiesPanel) {
        m_propertiesPanel->saveToDefinition(def);
    }
    if (m_subcktMappingTable) {
        QMap<int, QString> mapping;
        for (int row = 0; row < m_subcktMappingTable->rowCount(); ++row) {
            QTableWidgetItem* pinNumberItem = m_subcktMappingTable->item(row, 0);
            QTableWidgetItem* subcktPinItem = m_subcktMappingTable->item(row, 2);
            if (!pinNumberItem || !subcktPinItem) continue;
            const int pinNumber = pinNumberItem->text().toInt();
            const QString subcktPin = subcktPinItem->text().trimmed();
            if (pinNumber > 0 && !subcktPin.isEmpty()) {
                mapping.insert(pinNumber, subcktPin);
            }
        }
        def.setSpiceNodeMapping(mapping);
    }
    return def;
}

QStringList SymbolEditor::currentSymbolPinNames() const {
    QStringList pinNames;
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : m_symbol.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) pinPrimitives.append(&prim);
    }

    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });

    for (const SymbolPrimitive* prim : pinPrimitives) {
        pinNames << prim->data.value("name").toString().trimmed();
    }
    return pinNames;
}

QString SymbolEditor::currentSymbolPinSignature() const {
    QStringList parts;
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : m_symbol.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) pinPrimitives.append(&prim);
    }

    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });

    for (const SymbolPrimitive* prim : pinPrimitives) {
        parts << QString("%1:%2")
                     .arg(prim->data.value("number").toInt())
                     .arg(prim->data.value("name").toString().trimmed());
    }
    return parts.join("|");
}

void SymbolEditor::markSubcktMappingSynchronized() {
    m_subcktMappingPinSignature = currentSymbolPinSignature();
    refreshSubcktMappingStatus();
}

QStringList SymbolEditor::currentSubcktPinNames() const {
    QStringList pins;
    const QString modelName = m_modelNameEdit ? m_modelNameEdit->text().trimmed() : QString();
    if (modelName.isEmpty()) return pins;

    if (!g_symbolEditorHostCallbacks.findSubcircuitPins) return pins;
    return g_symbolEditorHostCallbacks.findSubcircuitPins(modelName);
}

QStringList SymbolEditor::buildSmartSubcktMapping(const QStringList& subcktPins) const {
    QStringList mapping;
    const QStringList symbolPins = currentSymbolPinNames();
    for (int i = 0; i < symbolPins.size(); ++i) mapping << QString();

    QMap<QString, int> subcktIndexByNormalized;
    for (int i = 0; i < subcktPins.size(); ++i) {
        const QString normalized = normalizePinNameForStatus(subcktPins.at(i));
        if (!normalized.isEmpty() && !subcktIndexByNormalized.contains(normalized)) {
            subcktIndexByNormalized.insert(normalized, i);
        }
    }

    QSet<int> usedSubcktIndexes;
    for (int i = 0; i < symbolPins.size(); ++i) {
        const QString normalized = normalizePinNameForStatus(symbolPins.at(i));
        if (normalized.isEmpty()) continue;
        auto it = subcktIndexByNormalized.constFind(normalized);
        if (it != subcktIndexByNormalized.constEnd() && !usedSubcktIndexes.contains(it.value())) {
            mapping[i] = subcktPins.at(it.value());
            usedSubcktIndexes.insert(it.value());
        }
    }

    for (int i = 0; i < mapping.size() && i < subcktPins.size(); ++i) {
        if (mapping[i].isEmpty() && !usedSubcktIndexes.contains(i)) {
            mapping[i] = subcktPins.at(i);
            usedSubcktIndexes.insert(i);
        }
    }

    return mapping;
}

void SymbolEditor::applySubcktMappingList(const QStringList& mappedPins) {
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    QMap<int, QString> mapping;
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : newDef.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) pinPrimitives.append(&prim);
    }

    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });

    for (int i = 0; i < pinPrimitives.size(); ++i) {
        const int pinNumber = pinPrimitives.at(i)->data.value("number").toInt();
        const QString pinName = pinPrimitives.at(i)->data.value("name").toString().trimmed();
        const QString mappedPin = (i < mappedPins.size()) ? mappedPins.at(i).trimmed() : QString();
        mapping.insert(pinNumber, mappedPin.isEmpty() ? pinName : mappedPin);
    }

    newDef.setSpiceNodeMapping(mapping);
    if (m_undoStack) {
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, tr("Update Subcircuit Mapping")));
    } else {
        m_symbol.setSpiceNodeMapping(mapping);
        updateSubcktMappingTable();
        markSubcktMappingSynchronized();
        updateCodePreview();
    }
}

void SymbolEditor::openSubcircuitPicker() {
    if (!g_symbolEditorHostCallbacks.pickSubcircuit) {
        QMessageBox::information(this, "Subcircuit Picker", "Subcircuit picker host is not registered.");
        return;
    }
    const QString currentModel = m_modelNameEdit ? m_modelNameEdit->text().trimmed() : QString();
    PickedSubcircuit picked;
    if (!g_symbolEditorHostCallbacks.pickSubcircuit(currentModel, currentSymbolPinNames(), this, picked)) {
        return;
    }

    const QString selected = picked.modelName.trimmed();
    if (selected.isEmpty()) return;

    if (m_modelNameEdit) m_modelNameEdit->setText(selected);
    if (m_modelSourceCombo && m_modelPathEdit && g_symbolEditorHostCallbacks.findLibraryPath) {
        const QString libraryPath = g_symbolEditorHostCallbacks.findLibraryPath(selected).trimmed();
        if (!libraryPath.isEmpty()) {
            const auto binding = classifyModelBindingPath(libraryPath, m_projectKey);
            const int sourceIndex = m_modelSourceCombo->findData(binding.first);
            if (sourceIndex >= 0) m_modelSourceCombo->setCurrentIndex(sourceIndex);
            m_modelPathEdit->setText(binding.second);
        }
    }

    if (picked.applySmartMap || picked.applyByOrder) {
        const QStringList subcktPins = picked.applySmartMap
            ? picked.suggestedMapping
            : picked.subcktPins;
        applySubcktMappingList(subcktPins);
    }

    updateCodePreview();
}

void SymbolEditor::onApplySmartSubcktMapping() {
    const QStringList subcktPins = currentSubcktPinNames();
    if (subcktPins.isEmpty()) {
        QMessageBox::information(this, "Smart Map", "Select a valid subcircuit model before applying smart mapping.");
        return;
    }
    applySubcktMappingList(buildSmartSubcktMapping(subcktPins));
}

void SymbolEditor::onApplyOrderedSubcktMapping() {
    const QStringList subcktPins = currentSubcktPinNames();
    if (subcktPins.isEmpty()) {
        QMessageBox::information(this, "Map By Order", "Select a valid subcircuit model before applying ordered mapping.");
        return;
    }
    applySubcktMappingList(subcktPins);
}

void SymbolEditor::onClearSubcktMapping() {
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    QMap<int, QString> mapping;
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : newDef.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) pinPrimitives.append(&prim);
    }
    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });
    for (const SymbolPrimitive* prim : pinPrimitives) {
        const int pinNumber = prim->data.value("number").toInt();
        const QString pinName = prim->data.value("name").toString().trimmed();
        mapping.insert(pinNumber, pinName);
    }
    newDef.setSpiceNodeMapping(mapping);
    if (m_undoStack) {
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, tr("Clear Subcircuit Mapping")));
    } else {
        m_symbol.setSpiceNodeMapping(mapping);
        updateSubcktMappingTable();
        markSubcktMappingSynchronized();
        updateCodePreview();
    }
}

void SymbolEditor::onAIDatasheetImport() {
    AIDatasheetImportDialog dlg(this);
    if (dlg.exec() == QDialog::Accepted) {
        const auto pins = dlg.generatedPins();
        if (!pins.isEmpty()) {
            const SymbolDefinition oldDef = m_symbol;
            for (const auto& pin : pins) {
                m_symbol.addPrimitive(pin);
            }
            // Mark as modified and refresh preview/view via undo command
            m_undoStack->push(new UpdateSymbolCommand(this, oldDef, m_symbol, tr("AI Pin Generation")));
        }
    }
}

void SymbolEditor::onImportSpiceSubcircuit() {
    if (!g_symbolEditorHostCallbacks.importSubcircuit) {
        QMessageBox::information(this, "Import SPICE Subcircuit", "Subcircuit import host is not registered.");
        return;
    }
    if (m_undoStack && !m_undoStack->isClean()) {
        if (QMessageBox::question(this, "Import SPICE Subcircuit",
                "Current symbol has unsaved changes. Discard changes and import subcircuit?")
                != QMessageBox::Yes) {
            return;
        }
    }
    ImportedSubcircuit res;
    if (!g_symbolEditorHostCallbacks.importSubcircuit(m_projectKey, this, res)) return;
    SymbolDefinition imported = buildImportedSubcktSymbolForEditor(res);
    applySymbolDefinition(imported);
    m_undoStack->clear();
    m_undoStack->setClean();
    m_lastSaveTarget = SaveTarget::None;
    statusBar()->showMessage(QString("Imported SPICE subcircuit %1 into Symbol Editor").arg(res.subcktName), 4000);
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – UI Setup
// ─────────────────────────────────────────────────────────────────────────────

QIcon SymbolEditor::getThemeIcon(const QString& path, bool tinted) {
    Q_UNUSED(tinted);
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) {
        return QIcon(path);
    }

    const bool isLight = (theme->type() == PCBTheme::Light);
    const bool isEng = (theme->type() == PCBTheme::Engineering);
    const QString fgHex = theme->textColor().name();
    const QString neutralDarkOnLight = QStringLiteral("#1e293b");
    const QString neutralOnDark = isEng ? QStringLiteral("#94a3b8") : QStringLiteral("#cbd5e1");

    QPixmap normalPix(64, 64);
    normalPix.fill(Qt::transparent);

    bool renderedSvg = false;
    if (path.endsWith(".svg", Qt::CaseInsensitive)) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            QString svg = QString::fromUtf8(file.readAll());
            // Resolve currentColor to active theme foreground
            svg.replace("currentColor", fgHex, Qt::CaseInsensitive);

            if (isLight) {
                // Remap white/light neutral strokes to dark slate for Light theme
                svg.replace("#ffffff", neutralDarkOnLight, Qt::CaseInsensitive);
                svg.replace("#e0e0e0", neutralDarkOnLight, Qt::CaseInsensitive);
                svg.replace("#cccccc", neutralDarkOnLight, Qt::CaseInsensitive);
                // Deepen neon dark-theme accents for crisp WCAG contrast on white
                svg.replace("#18ffff", "#0891b2", Qt::CaseInsensitive);
                svg.replace("#38bdf8", "#0284c7", Qt::CaseInsensitive);
                svg.replace("#06b6d4", "#0891b2", Qt::CaseInsensitive);
                svg.replace("#10b981", "#059669", Qt::CaseInsensitive);
                svg.replace("#f59e0b", "#d97706", Qt::CaseInsensitive);
                svg.replace("#ffd740", "#d97706", Qt::CaseInsensitive);
                svg.replace("#448aff", "#2563eb", Qt::CaseInsensitive);
                svg.replace("#ff5252", "#dc2626", Qt::CaseInsensitive);
                svg.replace("#536dfe", "#4f46e5", Qt::CaseInsensitive);
            } else {
                // Lift dark-slate/black structural strokes so they stay visible on dark chrome
                svg.replace("#4b5563", neutralOnDark, Qt::CaseInsensitive);
                svg.replace("#64748b", neutralOnDark, Qt::CaseInsensitive);
                svg.replace("#000000", neutralOnDark, Qt::CaseInsensitive);
            }

            QSvgRenderer renderer(svg.toUtf8());
            if (renderer.isValid()) {
                QPainter p(&normalPix);
                p.setRenderHint(QPainter::Antialiasing, true);
                renderer.render(&p, QRectF(0, 0, 64, 64));
                p.end();
                renderedSvg = true;
            }
        }
    }

    if (!renderedSvg) {
        QIcon fallback(path);
        normalPix = fallback.pixmap(QSize(64, 64));
        if (normalPix.isNull()) return fallback;
    }

    normalPix.setDevicePixelRatio(2.0);

    QPixmap disabledPix(64, 64);
    disabledPix.fill(Qt::transparent);
    {
        QPainter dp(&disabledPix);
        dp.setOpacity(0.35);
        dp.drawPixmap(0, 0, normalPix);
        dp.end();
    }
    disabledPix.setDevicePixelRatio(2.0);

    QIcon themed;
    themed.addPixmap(normalPix, QIcon::Normal, QIcon::Off);
    themed.addPixmap(normalPix, QIcon::Active, QIcon::Off);
    themed.addPixmap(normalPix, QIcon::Selected, QIcon::Off);
    themed.addPixmap(disabledPix, QIcon::Disabled, QIcon::Off);
    return themed;
}

void SymbolEditor::setupUI() {
    setWindowTitle("Symbol Editor");
    resize(1280, 850);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumSize(800, 600);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

    // Ensure standard window decorations and working maximize/minimize buttons (XFCE needs explicit hints)
    setWindowFlags(windowFlags()
                   | Qt::Window
                   | Qt::WindowTitleHint
                   | Qt::WindowSystemMenuHint
                   | Qt::WindowMaximizeButtonHint
                   | Qt::WindowMinimizeButtonHint
                   | Qt::WindowCloseButtonHint);

    // ── Main Canvas ─────────────────────────────────────────────────────────
    m_canvas = new SymbolCanvas(this, this);
    setCentralWidget(m_canvas);
    connectViewSignals();

    // ── Menus & Toolbars ───────────────────────────────────────────────────
    createMenuBar();
    createToolBar();
    addToolBar(Qt::TopToolBarArea, m_toolbar);
    addToolBar(Qt::LeftToolBarArea, m_leftToolbar);
    setupCanvasHud();

    // ── Docks ───────────────────────────────────────────────────────────────
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::VerticalTabs);

    // ZONE 1: THE INSPECTOR (Right Side - Properties & Metadata)
    // ---------------------------------------------------------
    m_propsDock = new QDockWidget("Properties", this);
    m_propsDock->setObjectName("PropertiesDock");
    
    m_propertiesPanel = new SymbolPropertiesPanel(this, this);
    m_propsDock->setWidget(m_propertiesPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_propsDock);
    m_propsDock->raise();

    // Map legacy pointers to internal widgets of the properties panel
    m_nameEdit = m_propertiesPanel->nameEdit();
    m_descriptionEdit = m_propertiesPanel->descriptionEdit();
    m_categoryCombo = m_propertiesPanel->categoryCombo();
    m_prefixEdit = m_propertiesPanel->prefixEdit();
    m_footprintEdit = m_propertiesPanel->footprintEdit();
    m_modelSourceCombo = m_propertiesPanel->modelSourceCombo();
    m_modelPathEdit = m_propertiesPanel->modelPathEdit();
    m_modelNameEdit = m_propertiesPanel->modelNameEdit();
    m_spiceSubcircuitEdit = m_propertiesPanel->spiceSubcircuitEdit();
    m_embeddedCodeWidget = m_propertiesPanel->embeddedCodeWidget();
    m_aiPanel = m_propertiesPanel->aiPanel();
    m_livePreview = m_propertiesPanel->livePreview();
    m_propertyEditor = m_propertiesPanel->propertyEditor();
    m_propsTabWidget = m_propertiesPanel->tabWidget();

    // ZONE 2: THE NAVIGATOR (Left Side - Assets & Wizards)
    // ----------------------------------------------------
    auto* libDock = new QDockWidget("Library", this);
    libDock->setObjectName("LibraryDock");
    m_libraryBrowser = new SymbolLibraryBrowserPanel(this, libDock);
    libDock->setWidget(m_libraryBrowser);
    addDockWidget(Qt::LeftDockWidgetArea, libDock);

    auto* wizDock = new QDockWidget("IC Wizard", this);
    wizDock->setObjectName("WizardDock");
    m_wizardPanel = new SymbolWizardPanel(m_canvas, this);
    m_wizardPanel->setProjectKey(m_projectKey);
    wizDock->setWidget(m_wizardPanel);
    addDockWidget(Qt::LeftDockWidgetArea, wizDock);

    connect(m_wizardPanel, &SymbolWizardPanel::symbolGenerated,
            this, &SymbolEditor::onWizardSymbolGenerated);
    connect(m_wizardPanel, &SymbolWizardPanel::importSpiceSubcircuitRequested,
            this, &SymbolEditor::onImportSpiceSubcircuit);
    connect(m_wizardPanel, &SymbolWizardPanel::importKicadSymbolRequested,
            this, &SymbolEditor::onImportKicadSymbol);
    connect(m_wizardPanel, &SymbolWizardPanel::importLtspiceSymbolRequested,
            this, &SymbolEditor::onImportLtspiceSymbol);
    connect(m_wizardPanel, &SymbolWizardPanel::saveCurrentAsTemplateRequested,
            this, &SymbolEditor::onWizardSaveTemplate);

    tabifyDockWidget(libDock, wizDock);
    libDock->raise();

    // ZONE 3: THE CONSOLE (Bottom - Data & Validation)
    // ------------------------------------------------
    auto* pinDock = new QDockWidget("Pins", this);
    pinDock->setObjectName("PinDock");
    m_pinTablePanel = new SymbolPinTablePanel(this, pinDock);
    pinDock->setWidget(m_pinTablePanel);
    addDockWidget(Qt::BottomDockWidgetArea, pinDock);

    auto* codeDock = new QDockWidget("JSON", this);
    codeDock->setObjectName("CodeDock");
    m_codePreview = new QTextEdit();
    m_codePreview->setReadOnly(true);
    m_codePreview->setFont(QFont("Monospace", 9));
    codeDock->setWidget(m_codePreview);
    addDockWidget(Qt::BottomDockWidgetArea, codeDock);

    auto* srcDock = new QDockWidget("SRC", this);
    srcDock->setObjectName("SRCDock");
    m_srcList = new QListWidget();
    connect(m_srcList, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item || !m_canvas || !m_canvas->scene()) return;
        const QVariant rawIdx = item->data(Qt::UserRole);
        if (!rawIdx.isValid()) return;
        const int idx = rawIdx.toInt();
        if (idx >= 0 && idx < m_canvas->m_drawnItems.size() && m_canvas->m_drawnItems[idx]) {
            m_canvas->scene()->clearSelection();
            m_canvas->m_drawnItems[idx]->setSelected(true);
            m_canvas->centerOn(m_canvas->m_drawnItems[idx]);
        }
    });
    srcDock->setWidget(m_srcList);
    addDockWidget(Qt::BottomDockWidgetArea, srcDock);

    tabifyDockWidget(pinDock, codeDock);
    tabifyDockWidget(codeDock, srcDock);
    pinDock->raise();

    auto installStudioDockHeader = [](QDockWidget* dock, const QString& title) {
        if (!dock) return;
        auto* hdr = new QWidget(dock);
        hdr->setObjectName("studioDockTitle");
        hdr->setFixedHeight(26);
        auto* lay = new QHBoxLayout(hdr);
        lay->setContentsMargins(10, 0, 6, 0);
        lay->setSpacing(4);
        auto* lbl = new QLabel(title.toUpper(), hdr);
        lbl->setObjectName("studioDockTitleLabel");
        auto* closeBtn = new QToolButton(hdr);
        closeBtn->setObjectName("studioDockCloseBtn");
        closeBtn->setText(QString::fromUtf8("×"));
        closeBtn->setToolTip("Close panel");
        closeBtn->setCursor(Qt::PointingHandCursor);
        QObject::connect(closeBtn, &QToolButton::clicked, dock, &QDockWidget::close);
        lay->addWidget(lbl);
        lay->addStretch();
        lay->addWidget(closeBtn);
        dock->setTitleBarWidget(hdr);
    };
    installStudioDockHeader(m_propsDock, "Properties");
    installStudioDockHeader(libDock, "Library");
    installStudioDockHeader(wizDock, "IC Wizard");
    installStudioDockHeader(pinDock, "Pins");
    installStudioDockHeader(codeDock, "JSON");
    installStudioDockHeader(srcDock, "SRC");

    resizeDocks({libDock, wizDock, m_propsDock}, {264, 264, 268}, Qt::Horizontal);
    resizeDocks({pinDock}, {180}, Qt::Vertical);
    QTimer::singleShot(0, this, [this, libDock, wizDock]() {
        resizeDocks({libDock, wizDock, m_propsDock}, {264, 264, 268}, Qt::Horizontal);
    });

    m_statusBar = new QStatusBar(this);
    setStatusBar(m_statusBar);
    createStatusBar();

    // Panel toggle icons (match schematic editor panel toggles)
    auto makePanelIcon = [](const QString& type) -> QIcon {
        QPixmap px(32, 32);
        px.fill(Qt::transparent);
        QPainter p(&px);
        p.setRenderHint(QPainter::Antialiasing);
        QColor color = Qt::white;
        if (ThemeManager::theme()) {
            color = ThemeManager::theme()->textColor();
        }
        p.setPen(QPen(color, 2));
        p.drawRect(6, 8, 20, 16);
        p.setBrush(color);
        if (type == "left") {
            p.drawRect(6, 8, 6, 16);
        } else if (type == "bottom") {
            p.drawRect(6, 18, 20, 6);
        } else if (type == "right") {
            p.drawRect(20, 8, 6, 16);
        }
        p.end();
        return QIcon(px);
    };

    m_toolbar->addSeparator();

    // Left sidebar toggle (hides both Library + Wizard docks)
    {
        QAction* leftToggle = new QAction(makePanelIcon("left"), "Toggle Left Sidebar", this);
        leftToggle->setProperty("panelIconType", "left");
        leftToggle->setToolTip("Toggle Left Sidebar");
        leftToggle->setCheckable(true);
        leftToggle->setChecked(true);
        m_toolbar->addAction(leftToggle);
        connect(leftToggle, &QAction::toggled, this, [libDock, wizDock](bool visible) {
            if (libDock) libDock->setVisible(visible);
            if (wizDock) wizDock->setVisible(visible);
        });
        // Sync check state if any dock in the left group changes visibility
        auto syncLeft = [leftToggle, libDock, wizDock]() {
            const bool anyOpen = (libDock && !libDock->isHidden()) || (wizDock && !wizDock->isHidden());
            QSignalBlocker block(leftToggle);
            leftToggle->setChecked(anyOpen);
        };
        if (libDock) connect(libDock, &QDockWidget::visibilityChanged, this, syncLeft);
        if (wizDock) connect(wizDock, &QDockWidget::visibilityChanged, this, syncLeft);
    }

    // Bottom panel toggle (hides Pin + JSON Source + Rule Checker docks)
    {
        QAction* bottomToggle = new QAction(makePanelIcon("bottom"), "Toggle Bottom Panel", this);
        bottomToggle->setProperty("panelIconType", "bottom");
        bottomToggle->setToolTip("Toggle Bottom Panel");
        bottomToggle->setCheckable(true);
        bottomToggle->setChecked(true);
        m_toolbar->addAction(bottomToggle);
        connect(bottomToggle, &QAction::toggled, this, [pinDock, codeDock, srcDock](bool visible) {
            if (pinDock) pinDock->setVisible(visible);
            if (codeDock) codeDock->setVisible(visible);
            if (srcDock) srcDock->setVisible(visible);
        });
        auto syncBottom = [bottomToggle, pinDock, codeDock, srcDock]() {
            const bool anyOpen = (pinDock && !pinDock->isHidden())
                              || (codeDock && !codeDock->isHidden())
                              || (srcDock && !srcDock->isHidden());
            QSignalBlocker block(bottomToggle);
            bottomToggle->setChecked(anyOpen);
        };
        if (pinDock) connect(pinDock, &QDockWidget::visibilityChanged, this, syncBottom);
        if (codeDock) connect(codeDock, &QDockWidget::visibilityChanged, this, syncBottom);
        if (srcDock) connect(srcDock, &QDockWidget::visibilityChanged, this, syncBottom);
    }

    // Right sidebar toggle
    if (m_propsDock) {
        QAction* propsToggle = m_propsDock->toggleViewAction();
        propsToggle->setIcon(makePanelIcon("right"));
        propsToggle->setProperty("panelIconType", "right");
        propsToggle->setText("Toggle Right Sidebar");
        propsToggle->setToolTip("Toggle Right Sidebar");
        m_toolbar->addAction(propsToggle);
    }

    m_toolbar->addSeparator();

    // Quick Grid Size picker
    auto* tbGridCombo = new QComboBox(this);
    tbGridCombo->setObjectName("tbPillCombo");
    tbGridCombo->addItems({"5", "10", "15", "25", "50"});
    tbGridCombo->setCurrentText("15");
    tbGridCombo->setToolTip("Canvas Grid Spacing");
    connect(tbGridCombo, &QComboBox::currentTextChanged, this, &SymbolEditor::onGridSizeChanged);
    m_toolbar->addWidget(tbGridCombo);

    // Snap-to-Grid toggle (Dots/Lines and Center 0,0 live exclusively in the bottom canvas HUD)
    m_tbGridStyleBtn = nullptr;
    m_tbSnapBtn = new QPushButton("Snap", this);
    m_tbSnapBtn->setObjectName("tbPillBtn");
    m_tbSnapBtn->setCheckable(true);
    m_tbSnapBtn->setChecked(true);
    m_tbSnapBtn->setCursor(Qt::PointingHandCursor);
    m_tbSnapBtn->setToolTip("Toggle Snap to Grid");
    connect(m_tbSnapBtn, &QPushButton::toggled, this, [this](bool on) {
        if (m_canvas) m_canvas->setSnapToGrid(on);
        if (statusBar()) statusBar()->showMessage(on ? "Grid snap: ON" : "Grid snap: OFF", 1500);
    });
    m_toolbar->addWidget(m_tbSnapBtn);
}

#include <QApplication>
#include <QMetaMethod>

void SymbolEditor::onPlaceInSchematic() {
    SymbolDefinition def = symbolDefinition();
    if (!def.isValid()) {
        QMessageBox::warning(this, "Place Symbol", "Current symbol is empty or invalid.");
        return;
    }
    const bool hasSignalReceiver = isSignalConnected(QMetaMethod::fromSignal(&SymbolEditor::placeInSchematicRequested));
    Q_EMIT placeInSchematicRequested(def);
    if (hasSignalReceiver) {
        return;
    }

    if (g_symbolEditorHostCallbacks.placeInSchematic &&
        g_symbolEditorHostCallbacks.placeInSchematic(def)) {
        return;
    }
    QMessageBox::information(this, "Place in Schematic",
        "Open a schematic editor first, then use this button to place the symbol.");
}

void SymbolEditor::connectViewSignals() {
    if (!m_canvas) return;
    connect(m_canvas, &SymbolCanvas::contextMenuRequested, this, &SymbolEditor::onCanvasContextMenu);
    connect(m_canvas, &SymbolCanvas::rotateCWRequested,  this, &SymbolEditor::onRotateCW);
    connect(m_canvas, &SymbolCanvas::rotateCCWRequested, this, &SymbolEditor::onRotateCCW);
    connect(m_canvas, &SymbolCanvas::flipHRequested,     this, &SymbolEditor::onFlipH);
    connect(m_canvas, &SymbolCanvas::flipVRequested,     this, &SymbolEditor::onFlipV);
    connect(m_canvas, &SymbolCanvas::coordinatesChanged, this, &SymbolEditor::updateCoordinates);
    connect(m_canvas, &SymbolCanvas::itemErased,         this, &SymbolEditor::onItemErased);
    if (m_canvas->scene()) {
        connect(m_canvas->scene(), &QGraphicsScene::selectionChanged, this, &SymbolEditor::onSelectionChanged);
    }
}

void SymbolEditor::createMenuBar() {
    QMenuBar* mb = menuBar();
    mb->setStyleSheet("QMenuBar { background-color: #2d2d30; color: #ccc; } "
                      "QMenuBar::item:selected { background-color: #3e3e42; }");

    auto addMenuIconAction = [&](QMenu* menu, const QString& iconPath, const QString& text,
                                 const QKeySequence& shortcut, auto slot) -> QAction* {
        QAction* act = menu->addAction(getThemeIcon(iconPath), text, shortcut, this, slot);
        act->setProperty("iconPath", iconPath);
        return act;
    };

    // --- File Menu ---
    QMenu* fileMenu = mb->addMenu("&File");
    m_newSymAction = addMenuIconAction(fileMenu, ":/icons/tool_new.svg", "&New Symbol", QKeySequence::New, &SymbolEditor::onNewSymbol);
    m_newSymAction->setToolTip("New Symbol (Ctrl+N)");
    m_saveAction = addMenuIconAction(fileMenu, ":/icons/tool_save.svg", "&Save", QKeySequence::Save, &SymbolEditor::onSave);
    m_saveAction->setToolTip("Save (Ctrl+S)");
    addMenuIconAction(fileMenu, ":/icons/tool_save_as.svg", "Save As...", QKeySequence(), &SymbolEditor::onExportVioSym);
    addMenuIconAction(fileMenu, ":/icons/tool_gear.svg", "Save as Wizard Template...", QKeySequence(), &SymbolEditor::onWizardSaveTemplate);
    addMenuIconAction(fileMenu, ":/icons/tool_refresh.svg", "Refresh Libraries", QKeySequence::Refresh, &SymbolEditor::onRefreshLibraries);
    fileMenu->addSeparator();
    addMenuIconAction(fileMenu, ":/icons/nav_schematic.svg", "&Place in Schematic", QKeySequence(), &SymbolEditor::onPlaceInSchematic);
    fileMenu->addSeparator();
    fileMenu->addAction("Close", QKeySequence::Close, this, &QWidget::close);

    // --- Edit Menu ---
    QMenu* editMenu = mb->addMenu("&Edit");
    m_undoAction = m_undoStack->createUndoAction(this, "&Undo");
    m_undoAction->setIcon(getThemeIcon(":/icons/undo.svg"));
    m_undoAction->setProperty("iconPath", ":/icons/undo.svg");
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_undoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    editMenu->addAction(m_undoAction);
    m_redoAction = m_undoStack->createRedoAction(this, "&Redo");
    m_redoAction->setIcon(getThemeIcon(":/icons/redo.svg"));
    m_redoAction->setProperty("iconPath", ":/icons/redo.svg");
    m_redoAction->setShortcut(QKeySequence::Redo);
    m_redoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    editMenu->addAction(m_redoAction);
    editMenu->addSeparator();
    m_deleteAction = addMenuIconAction(editMenu, ":/icons/tool_delete.svg", "&Delete", QKeySequence::Delete, &SymbolEditor::onDelete);
    QAction* selectAllAct = editMenu->addAction("Select &All");
    selectAllAct->setShortcut(QKeySequence::SelectAll);
    connect(selectAllAct, &QAction::triggered, this, [this]() {
        if (!m_canvas || !m_canvas->scene()) return;
        for (auto* it : m_canvas->scene()->items()) {
            if (it && it->data(1).isValid() && (it->flags() & QGraphicsItem::ItemIsSelectable)) {
                it->setSelected(true);
            }
        }
    });
    editMenu->addSeparator();
    addMenuIconAction(editMenu, ":/icons/tool_pin.svg", "Pin &Array / Bus...", QKeySequence("Ctrl+Shift+P"), &SymbolEditor::onPinArrayDialog);
    QAction* addUnitAct = editMenu->addAction("Add Symbol &Unit");
    connect(addUnitAct, &QAction::triggered, this, &SymbolEditor::onAddSymbolUnit);
    editMenu->addSeparator();
    QMenu* alignMenu = editMenu->addMenu("Align && Distribute");
    addMenuIconAction(alignMenu, ":/icons/tool_align_left.svg",   "Align Left",              QKeySequence(), &SymbolEditor::onAlignLeft);
    addMenuIconAction(alignMenu, ":/icons/tool_align_right.svg",  "Align Right",             QKeySequence(), &SymbolEditor::onAlignRight);
    addMenuIconAction(alignMenu, ":/icons/tool_align_top.svg",    "Align Top",               QKeySequence(), &SymbolEditor::onAlignTop);
    addMenuIconAction(alignMenu, ":/icons/tool_align_bottom.svg", "Align Bottom",            QKeySequence(), &SymbolEditor::onAlignBottom);
    alignMenu->addSeparator();
    alignMenu->addAction("Align Center Horizontally", this, &SymbolEditor::onAlignCenterX);
    alignMenu->addAction("Align Center Vertically",   this, &SymbolEditor::onAlignCenterY);
    alignMenu->addSeparator();
    addMenuIconAction(alignMenu, ":/icons/tool_distribute_h.svg", "Distribute Horizontally", QKeySequence(), &SymbolEditor::onDistributeH);
    addMenuIconAction(alignMenu, ":/icons/tool_distribute_v.svg", "Distribute Vertically",   QKeySequence(), &SymbolEditor::onDistributeV);

    // --- AI Menu ---
    QMenu* aiMenu = mb->addMenu("&AI");
    addMenuIconAction(aiMenu, ":/icons/tool_ai_sparkle.svg", "Generate Pins from Datasheet Text...", QKeySequence(), &SymbolEditor::onAIDatasheetImport);
    addMenuIconAction(aiMenu, ":/icons/tool_sheet.svg", "Import SPICE Subcircuit...", QKeySequence(), &SymbolEditor::onImportSpiceSubcircuit);

    // --- View Menu (The core request) ---
    QMenu* viewMenu = mb->addMenu("&View");
    
    // Helper to add dock toggle
    auto addDockToggle = [&](const QString& title, const QString& dockName) {
        QDockWidget* dock = findChild<QDockWidget*>(dockName);
        if (dock) {
            QAction* act = viewMenu->addAction(title);
            act->setCheckable(true);
            act->setChecked(dock->isVisible());
            connect(act, &QAction::toggled, dock, &QDockWidget::setVisible);
            connect(dock, &QDockWidget::visibilityChanged, act, &QAction::setChecked);
        }
    };

    addDockToggle("Show Properties",  "PropertiesDock");
    addDockToggle("Show Library Browser", "LibraryDock");
    addDockToggle("Show IC Wizard", "WizardDock");
    viewMenu->addSeparator();
    addDockToggle("Show Pin Table", "PinDock");
    addDockToggle("Show JSON Preview", "CodeDock");
    addDockToggle("Show Rule Checker", "SRCDock");
    
    viewMenu->addSeparator();
    QAction* resetLayoutAct = viewMenu->addAction("Reset Layout");
    connect(resetLayoutAct, &QAction::triggered, this, [this]() {
        // Find and show all docks
        for (auto* dock : findChildren<QDockWidget*>()) {
            dock->show();
        }
        
        // Logical zones
        QDockWidget* props = findChild<QDockWidget*>("PropertiesDock");
        QDockWidget* lib = findChild<QDockWidget*>("LibraryDock");
        QDockWidget* wiz = findChild<QDockWidget*>("WizardDock");
        QDockWidget* pin = findChild<QDockWidget*>("PinDock");
        QDockWidget* code = findChild<QDockWidget*>("CodeDock");
        QDockWidget* src = findChild<QDockWidget*>("SRCDock");

        if (props) {
            addDockWidget(Qt::RightDockWidgetArea, props);
            props->raise();
        }
        if (lib && wiz) {
            addDockWidget(Qt::LeftDockWidgetArea, lib);
            tabifyDockWidget(lib, wiz);
            lib->raise();
        }
        if (pin && code && src) {
            addDockWidget(Qt::BottomDockWidgetArea, pin);
            tabifyDockWidget(pin, code);
            tabifyDockWidget(code, src);
            pin->raise();
        }
    });
    viewMenu->addAction("Zoom Fit", QKeySequence("F"), this, &SymbolEditor::onZoomFit);
    viewMenu->addAction("Zoom Selection", QKeySequence("Ctrl+0"), this, &SymbolEditor::onZoomSelection);
    QAction* snapCursorCrosshairAct = viewMenu->addAction("Snap Cursor Crosshair");
    snapCursorCrosshairAct->setCheckable(true);
    snapCursorCrosshairAct->setChecked(false);
    connect(snapCursorCrosshairAct, &QAction::toggled, this, [this](bool on) {
        if (m_canvas) m_canvas->setSnapCursorCrosshairEnabled(on);
        if (statusBar()) {
            statusBar()->showMessage(on ? "Snap cursor crosshair: ON" : "Snap cursor crosshair: OFF", 1800);
        }
    });
    viewMenu->addSeparator();
    auto* toggleMaxAct = viewMenu->addAction("Toggle Maximize");
    toggleMaxAct->setShortcut(QKeySequence("F11"));
    connect(toggleMaxAct, &QAction::triggered, this, [this]() {
        if (this->isMaximized()) {
            this->showNormal();
            return;
        }
        this->setWindowState(this->windowState() | Qt::WindowMaximized);
        if (!this->isMaximized()) {
            if (QScreen* s = this->window()->screen()) {
                this->setGeometry(s->availableGeometry());
            }
        }
    });
    
    viewMenu->addSeparator();
    QAction* resetDefaultLayoutAct = viewMenu->addAction("Reset Default Layout");
    connect(resetDefaultLayoutAct, &QAction::triggered, this, [this]() {
        // Restore visibility of primary docks
        for (auto* dock : findChildren<QDockWidget*>()) {
            if (dock->objectName() != "CodeDock" && dock->objectName() != "SRCDock") {
                dock->show();
            }
        }
        statusBar()->showMessage("Workspace layout reset", 2000);
    });
}

void SymbolEditor::createToolBar() {
    m_toolbar = new QToolBar("Utilities", this);
    m_toolbar->setObjectName("TopToolbar");
    m_toolbar->setIconSize(QSize(18, 18));
    m_toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_toolbar->setMovable(false);
    m_toolbar->setStyleSheet(
        "QToolBar#TopToolbar {"
        "  background: #252526;"
        "  border: 1px solid #3e3e42;"
        "  border-radius: 8px;"
        "  margin: 5px;"
        "  padding: 2px;"
        "}"
        "QToolBar#TopToolbar QToolButton {"
        "  border-radius: 4px;"
        "  padding: 4px;"
        "  margin: 1px;"
        "  background: transparent;"
        "  color: #cccccc;"
        "}"
        "QToolBar#TopToolbar QToolButton:hover {"
        "  background: #3e3e42;"
        "  border: 1px solid #555;"
        "}"
        "QToolBar#TopToolbar QToolButton:checked, QToolBar#TopToolbar QToolButton:pressed {"
        "  background: #3f3f46;"
        "}"
        "QToolBar#TopToolbar QLabel {"
        "  color: #888;"
        "  font-size: 11px;"
        "  padding: 0 2px;"
        "}"
        "QToolBar#TopToolbar QComboBox {"
        "  background-color: #1e1e1e;"
        "  color: #cccccc;"
        "  border: 1px solid #3c3c3c;"
        "  border-radius: 3px;"
        "  padding: 2px 6px;"
        "  font-size: 11px;"
        "}"
    );

    m_leftToolbar = new QToolBar("Drawing Tools", this);
    m_leftToolbar->setOrientation(Qt::Vertical);
    m_leftToolbar->setIconSize(QSize(18, 18));
    m_leftToolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_leftToolbar->setMovable(false);
    m_leftToolbar->setObjectName("LeftToolBar");
    m_leftToolbar->setStyleSheet(
        "QToolBar#LeftToolBar {"
        "  background-color: #1e1e1e;"
        "  border-right: 1px solid #3c3c3c;"
        "  padding: 6px 4px;"
        "  spacing: 2px;"
        "}"
        "QToolBar#LeftToolBar QToolButton {"
        "  background: transparent;"
        "  border: 1px solid transparent;"
        "  border-radius: 4px;"
        "  padding: 5px;"
        "  margin: 1px 2px;"
        "  color: #cccccc;"
        "}"
        "QToolBar#LeftToolBar QToolButton:hover {"
        "  border-color: #555;"
        "  background-color: #3c3c3c;"
        "}"
        "QToolBar#LeftToolBar QToolButton:checked {"
        "  background-color: #3f3f46;"
        "  border-color: #3f3f46;"
        "  color: white;"
        "}"
    );

    auto* toolGroup = new QActionGroup(this);
    toolGroup->setExclusive(true);

    // Helper: add a checkable drawing tool to the left toolbar
    auto addTool = [&](const QString& name, const QString& icon,
                       Tool tool, const QString& shortcut = "") -> QAction* {
        QAction* act = m_leftToolbar->addAction(getThemeIcon(icon), name);
        act->setCheckable(true);
        act->setData(static_cast<int>(tool));
        act->setProperty("iconPath", icon);
        if (tool == Select) m_selectAction = act;
        if (!shortcut.isEmpty()) {
            act->setShortcut(QKeySequence(shortcut));
            act->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            act->setToolTip(name + " (" + shortcut + ")");
            this->addAction(act);
        } else {
            act->setToolTip(name);
        }
        toolGroup->addAction(act);
        m_toolActions[name] = act;
        connect(act, &QAction::triggered, this, &SymbolEditor::onToolSelected);
        return act;
    };

    addTool("Select",  ":/icons/tool_select.svg",  Select,  "Escape")->setChecked(true);
    m_leftToolbar->addSeparator();
    addTool("Pin",     ":/icons/tool_pin.svg",     Pin,     "P");
    addTool("Line",    ":/icons/tool_line.svg",    Line,    "L");
    addTool("Rect",    ":/icons/tool_rect.svg",    Rect,    "R");
    addTool("Circle",  ":/icons/tool_circle.svg",  Circle,  "C");
    addTool("Arc",     ":/icons/tool_arc.svg",     Arc,     "A");
    addTool("Polygon", ":/icons/tool_polygon.svg", Polygon, "G");
    addTool("Bezier",  ":/icons/tool_bezier.svg",  Bezier,  "B");
    addTool("Pen",     ":/icons/tool_pen.svg",     Pen,     "Shift+P");
    addTool("Image",   ":/icons/tool_image.svg",   SymbolEditor::Image,  "I");
    addTool("Text",    ":/icons/tool_text.svg",    Text,    "T");
    addTool("Erase",   ":/icons/tool_erase.svg",   Erase,   "E");
    // Anchor tool
    addTool("Anchor",  ":/icons/tool_anchor.svg",  Anchor,  "H");

    auto addAlignAction = [&](const QString& name, const QString& objName, const QString& icon,
                              auto slot, bool isDistribute) -> QAction* {
        auto* act = new QAction(getThemeIcon(icon), name, this);
        act->setObjectName(objName);
        act->setProperty("iconPath", icon);
        act->setToolTip(isDistribute ? (name + " (select 3+ items)") : (name + " (select 2+ items)"));
        act->setEnabled(false);
        connect(act, &QAction::triggered, this, slot);
        if (isDistribute) m_distributeActions.append(act);
        else              m_alignActions.append(act);
        return act;
    };
    addAlignAction("Align Left",              "actAlignLeft",   ":/icons/tool_align_left.svg",   &SymbolEditor::onAlignLeft,   false);
    addAlignAction("Align Right",             "actAlignRight",  ":/icons/tool_align_right.svg",  &SymbolEditor::onAlignRight,  false);
    addAlignAction("Align Top",               "actAlignTop",    ":/icons/tool_align_top.svg",    &SymbolEditor::onAlignTop,    false);
    addAlignAction("Align Bottom",            "actAlignBottom", ":/icons/tool_align_bottom.svg", &SymbolEditor::onAlignBottom, false);
    addAlignAction("Distribute Horizontally", "actDistributeH", ":/icons/tool_distribute_h.svg", &SymbolEditor::onDistributeH, true);
    addAlignAction("Distribute Vertically",   "actDistributeV", ":/icons/tool_distribute_v.svg", &SymbolEditor::onDistributeV, true);

    // ── Top toolbar ──────────────────────────────────────────────────────────

    auto addTopAction = [&](const QString& name, const QString& iconPath, bool tinted = true) -> QAction* {
        QAction* act = m_toolbar->addAction(getThemeIcon(iconPath, tinted), name);
        act->setProperty("iconPath", iconPath);
        return act;
    };

    if (m_newSymAction) {
        m_toolbar->addAction(m_newSymAction);
    }

    if (m_saveAction) {
        m_toolbar->addAction(m_saveAction);
    }

    QAction* exportAction = addTopAction("Save As...", ":/icons/tool_save_as.svg");
    exportAction->setToolTip("Save symbol to a .viosym file");
    connect(exportAction, &QAction::triggered, this, &SymbolEditor::onExportVioSym);

    QAction* saveTplAction = addTopAction("Save Wizard Template", ":/icons/tool_gear.svg");
    saveTplAction->setToolTip("Save current symbol as IC Wizard template");
    connect(saveTplAction, &QAction::triggered, this, &SymbolEditor::onWizardSaveTemplate);

    auto* openSchAct = addTopAction("Open in Schematic", ":/icons/nav_schematic.svg");
    openSchAct->setToolTip("Place this symbol in the current schematic");
    connect(openSchAct, &QAction::triggered, this, &SymbolEditor::onPlaceInSchematic);

    auto* importImgAct = addTopAction("Import Image", ":/icons/tool_image.svg");
    importImgAct->setToolTip("Import a bitmap image into the symbol");
    connect(importImgAct, &QAction::triggered, this, &SymbolEditor::onImportImage);

    m_toolbar->addSeparator();

    if (m_undoAction) {
        m_toolbar->addAction(m_undoAction);
    }

    if (m_redoAction) {
        m_toolbar->addAction(m_redoAction);
    }

    if (m_deleteAction) {
        m_toolbar->addAction(m_deleteAction);
    }

    m_toolbar->addSeparator();

    auto* zoomIn  = addTopAction("Zoom In",  ":/icons/view_zoom_in.svg");
    auto* zoomOut = addTopAction("Zoom Out", ":/icons/view_zoom_out.svg");
    auto* zoomFit = addTopAction("Zoom Fit", ":/icons/view_fit.svg");
    connect(zoomIn,  &QAction::triggered, this, &SymbolEditor::onZoomIn);
    connect(zoomOut, &QAction::triggered, this, &SymbolEditor::onZoomOut);
    connect(zoomFit, &QAction::triggered, this, &SymbolEditor::onZoomFit);

    m_toolbar->addSeparator();

    m_rotateCWAct = addTopAction("Rotate 90° CW", ":/icons/tool_rotate.svg");
    m_rotateCWAct->setShortcut(QKeySequence("Ctrl+R"));
    m_rotateCWAct->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_rotateCWAct, &QAction::triggered, this, &SymbolEditor::onRotateCW);
    this->addAction(m_rotateCWAct);

    auto* rotateCCWAct = addTopAction("Rotate 90° CCW", ":/icons/tool_rotate_ccw.svg");
    rotateCCWAct->setShortcut(QKeySequence("Ctrl+Shift+R"));
    rotateCCWAct->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(rotateCCWAct, &QAction::triggered, this, &SymbolEditor::onRotateCCW);
    this->addAction(rotateCCWAct);

    m_flipHAct = addTopAction("Flip Horizontal", ":/icons/flip_h.svg");
    m_flipHAct->setShortcut(QKeySequence("X"));
    connect(m_flipHAct, &QAction::triggered, this, &SymbolEditor::onFlipH);
    this->addAction(m_flipHAct);

    m_flipVAct = addTopAction("Flip Vertical", ":/icons/flip_v.svg");
    m_flipVAct->setShortcut(QKeySequence("Y"));
    connect(m_flipVAct, &QAction::triggered, this, &SymbolEditor::onFlipV);
    this->addAction(m_flipVAct);

    auto* srcAct = addTopAction("Run SRC", ":/icons/tool_src.svg");
    srcAct->setToolTip("Run Symbol Rule Checker (F7)");
    srcAct->setShortcut(QKeySequence("F7"));
    connect(srcAct, &QAction::triggered, this, &SymbolEditor::onRunSRC);

}

void SymbolEditor::setupCanvasHud() {
    if (!m_canvas || !m_canvas->viewport()) return;
    m_canvas->viewport()->installEventFilter(this);

    // Top-left floating symbol badge
    m_canvasHudTop = new QFrame(m_canvas->viewport());
    m_canvasHudTop->setObjectName("canvasHudTop");
    auto* topLay = new QHBoxLayout(m_canvasHudTop);
    topLay->setContentsMargins(10, 5, 10, 5);
    topLay->setSpacing(8);

    m_hudSymTitle = new QLabel("Untitled", m_canvasHudTop);
    m_hudSymTitle->setObjectName("hudSymTitle");
    m_hudSymMeta = new QLabel("0 Pins", m_canvasHudTop);
    m_hudSymMeta->setObjectName("hudSymMeta");
    m_hudSrcBadge = new QLabel("✓ Ready", m_canvasHudTop);
    m_hudSrcBadge->setObjectName("hudSrcOk");

    m_unitCombo = new QComboBox(m_canvasHudTop);
    m_unitCombo->setObjectName("hudUnitCombo");
    m_unitCombo->setToolTip("Switch active symbol unit (All Units / Unit A / Unit B ...)");
    m_unitCombo->addItem("All Units", 0);
    m_unitCombo->addItem("Unit A", 1);
    m_unitCombo->setCurrentIndex(1);
    connect(m_unitCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &SymbolEditor::onUnitChanged);

    m_hudAddUnitBtn = new QPushButton("+", m_canvasHudTop);
    m_hudAddUnitBtn->setObjectName("hudAddUnitBtn");
    m_hudAddUnitBtn->setToolTip("Add a new unit (e.g. Unit B, Unit C) to this multi-unit symbol");
    m_hudAddUnitBtn->setCursor(Qt::PointingHandCursor);
    connect(m_hudAddUnitBtn, &QPushButton::clicked, this, &SymbolEditor::onAddSymbolUnit);

    topLay->addWidget(m_hudSymTitle);
    topLay->addWidget(m_hudSymMeta);
    topLay->addWidget(m_unitCombo);
    topLay->addWidget(m_hudAddUnitBtn);
    topLay->addWidget(m_hudSrcBadge);
    m_canvasHudTop->adjustSize();
    m_canvasHudTop->show();

    // Bottom-right floating viewport controls
    m_canvasHudBottom = new QFrame(m_canvas->viewport());
    m_canvasHudBottom->setObjectName("canvasHudBottom");
    auto* botLay = new QHBoxLayout(m_canvasHudBottom);
    botLay->setContentsMargins(6, 4, 6, 4);
    botLay->setSpacing(2);

    auto* zOutBtn = new QPushButton("-", m_canvasHudBottom);
    zOutBtn->setToolTip("Zoom Out");
    zOutBtn->setCursor(Qt::PointingHandCursor);
    connect(zOutBtn, &QPushButton::clicked, this, &SymbolEditor::onZoomOut);

    m_hudZoomBtn = new QPushButton("150%", m_canvasHudBottom);
    m_hudZoomBtn->setObjectName("hudZoomBtn");
    m_hudZoomBtn->setToolTip("Zoom Level — Click to Fit Symbol");
    m_hudZoomBtn->setCursor(Qt::PointingHandCursor);
    connect(m_hudZoomBtn, &QPushButton::clicked, this, &SymbolEditor::onZoomFit);
    auto* zFitBtn = m_hudZoomBtn;

    auto* zInBtn = new QPushButton("+", m_canvasHudBottom);
    zInBtn->setToolTip("Zoom In");
    zInBtn->setCursor(Qt::PointingHandCursor);
    connect(zInBtn, &QPushButton::clicked, this, &SymbolEditor::onZoomIn);

    m_hudGridBtn = new QPushButton("Dots", m_canvasHudBottom);
    m_hudGridBtn->setToolTip("Toggle Grid Style (Dots / Lines)");
    m_hudGridBtn->setCursor(Qt::PointingHandCursor);
    connect(m_hudGridBtn, &QPushButton::clicked, this, [this]() {
        if (!m_canvas) return;
        const bool toLines = (m_canvas->gridStyle() == SymbolEditorView::Dots);
        m_canvas->setGridStyle(toLines ? SymbolEditorView::Lines : SymbolEditorView::Dots);
        const QString lbl = toLines ? "Lines" : "Dots";
        if (m_hudGridBtn)     m_hudGridBtn->setText(lbl);
        if (m_tbGridStyleBtn) m_tbGridStyleBtn->setText(lbl);
    });

    auto* ctrBtn = new QPushButton("0,0", m_canvasHudBottom);
    ctrBtn->setToolTip("Center Symbol at Origin (0, 0)");
    ctrBtn->setCursor(Qt::PointingHandCursor);
    connect(ctrBtn, &QPushButton::clicked, this, &SymbolEditor::onCenterSymbolAtOrigin);

    botLay->addWidget(zOutBtn);
    botLay->addWidget(zFitBtn);
    botLay->addWidget(zInBtn);
    botLay->addWidget(m_hudGridBtn);
    botLay->addWidget(ctrBtn);
    m_canvasHudBottom->adjustSize();
    m_canvasHudBottom->show();

    // Bottom-left floating Align & Distribute toolbar strip
    m_canvasHudAlign = new QFrame(m_canvas->viewport());
    m_canvasHudAlign->setObjectName("canvasHudAlign");
    auto* alignLay = new QHBoxLayout(m_canvasHudAlign);
    alignLay->setContentsMargins(5, 3, 5, 3);
    alignLay->setSpacing(2);
    auto addHudBtn = [&](QAction* act) {
        auto* tb = new QToolButton(m_canvasHudAlign);
        tb->setDefaultAction(act);
        tb->setIconSize(QSize(16, 16));
        tb->setFixedSize(28, 28);
        tb->setAutoRaise(true);
        tb->setCursor(Qt::PointingHandCursor);
        alignLay->addWidget(tb);
    };
    for (QAction* act : m_alignActions) addHudBtn(act);
    for (QAction* act : m_distributeActions) addHudBtn(act);
    m_canvasHudAlign->adjustSize();
    m_canvasHudAlign->hide();

    auto attachShadow = [](QWidget* w) {
        auto* fx = new QGraphicsDropShadowEffect(w);
        fx->setBlurRadius(14);
        fx->setOffset(0, 3);
        fx->setColor(QColor(0, 0, 0, 68));
        w->setGraphicsEffect(fx);
    };
    attachShadow(m_canvasHudTop);
    attachShadow(m_canvasHudBottom);
    attachShadow(m_canvasHudAlign);

    connect(m_canvas, &SymbolEditorView::zoomChanged, this, &SymbolEditor::updateZoomHud);
    updateZoomHud(m_canvas->zoomPercent());
    repositionCanvasHud();
}

void SymbolEditor::updateZoomHud(double percent) {
    if (!m_hudZoomBtn) return;
    m_hudZoomBtn->setText(QString("%1%").arg(qMax(1, qRound(percent))));
    repositionCanvasHud();
}

void SymbolEditor::repositionCanvasHud() {
    if (!m_canvas || !m_canvas->viewport()) return;
    const QSize vp = m_canvas->viewport()->size();
    if (m_canvasHudTop) {
        m_canvasHudTop->adjustSize();
        m_canvasHudTop->move(38, 30);
        m_canvasHudTop->raise();
    }
    if (m_canvasHudBottom) {
        m_canvasHudBottom->adjustSize();
        m_canvasHudBottom->move(qMax(38, vp.width() - m_canvasHudBottom->width() - 12),
                                qMax(30, vp.height() - m_canvasHudBottom->height() - 12));
        m_canvasHudBottom->raise();
    }
    if (m_canvasHudAlign) {
        m_canvasHudAlign->adjustSize();
        m_canvasHudAlign->move(38, qMax(30, vp.height() - m_canvasHudAlign->height() - 12));
        m_canvasHudAlign->raise();
    }
}

void SymbolEditor::updateCanvasHudInfo() {
    if (!m_canvasHudTop) return;
    int pinCount = 0;
    for (const auto& pr : m_symbol.primitives()) {
        if (pr.type == SymbolPrimitive::Pin) ++pinCount;
    }
    if (m_hudSymTitle) {
        m_hudSymTitle->setText(m_symbol.name().isEmpty() ? "Untitled" : m_symbol.name());
    }
    if (m_hudSymMeta) {
        const QString cat = m_symbol.category().isEmpty() ? "Symbol" : m_symbol.category();
        m_hudSymMeta->setText(QString("•  %1  •  %2 Pin%3").arg(cat).arg(pinCount).arg(pinCount == 1 ? "" : "s"));
    }
    repositionCanvasHud();
}

bool SymbolEditor::eventFilter(QObject* watched, QEvent* event) {
    if (m_canvas && watched == m_canvas->viewport() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        repositionCanvasHud();
    }
    return QMainWindow::eventFilter(watched, event);
}

void SymbolEditor::onCenterSymbolAtOrigin() {
    SymbolDefinition oldDef = symbolDefinition();
    if (oldDef.primitives().isEmpty()) return;
    const QRectF bounds = oldDef.boundingRect();
    if (!bounds.isValid() || bounds.isEmpty()) return;

    const qreal grid = (m_canvas && m_canvas->gridSize() > 0.0) ? m_canvas->gridSize() : 10.0;
    const QPointF center = bounds.center();
    const qreal dx = -std::round(center.x() / grid) * grid;
    const qreal dy = -std::round(center.y() / grid) * grid;
    if (std::abs(dx) < 1e-6 && std::abs(dy) < 1e-6) {
        if (statusBar()) statusBar()->showMessage("Symbol is already centered on origin (0, 0)", 2000);
        return;
    }

    SymbolDefinition newDef = oldDef;
    for (auto& pr : newDef.primitives()) {
        auto shiftKey = [&](const char* kx, const char* ky) {
            if (pr.data.contains(kx)) pr.data[kx] = pr.data[kx].toDouble() + dx;
            if (pr.data.contains(ky)) pr.data[ky] = pr.data[ky].toDouble() + dy;
        };
        shiftKey("x", "y");
        shiftKey("x1", "y1");
        shiftKey("x2", "y2");
        shiftKey("x3", "y3");
        shiftKey("x4", "y4");
        shiftKey("centerX", "centerY");
        shiftKey("cx", "cy");
        if (pr.data.contains("points") && pr.data["points"].isArray()) {
            QJsonArray pts = pr.data["points"].toArray();
            QJsonArray shifted;
            for (const auto& v : pts) {
                QJsonObject o = v.toObject();
                o["x"] = o["x"].toDouble() + dx;
                o["y"] = o["y"].toDouble() + dy;
                shifted.append(o);
            }
            pr.data["points"] = shifted;
        }
    }
    if (m_undoStack) {
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Center Symbol at Origin"));
    } else {
        applySymbolDefinition(newDef);
    }
    onZoomFit();
    if (statusBar()) statusBar()->showMessage("Centered symbol at origin (0, 0)", 2500);
}

void SymbolEditor::onPinArrayDialog() {
    SymbolDefinition oldDef = symbolDefinition();
    int maxPin = 0;
    for (const auto& pr : oldDef.primitives()) {
        if (pr.type == SymbolPrimitive::Pin) {
            maxPin = qMax(maxPin, pr.data["number"].toInt());
        }
    }
    const qreal grid = (m_canvas && m_canvas->gridSize() > 0.0) ? m_canvas->gridSize() : 15.0;
    QPointF anchor(-90.0, -45.0);
    const QRectF b = oldDef.boundingRect();
    if (b.isValid() && !b.isEmpty()) {
        const qreal ax = std::floor((b.left() - 2.0 * grid) / grid) * grid;
        const qreal ay = std::round(b.top() / grid) * grid;
        anchor = QPointF(ax, ay);
    }

    PinArrayDialog dlg(maxPin + 1, grid, oldDef.unitCount(), m_currentUnit, anchor, this);
    if (dlg.exec() != QDialog::Accepted) return;

    const QList<SymbolPrimitive> pins = dlg.generatedPins();
    if (pins.isEmpty()) return;

    SymbolDefinition newDef = oldDef;
    for (const auto& pin : pins) {
        newDef.addPrimitive(pin);
    }
    if (m_undoStack) {
        m_undoStack->push(new UpdateSymbolCommand(
            this, oldDef, newDef, QString("Generate Pin Array (%1 pins)").arg(pins.size())));
    } else {
        applySymbolDefinition(newDef);
    }
    onZoomFit();
    if (statusBar()) {
        statusBar()->showMessage(QString("Generated %1 pins (%2)").arg(pins.size()).arg(dlg.config().side), 3000);
    }
}

void SymbolEditor::onAddSymbolUnit() {
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    const int nextUnit = qMin(26, oldDef.unitCount() + 1);
    if (nextUnit == oldDef.unitCount()) {
        if (statusBar()) statusBar()->showMessage("Maximum 26 units (A-Z) reached", 2500);
        return;
    }
    newDef.setUnitCount(nextUnit);
    if (m_undoStack) {
        m_undoStack->push(new UpdateSymbolCommand(
            this, oldDef, newDef, QString("Add Unit %1").arg(QChar('A' + nextUnit - 1))));
    } else {
        applySymbolDefinition(newDef);
    }
    m_currentUnit = nextUnit;
    if (m_unitCombo) {
        const int idx = m_unitCombo->findData(nextUnit);
        if (idx >= 0) m_unitCombo->setCurrentIndex(idx);
    }
    if (statusBar()) {
        statusBar()->showMessage(
            QString("Added Unit %1 (%2 units total)").arg(QChar('A' + nextUnit - 1)).arg(nextUnit), 2500);
    }
}

void SymbolEditor::createStatusBar() {
    m_statusBar->setSizeGripEnabled(false);

    m_toolStatusLabel = new QLabel("Tool: Select", this);
    m_toolStatusLabel->setObjectName("statusPill");
    m_statusBar->addPermanentWidget(m_toolStatusLabel);

    m_statsLabel = new QLabel("0 Pins  •  0 Primitives", this);
    m_statsLabel->setObjectName("statusAccentPill");
    m_statusBar->addPermanentWidget(m_statsLabel);

    m_coordLabel = new QLabel("X: 0.00  Y: 0.00 mm", this);
    m_coordLabel->setObjectName("statusPill");
    m_coordLabel->setMinimumWidth(168);
    m_coordLabel->setAlignment(Qt::AlignCenter);
    m_statusBar->addPermanentWidget(m_coordLabel);

    auto* unitLbl = new QLabel("Unit:", this);
    m_statusBar->addPermanentWidget(unitLbl);
    auto* unitCombo = new QComboBox(this);
    unitCombo->addItems({"mm", "mil", "in"});
    connect(unitCombo, &QComboBox::currentTextChanged, this, [this](const QString& unit) {
        m_canvas->setProperty("currentUnit", unit);
        updateCoordinates(m_canvas->mapToScene(m_canvas->mapFromGlobal(QCursor::pos())));
    });
    m_statusBar->addPermanentWidget(unitCombo);

    m_gridLabel = new QLabel("Grid: 15.0", this);
    m_gridLabel->setObjectName("statusPill");
    m_statusBar->addPermanentWidget(m_gridLabel);

    m_statusBar->showMessage("Ready");
}

void SymbolEditor::updateCoordinates(QPointF pos) {
    if (m_coordLabel) {
        QString unit = m_canvas->property("currentUnit").toString();
        if (unit.isEmpty()) unit = "mm";

        double factor = 1.0;
        if (unit == "mil") factor = 39.3701;
        else if (unit == "in") factor = 0.0393701;

        m_coordLabel->setText(QString("X: %1  Y: %2 %3")
            .arg(pos.x() * factor, 0, 'f', unit == "mm" ? 2 : 1)
            .arg(pos.y() * factor, 0, 'f', unit == "mm" ? 2 : 1)
            .arg(unit));
    }
}

void SymbolEditor::onGridSizeChanged(const QString& size) {
    bool ok;
    double val = size.toDouble(&ok);
    if (ok && val > 0) {
        m_canvas->setGridSize(val);
        if (m_gridLabel) m_gridLabel->setText(QString("Grid: %1").arg(val));
    }
}

void SymbolEditor::onCopyToAlternateStyle() {
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    int count = 0;

    for (auto* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx != -1) {
            SymbolPrimitive copy = oldDef.primitives().at(idx);
            copy.setBodyStyle(2); // Assign to Alternate Style
            newDef.addPrimitive(copy);
            count++;
        }
    }

    if (count > 0) {
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Copy to Alternate Style"));
        statusBar()->showMessage(QString("Copied %1 items to Alternate Style").arg(count), 3000);
    }
}

void SymbolEditor::onUnitChanged(int index) {
    if (!m_unitCombo) return;
    m_currentUnit = m_unitCombo->itemData(index).toInt();
    applySymbolDefinition(m_symbol);
    statusBar()->showMessage(QString("Switched to %1").arg(m_unitCombo->currentText()), 2000);
}

void SymbolEditor::createSymbolInfoPanel() {
    // Moved to SymbolPropertiesPanel
}

QWidget* SymbolEditor::createSymbolMetadataWidget() {
    auto* widget = new QWidget();
    auto* layout = new QVBoxLayout(widget);
    layout->setContentsMargins(4, 4, 4, 4);
    
    // Apply light theme styling
    bool isLightTheme = ThemeManager::theme() && ThemeManager::theme()->type() == PCBTheme::Light;
    QString lightStyle;
    if (isLightTheme) {
        lightStyle = R"(
            QWidget { background-color: #f8fafc; color: #1f2937; }
            QGroupBox { font-weight: bold; border: 1px solid #cbd5e1; border-radius: 4px; margin-top: 8px; padding-top: 8px; background-color: #ffffff; }
            QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; color: #374151; }
            QFormLayout { spacing: 6px; }
            QFormLayout > QWidget { background-color: transparent; }
            QLabel { background-color: transparent; color: #374151; }
            QLabel[objectName="metaName"] { font-weight: bold; color: #059669; }
            QTableWidget { background-color: #ffffff; alternate-background-color: #f1f5f9; gridline-color: #e2e8f0; border: 1px solid #cbd5e1; border-radius: 4px; }
            QTableWidget::item { color: #1f2937; }
            QTableWidget::item:selected { background-color: #e2e8f0; color: #334155; }
            QHeaderView::section { background-color: #f1f5f9; color: #475569; border: none; border-right: 1px solid #e2e8f0; border-bottom: 1px solid #e2e8f0; padding: 4px; font-weight: bold; }
            QScrollArea { background-color: transparent; border: none; }
            QScrollBar:vertical { background: #f1f5f9; width: 8px; }
            QScrollBar::handle:vertical { background: #cbd5e1; border-radius: 4px; }
        )";
        widget->setStyleSheet(lightStyle);
    }
    
    // Create scroll area
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { border: none; }");
    
    auto* content = new QWidget();
    auto* form = new QFormLayout(content);
    form->setLabelAlignment(Qt::AlignLeft);
    form->setSpacing(6);
    
    // Basic Info Section
    auto* basicGroup = new QGroupBox("Basic Information");
    auto* basicLayout = new QFormLayout(basicGroup);
    basicLayout->setLabelAlignment(Qt::AlignLeft);
    
    QLabel* nameLabel = new QLabel();
    nameLabel->setObjectName("metaName");
    basicLayout->addRow("Name:", nameLabel);
    
    QLabel* descLabel = new QLabel();
    descLabel->setObjectName("metaDesc");
    descLabel->setWordWrap(true);
    basicLayout->addRow("Description:", descLabel);
    
    QLabel* categoryLabel = new QLabel();
    categoryLabel->setObjectName("metaCategory");
    basicLayout->addRow("Category:", categoryLabel);
    
    QLabel* prefixLabel = new QLabel();
    prefixLabel->setObjectName("metaPrefix");
    basicLayout->addRow("Prefix:", prefixLabel);
    
    QLabel* unitCountLabel = new QLabel();
    unitCountLabel->setObjectName("metaUnits");
    basicLayout->addRow("Unit Count:", unitCountLabel);
    
    form->addRow(basicGroup);
    
    // SPICE Model Section
    auto* spiceGroup = new QGroupBox("SPICE Model");
    auto* spiceLayout = new QFormLayout(spiceGroup);
    
    QLabel* modelNameLabel = new QLabel();
    modelNameLabel->setObjectName("metaModelName");
    modelNameLabel->setWordWrap(true);
    spiceLayout->addRow("Model Name:", modelNameLabel);
    
    QLabel* modelSourceLabel = new QLabel();
    modelSourceLabel->setObjectName("metaModelSource");
    spiceLayout->addRow("Source:", modelSourceLabel);
    
    QLabel* modelPathLabel = new QLabel();
    modelPathLabel->setObjectName("metaModelPath");
    modelPathLabel->setWordWrap(true);
    spiceLayout->addRow("Path:", modelPathLabel);

    m_subcktMappingTable = new QTableWidget(0, 4);
    m_subcktMappingTable->setHorizontalHeaderLabels({"Symbol Pin", "Symbol Name", "Subckt Pin", "Status"});
    m_subcktMappingTable->horizontalHeader()->setStretchLastSection(false);
    m_subcktMappingTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_subcktMappingTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_subcktMappingTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_subcktMappingTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_subcktMappingTable->verticalHeader()->setVisible(false);
    m_subcktMappingTable->setMinimumHeight(180);
    spiceLayout->addRow("Node Mapping:", m_subcktMappingTable);
    auto* mappingButtonRow = new QHBoxLayout();
    auto* smartMapButton = new QPushButton("Smart Map");
    auto* orderedMapButton = new QPushButton("Map By Order");
    auto* clearMapButton = new QPushButton("Clear Mapping");
    mappingButtonRow->addWidget(smartMapButton);
    mappingButtonRow->addWidget(orderedMapButton);
    mappingButtonRow->addWidget(clearMapButton);
    mappingButtonRow->addStretch(1);
    spiceLayout->addRow(QString(), mappingButtonRow);
    m_subcktMappingSummaryLabel = new QLabel();
    m_subcktMappingSummaryLabel->setWordWrap(true);
    m_subcktMappingSummaryLabel->setTextFormat(Qt::PlainText);
    spiceLayout->addRow("Mapping Summary:", m_subcktMappingSummaryLabel);
    m_subcktSyncLabel = new QLabel();
    m_subcktSyncLabel->setWordWrap(true);
    m_subcktSyncLabel->setTextFormat(Qt::PlainText);
    spiceLayout->addRow("Sync Status:", m_subcktSyncLabel);
    connect(m_subcktMappingTable, &QTableWidget::cellChanged, this, [this](int, int col) {
        if (col == 2 && m_subcktMappingTable && m_undoStack) {
            SymbolDefinition oldDef = m_symbol;
            QMap<int, QString> newMapping = oldDef.spiceNodeMapping();
            for (int r = 0; r < m_subcktMappingTable->rowCount(); ++r) {
                QTableWidgetItem* pinItem = m_subcktMappingTable->item(r, 0);
                QTableWidgetItem* nodeItem = m_subcktMappingTable->item(r, 2);
                if (!pinItem || !nodeItem) continue;
                bool ok = false;
                const int pinNum = pinItem->text().trimmed().toInt(&ok);
                if (ok) newMapping.insert(pinNum, nodeItem->text().trimmed());
            }
            if (newMapping != oldDef.spiceNodeMapping()) {
                SymbolDefinition newDef = oldDef;
                newDef.setSpiceNodeMapping(newMapping);
                m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, tr("Edit Subcircuit Mapping")));
                return;
            }
        }
        markSubcktMappingSynchronized();
    });
    connect(smartMapButton, &QPushButton::clicked, this, &SymbolEditor::onApplySmartSubcktMapping);
    connect(orderedMapButton, &QPushButton::clicked, this, &SymbolEditor::onApplyOrderedSubcktMapping);
    connect(clearMapButton, &QPushButton::clicked, this, &SymbolEditor::onClearSubcktMapping);
     
    form->addRow(spiceGroup);
    
    // Physical Info Section
    auto* physicalGroup = new QGroupBox("Physical");
    auto* physicalLayout = new QFormLayout(physicalGroup);
    
    QLabel* footprintLabel = new QLabel();
    footprintLabel->setObjectName("metaFootprint");
    physicalLayout->addRow("Default Footprint:", footprintLabel);
    
    QLabel* datasheetLabel = new QLabel();
    datasheetLabel->setObjectName("metaDatasheet");
    datasheetLabel->setOpenExternalLinks(true);
    physicalLayout->addRow("Datasheet:", datasheetLabel);
    
    form->addRow(physicalGroup);
    
    // Custom Fields Section
    auto* fieldsGroup = new QGroupBox("Custom Fields");
    auto* fieldsLayout = new QVBoxLayout(fieldsGroup);
    
    auto* fieldsTable = new QTableWidget(0, 2);
    fieldsTable->setObjectName("metaFieldsTable");
    fieldsTable->setHorizontalHeaderLabels({"Field", "Value"});
    fieldsTable->horizontalHeader()->setStretchLastSection(true);
    fieldsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    fieldsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fieldsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    fieldsLayout->addWidget(fieldsTable);
    
    form->addRow(fieldsGroup);
    
    layout->addWidget(scroll);
    
    return widget;
}



// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Wizard
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onWizardSymbolGenerated(const SymbolDefinition& def) {
    if (!m_canvas->m_drawnItems.isEmpty()) {
        if (QMessageBox::question(this, "Generate", "This will clear the current symbol. Continue?")
                != QMessageBox::Yes)
            return;
    }

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = def;

    const QString name = m_nameEdit->text().trimmed();
    const QString prefix = m_prefixEdit->text().trimmed();
    const QString category = m_categoryCombo ? m_categoryCombo->currentText().trimmed() : QString();

    if (!name.isEmpty()) newDef.setName(name);
    else if (newDef.name().isEmpty()) newDef.setName("New_IC");

    if (!prefix.isEmpty()) newDef.setReferencePrefix(prefix);
    else if (newDef.referencePrefix().isEmpty()) newDef.setReferencePrefix("U");

    if (!category.isEmpty()) newDef.setCategory(category);

    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Wizard Generate"));
}

void SymbolEditor::onWizardSaveTemplate() {
    if (m_wizardPanel) {
        m_wizardPanel->saveTemplate(symbolDefinition());
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Edit operations (New / Clone / Clear / Delete / Undo / Redo)
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onNewSymbol() {
    const bool hasContent = m_canvas && !m_canvas->m_drawnItems.isEmpty();
    const bool isDirty = m_undoStack && !m_undoStack->isClean();
    if (hasContent || isDirty) {
        if (QMessageBox::question(this, "New Symbol",
                "Current symbol has unsaved changes or content. Discard changes and create new?")
                != QMessageBox::Yes)
            return;
    }

    if (m_undoStack) {
        m_undoStack->clear();
        m_undoStack->setClean();
    }
    if (m_canvas) m_canvas->clearScene();
    m_symbol = SymbolDefinition();
    m_currentUnit = 1;
    m_currentStyle = 0;
    m_lastSaveTarget = SaveTarget::None;
    if (m_nameEdit) m_nameEdit->clear();
    if (m_descriptionEdit) m_descriptionEdit->clear();
    if (m_prefixEdit) m_prefixEdit->setText("U");
    if (m_footprintEdit) m_footprintEdit->clear();
    if (m_modelPathEdit) m_modelPathEdit->clear();
    if (m_modelNameEdit) m_modelNameEdit->clear();
    if (m_spiceSubcircuitEdit) m_spiceSubcircuitEdit->clear();
    if (m_subcktMappingTable) {
        const QSignalBlocker blocker(m_subcktMappingTable);
        m_subcktMappingTable->setRowCount(0);
    }
    if (m_srcList) m_srcList->clear();
    if (m_unitCombo) m_unitCombo->setCurrentIndex(0);
    if (m_styleCombo) m_styleCombo->setCurrentIndex(0);
    if (m_livePreview) m_livePreview->setSymbol(m_symbol);
    if (m_pinTablePanel) m_pinTablePanel->updatePinTable();
    if (m_statsLabel) m_statsLabel->setText("Primitives: 0");
    updateCodePreview();
    updateCanvasHudInfo();
    updatePropertiesPanel();
}

void SymbolEditor::onClear() {
    if (m_canvas->m_drawnItems.isEmpty()) return;
    if (QMessageBox::question(this, "Clear All",
            "Are you sure you want to delete all primitives?")
            != QMessageBox::Yes)
        return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    newDef.clearPrimitives();
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Clear All"));
}

void SymbolEditor::onDelete() {
    // Collect valid primitive indices, sort descending to avoid index shifting
    QList<int> toDelete;
    // Walk our primitive visuals directly, so text primitives are always handled.
    for (QGraphicsItem* vis : m_canvas->m_drawnItems) {
        if (!vis || !vis->isSelected()) continue;
        int idx = m_canvas->primitiveIndex(vis);
        if (idx != -1 && !toDelete.contains(idx)) toDelete.append(idx);
    }
    // Fallback for selections that hit child items of primitive groups.
    if (toDelete.isEmpty()) {
        QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
        for (QGraphicsItem* item : selected) {
            int idx = m_canvas->primitiveIndex(item);
            if (idx != -1 && !toDelete.contains(idx)) toDelete.append(idx);
        }
    }
    if (toDelete.isEmpty()) return;

    std::sort(toDelete.begin(), toDelete.end(), std::greater<int>());

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    for (int idx : toDelete) {
        newDef.removePrimitive(idx);
    }
    
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Delete Items"));
}

void SymbolEditor::onUndo() { if (m_undoStack) m_undoStack->undo(); }
void SymbolEditor::onRedo() { if (m_undoStack) m_undoStack->redo(); }

void SymbolEditor::onToolSelected() {
    auto* action = qobject_cast<QAction*>(sender());
    if (!action) return;
    Tool tool = static_cast<Tool>(action->data().toInt());
    
    // Immediate action for Image import
    if (tool == Image) {
        onImportImage();
        if (m_selectAction) m_selectAction->trigger(); // Revert to select
        return;
    }

    if (!m_canvas) return;
    
    // Clear pen state inside canvas when switching tools
    if (tool != Pen) {
        m_canvas->clearPenState();
    }
    
    m_canvas->setCurrentTool(static_cast<int>(tool));
    if (m_toolStatusLabel) {
        static const char* kToolNames[] = {
            "Select", "Line", "Rect", "Circle", "Arc", "Text", "Pin",
            "Polygon", "Erase", "Zoom Area", "Anchor", "Bezier", "Image", "Pen"
        };
        const int ti = static_cast<int>(tool);
        const char* tname = (ti >= 0 && ti < 14) ? kToolNames[ti] : "Select";
        m_toolStatusLabel->setText(QString("Tool: %1").arg(tname));
    }
    m_canvas->setDragMode(tool == Select ? QGraphicsView::RubberBandDrag
                                         : QGraphicsView::NoDrag);
    m_canvas->m_polyPoints.clear();
    if (m_canvas->m_previewItem) {
        m_canvas->scene()->removeItem(m_canvas->m_previewItem);
        delete m_canvas->m_previewItem;
        m_canvas->m_previewItem = nullptr;
    }

    // When Pin tool is active, disable conflicting shortcuts so they don't
    // consume keys used for pin orientation: "R" (Rect), "H" (Anchor),
    // "Ctrl+R" (rotateCW), "X" (flipH), "Y" (flipV).
    const bool isPin = (tool == Pin);
    if (auto* r = m_toolActions.value("Rect"))
        r->setShortcut(isPin ? QKeySequence() : QKeySequence("R"));
    if (auto* a = m_toolActions.value("Anchor"))
        a->setShortcut(isPin ? QKeySequence() : QKeySequence("H"));
    if (m_rotateCWAct)
        m_rotateCWAct->setShortcut(isPin ? QKeySequence() : QKeySequence("Ctrl+R"));
    if (m_flipHAct)
        m_flipHAct->setShortcut(isPin ? QKeySequence() : QKeySequence("X"));
    if (m_flipVAct)
        m_flipVAct->setShortcut(isPin ? QKeySequence() : QKeySequence("Y"));
}

void SymbolEditor::onItemErased(QGraphicsItem* item) {
    int idx = m_canvas->primitiveIndex(item);
    if (idx != -1) {
        SymbolDefinition oldDef = symbolDefinition();
        SymbolDefinition newDef = oldDef;
        newDef.removePrimitive(idx);
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Erase Item"));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Save
// ─────────────────────────────────────────────────────────────────────────────

bool SymbolEditor::saveSymbolToCurrentFlow() {
    QStringList errors;
    QStringList warnings;
    if (!validateCurrentSymbolForSave(&errors, &warnings)) {
        QMessageBox::warning(this, "Save Symbol", errors.join("\n"));
        return false;
    }
    if (!warnings.isEmpty()) {
        const auto choice = QMessageBox::warning(this,
                                                 "Save Symbol",
                                                 warnings.join("\n") + "\n\nSave anyway?",
                                                 QMessageBox::Yes | QMessageBox::No,
                                                 QMessageBox::No);
        if (choice != QMessageBox::Yes) return false;
    }
    m_symbol = symbolDefinition();
    m_lastSaveTarget = SaveTarget::CurrentFlow;
    Q_EMIT symbolSaved(m_symbol);
    if (m_undoStack) m_undoStack->setClean();
    return true;
}

bool SymbolEditor::promptForSaveTarget() {
    QMessageBox msg(this);
    msg.setWindowTitle("Save Symbol");
    msg.setText("Choose where to save this symbol.");
    QPushButton* currentBtn = msg.addButton("Save to Project", QMessageBox::AcceptRole);
    QPushButton* libraryBtn = msg.addButton("Save to Library", QMessageBox::AcceptRole);
    msg.addButton(QMessageBox::Cancel);
    msg.setDefaultButton(currentBtn);
    msg.exec();

    QAbstractButton* clicked = msg.clickedButton();
    if (clicked == currentBtn) return saveSymbolToCurrentFlow();
    if (clicked == libraryBtn) return saveSymbolToLibrary();
    return false;
}

void SymbolEditor::onSave() {
    switch (m_lastSaveTarget) {
    case SaveTarget::CurrentFlow:
        saveSymbolToCurrentFlow();
        break;
    case SaveTarget::Library:
        saveSymbolToLibrary();
        break;
    case SaveTarget::None:
    default:
        promptForSaveTarget();
        break;
    }
}

void SymbolEditor::onSaveToLibrary() {
    saveSymbolToLibrary();
}

bool SymbolEditor::saveSymbolToLibrary() {
    if (m_nameEdit->text().trimmed().isEmpty()) {
        bool ok = false;
        QString name = QInputDialog::getText(this, "Symbol Name",
                                             "Enter symbol name:", QLineEdit::Normal,
                                             "", &ok);
        if (!ok || name.trimmed().isEmpty()) {
            QMessageBox::warning(this, "Error", "Please enter a symbol name.");
            return false;
        }
        m_nameEdit->setText(name.trimmed());
    }

    QStringList errors;
    QStringList warnings;
    if (!validateCurrentSymbolForSave(&errors, &warnings)) {
        QMessageBox::warning(this, "Save to Library", errors.join("\n"));
        return false;
    }
    if (!warnings.isEmpty()) {
        const auto choice = QMessageBox::warning(this,
                                                 "Save to Library",
                                                 warnings.join("\n") + "\n\nSave anyway?",
                                                 QMessageBox::Yes | QMessageBox::No,
                                                 QMessageBox::No);
        if (choice != QMessageBox::Yes) return false;
    }

    m_symbol = symbolDefinition();
    m_symbol.setName(m_nameEdit->text().trimmed());

    const QString symBaseDir = QDir::homePath() + "/ViospiceLib/sym";
    QDir symDir(symBaseDir);
    if (!symDir.exists()) symDir.mkpath(".");

    QStringList subDirs;
    for (const QFileInfo& fi : QDir(symBaseDir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        subDirs.append(fi.fileName());
    }
    subDirs.sort();

    QStringList sclibNames;
    for (SymbolLibrary* lib : SymbolLibraryManager::instance().libraries()) {
        if (!lib->isBuiltIn()) sclibNames.append(lib->name());
    }

    QStringList options;
    options << "[ Create New Category... ]";
    for (const QString& d : subDirs) options << QString("[Dir] %1").arg(d);
    if (!sclibNames.isEmpty()) {
        options << "---- .sclib Libraries ----";
        for (const QString& n : sclibNames) options << QString("[Lib] %1").arg(n);
    }

    bool ok = false;
    QString selection = QInputDialog::getItem(this, "Save to Library",
                            "Select category folder:", options, 1, false, &ok);
    if (!ok || selection.isEmpty()) return false;

    if (selection == "[ Create New Category... ]") {
        bool ok2 = false;
        QString dirName = QInputDialog::getText(this, "New Category",
                                "Category name (used as folder):",
                                QLineEdit::Normal, "", &ok2);
        if (!ok2 || dirName.trimmed().isEmpty()) return false;
        dirName = dirName.trimmed();
        QDir(symBaseDir).mkpath(dirName);
        selection = QString("[Dir] %1").arg(dirName);
    }

    if (selection.startsWith("[Dir] ")) {
        QString dirName = selection.mid(QString("[Dir] ").size()).trimmed();
        QString dirPath = symBaseDir + "/" + dirName;
        QDir().mkpath(dirPath);

        m_symbol.setCategory(dirName);

        QString symFile = dirPath + "/" + m_symbol.name() + ".viosym";
        QJsonDocument doc(m_symbol.toJson());
        const QByteArray payload = doc.toJson(QJsonDocument::Indented);
        QSaveFile file(symFile);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            file.write(payload) != payload.size() || !file.commit()) {
            file.cancelWriting();
            QMessageBox::warning(this, "Error",
                QString("Failed to write:\n%1").arg(symFile));
            return false;
        }

        LibraryIndex::instance().addSymbol(m_symbol.name(), dirName, dirName);
        QMessageBox::information(this, "Saved",
            QString("'%1' saved to %2/").arg(m_symbol.name(), dirName));
        SymbolLibraryManager::instance().reloadUserLibraries();
        Q_EMIT symbolSaved(m_symbol);
        if (m_undoStack) m_undoStack->setClean();
        if (m_libraryBrowser) m_libraryBrowser->populateLibraryTree();
        m_lastSaveTarget = SaveTarget::Library;
        return true;
    }

    if (selection.startsWith("----")) return false;

    QString libName = selection;
    libName.remove(0, QString("[Lib] ").size());
    libName = libName.trimmed();
    SymbolLibrary* lib = SymbolLibraryManager::instance().findLibrary(libName);
    if (!lib) return false;

    if (!lib->path().isEmpty() && QFileInfo(lib->path()).isDir()) {
        QString dirPath = lib->path();
        QString symFile = dirPath + "/" + m_symbol.name() + ".viosym";
        QJsonDocument doc(m_symbol.toJson());
        const QByteArray payload = doc.toJson(QJsonDocument::Indented);
        QSaveFile file(symFile);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            file.write(payload) != payload.size() || !file.commit()) {
            file.cancelWriting();
            QMessageBox::warning(this, "Error",
                QString("Failed to write:\n%1").arg(symFile));
            return false;
        }

        LibraryIndex::instance().addSymbol(m_symbol.name(), lib->name(), m_symbol.category());
        QMessageBox::information(this, "Saved",
            QString("Symbol '%1' saved to library '%2'.").arg(m_symbol.name(), libName));
        SymbolLibraryManager::instance().reloadUserLibraries();
        Q_EMIT symbolSaved(m_symbol);
        if (m_undoStack) m_undoStack->setClean();
        if (m_libraryBrowser) m_libraryBrowser->populateLibraryTree();
        m_lastSaveTarget = SaveTarget::Library;
        return true;
    }

    lib->addSymbol(m_symbol);
    if (!lib->save()) return false;

    LibraryIndex::instance().addSymbol(m_symbol.name(), lib->name(), m_symbol.category());
    QMessageBox::information(this, "Saved",
        QString("Symbol '%1' saved to library '%2'.").arg(m_symbol.name(), libName));
    SymbolLibraryManager::instance().reloadUserLibraries();
    Q_EMIT symbolSaved(m_symbol);
    if (m_undoStack) m_undoStack->setClean();
    if (m_libraryBrowser) m_libraryBrowser->populateLibraryTree();
    m_lastSaveTarget = SaveTarget::Library;
    return true;
}

void SymbolEditor::onExportVioSym() {
    if (m_nameEdit->text().trimmed().isEmpty()) {
        bool ok = false;
        QString name = QInputDialog::getText(this, "Symbol Name",
                                             "Enter symbol name:", QLineEdit::Normal,
                                             "", &ok);
        if (!ok || name.trimmed().isEmpty()) {
            QMessageBox::warning(this, "Export", "Please enter a symbol name before exporting.");
            return;
        }
        m_nameEdit->setText(name.trimmed());
    }

    QString baseDir = QDir::homePath() + "/ViospiceLib/sym";
    QDir().mkpath(baseDir);
    QString suggested = QDir(baseDir).filePath(m_nameEdit->text().trimmed() + ".viosym");

    QString path = runThemedSaveFileDialog(this, "Export Symbol (.viosym)", "viospice Symbol (*.viosym)", suggested);
    if (path.isEmpty()) return;
    if (!path.endsWith(".viosym", Qt::CaseInsensitive)) path += ".viosym";

    SymbolDefinition def = symbolDefinition();
    QJsonDocument doc(def.toJson());
    const QByteArray payload = doc.toJson(QJsonDocument::Indented);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(payload) != payload.size() || !file.commit()) {
        file.cancelWriting();
        QMessageBox::critical(this, "Export Failed", "Could not write symbol file.");
        return;
    }

    m_symbol = def;
    m_lastSaveTarget = SaveTarget::Library;
    SymbolLibraryManager::instance().reloadUserLibraries();
    if (m_libraryBrowser) m_libraryBrowser->populateLibraryTree();
    statusBar()->showMessage("Exported symbol to " + path, 4000);
    if (m_undoStack) m_undoStack->setClean();
    Q_EMIT symbolSaved(m_symbol);
}

void SymbolEditor::onRefreshLibraries() {
    if (m_libraryBrowser) {
        m_libraryBrowser->onRefreshLibraries();
    }
}

namespace {
QPointF computeTransformPivot(SymbolCanvas* canvas,
                              const QList<QGraphicsItem*>& selected,
                              const SymbolDefinition& sym) {
    if (!canvas || selected.isEmpty()) return QPointF(0, 0);
    if (selected.size() == 1) {
        const int idx = canvas->primitiveIndex(selected.first());
        if (idx >= 0 && idx < sym.primitives().size()) {
            const SymbolPrimitive& prim = sym.primitives().at(idx);
            if (prim.type == SymbolPrimitive::Pin) {
                return QPointF(prim.data.value("x").toDouble(), prim.data.value("y").toDouble());
            }
        }
        return canvas->snapToGrid(selected.first()->sceneBoundingRect().center());
    }
    QRectF bbox;
    for (auto* item : selected) {
        if (item) bbox = bbox.united(item->sceneBoundingRect());
    }
    return canvas->snapToGrid(bbox.center());
}
} // namespace

void SymbolEditor::onRotateCW() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    const QPointF center = computeTransformPivot(m_canvas, selected, m_symbol);
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;

    for (QGraphicsItem* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size())
            newDef.primitives()[idx].rotateCW(center);
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Rotate CW"));
}

void SymbolEditor::onRotateCCW() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    const QPointF center = computeTransformPivot(m_canvas, selected, m_symbol);
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;

    for (QGraphicsItem* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size())
            newDef.primitives()[idx].rotateCCW(center);
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Rotate CCW"));
}

void SymbolEditor::onFlipH() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    const QPointF center = computeTransformPivot(m_canvas, selected, m_symbol);
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;

    for (QGraphicsItem* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size())
            newDef.primitives()[idx].flipH(center);
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Flip Horizontal"));
}

void SymbolEditor::onFlipV() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    const QPointF center = computeTransformPivot(m_canvas, selected, m_symbol);
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;

    for (QGraphicsItem* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size())
            newDef.primitives()[idx].flipV(center);
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Flip Vertical"));
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Align / Distribute
// ─────────────────────────────────────────────────────────────────────────────

namespace {
QRectF itemAlignRect(QGraphicsItem* item, const SymbolDefinition& def, int idx) {
    if (idx >= 0 && idx < def.primitives().size()) {
        const auto& prim = def.primitives().at(idx);
        if (prim.type == Flux::Model::SymbolPrimitive::Pin) {
            const qreal px = prim.data.value("x").toDouble();
            const qreal py = prim.data.value("y").toDouble();
            return QRectF(px, py, 0.0, 0.0);
        }
    }
    return item ? item->sceneBoundingRect() : QRectF();
}
} // namespace

void SymbolEditor::onAlignLeft() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal minX = 1e9;
    for (auto* item : selected) {
        minX = qMin(minX, itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item)).left());
    }
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dx = minX - itemAlignRect(item, oldDef, idx).left();
            translatePrimitive(newDef.primitives()[idx], dx, 0.0);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Align Left"));
    if (statusBar()) statusBar()->showMessage(QString("Aligned %1 items Left").arg(selected.size()), 2000);
}

void SymbolEditor::onAlignRight() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal maxX = -1e9;
    for (auto* item : selected) {
        maxX = qMax(maxX, itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item)).right());
    }
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dx = maxX - itemAlignRect(item, oldDef, idx).right();
            translatePrimitive(newDef.primitives()[idx], dx, 0.0);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Align Right"));
    if (statusBar()) statusBar()->showMessage(QString("Aligned %1 items Right").arg(selected.size()), 2000);
}

void SymbolEditor::onAlignTop() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal minY = 1e9;
    for (auto* item : selected) {
        minY = qMin(minY, itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item)).top());
    }
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dy = minY - itemAlignRect(item, oldDef, idx).top();
            translatePrimitive(newDef.primitives()[idx], 0.0, dy);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Align Top"));
    if (statusBar()) statusBar()->showMessage(QString("Aligned %1 items Top").arg(selected.size()), 2000);
}

void SymbolEditor::onAlignBottom() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal maxY = -1e9;
    for (auto* item : selected) {
        maxY = qMax(maxY, itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item)).bottom());
    }
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dy = maxY - itemAlignRect(item, oldDef, idx).bottom();
            translatePrimitive(newDef.primitives()[idx], 0.0, dy);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Align Bottom"));
    if (statusBar()) statusBar()->showMessage(QString("Aligned %1 items Bottom").arg(selected.size()), 2000);
}

void SymbolEditor::onAlignCenterX() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal minX = 1e9, maxX = -1e9;
    for (auto* item : selected) {
        const QRectF r = itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item));
        minX = qMin(minX, r.left());
        maxX = qMax(maxX, r.right());
    }
    const qreal centerX = 0.5 * (minX + maxX);
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dx = centerX - itemAlignRect(item, oldDef, idx).center().x();
            translatePrimitive(newDef.primitives()[idx], dx, 0.0);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Center X"));
}

void SymbolEditor::onAlignCenterY() {
    if (!m_canvas || !m_canvas->scene()) return;
    const QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    qreal minY = 1e9, maxY = -1e9;
    for (auto* item : selected) {
        const QRectF r = itemAlignRect(item, oldDef, m_canvas->primitiveIndex(item));
        minY = qMin(minY, r.top());
        maxY = qMax(maxY, r.bottom());
    }
    const qreal centerY = 0.5 * (minY + maxY);
    for (QGraphicsItem* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dy = centerY - itemAlignRect(item, oldDef, idx).center().y();
            translatePrimitive(newDef.primitives()[idx], 0.0, dy);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Center Y"));
}

void SymbolEditor::onDistributeH() {
    if (!m_canvas || !m_canvas->scene()) return;
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 3) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    std::sort(selected.begin(), selected.end(), [&](auto* a, auto* b) {
        return itemAlignRect(a, oldDef, m_canvas->primitiveIndex(a)).center().x()
             < itemAlignRect(b, oldDef, m_canvas->primitiveIndex(b)).center().x();
    });
    const qreal firstX = itemAlignRect(selected.first(), oldDef, m_canvas->primitiveIndex(selected.first())).center().x();
    const qreal lastX  = itemAlignRect(selected.last(),  oldDef, m_canvas->primitiveIndex(selected.last())).center().x();
    const qreal step   = (lastX - firstX) / (selected.size() - 1);
    for (int i = 1; i < selected.size() - 1; ++i) {
        const int idx = m_canvas->primitiveIndex(selected[i]);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dx = (firstX + i * step) - itemAlignRect(selected[i], oldDef, idx).center().x();
            translatePrimitive(newDef.primitives()[idx], dx, 0.0);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Distribute H"));
    if (statusBar()) statusBar()->showMessage(QString("Distributed %1 items horizontally").arg(selected.size()), 2000);
}

void SymbolEditor::onDistributeV() {
    if (!m_canvas || !m_canvas->scene()) return;
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 3) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    std::sort(selected.begin(), selected.end(), [&](auto* a, auto* b) {
        return itemAlignRect(a, oldDef, m_canvas->primitiveIndex(a)).center().y()
             < itemAlignRect(b, oldDef, m_canvas->primitiveIndex(b)).center().y();
    });
    const qreal firstY = itemAlignRect(selected.first(), oldDef, m_canvas->primitiveIndex(selected.first())).center().y();
    const qreal lastY  = itemAlignRect(selected.last(),  oldDef, m_canvas->primitiveIndex(selected.last())).center().y();
    const qreal step   = (lastY - firstY) / (selected.size() - 1);
    for (int i = 1; i < selected.size() - 1; ++i) {
        const int idx = m_canvas->primitiveIndex(selected[i]);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const qreal dy = (firstY + i * step) - itemAlignRect(selected[i], oldDef, idx).center().y();
            translatePrimitive(newDef.primitives()[idx], 0.0, dy);
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Distribute V"));
    if (statusBar()) statusBar()->showMessage(QString("Distributed %1 items vertically").arg(selected.size()), 2000);
}

void SymbolEditor::onMatchSpacing() {
    if (!m_canvas || !m_canvas->scene()) return;
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() < 2) return;

    bool ok;
    double pitch = QInputDialog::getDouble(this, "Match Spacing", "Enter spacing (mm):",
                                          m_canvas->gridSize(), 0.1, 100.0, 2, &ok);
    if (!ok) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;

    auto anchorCenter = [&](QGraphicsItem* item) -> QPointF {
        const int idx = m_canvas->primitiveIndex(item);
        return itemAlignRect(item, oldDef, idx).center();
    };

    // Sort items by position
    bool horizontal = true;
    QRectF totalRect;
    for (auto* item : selected) {
        const int idx = m_canvas->primitiveIndex(item);
        totalRect = totalRect.united(itemAlignRect(item, oldDef, idx));
    }
    if (totalRect.height() > totalRect.width()) horizontal = false;

    if (horizontal) {
        std::sort(selected.begin(), selected.end(), [&](auto* a, auto* b) {
            return anchorCenter(a).x() < anchorCenter(b).x();
        });
    } else {
        std::sort(selected.begin(), selected.end(), [&](auto* a, auto* b) {
            return anchorCenter(a).y() < anchorCenter(b).y();
        });
    }

    const QPointF start = anchorCenter(selected.first());

    for (int i = 1; i < selected.size(); ++i) {
        int idx = m_canvas->primitiveIndex(selected[i]);
        if (idx >= 0 && idx < newDef.primitives().size()) {
            const QPointF target = horizontal ? (start + QPointF(i * pitch, 0))
                                              : (start + QPointF(0, i * pitch));
            const QPointF delta = target - anchorCenter(selected[i]);
            SymbolPrimitive& prim = newDef.primitives()[idx];
            translatePrimitive(prim, delta.x(), delta.y());
        }
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Match Spacing"));
}

void SymbolEditor::onSnapToGrid() {
    if (!m_canvas || !m_canvas->scene()) return;
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.isEmpty()) return;

    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    bool anyChanged = false;

    for (auto* item : selected) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx < 0 || idx >= newDef.primitives().size()) continue;

        SymbolPrimitive& prim = newDef.primitives()[idx];

        if (prim.type == SymbolPrimitive::Pin ||
            prim.type == SymbolPrimitive::Text ||
            prim.type == SymbolPrimitive::Image) {
            QPointF p(prim.data["x"].toDouble(), prim.data["y"].toDouble());
            QPointF snapped = m_canvas->snapToGrid(p);
            if (p != snapped) {
                prim.data["x"] = snapped.x();
                prim.data["y"] = snapped.y();
                anyChanged = true;
            }
        } else if (prim.type == SymbolPrimitive::Line || prim.type == SymbolPrimitive::Bezier) {
            for (int i = 1; i <= 4; ++i) {
                QString kX = QString("x%1").arg(i);
                QString kY = QString("y%1").arg(i);
                if (prim.data.contains(kX)) {
                    QPointF p(prim.data[kX].toDouble(), prim.data[kY].toDouble());
                    QPointF snapped = m_canvas->snapToGrid(p);
                    if (p != snapped) {
                        prim.data[kX] = snapped.x();
                        prim.data[kY] = snapped.y();
                        anyChanged = true;
                    }
                }
            }
        } else if (prim.type == SymbolPrimitive::Rect || prim.type == SymbolPrimitive::Circle || prim.type == SymbolPrimitive::Arc) {
            const bool hasCenter = prim.data.contains("centerX") || prim.data.contains("centerY");
            const bool hasC = prim.data.contains("cx") || prim.data.contains("cy");
            QString kX = prim.data.contains("centerX") ? "centerX" : (prim.data.contains("cx") ? "cx" : "x");
            QString kY = prim.data.contains("centerY") ? "centerY" : (prim.data.contains("cy") ? "cy" : "y");
            QPointF p(prim.data[kX].toDouble(), prim.data[kY].toDouble());
            QPointF snapped = m_canvas->snapToGrid(p);
            if (p != snapped) {
                prim.data[kX] = snapped.x();
                prim.data[kY] = snapped.y();
                if (hasCenter && hasC) {
                    prim.data["centerX"] = snapped.x();
                    prim.data["centerY"] = snapped.y();
                    prim.data["cx"] = snapped.x();
                    prim.data["cy"] = snapped.y();
                }
                anyChanged = true;
            }
        } else if (prim.type == SymbolPrimitive::Polygon && prim.data.contains("points")) {
            QJsonArray pts = prim.data["points"].toArray();
            bool polyChanged = false;
            for (int i = 0; i < pts.size(); ++i) {
                QJsonObject ptObj = pts[i].toObject();
                QPointF p(ptObj["x"].toDouble(), ptObj["y"].toDouble());
                QPointF snapped = m_canvas->snapToGrid(p);
                if (p != snapped) {
                    ptObj["x"] = snapped.x();
                    ptObj["y"] = snapped.y();
                    pts[i] = ptObj;
                    polyChanged = true;
                }
            }
            if (polyChanged) {
                prim.data["points"] = pts;
                anyChanged = true;
            }
        }
    }

    if (anyChanged) {
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Snap to Grid"));
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Pin Table
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onPinTable() {
    QList<int> pinIndices;
    QList<SymbolPrimitive> pins;
    for (int i = 0; i < m_symbol.primitives().size(); ++i) {
        if (m_symbol.primitives()[i].type == SymbolPrimitive::Pin) {
            pinIndices.append(i);
            pins.append(m_symbol.primitives()[i]);
        }
    }

    if (pins.isEmpty()) {
        QMessageBox::information(this, "Pin Table", "No pins found in this symbol.");
        return;
    }

    PinTableDialog dlg(pins, this);
    if (dlg.exec() == QDialog::Accepted) {
        SymbolDefinition oldDef = symbolDefinition();
        SymbolDefinition newDef = oldDef;
        auto res = dlg.results();
        
        auto applyPinNumber = [](SymbolPrimitive& p, const QVariant& numVar) {
            const QString numStr = numVar.toString().trimmed();
            bool isInt = false;
            const int intVal = numStr.toInt(&isInt);
            if (isInt && QString::number(intVal) == numStr) {
                p.data["number"] = intVal;
                p.data["num"] = intVal;
            } else {
                p.data["number"] = numStr;
                p.data["num"] = numStr;
            }
        };

        if (res.size() == pinIndices.size()) {
            // Update in-place
            for (int i = 0; i < pinIndices.size(); ++i) {
                int idx = pinIndices[i];
                newDef.primitives()[idx].data["name"] = res[i]["name"].toString();
                applyPinNumber(newDef.primitives()[idx], res[i]["number"]);
                newDef.primitives()[idx].data["orientation"] = res[i]["orientation"].toString();
                newDef.primitives()[idx].data["electricalType"] = res[i]["electricalType"].toString();
                newDef.primitives()[idx].data["visible"] = res[i]["visible"].toBool();
                newDef.primitives()[idx].data["swapGroup"] = res[i]["swapGroup"].toInt();
                newDef.primitives()[idx].data["jumperGroup"] = res[i]["jumperGroup"].toInt();
                newDef.primitives()[idx].data["stackedNumbers"] = res[i]["stackedNumbers"].toString();
                newDef.primitives()[idx].data["alternateNames"] = res[i]["alternateNames"].toString();
            }
        } else {
            // Rebuild all pins (count changed via import)
            QList<SymbolPrimitive> others;
            for (const auto& p : newDef.primitives()) if (p.type != SymbolPrimitive::Pin) others.append(p);
            
            newDef.clearPrimitives();
            for (const auto& p : others) newDef.addPrimitive(p);
            
            for (int i = 0; i < res.size(); ++i) {
                // Heuristic: vertical stack for new pins
                QPointF pos(0, i * 15.0);
                SymbolPrimitive p = SymbolPrimitive::createPin(pos, 0, res[i]["name"].toString());
                applyPinNumber(p, res[i]["number"]);
                p.data["orientation"] = res[i]["orientation"].toString();
                p.data["electricalType"] = res[i]["electricalType"].toString();
                p.data["visible"] = res[i]["visible"].toBool();
                p.data["swapGroup"] = res[i]["swapGroup"].toInt();
                p.data["jumperGroup"] = res[i]["jumperGroup"].toInt();
                p.data["stackedNumbers"] = res[i]["stackedNumbers"].toString();
                p.data["alternateNames"] = res[i]["alternateNames"].toString();
                newDef.addPrimitive(p);
            }
        }
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Batch Edit Pins"));
    }
}



void SymbolEditor::updateSubcktMappingTable() {
    if (!m_subcktMappingTable) return;

    m_subcktMappingTable->blockSignals(true);
    m_subcktMappingTable->setRowCount(0);

    const QMap<int, QString> mapping = m_symbol.spiceNodeMapping();
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : m_symbol.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) {
            pinPrimitives.append(&prim);
        }
    }

    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });

    for (const SymbolPrimitive* prim : pinPrimitives) {
        const int row = m_subcktMappingTable->rowCount();
        m_subcktMappingTable->insertRow(row);

        const int pinNumber = prim->data.value("number").toInt();
        const QString pinName = prim->data.value("name").toString();
        const QString subcktPin = mapping.value(pinNumber, pinName);

        auto* pinNumberItem = new QTableWidgetItem(QString::number(pinNumber));
        pinNumberItem->setFlags(pinNumberItem->flags() & ~Qt::ItemIsEditable);

        auto* pinNameItem = new QTableWidgetItem(pinName);
        pinNameItem->setFlags(pinNameItem->flags() & ~Qt::ItemIsEditable);

        auto* subcktPinItem = new QTableWidgetItem(subcktPin);
        auto* statusItem = new QTableWidgetItem();
        statusItem->setFlags(statusItem->flags() & ~Qt::ItemIsEditable);

        m_subcktMappingTable->setItem(row, 0, pinNumberItem);
        m_subcktMappingTable->setItem(row, 1, pinNameItem);
        m_subcktMappingTable->setItem(row, 2, subcktPinItem);
        m_subcktMappingTable->setItem(row, 3, statusItem);
    }

    m_subcktMappingTable->blockSignals(false);
    refreshSubcktMappingStatus();
}

void SymbolEditor::refreshSubcktMappingStatus() {
    if (!m_subcktMappingTable) return;

    const QString modelName = m_modelNameEdit ? m_modelNameEdit->text().trimmed() : QString();
    const QString currentPinSignature = currentSymbolPinSignature();
    const bool mappingOutOfSync = !m_subcktMappingPinSignature.isEmpty() && currentPinSignature != m_subcktMappingPinSignature;
    QStringList subcktPins;
    QMap<QString, int> subcktIndexByNormalized;
    if (!modelName.isEmpty() && g_symbolEditorHostCallbacks.findSubcircuitPins) {
        const QStringList foundPins = g_symbolEditorHostCallbacks.findSubcircuitPins(modelName);
        for (int i = 0; i < foundPins.size(); ++i) {
            const QString pin = foundPins.at(i);
            subcktPins << pin;
            const QString normalized = normalizePinNameForStatus(pin);
            if (!normalized.isEmpty() && !subcktIndexByNormalized.contains(normalized)) {
                subcktIndexByNormalized.insert(normalized, i);
            }
        }
    }

    QMap<QString, int> usageCount;
    for (int row = 0; row < m_subcktMappingTable->rowCount(); ++row) {
        if (QTableWidgetItem* subcktPinItem = m_subcktMappingTable->item(row, 2)) {
            const QString key = subcktPinItem->text().trimmed().toUpper();
            if (!key.isEmpty()) usageCount[key] += 1;
        }
    }

    QMap<QString, int> counts;
    auto increment = [&counts](const QString& key) {
        counts[key] = counts.value(key) + 1;
    };

    const bool haveModel = !modelName.isEmpty();
    const bool haveKnownSubckt = !subcktPins.isEmpty();
    for (int row = 0; row < m_subcktMappingTable->rowCount(); ++row) {
        QTableWidgetItem* pinNumberItem = m_subcktMappingTable->item(row, 0);
        QTableWidgetItem* pinNameItem = m_subcktMappingTable->item(row, 1);
        QTableWidgetItem* subcktPinItem = m_subcktMappingTable->item(row, 2);
        QTableWidgetItem* statusItem = m_subcktMappingTable->item(row, 3);
        if (!pinNumberItem || !pinNameItem || !subcktPinItem || !statusItem) continue;

        const QString symbolPin = pinNameItem->text().trimmed();
        const QString mappedPin = subcktPinItem->text().trimmed();
        const QString normalizedSymbol = normalizePinNameForStatus(symbolPin);
        const QString normalizedMapped = normalizePinNameForStatus(mappedPin);

        MappingStatusInfo status;
        if (mappedPin.isEmpty()) {
            status = {"Missing", "No subcircuit pin is assigned for this symbol pin.", QColor("#b91c1c")};
            increment("missing");
        } else if (usageCount.value(mappedPin.toUpper()) > 1) {
            status = {"Duplicate", QString("Subcircuit pin '%1' is assigned more than once.").arg(mappedPin), QColor("#b91c1c")};
            increment("duplicate");
        } else if (!haveModel) {
            status = {"Manual", "Pick a subcircuit model to evaluate mapping quality.", QColor("#475569")};
            increment("manual");
        } else if (!haveKnownSubckt) {
            status = {"Unknown", QString("Model '%1' is not indexed as a subcircuit.").arg(modelName), QColor("#b45309")};
            increment("unknown");
        } else {
            const bool existsByName = std::any_of(subcktPins.begin(), subcktPins.end(), [&](const QString& candidate) {
                return candidate.compare(mappedPin, Qt::CaseInsensitive) == 0;
            });
            const int normalizedIndex = subcktIndexByNormalized.value(normalizedMapped, -1);
            const bool rowMatchesOrder = row < subcktPins.size() && subcktPins.at(row).compare(mappedPin, Qt::CaseInsensitive) == 0;
            const bool normalizedMatchesSymbol = !normalizedSymbol.isEmpty() && normalizedSymbol == normalizedMapped;

            if (existsByName && symbolPin.compare(mappedPin, Qt::CaseInsensitive) == 0) {
                status = {"Exact", "Mapped pin matches the symbol pin name exactly.", QColor("#15803d")};
                increment("exact");
            } else if (normalizedIndex >= 0 && normalizedMatchesSymbol) {
                status = {"Alias", QString("Mapped via normalized alias to subcircuit pin '%1'.").arg(subcktPins.at(normalizedIndex)), QColor("#0f766e")};
                increment("alias");
            } else if (rowMatchesOrder) {
                status = {"Order", "Mapped by pin order rather than by matching names.", QColor("#b45309")};
                increment("order");
            } else if (existsByName || normalizedIndex >= 0) {
                status = {"Manual", "Mapped to a valid subcircuit pin, but not by exact name or order.", QColor("#475569")};
                increment("manual");
            } else {
                status = {"Unknown", QString("Mapped pin '%1' does not exist on subcircuit '%2'.").arg(mappedPin, modelName), QColor("#b91c1c")};
                increment("unknown");
            }
        }

        statusItem->setText(status.label);
        statusItem->setToolTip(status.detail);
        statusItem->setForeground(QBrush(status.color));
        const QColor bg = status.color.lighter(185);
        pinNumberItem->setBackground(QBrush(bg));
        pinNameItem->setBackground(QBrush(bg));
        subcktPinItem->setBackground(QBrush(bg));
        statusItem->setBackground(QBrush(bg));
        pinNumberItem->setForeground(QBrush(status.color.darker(125)));
        pinNameItem->setToolTip(status.detail);
        subcktPinItem->setToolTip(status.detail);
        pinNumberItem->setToolTip(status.detail);
    }

    if (m_subcktMappingSummaryLabel) {
        QStringList parts;
        auto appendCount = [&](const QString& key, const QString& label) {
            const int value = counts.value(key);
            if (value > 0) parts << QString("%1 %2").arg(value).arg(label);
        };
        appendCount("exact", "exact");
        appendCount("alias", "alias");
        appendCount("order", "order fallback");
        appendCount("manual", "manual");
        appendCount("duplicate", "duplicate");
        appendCount("unknown", "unknown");
        appendCount("missing", "missing");

        QString summary;
        if (!haveModel) {
            summary = "Select a subcircuit model to evaluate mapping quality.";
        } else if (!haveKnownSubckt) {
            summary = QString("Model '%1' is not currently indexed as a subcircuit.").arg(modelName);
        } else {
            summary = QString("Subcircuit '%1' has %2 pin(s).").arg(modelName).arg(subcktPins.size());
            if (!parts.isEmpty()) summary += "  Status: " + parts.join(", ");
        }
        m_subcktMappingSummaryLabel->setText(summary);
    }

    if (m_subcktSyncLabel) {
        if (mappingOutOfSync) {
            m_subcktSyncLabel->setText("Pin names or numbers changed since the last mapping update. Re-run Smart Map or Map By Order, or edit the mapping table manually.");
            QPalette palette = m_subcktSyncLabel->palette();
            palette.setColor(QPalette::WindowText, QColor("#b45309"));
            m_subcktSyncLabel->setPalette(palette);
        } else {
            m_subcktSyncLabel->setText("Mapping is in sync with the current symbol pin names and numbers.");
            QPalette palette = m_subcktSyncLabel->palette();
            palette.setColor(QPalette::WindowText, QColor("#15803d"));
            m_subcktSyncLabel->setPalette(palette);
        }
    }
}

bool SymbolEditor::validateCurrentSymbolForSave(QStringList* errors, QStringList* warnings) const {
    if (errors) errors->clear();
    if (warnings) warnings->clear();

    const SymbolDefinition def = symbolDefinition();
    const QString modelName = def.modelName().trimmed();
    const QString modelPath = def.modelPath().trimmed();
    const QString modelSource = def.modelSource().trimmed().toLower();
    const bool hasBinding = !modelName.isEmpty() || !modelPath.isEmpty() || modelSource == "project" || modelSource == "library" || modelSource == "absolute";
    if (!hasBinding) return true;

    if (modelName.isEmpty() && errors) {
        errors->append("SPICE model binding is enabled but Model Name is empty.");
    }
    if (modelPath.isEmpty() && errors) {
        errors->append("SPICE model binding is enabled but Model File is empty.");
    }
    if (!modelPath.isEmpty()) {
        const QString resolved = resolveModelPathForEditor(modelPath, modelSource, m_projectKey);
        if (resolved.isEmpty() && warnings) {
            warnings->append(QString("Model file '%1' could not be resolved from the current source settings.").arg(modelPath));
        }
    }

    const QStringList foundPins = (!modelName.isEmpty() && g_symbolEditorHostCallbacks.findSubcircuitPins)
        ? g_symbolEditorHostCallbacks.findSubcircuitPins(modelName)
        : QStringList();
    if (foundPins.isEmpty()) return errors ? errors->isEmpty() : true;

    QStringList subcktPins;
    QSet<QString> expectedPins;
    for (const QString& rawPin : foundPins) {
        const QString name = rawPin.trimmed();
        subcktPins << name;
        expectedPins.insert(name.toUpper());
    }

    QMap<int, QString> mapping = def.spiceNodeMapping();
    QList<const SymbolPrimitive*> pinPrimitives;
    for (const SymbolPrimitive& prim : def.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) pinPrimitives.append(&prim);
    }
    std::sort(pinPrimitives.begin(), pinPrimitives.end(), [](const SymbolPrimitive* a, const SymbolPrimitive* b) {
        return a->data.value("number").toInt() < b->data.value("number").toInt();
    });

    QSet<QString> usedPins;
    for (const SymbolPrimitive* prim : pinPrimitives) {
        const int pinNumber = prim->data.value("number").toInt();
        const QString symbolPinName = prim->data.value("name").toString().trimmed();
        const QString mappedPin = mapping.value(pinNumber).trimmed();
        if (mappedPin.isEmpty()) {
            if (warnings) warnings->append(QString("Symbol pin %1 (%2) has no mapped subcircuit pin.").arg(pinNumber).arg(symbolPinName));
            continue;
        }

        const QString upper = mappedPin.toUpper();
        if (usedPins.contains(upper)) {
            if (errors) errors->append(QString("Subcircuit pin '%1' is assigned more than once.").arg(mappedPin));
        }
        usedPins.insert(upper);

        if (!expectedPins.contains(upper) && warnings) {
            warnings->append(QString("Mapped pin '%1' for symbol pin %2 is not present on subcircuit '%3'.").arg(mappedPin).arg(pinNumber).arg(modelName));
        }
    }

    if (pinPrimitives.size() != subcktPins.size() && warnings) {
        warnings->append(QString("Pin count mismatch: symbol has %1 pin(s) while subcircuit '%2' has %3 pin(s).").arg(pinPrimitives.size()).arg(modelName).arg(subcktPins.size()));
    }

    return errors ? errors->isEmpty() : true;
}



void SymbolEditor::onManageCustomFields() {
    QDialog dlg(this);
    dlg.setWindowTitle("Manage Custom Fields");
    dlg.resize(500, 400);
    QVBoxLayout* layout = new QVBoxLayout(&dlg);

    QTableWidget* table = new QTableWidget(0, 2);
    table->setHorizontalHeaderLabels({"Field Name", "Default Value"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setStyleSheet("QTableWidget { background-color: #1e1e1e; color: #ccc; gridline-color: #333; }");
    layout->addWidget(table);

    // Populate current fields
    auto currentFields = m_symbol.customFields();
    for (auto it = currentFields.begin(); it != currentFields.end(); ++it) {
        int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem(it.key()));
        table->setItem(r, 1, new QTableWidgetItem(it.value()));
    }

    QHBoxLayout* btnLayout = new QHBoxLayout();
    QPushButton* addBtn = new QPushButton("Add Field");
    QPushButton* remBtn = new QPushButton("Remove Selected");
    btnLayout->addWidget(addBtn);
    btnLayout->addWidget(remBtn);
    btnLayout->addStretch();
    layout->addLayout(btnLayout);

    connect(addBtn, &QPushButton::clicked, [&](){
        int r = table->rowCount();
        table->insertRow(r);
        table->setItem(r, 0, new QTableWidgetItem("NewField"));
        table->setItem(r, 1, new QTableWidgetItem(""));
    });

    connect(remBtn, &QPushButton::clicked, [&](){
        QSet<int> rows;
        for (auto* item : table->selectedItems()) {
            if (item) rows.insert(item->row());
        }
        QList<int> ordered = rows.values();
        std::sort(ordered.begin(), ordered.end(), std::greater<int>());
        for (int row : ordered) {
            table->removeRow(row);
        }
    });

    QDialogButtonBox* bbox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(bbox);
    connect(bbox, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bbox, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() == QDialog::Accepted) {
        SymbolDefinition oldDef = symbolDefinition();
        SymbolDefinition newDef = oldDef;
        QMap<QString, QString> newFields;
        for (int i = 0; i < table->rowCount(); ++i) {
            QTableWidgetItem* keyItem = table->item(i, 0);
            QTableWidgetItem* valItem = table->item(i, 1);
            const QString key = keyItem ? keyItem->text().trimmed() : QString();
            const QString val = valItem ? valItem->text() : QString();
            if (!key.isEmpty()) newFields[key] = val;
        }
        newDef.setCustomFields(newFields);
        m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Manage Custom Fields"));
    }
}

void SymbolEditor::onBrowseFootprint() {
    QMessageBox::information(this, "Footprint Browser", "Footprint browser is currently being refactored.");
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Imports
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onImportKicadSymbol() {
    QString path = runThemedOpenFileDialog(this, "Import KiCad Symbol", "KiCad Symbols (*.kicad_sym)");
    if (path.isEmpty()) return;

    QStringList names = KicadSymbolImporter::getSymbolNames(path);
    if (names.isEmpty()) {
        QMessageBox::warning(this, "Import", "No symbols found in file.");
        return;
    }

    bool ok;
    QString choice = QInputDialog::getItem(this, "Import Symbol", "Select symbol:", names, 0, false, &ok);
    if (ok && !choice.isEmpty()) {
        SymbolDefinition imported = KicadSymbolImporter::importSymbol(path, choice);
        if (imported.isValid()) {
            setSymbolDefinition(imported);
        } else {
            QMessageBox::critical(this, "Error", "Failed to import selected symbol.");
        }
    }
}

void SymbolEditor::onImportLtspiceSymbol() {
    const QString path = runThemedOpenFileDialog(this, "Import SPICE Symbol", "SPICE Symbols (*.asy)");
    if (path.isEmpty()) return;
    importLtspiceSymbol(path);
}

#include <QBuffer>

void SymbolEditor::onImportImage() {
    QString path = runThemedOpenFileDialog(this, "Import Image", "Images (*.png *.jpg *.jpeg *.bmp *.svg)");
    if (path.isEmpty()) return;

    QImage img(path);
    if (img.isNull()) {
        QMessageBox::critical(this, "Error", "Failed to load image.");
        return;
    }

    QByteArray ba;
    QBuffer buffer(&ba);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG"); // Save as PNG for transparency support
    QString base64 = QString::fromLatin1(ba.toBase64());

    // Default size 100x100, centered at 0,0
    QRectF rect(-50, -50, 100, 100);
    SymbolPrimitive prim = SymbolPrimitive::createImage(base64, rect);
    prim.setUnit(m_currentUnit);
    prim.setBodyStyle(m_currentStyle);
    
    QGraphicsItem* visual = m_canvas->buildVisual(prim, m_symbol.primitives().size());
    if (visual) {
        m_undoStack->push(new AddPrimitiveCommand(this, prim, visual));
    }
}

void SymbolEditor::onAiSymbolGenerated(const QString& json) {
    QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isNull() || !doc.isArray()) {
        QMessageBox::warning(this, "AI Generation Error",
            "The AI returned an invalid format. Please try again with a clearer prompt.");
        return;
    }

    const QJsonArray primArray = doc.array();
    SymbolDefinition newDef = symbolDefinition(); // keep name/prefix
    newDef.clearPrimitives();

    for (const QJsonValue& val : primArray) {
        if (val.isObject())
            newDef.addPrimitive(SymbolPrimitive::fromJson(val.toObject()));
    }

    if (newDef.primitives().isEmpty()) {
        QMessageBox::warning(this, "AI Generation Error",
            "The AI response contained no drawable primitives.");
        return;
    }

    m_undoStack->push(new UpdateSymbolCommand(this, symbolDefinition(), newDef, "AI Generate Symbol"));
    if (m_canvas && m_canvas->scene()) {
        m_canvas->fitInView(m_canvas->scene()->itemsBoundingRect().adjusted(-20, -20, 20, 20),
                            Qt::KeepAspectRatio);
        m_canvas->notifyZoomChanged();
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Pen Tool (Figma-style bezier path)
// ─────────────────────────────────────────────────────────────────────────────


// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Zoom
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onZoomIn()  { if (m_canvas) m_canvas->zoomByFactor(1.25); }
void SymbolEditor::onZoomOut() { if (m_canvas) m_canvas->zoomByFactor(1.0 / 1.25); }
void SymbolEditor::onZoomFit() {
    if (!m_canvas || !m_canvas->scene()) return;
    QRectF bounds = m_canvas->scene()->itemsBoundingRect();
    if (bounds.isNull()) return;
    bounds.adjust(-20, -20, 20, 20);
    m_canvas->fitInView(bounds, Qt::KeepAspectRatio);
    m_canvas->notifyZoomChanged();
}
void SymbolEditor::onZoomSelection() {
    if (!m_canvas || !m_canvas->scene()) return;
    QRectF bounds;
    for (auto* item : m_canvas->scene()->selectedItems()) bounds = bounds.united(item->sceneBoundingRect());
    if (!bounds.isNull()) {
        m_canvas->fitInView(bounds.adjusted(-10,-10,10,10), Qt::KeepAspectRatio);
        m_canvas->notifyZoomChanged();
    }
}

// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Clipboard
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::onCopy() {
    m_copyBuffer.clear();
    for (auto* item : m_canvas->scene()->selectedItems()) {
        int idx = m_canvas->primitiveIndex(item);
        if (idx != -1) m_copyBuffer.append(m_symbol.primitives()[idx]);
    }
}

void SymbolEditor::onPaste() {
    if (m_copyBuffer.isEmpty() || !m_canvas) return;
    SymbolDefinition oldDef = symbolDefinition();
    SymbolDefinition newDef = oldDef;
    const int startIdx = newDef.primitives().size();
    const double step = qMax(1.0, m_canvas->gridSize());

    QSet<int> usedPinNumbers;
    int maxPinNumber = 0;
    for (const auto& existing : newDef.primitives()) {
        if (existing.type == SymbolPrimitive::Pin) {
            const int n = existing.data.value("number").toInt();
            usedPinNumbers.insert(n);
            if (n > maxPinNumber) maxPinNumber = n;
        }
    }

    for (const auto& prim : m_copyBuffer) {
        SymbolPrimitive p = prim;
        translatePrimitive(p, step, step);
        p.setUnit(m_currentUnit);
        p.setBodyStyle(m_currentStyle);
        if (p.type == SymbolPrimitive::Pin) {
            const int origNum = p.data.value("number").toInt();
            if (usedPinNumbers.contains(origNum)) {
                ++maxPinNumber;
                p.data["number"] = maxPinNumber;
                usedPinNumbers.insert(maxPinNumber);
            } else {
                usedPinNumbers.insert(origNum);
                if (origNum > maxPinNumber) maxPinNumber = origNum;
            }
        }
        newDef.addPrimitive(p);
    }
    m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Paste Items"));

    if (m_canvas && m_canvas->scene()) {
        const QSignalBlocker blocker(m_canvas->scene());
        m_canvas->scene()->clearSelection();
        const int endIdx = newDef.primitives().size();
        for (QGraphicsItem* vis : m_canvas->m_drawnItems) {
            const int idx = m_canvas->primitiveIndex(vis);
            if (idx >= startIdx && idx < endIdx) {
                vis->setSelected(true);
            }
        }
    }
    onSelectionChanged();
}

void SymbolEditor::onDuplicate() {
    onCopy();
    onPaste();
}

void SymbolEditor::onSelectionChanged() {
    if (m_propsTabWidget && m_canvas && m_canvas->scene() && !m_canvas->scene()->selectedItems().isEmpty()) {
        if (m_propsTabWidget->currentIndex() != 0) {
            m_propsTabWidget->setCurrentIndex(0);
        }
        if (m_propsDock) {
            m_propsDock->raise();
        }
    }
    
    const int selCount = (m_canvas && m_canvas->scene()) ? m_canvas->scene()->selectedItems().size() : 0;
    for (QAction* a : m_alignActions)      if (a) a->setEnabled(selCount >= 2);
    for (QAction* a : m_distributeActions) if (a) a->setEnabled(selCount >= 3);
    if (m_canvasHudAlign) {
        m_canvasHudAlign->setVisible(selCount >= 2);
        if (selCount >= 2) repositionCanvasHud();
    }

    updatePropertiesPanel();
    if (m_canvas) m_canvas->updateResizeHandles();
}

void SymbolEditor::populatePropertiesFor(int index) {
    if (!m_propertyEditor) return;
    m_propertyEditor->clear();
    if (index < 0 || index >= m_symbol.primitives().size()) return;

    const SymbolPrimitive& prim = m_symbol.primitives().at(index);

    auto dbl = [&](const char* a, const char* b = nullptr) -> double {
        if (prim.data.contains(a)) return prim.data[a].toDouble();
        return b ? prim.data.value(b).toDouble() : 0.0;
    };
    auto str = [&](const char* k, const char* def = "") -> QString {
        const QString s = prim.data.value(k).toString();
        return s.isEmpty() ? QString(def) : s;
    };

    m_propertyEditor->addProperty("Unit", prim.unit());
    m_propertyEditor->addProperty("Body Style", prim.bodyStyle(), "enum|Shared,Standard,De Morgan");

    switch (prim.type) {
    case SymbolPrimitive::Pin: {
        m_propertyEditor->addProperty("Number",      prim.data.value("number").toInt());
        m_propertyEditor->addProperty("Name",        str("name"));
        m_propertyEditor->addProperty("X",           dbl("x"));
        m_propertyEditor->addProperty("Y",           dbl("y"));
        m_propertyEditor->addProperty("Orientation", str("orientation","Right"),
                                      "enum|Right,Left,Up,Down");
        m_propertyEditor->addProperty("Type",        str("electricalType","Passive"),
                                      "enum|Input,Output,Bidirectional,Tri-state,Passive,Free,Unspecified,Power Input,Power Output,Open Collector,Open Emitter");
        m_propertyEditor->addProperty("Shape",       str("pinShape","Line"),
                                      "enum|Line,Inverted,Clock,Inverted Clock,Falling Edge Clock");
        m_propertyEditor->addProperty("Stacked Pins", str("stackedNumbers"));
        int modeCount = prim.data.value("pinModes").toArray().size();
        m_propertyEditor->addProperty("Pin Modes", QString("%1 Defined").arg(modeCount), "button");
        m_propertyEditor->addProperty("Name Size",   prim.data.value("nameSize").toDouble(7.0));
        m_propertyEditor->addProperty("Number Size", prim.data.value("numSize").toDouble(7.0));
        m_propertyEditor->addProperty("Visible",     prim.data.value("visible").toBool(true));
        m_propertyEditor->addProperty("Length",      dbl("length") > 0 ? dbl("length") : 15.0);
        m_propertyEditor->addProperty("Swap Group",  prim.data.value("swapGroup").toInt(0));
        m_propertyEditor->addProperty("Jumper Group", prim.data.value("jumperGroup").toInt(0));
        m_propertyEditor->addProperty("Alternate Names", str("alternateNames"));
        m_propertyEditor->addProperty("Hide Name",   prim.data.value("hideName").toBool());
        m_propertyEditor->addProperty("Hide Number", prim.data.value("hideNum").toBool());
        break;
    }
    case SymbolPrimitive::Text:
        m_propertyEditor->addProperty("Text",      str("text"));
        m_propertyEditor->addProperty("X",         dbl("x"));
        m_propertyEditor->addProperty("Y",         dbl("y"));
        m_propertyEditor->addProperty("Font Size", prim.data.value("fontSize").toInt(10));
        break;
    case SymbolPrimitive::Line:
        m_propertyEditor->addProperty("X1",         dbl("x1"));
        m_propertyEditor->addProperty("Y1",         dbl("y1"));
        m_propertyEditor->addProperty("X2",         dbl("x2"));
        m_propertyEditor->addProperty("Y2",         dbl("y2"));
        m_propertyEditor->addProperty("Line Width",  dbl("lineWidth") > 0 ? dbl("lineWidth") : 1.5);
        m_propertyEditor->addProperty("Line Style",  str("lineStyle","Solid"),
                                      "enum|Solid,Dash,Dot,DashDot");
        break;
    case SymbolPrimitive::Rect:
        m_propertyEditor->addProperty("X",          dbl("x"));
        m_propertyEditor->addProperty("Y",          dbl("y"));
        m_propertyEditor->addProperty("Width",      dbl("width","w"));
        m_propertyEditor->addProperty("Height",     dbl("height","h"));
        m_propertyEditor->addProperty("Filled",     prim.data.value("filled").toBool());
        m_propertyEditor->addProperty("Fill Color", str("fillColor","#52525b33"));
        m_propertyEditor->addProperty("Line Width",  dbl("lineWidth") > 0 ? dbl("lineWidth") : 1.5);
        break;
    case SymbolPrimitive::Circle:
        m_propertyEditor->addProperty("Center X",   dbl("centerX","cx"));
        m_propertyEditor->addProperty("Center Y",   dbl("centerY","cy"));
        m_propertyEditor->addProperty("Radius",     dbl("radius","r"));
        m_propertyEditor->addProperty("Filled",     prim.data.value("filled").toBool());
        m_propertyEditor->addProperty("Fill Color", str("fillColor","#52525b33"));
        m_propertyEditor->addProperty("Line Width",  dbl("lineWidth") > 0 ? dbl("lineWidth") : 1.5);
        break;
    case SymbolPrimitive::Arc:
        m_propertyEditor->addProperty("X",          dbl("x"));
        m_propertyEditor->addProperty("Y",          dbl("y"));
        m_propertyEditor->addProperty("Width",      dbl("width","w"));
        m_propertyEditor->addProperty("Height",     dbl("height","h"));
        m_propertyEditor->addProperty("Start Angle (°×16)", prim.data.value("startAngle").toInt(0));
        m_propertyEditor->addProperty("Span Angle (°×16)",  prim.data.value("spanAngle").toInt(180 * 16));
        m_propertyEditor->addProperty("Line Width",  dbl("lineWidth") > 0 ? dbl("lineWidth") : 1.5);
        break;
    case SymbolPrimitive::Polygon:
        m_propertyEditor->addProperty("Points",     prim.data.value("points").toArray().size());
        m_propertyEditor->addProperty("Filled",     prim.data.value("filled").toBool());
        m_propertyEditor->addProperty("Fill Color", str("fillColor","#52525b33"));
        break;
    case SymbolPrimitive::Bezier:
        m_propertyEditor->addProperty("X1", dbl("x1"));
        m_propertyEditor->addProperty("Y1", dbl("y1"));
        m_propertyEditor->addProperty("X2", dbl("x2"));
        m_propertyEditor->addProperty("Y2", dbl("y2"));
        m_propertyEditor->addProperty("X3", dbl("x3"));
        m_propertyEditor->addProperty("Y3", dbl("y3"));
        m_propertyEditor->addProperty("X4", dbl("x4"));
        m_propertyEditor->addProperty("Y4", dbl("y4"));
        m_propertyEditor->addProperty("Line Width", dbl("lineWidth") > 0 ? dbl("lineWidth") : 1.5);
        break;
    case SymbolPrimitive::Image:
        m_propertyEditor->addProperty("X",      dbl("x"));
        m_propertyEditor->addProperty("Y",      dbl("y"));
        m_propertyEditor->addProperty("Width",  dbl("width", "w"));
        m_propertyEditor->addProperty("Height", dbl("height", "h"));
        break;
    default:
        break;
    }
}

void SymbolEditor::updatePropertiesPanel() {
    if (!m_propertyEditor) return;
    m_propertyEditor->beginUpdate();
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();
    if (selected.size() == 1) {
        QGraphicsItem* item = selected.first();
        if (item->data(0).toString() == "label") {
            m_propertyEditor->clear();
            QString type = item->data(1).toString();
            m_propertyEditor->addSectionHeader(type == "reference" ? "Reference Label" : "Symbol Name Label");
            m_propertyEditor->addProperty("Label X", item->pos().x());
            m_propertyEditor->addProperty("Label Y", item->pos().y());
            m_propertyEditor->endUpdate();
            return;
        }

        int idx = m_canvas->primitiveIndex(item);
        if (idx != -1) {
            populatePropertiesFor(idx);
            m_propertyEditor->endUpdate();
            return;
        }
    }

    m_propertyEditor->clear();
    if (m_symbol.isDerived()) {
        m_propertyEditor->addSectionHeader("Inheritance");
        m_propertyEditor->addProperty("Parent Symbol",  m_symbol.parentName());
        m_propertyEditor->addProperty("Parent Library", m_symbol.parentLibrary());
    }
    m_propertyEditor->addSectionHeader("Symbol Settings");
    m_propertyEditor->addProperty("Symbol Name", m_nameEdit->text());
    m_propertyEditor->addProperty("Ref Prefix",   m_prefixEdit->text());
    m_propertyEditor->addProperty("Default Value", m_symbol.defaultValue());
    m_propertyEditor->addProperty("Default Footprint", m_symbol.defaultFootprint());
    m_propertyEditor->addProperty("Category",     m_categoryCombo->currentText(),
                                  "enum|Passives,Semiconductors,Integrated Circuits,Connectors,Power,Other");
    m_propertyEditor->endUpdate();
}

void SymbolEditor::onPropertyChanged(const QString& name, const QVariant& value) {
    if (!m_canvas || !m_canvas->scene()) return;
    QList<QGraphicsItem*> selected = m_canvas->scene()->selectedItems();

    if (selected.isEmpty()) {
        SymbolDefinition oldDef = symbolDefinition();
        SymbolDefinition newDef = oldDef;
        bool changed = false;

        if (name == "Symbol Name") {
            const QString s = value.toString();
            if (newDef.name() != s) {
                newDef.setName(s);
                changed = true;
            }
        } else if (name == "Ref Prefix") {
            const QString s = value.toString();
            if (newDef.referencePrefix() != s) {
                newDef.setReferencePrefix(s);
                changed = true;
            }
        } else if (name == "Default Value") {
            const QString s = value.toString();
            if (newDef.defaultValue() != s) {
                newDef.setDefaultValue(s);
                changed = true;
            }
        } else if (name == "Default Footprint") {
            const QString s = value.toString();
            if (newDef.defaultFootprint() != s) {
                newDef.setDefaultFootprint(s);
                changed = true;
            }
        } else if (name == "Category") {
            const QString s = value.toString();
            if (newDef.category() != s) {
                newDef.setCategory(s);
                changed = true;
            }
        }

        if (changed && m_undoStack) {
            m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Edit Symbol Property"));
        }
        return;
    }

    auto applyPrimitiveProperty = [&](SymbolPrimitive& prim, const QString& propName, const QVariant& val) -> bool {
        const QString key = propName.toLower().replace(' ', '_');

        static const QHash<QString, QString> keyMap {
            {"x",             "x"},    {"y",             "y"},
            {"x1",            "x1"},   {"y1",            "y1"},
            {"x2",            "x2"},   {"y2",            "y2"},
            {"x3",            "x3"},   {"y3",            "y3"},
            {"x4",            "x4"},   {"y4",            "y4"},
            {"center_x",      "centerX"}, {"center_y",   "centerY"},
            {"radius",        "radius"},  {"width",       "width"},
            {"height",        "height"},  {"filled",      "filled"},
            {"fill_color",    "fillColor"},{"line_width",  "lineWidth"},
            {"line_style",    "lineStyle"},{"text",        "text"},
            {"font_size",     "fontSize"}, {"name",        "name"},
            {"unit",          "unit"},     {"body_style",  "bodyStyle"},
            {"number",        "number"},   {"orientation", "orientation"},
            {"type",          "electricalType"}, {"length", "length"},
            {"shape",         "pinShape"},
            {"pin_modes",     "pinModes"},
            {"name_size",     "nameSize"},
            {"number_size",   "numSize"},
            {"stacked_pins",  "stackedNumbers"},
            {"swap_group",    "swapGroup"},
            {"jumper_group",  "jumperGroup"},
            {"alternate_names", "alternateNames"},
            {"hide_name",     "hideName"}, {"hide_number", "hideNum"},
            {"start_angle_(°×16)", "startAngle"},
            {"span_angle_(°×16)",  "spanAngle"},
        };

        const QString dataKey = keyMap.value(key, key);

        if (dataKey == "pinModes") {
            if (val.typeId() == QMetaType::QJsonArray) {
                prim.data["pinModes"] = val.toJsonArray();
            } else {
                PinModesDialog dlg(prim.data.value("pinModes").toArray(), this);
                if (dlg.exec() != QDialog::Accepted) return false;
                prim.data["pinModes"] = dlg.results();
            }
        } else if (dataKey == "unit") {
            prim.setUnit(val.toInt());
        } else if (dataKey == "bodyStyle") {
            if (val.typeId() == QMetaType::QString) {
                QString s = val.toString();
                if (s == "Standard") prim.setBodyStyle(1);
                else if (s == "De Morgan") prim.setBodyStyle(2);
                else prim.setBodyStyle(0);
            } else {
                prim.setBodyStyle(val.toInt());
            }
        } else {
            static const QSet<QString> boolKeys = {
                "filled", "visible", "hideName", "hideNum"
            };
            static const QSet<QString> intKeys = {
                "number", "swapGroup", "jumperGroup", "fontSize", "startAngle", "spanAngle"
            };
            static const QSet<QString> doubleKeys = {
                "x","y","x1","y1","x2","y2","x3","y3","x4","y4",
                "centerX","centerY","radius","width","height","lineWidth",
                "length","nameSize","numSize"
            };

            if (boolKeys.contains(dataKey)) {
                prim.data[dataKey] = QJsonValue(val.toBool());
            } else if (intKeys.contains(dataKey)) {
                prim.data[dataKey] = QJsonValue(val.toInt());
            } else if (doubleKeys.contains(dataKey)) {
                prim.data[dataKey] = QJsonValue(val.toDouble());
            } else {
                prim.data[dataKey] = QJsonValue::fromVariant(val);
            }
        }
        return true;
    };

    if (selected.size() == 1) {
        QGraphicsItem* item = selected.first();

        if (item->data(0).toString() == "label") {
            QString type = item->data(1).toString();
            SymbolDefinition oldDef = symbolDefinition();
            SymbolDefinition newDef = oldDef;

            if (type == "reference") {
                QPointF p = oldDef.referencePos();
                if (name == "Label X") p.setX(value.toDouble());
                else if (name == "Label Y") p.setY(value.toDouble());
                newDef.setReferencePos(p);
            } else {
                QPointF p = oldDef.namePos();
                if (name == "Label X") p.setX(value.toDouble());
                else if (name == "Label Y") p.setY(value.toDouble());
                newDef.setNamePos(p);
            }

            m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Move Label"));
            return;
        }

        int index = m_canvas->primitiveIndex(item);
        if (index >= 0 && index < m_symbol.primitives().size()) {
            SymbolDefinition oldDef = symbolDefinition();
            SymbolDefinition newDef = oldDef;
            if (applyPrimitiveProperty(newDef.primitives()[index], name, value)) {
                m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Edit Properties"));
            }
            return;
        }
    } else {
        SymbolDefinition oldDef = symbolDefinition();
        SymbolDefinition newDef = oldDef;
        bool anyChanged = false;
        for (QGraphicsItem* item : selected) {
            const int index = m_canvas->primitiveIndex(item);
            if (index >= 0 && index < newDef.primitives().size()) {
                if (applyPrimitiveProperty(newDef.primitives()[index], name, value)) {
                    anyChanged = true;
                }
            }
        }
        if (anyChanged && m_undoStack) {
            m_undoStack->push(new UpdateSymbolCommand(this, oldDef, newDef, "Edit Properties"));
        }
    }
}

void SymbolEditor::onRunSRC() {
    if (!m_srcList) return;
    m_srcList->clear();
    
    struct SRCIssue { QString msg; bool isError; int primitiveIndex; };
    QList<SRCIssue> issues;

    const auto& prims = m_symbol.primitives();

    // 1. Symbol-level metadata checks
    if (m_symbol.referencePrefix().isEmpty()) {
        issues << SRCIssue{"WARNING: Reference prefix is empty (e.g. 'U', 'R').", false, -1};
    }
    if (m_symbol.name().isEmpty()) {
        issues << SRCIssue{"ERROR: Symbol name is empty.", true, -1};
    }

    // 2. Check if empty
    if (prims.isEmpty() && !m_symbol.isDerived()) {
        issues << SRCIssue{"CRITICAL: Symbol contains no primitives.", true, -1};
    }

    // 3. Scan Pins & Units
    QMap<int, int> pinNumbers; // Number -> Count
    QList<QPair<QPointF, int>> pinPositions; // pos, index
    QMap<int, QString> unitPinTypes; // pinNumber -> electricalType (for multi-unit consistency)
    
    for (int i = 0; i < prims.size(); ++i) {
        const auto& prim = prims[i];
        if (prim.type == SymbolPrimitive::Pin) {
            int num = prim.data.value("number").toInt();
            QString name = prim.data.value("name").toString();
            QString type = prim.data.value("electricalType").toString("Passive");
            QPointF pos(prim.data.value("x").toDouble(), prim.data.value("y").toDouble());

            // Duplicate Pin Number (within same unit or shared)
            // Usually pin numbers must be unique across the WHOLE symbol unless they are power
            if (pinNumbers.contains(num) && type != "Power") {
                issues << SRCIssue{QString("ERROR: Duplicate Pin Number '%1' detected.").arg(num), true, i};
            }
            pinNumbers[num]++;

            // Missing Name
            if (name.trimmed().isEmpty()) {
                issues << SRCIssue{QString("WARNING: Pin %1 has no name.").arg(num), false, i};
            }

            // Overlapping Pins
            for (const auto& pair : pinPositions) {
                if (QLineF(pos, pair.first).length() < 0.1) {
                    issues << SRCIssue{QString("ERROR: Pin %1 overlaps another pin at (%2, %3)").arg(QString::number(num), QString::number(pos.x()), QString::number(pos.y())), true, i};
                }
            }
            pinPositions.append({pos, i});

            // Multi-unit consistency: Same pin number across units should have same type
            if (unitPinTypes.contains(num) && unitPinTypes[num] != type) {
                issues << SRCIssue{QString("ERROR: Pin %1 has inconsistent electrical types across units (%2 vs %3)").arg(QString::number(num), type, unitPinTypes[num]), true, i};
            }
            unitPinTypes[num] = type;
        }
    }

    // Add to list
    for (const auto& issue : issues) {
        auto* item = new QListWidgetItem((issue.isError ? "❌ " : "⚠️ ") + issue.msg);
        item->setForeground(QBrush(QColor(issue.isError ? "#f87171" : "#fbbf24"))); 
        item->setData(Qt::UserRole, issue.primitiveIndex);
        m_srcList->addItem(item);
    }

    if (issues.isEmpty()) {
        auto* item = new QListWidgetItem("✅ Symbol passed all checks. No issues found.");
        item->setForeground(QBrush(QColor("#34d399"))); // Green
        m_srcList->addItem(item);
    }

    // Switch to the SRC tab
    if (auto* dock = findChild<QDockWidget*>("SRCDock")) {
        dock->raise();
    }
}



// ─────────────────────────────────────────────────────────────────────────────
//  SymbolEditor – Key events
// ─────────────────────────────────────────────────────────────────────────────

void SymbolEditor::keyPressEvent(QKeyEvent* event) {
    if (!m_canvas) {
        QMainWindow::keyPressEvent(event);
        return;
    }
    const int toolInt = m_canvas->currentTool();
    Tool tool = static_cast<Tool>(toolInt);

    if (event->key() == Qt::Key_Escape) {
        // Finalize pen path if active
        if (tool == Pen && m_canvas->m_penPoints.size() >= 2) {
            m_canvas->finalizePenPath();
        }
        // Switch to select tool via action trigger so shortcuts and HUD status are restored
        m_canvas->m_polyPoints.clear();
        m_canvas->clearPenState();
        m_canvas->m_penFinalizing = false;  // Reset guard flag after all cleanup
        if (m_selectAction) {
            m_selectAction->trigger();
        } else {
            m_canvas->setCurrentTool(0);
            m_canvas->setDragMode(QGraphicsView::RubberBandDrag);
            if (m_toolStatusLabel) m_toolStatusLabel->setText("Tool: Select");
        }
        event->accept();
        return;
    } else if (event->key() == Qt::Key_Backspace && tool != Pen) {
        onDelete();
        event->accept();
        return;
    } else if (event->key() == Qt::Key_Return && tool == Pen) {
        // Enter key: finalize pen path
        m_canvas->finalizePenPath();
        event->accept();
        return;
    } else if (event->key() == Qt::Key_Backspace && tool == Pen && !m_canvas->m_penPoints.isEmpty()) {
        // Backspace: remove last point
        m_canvas->m_penPoints.removeLast();
        m_canvas->updatePenPreview();
        event->accept();
        return;
    } else if (event->key() == Qt::Key_R && tool == Pin) {
        // R or Ctrl+R: rotate orientation Right->Down->Left->Up
        if (m_canvas->m_previewOrientation == "Right") m_canvas->m_previewOrientation = "Down";
        else if (m_canvas->m_previewOrientation == "Down") m_canvas->m_previewOrientation = "Left";
        else if (m_canvas->m_previewOrientation == "Left") m_canvas->m_previewOrientation = "Up";
        else m_canvas->m_previewOrientation = "Right";
        m_canvas->updatePinPreview(m_canvas->snapToGrid(m_canvas->mapToScene(m_canvas->mapFromGlobal(QCursor::pos()))));
        statusBar()->showMessage("Pin orientation: " + m_canvas->m_previewOrientation, 1200);
        event->accept();
        return;
    } else if (event->key() == Qt::Key_H && tool == Pin
               && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        // H: flip horizontal (toggle Right <-> Left)
        if (m_canvas->m_previewOrientation == "Right") m_canvas->m_previewOrientation = "Left";
        else if (m_canvas->m_previewOrientation == "Left") m_canvas->m_previewOrientation = "Right";
        m_canvas->updatePinPreview(m_canvas->snapToGrid(m_canvas->mapToScene(m_canvas->mapFromGlobal(QCursor::pos()))));
        statusBar()->showMessage("Pin orientation: " + m_canvas->m_previewOrientation, 1200);
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void SymbolEditor::setProjectKey(const QString& key) {
    m_projectKey = key.trimmed();

    if (m_wizardPanel) {
        m_wizardPanel->setProjectKey(m_projectKey);
    }

    const QString stateKey = symbolEditorStateKey(m_projectKey);
    QByteArray geom = ConfigManager::instance().windowGeometry(stateKey);
    QByteArray state = ConfigManager::instance().windowState(stateKey);
    if (geom.isEmpty()) {
        // Fall back to global editor state
        geom = ConfigManager::instance().windowGeometry("SymbolEditor");
        state = ConfigManager::instance().windowState("SymbolEditor");
    }
    if (!geom.isEmpty()) {
        restoreGeometry(geom);
    } else {
        resize(1100, 720);
        if (QScreen* screen = QGuiApplication::primaryScreen()) {
            const QRect area = screen->availableGeometry();
            move(area.center() - QPoint(width() / 2, height() / 2));
        }
    }
    if (!state.isEmpty()) restoreState(state);
}

void SymbolEditor::closeEvent(QCloseEvent* event) {
    auto* theme = ThemeManager::theme();
    const bool isDark = theme && theme->type() != PCBTheme::Light;
    const QString btnBg = isDark ? "#27272a" : "#ffffff";
    const QString btnHover = isDark ? "#3f3f46" : "#f8fafc";
    const QString btnPressed = isDark ? "#52525b" : "#e2e8f0";
    const QString border = isDark ? "#52525b" : "#cbd5e1";
    const QString fg = isDark ? "#e4e4e7" : "#1e293b";
    auto isMetadataDirty = [&]() -> bool {
        return (m_nameEdit && m_symbol.name() != m_nameEdit->text()) ||
               (m_descriptionEdit && m_symbol.description() != m_descriptionEdit->text()) ||
               (m_categoryCombo && m_symbol.category() != m_categoryCombo->currentText()) ||
               (m_prefixEdit && m_symbol.referencePrefix() != m_prefixEdit->text()) ||
               (m_footprintEdit && m_symbol.defaultFootprint() != m_footprintEdit->text()) ||
               (m_modelSourceCombo && m_symbol.modelSource() != m_modelSourceCombo->currentData().toString()) ||
               (m_modelPathEdit && m_symbol.modelPath() != m_modelPathEdit->text()) ||
               (m_modelNameEdit && m_symbol.modelName() != m_modelNameEdit->text()) ||
               (m_spiceSubcircuitEdit && m_symbol.spiceSubcircuitCode() != m_spiceSubcircuitEdit->toPlainText().trimmed());
    };
    auto isDocumentDirty = [&]() -> bool {
        return (m_undoStack && !m_undoStack->isClean()) || isMetadataDirty();
    };
    const bool hasUnsavedChanges = isDocumentDirty();
    if (hasUnsavedChanges) {
        QMessageBox msg(this);
        msg.setWindowTitle("Unsaved Changes");
        msg.setText("You have unsaved changes. Would you like to save them before closing?");
        QPushButton* saveAsBtn = msg.addButton("Save As...", QMessageBox::AcceptRole);
        QPushButton* saveLibBtn = msg.addButton("Save to Library", QMessageBox::AcceptRole);
        QPushButton* discardBtn = msg.addButton("Discard", QMessageBox::DestructiveRole);
        msg.addButton("Cancel", QMessageBox::RejectRole);
        msg.setDefaultButton(saveAsBtn);
        msg.setStyleSheet(QString(
            "QPushButton { background-color: %1; border: 1px solid %2; padding: 6px 16px; color: %3; border-radius: 4px; }"
            "QPushButton:hover { background-color: %4; border-color: %2; }"
            "QPushButton:pressed { background-color: %5; }"
        ).arg(btnBg, border, fg, btnHover, btnPressed));

        msg.exec();
        QAbstractButton* clicked = msg.clickedButton();
        if (clicked == saveAsBtn) {
            onExportVioSym();
            if (!isDocumentDirty()) event->accept();
            else event->ignore();
        } else if (clicked == saveLibBtn) {
            onSaveToLibrary();
            if (!isDocumentDirty()) event->accept();
            else event->ignore();
        } else if (clicked == discardBtn) {
            event->accept();
        } else {
            event->ignore();
        }
    } else {
        event->accept();
    }
    if (event->isAccepted()) {
        ConfigManager::instance().saveWindowState(symbolEditorStateKey(m_projectKey), saveGeometry(), saveState());
    }
}

void SymbolEditor::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (QScreen* screen = window()->screen()) {
        const QRect area = screen->availableGeometry();
        QRect g = frameGeometry();
        if (g.height() > area.height() || g.width() > area.width()) {
            const int w = qMin(g.width(), area.width());
            const int h = qMin(g.height(), area.height());
            resize(w, h);
            g = frameGeometry();
        }
        if (!area.contains(g.center())) {
            move(area.center() - QPoint(width() / 2, height() / 2));
        }
    }
}

void SymbolEditor::onCanvasContextMenu(const QPoint& pos) {
    QGraphicsItem* item = m_canvas->itemAt(pos);
    QMenu menu(this);
    menu.setStyleSheet(ThemeManager::theme() ? ThemeManager::theme()->widgetStylesheet() : "");

    if (item) {
        if (!item->isSelected()) {
            m_canvas->scene()->clearSelection();
            item->setSelected(true);
        }
        menu.addAction(getThemeIcon(":/icons/tool_duplicate.svg"), "Duplicate", this, &SymbolEditor::onDuplicate);
        menu.addAction(getThemeIcon(":/icons/tool_copy.svg"), "Copy", this, &SymbolEditor::onCopy);
        menu.addSeparator();
        menu.addAction(getThemeIcon(":/icons/tool_rotate.svg"), "Rotate 90° CW", this, &SymbolEditor::onRotateCW);
        menu.addAction(getThemeIcon(":/icons/tool_rotate_ccw.svg"), "Rotate 90° CCW", this, &SymbolEditor::onRotateCCW);
        QMenu* flipMenu = menu.addMenu("Flip");
        flipMenu->addAction(getThemeIcon(":/icons/flip_h.svg"), "Flip Horizontal", this, &SymbolEditor::onFlipH);
        flipMenu->addAction(getThemeIcon(":/icons/flip_v.svg"), "Flip Vertical", this, &SymbolEditor::onFlipV);
        
        menu.addSeparator();
        menu.addAction("Match Spacing...", this, &SymbolEditor::onMatchSpacing);
        menu.addAction("Snap to Grid", this, &SymbolEditor::onSnapToGrid);
        menu.addAction("Copy to Alternate Style", this, &SymbolEditor::onCopyToAlternateStyle);

        menu.addSeparator();
        menu.addAction(getThemeIcon(":/icons/tool_delete.svg"), "Delete", this, &SymbolEditor::onDelete);
    } else {
        // Empty space context menu
        menu.addAction(getThemeIcon(":/icons/tool_new.svg"), "New Symbol", this, &SymbolEditor::onNewSymbol);
        menu.addAction(getThemeIcon(":/icons/tool_save.svg"), "Save to Library", this, &SymbolEditor::onSaveToLibrary);
        menu.addAction(getThemeIcon(":/icons/tool_save_as.svg"), "Save As...", this, &SymbolEditor::onExportVioSym);
        menu.addAction(getThemeIcon(":/icons/nav_schematic.svg"), "Place in Schematic", this, &SymbolEditor::onPlaceInSchematic);
        
        menu.addSeparator();
        menu.addAction(getThemeIcon(":/icons/tool_paste.svg"), "Paste", this, &SymbolEditor::onPaste);
        menu.addAction("Select All", QKeySequence::SelectAll, [this]() {
            if (!m_canvas || !m_canvas->scene()) return;
            for (auto* it : m_canvas->scene()->items()) {
                if (it && it->data(1).isValid() && (it->flags() & QGraphicsItem::ItemIsSelectable)) {
                    it->setSelected(true);
                }
            }
        });
        
        menu.addSeparator();
        menu.addAction(getThemeIcon(":/icons/view_fit.svg"), "Zoom Fit", this, &SymbolEditor::onZoomFit);
        menu.addAction(getThemeIcon(":/icons/view_zoom_in.svg"), "Zoom Selection", this, &SymbolEditor::onZoomSelection);
        
        menu.addSeparator();
        QMenu* addMenu = menu.addMenu("Add Primitive");
        addMenu->addAction(getThemeIcon(":/icons/tool_pin.svg"), "Pin", [this, pos]() {
            if (auto* a = m_toolActions.value("Pin")) {
                a->trigger();
                if (m_canvas) m_canvas->updatePinPreview(m_canvas->mapToScene(pos));
            }
        });
        addMenu->addAction(getThemeIcon(":/icons/tool_line.svg"), "Line", [this]() { if (auto* a = m_toolActions.value("Line")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_rect.svg"), "Rectangle", [this]() { if (auto* a = m_toolActions.value("Rect")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_circle.svg"), "Circle", [this]() { if (auto* a = m_toolActions.value("Circle")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_arc.svg"), "Arc", [this]() { if (auto* a = m_toolActions.value("Arc")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_polygon.svg"), "Polygon", [this]() { if (auto* a = m_toolActions.value("Polygon")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_bezier.svg"), "Bezier Curve", [this]() { if (auto* a = m_toolActions.value("Bezier")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_pen.svg"), "Pen Tool", [this]() { if (auto* a = m_toolActions.value("Pen")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_text.svg"), "Text", [this, pos]() {
            if (auto* a = m_toolActions.value("Text")) {
                a->trigger();
                if (m_canvas) {
                    QPointF scenePos = m_canvas->snapToGrid(m_canvas->mapToScene(pos));
                    Q_EMIT m_canvas->pointClicked(scenePos);
                }
            }
        });
        addMenu->addSeparator();
        addMenu->addAction(getThemeIcon(":/icons/tool_anchor.svg"), "Set Anchor Point", [this]() { if (auto* a = m_toolActions.value("Anchor")) a->trigger(); });
        addMenu->addAction(getThemeIcon(":/icons/tool_image.svg"), "Import Image", this, &SymbolEditor::onImportImage);

        menu.addSeparator();
        QAction* snapAct = menu.addAction(getThemeIcon(":/icons/snap_grid.svg"), "Magnet Pull (Snapping)");
        snapAct->setCheckable(true);
        snapAct->setChecked(m_canvas ? m_canvas->snapToGridEnabled() : true);
        connect(snapAct, &QAction::toggled, this, [this](bool on) {
            if (m_canvas) m_canvas->setSnapToGrid(on);
            if (m_tbSnapBtn) {
                const QSignalBlocker blocker(m_tbSnapBtn);
                m_tbSnapBtn->setChecked(on);
            }
        });
    }

    menu.exec(m_canvas->viewport()->mapToGlobal(pos));
}


void SymbolEditor::updateCodePreview() {
    if (!m_codePreview) return;
    QJsonDocument doc(symbolDefinition().toJson());
    m_codePreview->setPlainText(doc.toJson(QJsonDocument::Indented));
}

void SymbolEditor::tryAutoDetectModelName() {
    if (!m_modelNameEdit || !m_modelPathEdit || !m_modelSourceCombo) return;
    if (!m_modelNameEdit->text().trimmed().isEmpty()) return;
    const QString rawPath = m_modelPathEdit->text().trimmed();
    if (rawPath.isEmpty()) return;
    const QString source = m_modelSourceCombo->currentData().toString();
    const QString resolved = resolveModelPathForEditor(rawPath, source, m_projectKey);
    if (resolved.isEmpty()) return;
    const QString prefix = m_prefixEdit ? m_prefixEdit->text() : QString();
    const QString detected = detectModelNameFromFile(resolved, prefix);
    if (!detected.isEmpty()) {
        m_modelNameEdit->setText(detected);
    }
}

void SymbolEditor::onSpiceSubcircuitCodeChanged() {
    if (!m_spiceSubcircuitEdit || !m_modelNameEdit || !m_modelSourceCombo) return;
    // Only auto-extract when source is "embedded"
    if (m_modelSourceCombo->currentData().toString() != "embedded") return;

    const QString code = m_spiceSubcircuitEdit->toPlainText();
    static const QRegularExpression re(R"(\.subckt\s+(\S+))",
        QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatch match = re.match(code);
    if (match.hasMatch()) {
        m_modelNameEdit->setText(match.captured(1).trimmed());
    } else {
        m_modelNameEdit->clear();
    }
}

// Select mode bezier editing - show edit points when bezier is selected
void SymbolEditor::onMoveExactly() {}
void SymbolEditor::onAddPrimitiveExact() {}
bool SymbolEditor::importKicadSymbol(const QString&, const QString&) { return false; }
bool SymbolEditor::importLtspiceSymbol(const QString& path) {
    if (path.isEmpty()) return false;
    auto result = LtspiceSymbolImporter::importSymbolDetailed(path);
    if (!result.success || !result.symbol.isValid()) {
        const QString msg = result.errorMessage.isEmpty()
                                ? "Failed to import SPICE Symbol."
                                : result.errorMessage;
        QMessageBox::critical(this, "Import Error", msg);
        return false;
    }
    setSymbolDefinition(result.symbol);
    tryAutoDetectModelName();
    return true;
}
bool SymbolEditor::loadLibrary(const QString&) { return false; }
