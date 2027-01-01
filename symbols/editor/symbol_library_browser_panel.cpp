/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_library_browser_panel.h"
#include "../symbol_editor.h"
#include "theme_manager.h"
#include "../symbol_library.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QMenu>
#include <QMessageBox>
#include <QGraphicsSimpleTextItem>
#include <QUndoStack>
#include <QDir>
#include <QPainter>
#include <QIcon>
#include <QPixmap>

SymbolLibraryBrowserPanel::SymbolLibraryBrowserPanel(SymbolEditor* editor, QWidget* parent)
    : QWidget(parent)
    , m_editor(editor)
{
    setupUI();
}

void SymbolLibraryBrowserPanel::setupUI() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    // Search + Expand/Collapse row
    auto* searchRow = new QHBoxLayout();
    searchRow->setContentsMargins(0, 0, 0, 0);
    searchRow->setSpacing(6);

    m_libSearchEdit = new QLineEdit(this);
    m_libSearchEdit->setPlaceholderText("Search symbols...");
    m_libSearchEdit->setClearButtonEnabled(true);
    m_libSearchEdit->setMinimumHeight(28);
    connect(m_libSearchEdit, &QLineEdit::textChanged,
            this, &SymbolLibraryBrowserPanel::onLibSearchChanged);

    m_expandToggleBtn = new QPushButton("Collapse", this);
    m_expandToggleBtn->setObjectName("libToggleBtn");
    m_expandToggleBtn->setCursor(Qt::PointingHandCursor);
    m_expandToggleBtn->setMinimumHeight(28);
    connect(m_expandToggleBtn, &QPushButton::clicked, this, [this]() {
        if (!m_libraryTree) return;
        m_allExpanded = !m_allExpanded;
        if (m_allExpanded) m_libraryTree->expandAll();
        else m_libraryTree->collapseAll();
        m_expandToggleBtn->setText(m_allExpanded ? "Collapse" : "Expand");
    });

    searchRow->addWidget(m_libSearchEdit, 1);
    searchRow->addWidget(m_expandToggleBtn);
    layout->addLayout(searchRow);

    // Status / count strip
    auto* infoRow = new QHBoxLayout();
    infoRow->setContentsMargins(2, 0, 2, 0);
    auto* libHint = new QLabel("LIBRARIES", this);
    libHint->setObjectName("libSectionHeader");
    m_countBadge = new QLabel("0 symbols", this);
    m_countBadge->setObjectName("libCountBadge");
    infoRow->addWidget(libHint);
    infoRow->addStretch();
    infoRow->addWidget(m_countBadge);
    layout->addLayout(infoRow);

    m_libraryTree = new QTreeWidget(this);
    m_libraryTree->setHeaderHidden(true);
    m_libraryTree->setMinimumHeight(180);
    m_libraryTree->setAnimated(true);
    m_libraryTree->setIndentation(16);
    m_libraryTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_libraryTree, &QTreeWidget::customContextMenuRequested, this, &SymbolLibraryBrowserPanel::onLibraryContextMenu);
    connect(m_libraryTree, &QTreeWidget::itemDoubleClicked,
            this, &SymbolLibraryBrowserPanel::onCloneSymbol);
    connect(m_libraryTree, &QTreeWidget::itemClicked,
            this, &SymbolLibraryBrowserPanel::onLibraryItemClicked);
    layout->addWidget(m_libraryTree, 1);

    // Framed Preview Card
    m_previewHeader = new QLabel("SYMBOL PREVIEW  (double-click to load)", this);
    m_previewHeader->setObjectName("libSectionHeader");
    layout->addWidget(m_previewHeader);

    m_libPreviewScene = new QGraphicsScene(this);
    m_libPreviewView = new QGraphicsView(m_libPreviewScene, this);
    m_libPreviewView->setFixedHeight(170);
    m_libPreviewView->setRenderHint(QPainter::Antialiasing);
    m_libPreviewView->setFrameShape(QFrame::NoFrame);
    layout->addWidget(m_libPreviewView);

    connect(&SymbolLibraryManager::instance(), &SymbolLibraryManager::librariesChanged,
            this, &SymbolLibraryBrowserPanel::populateLibraryTree);
    if (SymbolLibraryManager::instance().libraries().isEmpty()) {
        SymbolLibraryManager::instance().loadUserLibraries(QDir::homePath() + "/ViospiceLib/sym", true);
    }

    populateLibraryTree();
    applyTheme();
}

void SymbolLibraryBrowserPanel::populateLibraryTree() {
    if (!m_libraryTree) return;
    m_libraryTree->clear();
    
    QList<SymbolLibrary*> allLibs = SymbolLibraryManager::instance().libraries();
    
    // Pass 1: User / Project Libraries (Non-Built-in)
    for (SymbolLibrary* lib : allLibs) {
        if (lib->isBuiltIn()) continue;
        
        auto* libItem = new QTreeWidgetItem(m_libraryTree, {lib->name()});
        libItem->setIcon(0, getThemeIcon(":/icons/folder_closed.svg"));
        const bool isLightTheme = ThemeManager::theme() && ThemeManager::theme()->type() == PCBTheme::Light;
        libItem->setForeground(0, QBrush(QColor(isLightTheme ? "#b45309" : "#fbbf24"))); // Amber for user libs

        for (const QString& cat : lib->categories()) {
            QList<SymbolDefinition*> syms = lib->symbolsInCategory(cat);
            if (syms.isEmpty()) continue;

            auto* catItem = new QTreeWidgetItem(libItem, {cat});
            catItem->setIcon(0, getThemeIcon(":/icons/folder_open.svg"));

            for (SymbolDefinition* sym : syms) {
                auto* symItem = new QTreeWidgetItem(catItem, {sym->name()});
                symItem->setIcon(0, getThemeIcon(":/icons/component_file.svg"));
                symItem->setData(0, Qt::UserRole, lib->name());
            }
        }
    }

    // Pass 2: Built-in Libraries
    for (SymbolLibrary* lib : allLibs) {
        if (!lib->isBuiltIn()) continue;

        auto* libItem = new QTreeWidgetItem(m_libraryTree, {lib->name() + " [Built-in]"});
        libItem->setIcon(0, getThemeIcon(":/icons/folder_closed.svg"));
        const bool isLightTheme = ThemeManager::theme() && ThemeManager::theme()->type() == PCBTheme::Light;
        libItem->setForeground(0, QBrush(QColor(isLightTheme ? "#64748b" : "#94a3b8"))); // Grey for built-ins

        for (const QString& cat : lib->categories()) {
            QList<SymbolDefinition*> syms = lib->symbolsInCategory(cat);
            if (syms.isEmpty()) continue;

            auto* catItem = new QTreeWidgetItem(libItem, {cat});
            catItem->setIcon(0, getThemeIcon(":/icons/folder_open.svg"));

            for (SymbolDefinition* sym : syms) {
                auto* symItem = new QTreeWidgetItem(catItem, {sym->name()});
                symItem->setIcon(0, getThemeIcon(":/icons/component_file.svg"));
                symItem->setData(0, Qt::UserRole, lib->name());
            }
        }
    }
    
    int totalSymbols = 0;
    for (int i = 0; i < m_libraryTree->topLevelItemCount(); ++i) {
        auto* libIt = m_libraryTree->topLevelItem(i);
        for (int j = 0; j < libIt->childCount(); ++j)
            totalSymbols += libIt->child(j)->childCount();
    }
    if (m_countBadge) {
        m_countBadge->setText(QString("%1 symbol%2").arg(totalSymbols).arg(totalSymbols == 1 ? "" : "s"));
    }
    if (m_allExpanded) m_libraryTree->expandAll();
    if (m_libSearchEdit && !m_libSearchEdit->text().trimmed().isEmpty()) {
        onLibSearchChanged(m_libSearchEdit->text());
    }
}

void SymbolLibraryBrowserPanel::onLibSearchChanged(const QString& text) {
    const QString query = text.trimmed().toLower();

    for (int i = 0; i < m_libraryTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* libItem = m_libraryTree->topLevelItem(i);
        bool libVisible = false;

        for (int j = 0; j < libItem->childCount(); ++j) {
            QTreeWidgetItem* catItem = libItem->child(j);
            bool catVisible = false;

            for (int k = 0; k < catItem->childCount(); ++k) {
                QTreeWidgetItem* symItem = catItem->child(k);
                bool matches = query.isEmpty()
                            || symItem->text(0).toLower().contains(query);
                symItem->setHidden(!matches);
                if (matches) catVisible = true;
            }

            catItem->setHidden(!catVisible && !query.isEmpty());
            if (catVisible) catItem->setExpanded(true);
            if (catVisible) libVisible = true;
        }

        libItem->setHidden(!libVisible && !query.isEmpty());
        if (libVisible) libItem->setExpanded(true);
    }
}

void SymbolLibraryBrowserPanel::onCloneSymbol(QTreeWidgetItem* item, int column) {
    Q_UNUSED(column)
    if (!item || item->childCount() > 0) return; // leaf nodes only

    const QString symName = item->text(0);
    const QString libName = item->data(0, Qt::UserRole).toString();

    SymbolLibrary* lib = SymbolLibraryManager::instance().findLibrary(libName);
    if (!lib) return;

    SymbolDefinition* source = lib->findSymbol(symName);
    if (!source) return;

    if (m_editor && m_editor->m_undoStack && !m_editor->m_undoStack->isClean()) {
        if (QMessageBox::question(this, "Load Symbol",
                "Current symbol has unsaved changes. Discard and load selected symbol?")
                != QMessageBox::Yes)
            return;
    }

    m_editor->setSymbolDefinition(*source);
}

void SymbolLibraryBrowserPanel::onLibraryItemClicked(QTreeWidgetItem* item, int column) {
    Q_UNUSED(column);
    if (!item) return;

    QString libName = item->data(0, Qt::UserRole).toString();
    if (libName.isEmpty()) {
        m_libPreviewScene->clear();
        return;
    }

    QString symbolName = item->text(0);
    SymbolLibrary* lib = SymbolLibraryManager::instance().findLibrary(libName);
    if (!lib) return;

    SymbolDefinition* def = lib->findSymbol(symbolName);
    if (!def) return;

    m_libPreviewScene->clear();
    const QList<SymbolPrimitive> prims = def->effectivePrimitives();
    for (int i = 0; i < prims.size(); ++i) {
        if (m_editor->m_canvas) {
            QGraphicsItem* visual = m_editor->m_canvas->buildVisual(prims[i], -1);
            if (visual) {
                visual->setFlag(QGraphicsItem::ItemIsSelectable, false);
                visual->setFlag(QGraphicsItem::ItemIsMovable, false);
                m_libPreviewScene->addItem(visual);
            }
        }
    }

    QRectF bounds = def->boundingRect();
    auto* refLabel = new QGraphicsSimpleTextItem(def->referencePrefix() + "?");
    refLabel->setBrush(QColor("#4db6ac"));
    refLabel->setFont(QFont("SansSerif", 8, QFont::Bold));
    refLabel->setPos(bounds.left(), bounds.top() - 20);
    m_libPreviewScene->addItem(refLabel);

    auto* nameLabel = new QGraphicsSimpleTextItem(def->name());
    nameLabel->setBrush(QColor("#64b5f6"));
    nameLabel->setFont(QFont("SansSerif", 8, QFont::Bold));
    nameLabel->setPos(bounds.left(), bounds.bottom() + 5);
    m_libPreviewScene->addItem(nameLabel);

    m_libPreviewView->fitInView(m_libPreviewScene->itemsBoundingRect().adjusted(-15,-15,15,15), Qt::KeepAspectRatio);
}

void SymbolLibraryBrowserPanel::onLibraryContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_libraryTree->itemAt(pos);
    if (!item) return;

    QString libName = item->data(0, Qt::UserRole).toString();
    if (libName.isEmpty()) return;

    QString symbolName = item->text(0);
    SymbolLibrary* lib = SymbolLibraryManager::instance().findLibrary(libName);
    if (!lib) return;

    QMenu menu(this);
    menu.setStyleSheet(ThemeManager::theme() ? ThemeManager::theme()->widgetStylesheet() : "");

    QAction* editAct = menu.addAction(getThemeIcon(":/icons/tool_line.svg"), "Edit Symbol");
    QAction* dupAct  = menu.addAction(getThemeIcon(":/icons/tool_duplicate.svg"), "Duplicate / Copy");
    QAction* deriveAct = menu.addAction(getThemeIcon(":/icons/tool_bezier.svg"), "Create Derived Symbol");
    menu.addSeparator();
    QAction* placeAct = menu.addAction(getThemeIcon(":/icons/nav_schematic.svg"), "Place in Schematic");
    menu.addSeparator();
    QAction* delAct = menu.addAction(getThemeIcon(":/icons/tool_delete.svg"), "Delete from Library");

    if (lib->isBuiltIn()) {
        editAct->setText("View Symbol (Read-Only)");
        delAct->setEnabled(false);
    }

    QAction* selected = menu.exec(m_libraryTree->mapToGlobal(pos));
    if (!selected) return;

    SymbolDefinition* def = lib->findSymbol(symbolName);
    if (!def) return;

    auto confirmDiscard = [this]() -> bool {
        if (m_editor && m_editor->m_undoStack && !m_editor->m_undoStack->isClean()) {
            return QMessageBox::question(this, "Load Symbol",
                "Current symbol has unsaved changes. Discard and load selected symbol?") == QMessageBox::Yes;
        }
        return true;
    };

    if (selected == editAct) {
        if (!confirmDiscard()) return;
        m_editor->setSymbolDefinition(*def);
    } else if (selected == deriveAct) {
        if (!confirmDiscard()) return;
        SymbolDefinition derived;
        derived.setName(def->name() + "_Derived");
        derived.setParentName(def->name());
        derived.setParentLibrary(libName);
        derived.setCategory(def->category());
        derived.setReferencePrefix(def->referencePrefix());
        m_editor->setSymbolDefinition(derived);
        if (m_editor->statusBar()) {
            m_editor->statusBar()->showMessage("Created derived symbol inheriting from " + def->name(), 3000);
        }
    } else if (selected == dupAct) {
        if (!confirmDiscard()) return;
        SymbolDefinition copy = def->clone();
        copy.setName(copy.name() + "_Copy");
        m_editor->setSymbolDefinition(copy);
        if (m_editor->statusBar()) {
            m_editor->statusBar()->showMessage("Symbol copied. Edit and save to library.", 3000);
        }
    } else if (selected == placeAct) {
        Q_EMIT m_editor->placeInSchematicRequested(*def);
    } else if (selected == delAct) {
        if (QMessageBox::question(this, "Delete Symbol", 
            QString("Are you sure you want to delete '%1' from library '%2'?").arg(symbolName, libName)) == QMessageBox::Yes) {
            lib->removeSymbol(symbolName);
            if (!lib->save()) {
                QMessageBox::warning(this, "Delete Symbol",
                    QString("Symbol '%1' was removed in memory, but saving library '%2' failed.").arg(symbolName, libName));
            }
            populateLibraryTree();
        }
    }
}

void SymbolLibraryBrowserPanel::onRefreshLibraries() {
    SymbolLibraryManager::instance().reloadUserLibraries();
    populateLibraryTree();
    if (m_editor && m_editor->statusBar()) {
        m_editor->statusBar()->showMessage("Libraries refreshed.", 3000);
    }
}

QIcon SymbolLibraryBrowserPanel::getThemeIcon(const QString& path, bool tinted) {
    QIcon icon(path);
    if (!tinted || !ThemeManager::theme()) {
        return icon;
    }

    QPixmap pixmap = icon.pixmap(QSize(64, 64));
    if (pixmap.isNull()) return icon;

    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), ThemeManager::theme()->textColor());
    painter.end();
    return QIcon(pixmap);
}

void SymbolLibraryBrowserPanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;

    const bool isLight = (theme->type() == PCBTheme::Light);
    const bool isEng = (theme->type() == PCBTheme::Engineering);
    const QString border = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString fg = theme->textColor().name();
    const QString muted = theme->textSecondary().name();
    const QString accent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString inputBg = isLight ? "#ffffff" : (isEng ? "#0b1220" : "#111318");
    const QString previewBg = isLight ? "#f8fafc" : (isEng ? "#060b16" : "#111318");
    const QString hoverBg = isLight ? "#f1f5f9" : (isEng ? "#13223b" : "#232732");
    const QString selBg = isLight ? "#dbeafe" : (isEng ? "#0e7490" : "#2563eb");
    const QString selFg = isLight ? "#0f172a" : "#ffffff";
    const QString badgeBg = isLight ? "#e2e8f0" : (isEng ? "#172554" : "#252a36");

    setStyleSheet(QString(
        "QLabel#libSectionHeader { background: transparent; color: %1; font-size: 10px; font-weight: 700; letter-spacing: 0.6px; }"
        "QLabel#libCountBadge { background-color: %2; color: %3; border: 1px solid %4; border-radius: 9px; padding: 1px 8px; font-size: 10px; font-weight: 600; }"
        "QPushButton#libToggleBtn { background-color: %2; color: %5; border: 1px solid %4; border-radius: 5px; padding: 3px 8px; font-size: 10px; font-weight: 600; }"
        "QPushButton#libToggleBtn:hover { border-color: %3; }"
    ).arg(muted, badgeBg, accent, border, fg));

    if (m_libraryTree) {
        m_libraryTree->setStyleSheet(QString(
            "QTreeWidget { background-color: %1; border: 1px solid %2; border-radius: 6px; color: %3; padding: 4px; font-size: 11px; }"
            "QTreeWidget::item { padding: 4px 6px; border-radius: 4px; }"
            "QTreeWidget::item:hover:!selected { background-color: %4; }"
            "QTreeWidget::item:selected { background-color: %5; color: %6; font-weight: 600; }"
        ).arg(inputBg, border, fg, hoverBg, selBg, selFg));

        const QIcon folderClosedIcon = getThemeIcon(":/icons/folder_closed.svg");
        const QIcon folderOpenIcon = getThemeIcon(":/icons/folder_open.svg");
        const QIcon compIcon = getThemeIcon(":/icons/component_file.svg");
        const QColor userLibColor = isLight ? QColor("#b45309") : QColor("#fbbf24");
        const QColor builtInColor = isLight ? QColor("#64748b") : QColor("#94a3b8");

        for (int i = 0; i < m_libraryTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* libItem = m_libraryTree->topLevelItem(i);
            libItem->setIcon(0, folderClosedIcon);
            const bool isBuiltIn = libItem->text(0).endsWith("[Built-in]");
            libItem->setForeground(0, QBrush(isBuiltIn ? builtInColor : userLibColor));
            for (int j = 0; j < libItem->childCount(); ++j) {
                QTreeWidgetItem* catItem = libItem->child(j);
                catItem->setIcon(0, folderOpenIcon);
                for (int k = 0; k < catItem->childCount(); ++k) {
                    catItem->child(k)->setIcon(0, compIcon);
                }
            }
        }
    }

    if (m_libSearchEdit) {
        m_libSearchEdit->setStyleSheet(QString(
            "QLineEdit { background-color: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 4px 8px; }"
            "QLineEdit:focus { border-color: %4; }"
        ).arg(inputBg, fg, border, accent));
    }

    if (m_libPreviewView) {
        m_libPreviewView->setBackgroundBrush(QBrush(QColor(previewBg)));
        m_libPreviewView->setStyleSheet(QString(
            "background-color: %1; border: 1px solid %2; border-radius: 6px;"
        ).arg(previewBg, border));
    }
}
