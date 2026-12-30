/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_components_widget.h"
#include "footprint_preview_view.h"
#include "../dialogs/footprint_browser_dialog.h"
#include "theme_manager.h"
#include "../../footprints/footprint_library.h"
#include "../../footprints/footprint_editor.h"
#include <QPushButton>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QDebug>
#include <QSettings>

namespace {
QIcon tintCompIcon(const QString& path, const QColor& color) {
    QIcon icon(path);
    QPixmap pix = icon.pixmap(QSize(24, 24));
    if (pix.isNull()) return icon;
    QPainter painter(&pix);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pix.rect(), color);
    painter.end();
    return QIcon(pix);
}
} // namespace

PCBComponentsWidget::PCBComponentsWidget(QWidget *parent)
    : QWidget(parent)
{
    setObjectName("PCBComponentsWidget");
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    PCBTheme* theme = ThemeManager::theme();
    QString bg = theme ? theme->panelBackground().name() : "#1a1a1a";
    QString fg = theme ? theme->textColor().name() : "#dcdcdc";
    QString border = theme ? theme->panelBorder().name() : "#2d2d2d";

    // ── Search bar + Buttons ─────────────────────────────────────────────
    QWidget* searchBarContainer = new QWidget(this);
    QHBoxLayout* searchBarLayout = new QHBoxLayout(searchBarContainer);
    searchBarLayout->setContentsMargins(5, 5, 5, 5);
    searchBarLayout->setSpacing(2);

    m_searchBox = new QLineEdit(this);
    m_searchBox->setPlaceholderText("🔍  Search footprints...");
    m_searchBox->setObjectName("CompSearchBox");
    m_searchBox->setClearButtonEnabled(true);
    
    searchBarLayout->addWidget(m_searchBox);

    // Compact mode toggle
    m_compactToggle = new QPushButton(this);
    m_compactToggle->setIcon(QIcon(":/icons/view_rows.svg"));
    m_compactToggle->setIconSize(QSize(18, 18));
    m_compactToggle->setFixedSize(32, 32);
    m_compactToggle->setCursor(Qt::PointingHandCursor);
    m_compactToggle->setToolTip("Toggle compact mode");
    m_compactToggle->setStyleSheet(
        "QPushButton { border: none; background: transparent; }"
        "QPushButton:hover { background: rgba(128,128,128,0.15); border-radius: 4px; }"
    );
    connect(m_compactToggle, &QPushButton::clicked, this, &PCBComponentsWidget::onToggleCompactMode);
    searchBarLayout->addWidget(m_compactToggle);

    // Hide action cards toggle
    m_actionCardsToggle = new QPushButton(this);
    m_actionCardsToggle->setIcon(QIcon(":/icons/eye.svg"));
    m_actionCardsToggle->setIconSize(QSize(18, 18));
    m_actionCardsToggle->setFixedSize(32, 32);
    m_actionCardsToggle->setCursor(Qt::PointingHandCursor);
    m_actionCardsToggle->setToolTip("Toggle action cards");
    m_actionCardsToggle->setStyleSheet(
        "QPushButton { border: none; background: transparent; }"
        "QPushButton:hover { background: rgba(128,128,128,0.15); border-radius: 4px; }"
    );
    connect(m_actionCardsToggle, &QPushButton::clicked, this, &PCBComponentsWidget::onToggleActionCards);
    searchBarLayout->addWidget(m_actionCardsToggle);

    layout->addWidget(searchBarContainer);

    // Search Debounce timer setup
    m_searchDebounceTimer = new QTimer(this);
    m_searchDebounceTimer->setSingleShot(true);
    connect(m_searchDebounceTimer, &QTimer::timeout, this, [this]() {
        onSearchTextChanged(m_pendingSearchText);
    });
    connect(m_searchBox, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_pendingSearchText = text;
        m_searchDebounceTimer->start(150); // 150ms debounce
    });

    // ── Filter Dropdown ──────────────────────────────────────────────────
    m_filterCombo = new QComboBox(this);
    m_filterCombo->setObjectName("CompFilterCombo");
    
    setupFilterChips();
    connect(m_filterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PCBComponentsWidget::onFilterChanged);
    layout->addWidget(m_filterCombo);

    // ── Action Cards Container ───────────────────────────────────────────
    m_actionContainer = new QWidget(this);
    QVBoxLayout* actionLayout = new QVBoxLayout(m_actionContainer);
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(1);

    auto createActionCard = [this, actionLayout](const QString& title, const QString& subTitle, const char* slot) {
        QPushButton* btn = new QPushButton(this);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFixedHeight(60);
        
        QVBoxLayout* btnLayout = new QVBoxLayout(btn);
        btnLayout->setContentsMargins(15, 0, 15, 0);
        btnLayout->setSpacing(2);
        
        QLabel* titleLabel = new QLabel(title);
        titleLabel->setObjectName("CompActionTitle");
        titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        
        QLabel* descLabel = new QLabel(subTitle);
        descLabel->setObjectName("CompActionDesc");
        descLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        
        btnLayout->addWidget(titleLabel);
        btnLayout->addWidget(descLabel);
        
        btn->setObjectName("CompActionCard");
        
        
        connect(btn, SIGNAL(clicked()), this, slot);
        actionLayout->addWidget(btn);
        return btn;
    };

    createActionCard("New Footprint", "Open wizard to generate footprints", SLOT(onCreateFootprint()));
    createActionCard("Browse Libraries", "Search global footprint database", SLOT(onOpenLibraryBrowser()));

    layout->addWidget(m_actionContainer);

    // ── Collapsible Recent Section ──────────────────────────────────────
    setupRecentSection();
    layout->addWidget(m_recentHeader);
    layout->addWidget(m_recentContainer);

    // ── Collapsible Standard Libraries Section ───────────────────────────
    m_standardHeader = createSectionHeader("FOOTPRINT LIBRARIES", m_standardExpanded, [this]() {
        onToggleStandardSection();
    });
    layout->addWidget(m_standardHeader);

    // ── Footprint Tree ──────────────────────────────────────────────────
    m_componentList = new QTreeWidget(this);
    m_componentList->setFrameShape(QFrame::NoFrame);
    m_componentList->setHeaderHidden(true);
    m_componentList->setObjectName("CompTree");
    m_componentList->setIndentation(16);
    

    connect(m_componentList, &QTreeWidget::itemClicked, this, &PCBComponentsWidget::onItemClicked);
    layout->addWidget(m_componentList, 1);

    // ── Preview Panel ───────────────────────────────────────────────────
    QWidget* previewPanel = new QWidget(this);
    previewPanel->setFixedHeight(150);
    previewPanel->setObjectName("CompPreviewPanel");
    
    QVBoxLayout* previewLayout = new QVBoxLayout(previewPanel);
    previewLayout->setContentsMargins(10, 10, 10, 10);
    
    m_previewView = new FootprintPreviewView(this);
    m_previewView->setObjectName("CompPreviewView");
    
    previewLayout->addWidget(m_previewView);
    layout->addWidget(previewPanel);

    applyTheme();
    populate();
}

PCBComponentsWidget::~PCBComponentsWidget() {}

void PCBComponentsWidget::setupFilterChips() {
    m_filterCombo->clear();
    m_filterCombo->addItem("All Categories");

    QSet<QString> categories;
    auto libraries = FootprintLibraryManager::instance().libraries();
    for (auto* lib : libraries) {
        for (const auto& fpName : lib->getFootprintNames()) {
            FootprintDefinition def = lib->getFootprint(fpName);
            if (!def.category().isEmpty()) {
                categories.insert(def.category());
            }
        }
    }

    QStringList sortedCats = categories.values();
    std::sort(sortedCats.begin(), sortedCats.end());
    for (const auto& cat : sortedCats) {
        m_filterCombo->addItem(cat);
    }
}

void PCBComponentsWidget::onFilterChanged(int index) {
    if (index <= 0) m_activeCategory = "";
    else m_activeCategory = m_filterCombo->itemText(index);
    populate();
}

QWidget* PCBComponentsWidget::createSectionHeader(const QString& title, bool expanded, std::function<void()> toggleFn) {
    QWidget* header = new QWidget(this);
    header->setFixedHeight(28);
    header->setObjectName("CompSectionHeader");

    QHBoxLayout* layout = new QHBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QPushButton* indicator = new QPushButton(header);
    indicator->setIcon(QIcon(expanded ? ":/icons/chevron_down.svg" : ":/icons/chevron_right.svg"));
    indicator->setIconSize(QSize(12, 12));
    indicator->setFixedSize(24, 28);
    indicator->setCursor(Qt::PointingHandCursor);
    indicator->setStyleSheet("QPushButton { border: none; background: transparent; }");
    connect(indicator, &QPushButton::clicked, this, toggleFn);
    layout->addWidget(indicator);

    QLabel* label = new QLabel("   " + title, header);
    label->setObjectName("CompSectionTitle");
    layout->addWidget(label);
    layout->addStretch();

    if (title.contains("RECENT")) {
        m_recentIndicator = indicator;
    } else {
        m_standardIndicator = indicator;
    }

    return header;
}

void PCBComponentsWidget::setupRecentSection() {
    m_recentHeader = createSectionHeader("RECENTLY USED", m_recentExpanded, [this]() {
        onToggleRecentSection();
    });

    // Clear button for Recent section
    QHBoxLayout* recentHeaderLayout = dynamic_cast<QHBoxLayout*>(m_recentHeader->layout());
    if (recentHeaderLayout) {
        recentHeaderLayout->takeAt(recentHeaderLayout->count() - 1); // remove stretch
        recentHeaderLayout->addStretch();
        
        QPushButton* clearBtn = new QPushButton("Clear", m_recentHeader);
        clearBtn->setCursor(Qt::PointingHandCursor);
        const QString clrFg = ThemeManager::theme() ? ThemeManager::theme()->textSecondary().name() : "#94a3b8";
        const QString clrHover = ThemeManager::theme() ? ThemeManager::theme()->accentColor().name() : "#3b82f6";
        clearBtn->setStyleSheet(QString("QPushButton { color: %1; font-size: 10px; border: none; background: transparent; padding: 0 8px; }"
                                        "QPushButton:hover { color: %2; }").arg(clrFg, clrHover));
        connect(clearBtn, &QPushButton::clicked, this, &PCBComponentsWidget::onClearRecent);
        recentHeaderLayout->addWidget(clearBtn);
    }

    m_recentContainer = new QWidget(this);
    m_recentLayout = new QVBoxLayout(m_recentContainer);
    m_recentLayout->setContentsMargins(0, 0, 0, 0);
    m_recentLayout->setSpacing(0);

    QSettings settings;
    m_recentList = settings.value("Footprints/RecentPlacements").toStringList();
    updateRecentSection();
}

void PCBComponentsWidget::onClearRecent() {
    m_recentList.clear();
    QSettings settings;
    settings.setValue("Footprints/RecentPlacements", m_recentList);
    updateRecentSection();
}

void PCBComponentsWidget::onToggleRecentSection() {
    m_recentExpanded = !m_recentExpanded;
    m_recentContainer->setVisible(m_recentExpanded);
    updateSectionHeader(m_recentIndicator, m_recentExpanded);
}

void PCBComponentsWidget::onToggleStandardSection() {
    m_standardExpanded = !m_standardExpanded;
    m_componentList->setVisible(m_standardExpanded);
    updateSectionHeader(m_standardIndicator, m_standardExpanded);
}

void PCBComponentsWidget::updateSectionHeader(QPushButton* indicator, bool expanded) {
    if (indicator) {
        PCBTheme* theme = ThemeManager::theme();
        const QColor col = theme ? theme->textSecondary() : QColor("#a1a1aa");
        indicator->setIcon(tintCompIcon(expanded ? ":/icons/chevron_down.svg" : ":/icons/chevron_right.svg", col));
    }
}

void PCBComponentsWidget::addRecentFootprint(const QString& name) {
    if (name.isEmpty()) return;
    m_recentList.removeAll(name);
    m_recentList.prepend(name);
    m_recentList = m_recentList.mid(0, 10); // cap at 10 items

    QSettings settings;
    settings.setValue("Footprints/RecentPlacements", m_recentList);
    updateRecentSection();
}

void PCBComponentsWidget::updateRecentSection() {
    // Clear old layout items safely
    QLayoutItem* child;
    while ((child = m_recentLayout->takeAt(0)) != nullptr) {
        if (child->widget()) delete child->widget();
        delete child;
    }

    const bool hasRecent = !m_recentList.isEmpty();
    m_recentHeader->setVisible(hasRecent);
    const bool isSearching = m_searchBox && !m_searchBox->text().trimmed().isEmpty();
    const bool showContainer = hasRecent && m_recentExpanded && !isSearching;
    m_recentContainer->setVisible(showContainer);
    updateSectionHeader(m_recentIndicator, m_recentExpanded && !isSearching);

    if (m_recentList.isEmpty()) {
        QLabel* emptyLabel = new QLabel("No footprints used recently.", m_recentContainer);
        emptyLabel->setObjectName("CompRecentEmpty");
        m_recentLayout->addWidget(emptyLabel);
    } else {
        for (const QString& name : m_recentList) {
            QPushButton* btn = new QPushButton(m_recentContainer);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setFixedHeight(26);
            btn->setObjectName("CompRecentItem");

            // Icon positioning overlay
            QLabel* iconLabel = new QLabel(btn);
            iconLabel->setPixmap(tintCompIcon(":/icons/component_file.svg", ThemeManager::theme() ? ThemeManager::theme()->textSecondary() : QColor("#94a3b8")).pixmap(12, 12));
            iconLabel->setGeometry(6, 7, 12, 12);
            iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents);

            btn->setText(name);
            connect(btn, &QPushButton::clicked, this, [this, name]() {
                updatePreview(name);
                emit footprintSelected(name);
            });
            m_recentLayout->addWidget(btn);
        }
    }
}

void PCBComponentsWidget::onToggleCompactMode() {
    m_compactMode = !m_compactMode;
    applyCompactMode(m_compactMode);
}

void PCBComponentsWidget::applyCompactMode(bool compact) {
    if (compact) {
        m_actionContainer->hide();
        m_previewView->parentWidget()->hide();
        applyTheme();
    } else {
        if (m_actionsVisible) m_actionContainer->show();
        m_previewView->parentWidget()->show();
        applyTheme();
    }
}

void PCBComponentsWidget::onToggleActionCards() {
    m_actionsVisible = !m_actionsVisible;
    m_actionContainer->setVisible(m_actionsVisible && !m_compactMode);
}

void PCBComponentsWidget::populate() {
    m_componentList->clear();
    
    PCBTheme* theme = ThemeManager::theme();
    const QColor secCol = theme ? theme->textSecondary() : QColor("#94a3b8");
    QIcon libIcon = tintCompIcon(":/icons/folder_open.svg", secCol);
    QIcon catIcon = tintCompIcon(":/icons/folder_closed.svg", secCol);
    QIcon fpIcon = tintCompIcon(":/icons/component_file.svg", secCol);

    auto libraries = FootprintLibraryManager::instance().libraries();
    
    auto insertLib = [&](FootprintLibrary* lib, QColor color) {
        QTreeWidgetItem* libItem = new QTreeWidgetItem(m_componentList);
        libItem->setText(0, lib->name().toUpper() + (lib->isBuiltIn() ? " [BUILT-IN]" : ""));
        libItem->setIcon(0, libIcon);
        libItem->setData(0, Qt::UserRole + 2, "Library");
        libItem->setForeground(0, QBrush(color));
        
        QFont libFont = libItem->font(0);
        libFont.setBold(true);
        libFont.setPointSize(10);
        libItem->setFont(0, libFont);
        
        QMap<QString, QTreeWidgetItem*> categories;
        int insertCount = 0;

        for (const auto& fpName : lib->getFootprintNames()) {
            FootprintDefinition def = lib->getFootprint(fpName);
            QString catName = def.category();
            if (catName.isEmpty()) catName = "Uncategorized";

            // Apply category filter chip
            if (!m_activeCategory.isEmpty() && m_activeCategory != catName) {
                continue;
            }
            
            QTreeWidgetItem* catItem = nullptr;
            if (!categories.contains(catName)) {
                catItem = new QTreeWidgetItem(libItem);
                catItem->setText(0, catName);
                catItem->setIcon(0, catIcon);
                catItem->setData(0, Qt::UserRole + 2, "Category");
                categories[catName] = catItem;
            } else {
                catItem = categories[catName];
            }
            
            QTreeWidgetItem* item = new QTreeWidgetItem(catItem);
            item->setText(0, fpName);
            item->setData(0, Qt::UserRole, fpName);
            item->setData(0, Qt::UserRole + 1, lib->name());
            item->setData(0, Qt::UserRole + 2, "Footprint");
            item->setIcon(0, fpIcon);
            insertCount++;
        }

        if (insertCount > 0) {
            libItem->setExpanded(true);
            for (auto* cat : categories.values()) {
                cat->setExpanded(true);
            }
        } else {
            // Delete empty library item if it doesn't match category filter
            delete libItem;
        }
    };

    // Pass 1: User / Project Libraries
    for (auto* lib : libraries) {
        if (!lib->isBuiltIn()) {
            insertLib(lib, ThemeManager::theme() ? ThemeManager::theme()->textSecondary() : QColor("#94a3b8"));
        }
    }

    // Pass 2: Built-in Libraries
    for (auto* lib : libraries) {
        if (lib->isBuiltIn()) {
            insertLib(lib, QColor("#94a3b8")); // Grey
        }
    }
}

void PCBComponentsWidget::onSearchTextChanged(const QString &text) {
    const bool isSearching = !text.trimmed().isEmpty();
    if (isSearching) {
        m_recentContainer->setVisible(false);
        updateSectionHeader(m_recentIndicator, false);
    } else {
        updateSectionHeader(m_recentIndicator, m_recentExpanded);
        m_recentContainer->setVisible(m_recentExpanded && !m_recentList.isEmpty());
    }

    if (text.isEmpty()) {
        for (int i = 0; i < m_componentList->topLevelItemCount(); ++i) {
            QTreeWidgetItem* lib = m_componentList->topLevelItem(i);
            lib->setHidden(false);
            for (int j = 0; j < lib->childCount(); ++j) {
                QTreeWidgetItem* cat = lib->child(j);
                cat->setHidden(false);
                for (int k = 0; k < cat->childCount(); ++k) cat->child(k)->setHidden(false);
            }
        }
        return;
    }

    for (int i = 0; i < m_componentList->topLevelItemCount(); ++i) {
        QTreeWidgetItem* lib = m_componentList->topLevelItem(i);
        bool libMatches = false;
        for (int j = 0; j < lib->childCount(); ++j) {
            QTreeWidgetItem* cat = lib->child(j);
            bool catMatches = false;
            for (int k = 0; k < cat->childCount(); ++k) {
                QTreeWidgetItem* item = cat->child(k);
                bool matches = item->text(0).contains(text, Qt::CaseInsensitive);
                item->setHidden(!matches);
                if (matches) catMatches = true;
            }
            cat->setHidden(!catMatches);
            if (catMatches) {
                cat->setExpanded(true);
                libMatches = true;
            }
        }
        lib->setHidden(!libMatches);
        if (libMatches) lib->setExpanded(true);
    }
}

void PCBComponentsWidget::onItemClicked(QTreeWidgetItem *item, int column) {
    Q_UNUSED(column);
    if (!item) return;

    if (item->data(0, Qt::UserRole + 2).toString() == "Footprint") {
        QString fpName = item->data(0, Qt::UserRole).toString();
        QString libName = item->data(0, Qt::UserRole + 1).toString();
        
        if (!fpName.isEmpty()) {
            updatePreview(fpName, libName);
            addRecentFootprint(fpName);
            emit footprintSelected(fpName);
        }
    }
}

void PCBComponentsWidget::updatePreview(const QString& fpName, const QString& libName) {
    FootprintDefinition def;
    if (!libName.isEmpty()) {
        auto* lib = FootprintLibraryManager::instance().findLibrary(libName);
        if (lib) def = lib->getFootprint(fpName);
    }
    
    if (!def.isValid()) {
        def = FootprintLibraryManager::instance().findFootprint(fpName);
    }
    
    if (def.isValid()) {
        m_previewView->setFootprint(def);
    } else {
        m_previewView->clear();
    }
}

void PCBComponentsWidget::onCreateFootprint() {
     emit footprintCreated("");
}

void PCBComponentsWidget::onOpenLibraryBrowser() {
    FootprintBrowserDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted) {
        FootprintDefinition fp = dialog.selectedFootprint();
        if (!fp.name().isEmpty()) {
            addRecentFootprint(fp.name());
            emit footprintSelected(fp.name());
        }
    }
}

void PCBComponentsWidget::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString canvasBg = theme ? theme->canvasBackground().name() : "#0a0a0c";
    const QString inputBg = isLight ? "#ffffff" : winBg;
    const QString cardBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(115).name() : "#222226");
    const QString hoverBg = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(115).name() : "#2d2d30");
    const int itemPad = m_compactMode ? 3 : 6;

    setStyleSheet(QString(
        "QWidget#PCBComponentsWidget { background-color: %2; color: %4; }"
        "QLineEdit#CompSearchBox { background-color: %8; border: 1px solid %3; border-radius: 4px; padding: 7px 10px; color: %4; font-size: 12px; }"
        "QLineEdit#CompSearchBox:focus { border-color: %6; }"
        "QComboBox#CompFilterCombo { background-color: %8; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; font-size: 11px; color: %4; }"
        "QComboBox#CompFilterCombo::drop-down { border: none; }"
        "QComboBox#CompFilterCombo QAbstractItemView { background: %8; color: %4; border: 1px solid %3; }"
        "QPushButton#CompActionCard { background-color: %9; border: none; border-bottom: 1px solid %3; text-align: left; }"
        "QPushButton#CompActionCard:hover { background-color: %10; }"
        "QLabel#CompActionTitle { color: %4; font-weight: 600; font-size: 12px; border: none; background: transparent; }"
        "QLabel#CompActionDesc { color: %5; font-size: 10px; border: none; background: transparent; }"
        "QWidget#CompSectionHeader { background-color: %2; border-bottom: 1px solid %3; }"
        "QLabel#CompSectionTitle { color: %5; font-size: 10px; font-weight: 700; background: transparent; }"
        "QLabel#CompRecentEmpty { color: %5; font-size: 11px; padding: 8px 15px; background: %1; }"
        "QPushButton#CompRecentItem { text-align: left; background: %1; border: none; color: %4; font-size: 11px; padding-left: 24px; }"
        "QPushButton#CompRecentItem:hover { background-color: %10; }"
        "QTreeWidget#CompTree { background-color: %1; border: none; color: %4; font-size: 12px; outline: none; }"
        "QTreeWidget#CompTree::item { padding: %11px 4px; }"
        "QTreeWidget#CompTree::item:hover { background-color: %10; }"
        "QTreeWidget#CompTree::item:selected { background-color: %6; color: white; }"
        "QWidget#CompPreviewPanel { background-color: %2; border-top: 1px solid %3; }"
        "QGraphicsView#CompPreviewView { background-color: %7; border: 1px solid %3; }"
    ).arg(winBg, panelBg, border, text, textSec, accent, canvasBg, inputBg, cardBg, hoverBg).arg(itemPad));

    const QColor iconCol = theme ? theme->textColor() : QColor("#f4f4f5");
    const QColor secIconCol = theme ? theme->textSecondary() : QColor("#a1a1aa");
    if (m_compactToggle) {
        m_compactToggle->setIcon(tintCompIcon(m_compactMode ? ":/icons/view_cards.svg" : ":/icons/view_rows.svg", iconCol));
    }
    if (m_actionCardsToggle) {
        m_actionCardsToggle->setIcon(tintCompIcon(":/icons/eye.svg", iconCol));
    }
    if (m_recentIndicator) {
        m_recentIndicator->setIcon(tintCompIcon(m_recentExpanded ? ":/icons/chevron_down.svg" : ":/icons/chevron_right.svg", secIconCol));
    }
    if (m_standardIndicator) {
        m_standardIndicator->setIcon(tintCompIcon(m_standardExpanded ? ":/icons/chevron_down.svg" : ":/icons/chevron_right.svg", secIconCol));
    }
    if (m_componentList) {
        const QColor libCol = theme ? theme->textSecondary() : QColor("#94a3b8");
        const QIcon libIc = tintCompIcon(":/icons/folder_open.svg", libCol);
        const QIcon catIc = tintCompIcon(":/icons/folder_closed.svg", libCol);
        const QIcon fpIc = tintCompIcon(":/icons/component_file.svg", libCol);
        for (int i = 0; i < m_componentList->topLevelItemCount(); ++i) {
            QTreeWidgetItem* libItem = m_componentList->topLevelItem(i);
            libItem->setForeground(0, QBrush(libCol));
            libItem->setIcon(0, libIc);
            for (int j = 0; j < libItem->childCount(); ++j) {
                QTreeWidgetItem* catItem = libItem->child(j);
                catItem->setIcon(0, catIc);
                for (int k = 0; k < catItem->childCount(); ++k) {
                    catItem->child(k)->setIcon(0, fpIc);
                }
            }
        }
    }
    if (m_filterCombo) {
        QPalette cp = m_filterCombo->palette();
        cp.setColor(QPalette::Button, QColor(inputBg));
        cp.setColor(QPalette::Base, QColor(inputBg));
        cp.setColor(QPalette::Window, QColor(inputBg));
        cp.setColor(QPalette::ButtonText, QColor(text));
        cp.setColor(QPalette::Text, QColor(text));
        m_filterCombo->setPalette(cp);
        m_filterCombo->setStyleSheet(QString(
            "QComboBox { background-color: %1; color: %2; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; font-size: 11px; }"
            "QComboBox::drop-down { border: none; background: transparent; }"
            "QComboBox QAbstractItemView { background-color: %1; color: %2; border: 1px solid %3; }"
        ).arg(inputBg, text, border));
    }
    if (m_previewView) m_previewView->applyTheme();
}
