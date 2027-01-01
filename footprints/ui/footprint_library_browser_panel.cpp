/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_library_browser_panel.h"
#include "../footprint_library.h"
#include <QVBoxLayout>
#include <QTreeWidget>
#include <QLineEdit>
#include <QIcon>
#include <QTreeWidgetItem>
#include <QFile>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#include "../core/visuals/theme_manager.h"
#include <algorithm>

namespace {
QIcon themedTreeIcon(const QString& path) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor fg = isLight ? QColor("#334155") : (theme ? theme->textColor() : QColor("#cbd5e1"));
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        QString svg = QString::fromUtf8(f.readAll());
        f.close();
        svg.replace("currentColor", fg.name(), Qt::CaseInsensitive);
        svg.replace("#ffffff", fg.name(), Qt::CaseInsensitive);
        svg.replace("#e0e0e0", fg.name(), Qt::CaseInsensitive);
        QSvgRenderer renderer(svg.toUtf8());
        if (renderer.isValid()) {
            QPixmap px(32, 32);
            px.fill(Qt::transparent);
            px.setDevicePixelRatio(2.0);
            QPainter p(&px);
            p.setRenderHint(QPainter::Antialiasing);
            renderer.render(&p, QRectF(0, 0, 16, 16));
            return QIcon(px);
        }
    }
    return QIcon(path);
}
} // namespace

FootprintLibraryBrowserPanel::FootprintLibraryBrowserPanel(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
    populateLibraryTree();
    connect(&FootprintLibraryManager::instance(), &FootprintLibraryManager::loadingFinished,
            this, &FootprintLibraryBrowserPanel::populateLibraryTree);
}

void FootprintLibraryBrowserPanel::setupUI() {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    m_libSearchEdit = new QLineEdit(this);
    m_libSearchEdit->setPlaceholderText("Search footprints...");
    m_libSearchEdit->setClearButtonEnabled(true);
    connect(m_libSearchEdit, &QLineEdit::textChanged, this, &FootprintLibraryBrowserPanel::onLibSearchChanged);

    m_libraryTree = new QTreeWidget(this);
    m_libraryTree->setHeaderHidden(true);
    m_libraryTree->setFrameShape(QFrame::NoFrame);
    m_libraryTree->setIndentation(14);
    m_libraryTree->setIconSize(QSize(16, 16));
    connect(m_libraryTree, &QTreeWidget::itemDoubleClicked, this, &FootprintLibraryBrowserPanel::onItemDoubleClicked);

    layout->addWidget(m_libSearchEdit);
    layout->addWidget(m_libraryTree);
}

void FootprintLibraryBrowserPanel::populateLibraryTree() {
    m_libraryTree->clear();
    
    QIcon libIcon = themedTreeIcon(":/icons/folder_open.svg");
    QIcon fpIcon = themedTreeIcon(":/icons/component_file.svg");

    for (FootprintLibrary* lib : FootprintLibraryManager::instance().libraries()) {
        if (!lib) continue;
        if (lib->name() == "__FootprintPreview__") continue;

        QTreeWidgetItem* libItem = new QTreeWidgetItem(m_libraryTree);
        libItem->setText(0, lib->name());
        libItem->setIcon(0, libIcon); 
        libItem->setData(0, Qt::UserRole, "Library");
        
        QStringList footprints = lib->getFootprintNames();
        std::sort(footprints.begin(), footprints.end());

        for (const QString& fpName : footprints) {
            QTreeWidgetItem* fpItem = new QTreeWidgetItem(libItem);
            fpItem->setText(0, fpName);
            fpItem->setIcon(0, fpIcon);
            fpItem->setData(0, Qt::UserRole, "Footprint");
            fpItem->setData(0, Qt::UserRole + 1, lib->name());
        }
        
        if (lib->name() == "User Library" || footprints.size() < 10) {
            libItem->setExpanded(true);
        }
    }

    if (m_libSearchEdit && !m_libSearchEdit->text().trimmed().isEmpty()) {
        onLibSearchChanged(m_libSearchEdit->text());
    }
}

void FootprintLibraryBrowserPanel::onLibSearchChanged(const QString& text) {
    QString query = text.trimmed();
    bool hasQuery = !query.isEmpty();
    
    for (int i = 0; i < m_libraryTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* libItem = m_libraryTree->topLevelItem(i);
        bool libMatches = libItem->text(0).contains(query, Qt::CaseInsensitive);
        bool anyChildMatches = false;
        
        for (int j = 0; j < libItem->childCount(); ++j) {
            QTreeWidgetItem* fpItem = libItem->child(j);
            bool fpMatches = fpItem->text(0).contains(query, Qt::CaseInsensitive);
            
            bool visible = !hasQuery || fpMatches || libMatches;
            fpItem->setHidden(!visible);
            
            if (visible) anyChildMatches = true;
        }
        
        if (hasQuery) {
            libItem->setHidden(!anyChildMatches && !libMatches);
            if (anyChildMatches) libItem->setExpanded(true);
        } else {
            libItem->setHidden(false);
        }
    }
}

void FootprintLibraryBrowserPanel::onItemDoubleClicked(QTreeWidgetItem* item, int column) {
    Q_UNUSED(column);
    if (!item) return;
    if (item->data(0, Qt::UserRole).toString() != "Footprint") return;
    
    const QString name = item->text(0);
    const QString libName = item->data(0, Qt::UserRole + 1).toString();
    FootprintDefinition def;
    if (!libName.isEmpty()) {
        if (FootprintLibrary* lib = FootprintLibraryManager::instance().findLibrary(libName)) {
            def = lib->getFootprint(name);
        }
    }
    if (!def.isValid()) {
        def = FootprintLibraryManager::instance().findFootprint(name);
    }
    
    if (def.isValid()) {
        emit footprintSelected(def);
    }
}

void FootprintLibraryBrowserPanel::applyTheme() {
    if (!m_libraryTree) return;
    QIcon libIcon = themedTreeIcon(":/icons/folder_open.svg");
    QIcon fpIcon = themedTreeIcon(":/icons/component_file.svg");
    for (int i = 0; i < m_libraryTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* libItem = m_libraryTree->topLevelItem(i);
        if (!libItem) continue;
        libItem->setIcon(0, libIcon);
        for (int j = 0; j < libItem->childCount(); ++j) {
            if (QTreeWidgetItem* fpItem = libItem->child(j)) {
                fpItem->setIcon(0, fpIcon);
            }
        }
    }
}
