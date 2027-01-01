/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

// schematic_editor_theme.cpp
// Theme, grid, and page frame rendering for SchematicEditor

#include "schematic_editor.h"
#include "../ui/netlist_editor.h"
#include "../ui/schematic_components_widget.h"
#include "../../ui/waveform_viewer.h"
#include "theme_manager.h"
#include "schematic_page_item.h"
#include <QToolButton>
#include <QGraphicsLineItem>
#include <QStatusBar>
#include <QDate>
#include <QFileInfo>
#include <QGraphicsDropShadowEffect>

void SchematicEditor::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    theme->applyToWidget(this);

    auto makeStrokeIcon = [&](std::function<void(QPainter&)> draw, const QSize& size = QSize(24, 24)) {
        QPixmap pixmap(size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        draw(painter);
        return QIcon(pixmap);
    };

    for (auto it = m_toolActions.begin(); it != m_toolActions.end(); ++it) {
        if (!it.value()) continue;
        const QIcon ic = createComponentIcon(it.key());
        if (!ic.isNull()) it.value()->setIcon(ic);
    }
    for (QToolBar* tb : findChildren<QToolBar*>()) {
        for (QAction* act : tb->actions()) {
            if (!act) continue;
            const QString key = act->data().toString();
            if (!key.isEmpty()) {
                const QIcon ic = createComponentIcon(key);
                if (!ic.isNull()) act->setIcon(ic);
            }
        }
    }

    const QList<QAction*> actions = findChildren<QAction*>();
    for (QAction* action : actions) {
        if (!action) continue;
        const QString text = action->text();
        if (text == "Zoom In") action->setIcon(getThemeIcon(":/icons/view_zoom_in.svg"));
        else if (text == "Zoom Out") action->setIcon(getThemeIcon(":/icons/view_zoom_out.svg"));
        else if (text == "Zoom to Fit") action->setIcon(getThemeIcon(":/icons/view_fit.svg"));
        else if (text == "Search (Ctrl+K)") action->setIcon(getThemeIcon(":/icons/tool_search.svg"));
        else if (text == "Place Component (A)") action->setIcon(getThemeIcon(":/icons/comp_ic.svg"));
        else if (text == "Rotate") action->setIcon(getThemeIcon(":/icons/tool_rotate.svg"));
        else if (text == "Simulation Setup...") action->setIcon(getThemeIcon(":/icons/tool_gear.svg"));
        else if (text == "Run Simulation (F8)") action->setIcon(getThemeIcon(":/icons/tool_run.svg"));
        else if (text == "Stop") action->setIcon(getThemeIcon(":/icons/tool_stop.svg"));
    }

    if (QToolButton* menuBtn = findChild<QToolButton*>("MainMenuButton")) {
        menuBtn->setIcon(makeStrokeIcon([&](QPainter& p) {
            p.setPen(QPen(theme->textColor(), 2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(4, 6, 20, 6);
            p.drawLine(4, 12, 20, 12);
            p.drawLine(4, 18, 20, 18);
        }));
    }

    if (QToolButton* newBtn = findChild<QToolButton*>("NewSchematicButton")) {
        newBtn->setIcon(makeStrokeIcon([&](QPainter& p) {
            p.setPen(QPen(theme->textColor(), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPolygonF filePoly;
            filePoly << QPointF(12, 8) << QPointF(28, 8) << QPointF(36, 16) << QPointF(36, 40) << QPointF(12, 40);
            p.drawPolygon(filePoly);
            p.drawLine(28, 8, 28, 16);
            p.drawLine(28, 16, 36, 16);
            p.setPen(QPen(theme->accentColor(), 4.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(20, 28, 28, 28);
            p.drawLine(24, 24, 24, 32);
        }, QSize(48, 48)));
    }

    if (QToolButton* openBtn = findChild<QToolButton*>("OpenSchematicButton")) {
        openBtn->setIcon(makeStrokeIcon([&](QPainter& p) {
            p.setPen(QPen(theme->textColor(), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPolygonF folderPoly;
            folderPoly << QPointF(8, 16) << QPointF(20, 16) << QPointF(24, 12) << QPointF(40, 12) << QPointF(40, 36) << QPointF(8, 36);
            p.drawPolygon(folderPoly);
            p.drawLine(8, 20, 40, 20);
        }, QSize(48, 48)));
    }

    if (QToolButton* moreBtn = findChild<QToolButton*>("MoreToolsButton")) {
        moreBtn->setIcon(getThemeIcon(":/icons/chevron_down.svg"));
    }

    const QList<QToolButton*> toolButtons = findChildren<QToolButton*>("qt_toolbar_ext_button");
    for (QToolButton* extBtn : toolButtons) {
        if (!extBtn) continue;
        extBtn->setIcon(getThemeIcon(":/icons/chevron_down.svg"));
    }

    // Modern status bar + studio pills
    const bool isLight = theme->type() == PCBTheme::Light;
    const bool isEng = theme->type() == PCBTheme::Engineering;
    const QString fg = theme->textColor().name();
    const QString muted = isLight ? "#475569" : "#94a3b8";
    const QString border = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString accent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString pillBg = isLight ? "#e2e8f0" : (isEng ? "#0f1a2e" : "#232730");
    const QString inputBg = isLight ? "#ffffff" : (isEng ? "#0b1220" : "#111318");
    const QString statusBg = isLight ? "#f1f5f9" : (isEng ? "#080f1d" : "#14161b");

    if (statusBar()) {
        QString sbCss = QStringLiteral(
            "QStatusBar { background-color: @statusBg; color: @fg; border-top: 1px solid @border; min-height: 26px; }"
            "QStatusBar::item { border: none; }"
            "QStatusBar QLabel { background: transparent; color: @fg; font-size: 11px; padding: 1px 6px; }"
            "QLabel#statusPill { background-color: @pillBg; color: @fg; border-radius: 5px; padding: 2px 8px; margin: 2px 3px; font-weight: 600; }"
            "QLabel#statusMuted { background: transparent; color: @muted; padding: 1px 6px; }"
            "QPushButton#themeSwitchBtn { background-color: @pillBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 2px 9px; font-size: 11px; font-weight: 600; }"
            "QPushButton#themeSwitchBtn:hover { border-color: @accent; color: @accent; }"
        );
        sbCss.replace("@statusBg", statusBg).replace("@fg", fg).replace("@border", border)
             .replace("@pillBg", pillBg).replace("@muted", muted).replace("@accent", accent);
        statusBar()->setStyleSheet(sbCss);
    }

    // Tab Widget styling (Central workspace)
    if (m_workspaceTabs) {
        const QString paneBg = theme->windowBackground().name();
        const QString tabBg = isLight ? "#f1f5f9" : (isEng ? "#0b1220" : "#1c1f26");
        const QString tabSelBg = isLight ? "#ffffff" : (isEng ? "#0f1a2e" : "#16181d");
        QString tabCss = QStringLiteral(
            "QTabWidget::pane { border: none; background: @paneBg; }"
            "QTabBar::tab { background: @tabBg; color: @muted; padding: 5px 12px; border-right: 1px solid @border; border-bottom: 1px solid @border; font-size: 11px; font-weight: 600; min-height: 22px; }"
            "QTabBar::tab:selected { background: @tabSelBg; color: @accent; border-top: 2px solid @accent; border-bottom: none; font-weight: 700; }"
            "QTabBar::tab:hover:!selected { color: @fg; }"
            "QTabBar::close-button { image: url(:/icons/tool_clear.svg); subcontrol-position: right; margin-right: 4px; }"
            "QTabBar::close-button:hover { background: rgba(148,163,184,0.22); border-radius: 3px; }"
        );
        tabCss.replace("@paneBg", paneBg).replace("@tabBg", tabBg).replace("@muted", muted)
              .replace("@border", border).replace("@tabSelBg", tabSelBg).replace("@accent", accent).replace("@fg", fg);
        m_workspaceTabs->setStyleSheet(tabCss);
    }

    // Apply specific toolbars and dock styling
    QString tbPillExtra = QStringLiteral(
        "QLabel#tbMetaLabel { background: transparent; color: @muted; font-size: 11px; font-weight: 600; padding: 0 4px; }"
        "QComboBox#tbPillCombo { background-color: @inputBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 2px 8px; font-size: 11px; font-weight: 600; min-height: 22px; }"
        "QComboBox#tbPillCombo:hover, QComboBox#tbPillCombo:focus { border-color: @accent; }"
        "QComboBox#tbPillCombo QAbstractItemView { background-color: @inputBg; color: @fg; selection-background-color: @accent; selection-color: #ffffff; border: 1px solid @border; }"
    );
    tbPillExtra.replace("@muted", muted).replace("@inputBg", inputBg).replace("@fg", fg)
               .replace("@border", border).replace("@accent", accent);
    for (auto toolbar : findChildren<QToolBar*>()) {
        if (toolbar->objectName() == "waveformToolbar") continue;
        toolbar->setStyleSheet(theme->toolbarStylesheet() + tbPillExtra);
    }
    const QString metaLblCss = QString(
        "QLabel#tbMetaLabel { background: transparent; color: %1; font-size: 11px; font-weight: 600; padding: 0 4px 0 8px; }"
    ).arg(muted);
    for (auto* lbl : findChildren<QLabel*>("tbMetaLabel")) {
        lbl->setStyleSheet(metaLblCss);
        QPalette pal = lbl->palette();
        pal.setColor(QPalette::WindowText, QColor(muted));
        pal.setColor(QPalette::ButtonText, QColor(muted));
        pal.setColor(QPalette::Text, QColor(muted));
        lbl->setPalette(pal);
    }

    const QString arrowIcon = isLight ? ":/icons/arrow_down_dark.svg" : ":/icons/arrow_down.svg";
    QString pillCbCss = QStringLiteral(
        "QComboBox#tbPillCombo { background-color: @inputBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 2px 22px 2px 8px; min-height: 22px; font-size: 11px; font-weight: 600; }"
        "QComboBox#tbPillCombo:hover, QComboBox#tbPillCombo:focus { border-color: @accent; }"
        "QComboBox#tbPillCombo::drop-down { border: none; width: 20px; background: transparent; }"
        "QComboBox#tbPillCombo::down-arrow { image: url(@arrowIcon); width: 10px; height: 10px; }"
        "QComboBox#tbPillCombo QAbstractItemView { background-color: @inputBg; color: @fg; selection-background-color: @accent; selection-color: #ffffff; border: 1px solid @border; }"
    );
    pillCbCss.replace("@inputBg", inputBg).replace("@fg", fg).replace("@border", border)
             .replace("@accent", accent).replace("@arrowIcon", arrowIcon);
    for (auto* cb : findChildren<QComboBox*>("tbPillCombo")) cb->setStyleSheet(pillCbCss);

    if (QToolButton* moreBtn = findChild<QToolButton*>("MoreToolsButton")) {
        const QString moreHover = isLight ? "#dbeafe" : (isEng ? "#172554" : "#323a4c");
        moreBtn->setStyleSheet(QString(
            "QToolButton#MoreToolsButton { background-color: %1; border: 1px solid %2; border-radius: 5px; padding: 3px; }"
            "QToolButton#MoreToolsButton:hover { background-color: %3; border-color: %4; }"
        ).arg(pillBg, border, moreHover, accent));
    }
    const QString panelBg = theme->panelBackground().name();
    const QString dockTitleBg = isLight ? "#f1f5f9" : (isEng ? "#0b1220" : "#161920");
    const QString dockHoverBg = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#2d3340");

    // 1px studio splitters + crisp dock tab strip across main window
    QString mwExtra = QStringLiteral(
        "/*MW_EXTRA_START*/\n"
        "QMainWindow::separator { background: @border; width: 1px; height: 1px; }\n"
        "QMainWindow::separator:hover { background: @accent; }\n"
        "QMainWindow > QTabBar::tab { background: @dockTitleBg; color: @muted; border: none; border-right: 1px solid @border; border-top: 1px solid @border; padding: 4px 8px; font-size: 10px; font-weight: 600; min-height: 20px; }\n"
        "QMainWindow > QTabBar::tab:selected { background: @panelBg; color: @accent; border-bottom: 2px solid @accent; font-weight: 700; }\n"
        "QMainWindow > QTabBar::tab:hover:!selected { color: @fg; }\n"
        "/*MW_EXTRA_END*/"
    );
    mwExtra.replace("@border", border).replace("@accent", accent).replace("@dockTitleBg", dockTitleBg)
           .replace("@muted", muted).replace("@panelBg", panelBg).replace("@fg", fg);
    QString baseCss = styleSheet();
    const int markerStart = baseCss.indexOf(QLatin1String("/*MW_EXTRA_START*/"));
    if (markerStart >= 0) {
        const int markerEnd = baseCss.indexOf(QLatin1String("/*MW_EXTRA_END*/"), markerStart);
        if (markerEnd >= 0) {
            baseCss.remove(markerStart, (markerEnd + int(sizeof("/*MW_EXTRA_END*/") - 1)) - markerStart);
        } else {
            baseCss.truncate(markerStart);
        }
        baseCss = baseCss.trimmed();
    }
    setStyleSheet(baseCss.isEmpty() ? mwExtra : (baseCss + QLatin1Char('\n') + mwExtra));

    QString studioDockCss = QStringLiteral(
        "QDockWidget { background: @panelBg; border: none; color: @fg; }"
        "QWidget#studioDockTitle { background: @dockTitleBg; border-bottom: 1px solid @border; min-height: 28px; max-height: 28px; }"
        "QLabel#studioDockTitleLabel { background: transparent; color: @muted; font-size: 10px; font-weight: 700; letter-spacing: 0.9px; padding: 0; margin: 0; }"
        "QToolButton#studioDockCloseBtn { background: transparent; border: none; border-radius: 3px; color: @muted; font-size: 14px; font-weight: 600; padding: 0; }"
        "QToolButton#studioDockCloseBtn:hover { background: @dockHoverBg; color: @fg; }"
        "QTreeWidget, QListWidget { border: none; }"
    );
    studioDockCss.replace("@panelBg", panelBg).replace("@dockTitleBg", dockTitleBg)
                 .replace("@border", border).replace("@muted", muted)
                 .replace("@dockHoverBg", dockHoverBg).replace("@fg", fg);

    for (auto dock : findChildren<QDockWidget*>()) {
        dock->setStyleSheet(studioDockCss);
        
        // Find scroll areas inside docks and update them
        for (auto scroll : dock->findChildren<QScrollArea*>()) {
            scroll->setStyleSheet(QString("QScrollArea { background-color: %1; border: none; }").arg(panelBg));
            if (scroll->widget()) {
                scroll->widget()->setStyleSheet(QString("background-color: %1; border: none;").arg(panelBg));
            }
        }
    }

    // Update all schematic views in all tabs
    for (auto* view : findChildren<SchematicView*>()) {
        QColor canvasBg = theme->canvasBackground();
        if (theme->type() == PCBTheme::Engineering) {
            canvasBg = QColor("#000000");
        }
        view->setBackgroundBrush(QBrush(canvasBg));
    }
    
    if (m_projectExplorer) {
        // Since it's a QWidget subclass with its own applyTheme()
        // we can find it and trigger or let its stylesheet handle it.
        // Forcing a stylesheet refresh is safest.
        QMetaObject::invokeMethod(m_projectExplorer, "applyTheme");
    }

    // Update all netlist editors
    for (auto* netEd : findChildren<NetlistEditor*>()) {
        netEd->applyTheme();
    }

    for (auto* cw : findChildren<SchematicComponentsWidget*>()) {
        cw->applyTheme();
    }
    for (auto* wv : findChildren<WaveformViewer*>()) {
        wv->applyTheme();
    }
    if (m_canvasHudTop && m_canvasHudBottom) {
        const QString hudBg = isLight ? "rgba(255, 255, 255, 232)" : (isEng ? "rgba(11, 18, 32, 224)" : "rgba(22, 24, 29, 224)");
        const QString hudHover = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#323a4c");
        QString topCss = QStringLiteral(
            "QFrame#canvasHudTop { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
            "QLabel#hudSchTitle { background: transparent; color: @fg; font-size: 11px; font-weight: 700; }"
            "QLabel#hudSchMeta { background: transparent; color: @muted; font-size: 10px; font-weight: 600; }"
            "QLabel#hudErcOk { background-color: rgba(16,185,129,0.16); color: #10b981; border: 1px solid rgba(16,185,129,0.45); border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; }"
        );
        topCss.replace("@hudBg", hudBg).replace("@border", border).replace("@fg", fg).replace("@muted", muted);
        m_canvasHudTop->setStyleSheet(topCss);

        QString botCss = QStringLiteral(
            "QFrame#canvasHudBottom { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
            "QPushButton { background: transparent; color: @fg; border: none; border-radius: 5px; padding: 3px 8px; font-size: 11px; font-weight: 600; min-height: 20px; }"
            "QPushButton#hudZoomBtn { font-family: 'JetBrains Mono', 'Monospace'; font-size: 11px; font-weight: 700; min-width: 44px; padding: 3px 6px; }"
            "QPushButton:hover { background-color: @hudHover; color: @accent; }"
            "QPushButton#hudRunBtn { background-color: @accent; color: #ffffff; border-radius: 5px; padding: 3px 9px; font-weight: 700; }"
            "QPushButton#hudRunBtn:hover { opacity: 0.9; }"
        );
        botCss.replace("@hudBg", hudBg).replace("@border", border).replace("@fg", fg)
              .replace("@hudHover", hudHover).replace("@accent", accent);
        m_canvasHudBottom->setStyleSheet(botCss);

        if (m_canvasHudAlign) {
            const QString selActiveBg = isEng ? "rgba(6,182,212,0.18)" : (isLight ? "rgba(37,99,235,0.12)" : "rgba(59,130,246,0.20)");
            QString alignCss = QStringLiteral(
                "QFrame#canvasHudAlign { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
                "QLabel#hudSelBadge { background: transparent; color: @muted; font-size: 10px; font-weight: 700; padding: 2px 6px; border-radius: 5px; }"
                "QLabel#hudSelBadge[active=\"true\"] { background-color: @selActiveBg; color: @accent; }"
                "QFrame#hudAlignDivider { background-color: @border; border: none; margin: 0 3px; }"
                "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 5px; padding: 2px; }"
                "QToolButton:hover:enabled { background-color: @hudHover; border-color: @accent; }"
                "QToolButton:pressed:enabled { background-color: @selActiveBg; }"
                "QToolButton:disabled { background: transparent; border-color: transparent; }"
            );
            alignCss.replace("@hudBg", hudBg).replace("@border", border).replace("@muted", muted)
                    .replace("@selActiveBg", selActiveBg).replace("@accent", accent).replace("@hudHover", hudHover);
            m_canvasHudAlign->setStyleSheet(alignCss);
            if (m_hudAlignLeftBtn)   m_hudAlignLeftBtn->setIcon(getThemeIcon(":/icons/tool_align_left.svg"));
            if (m_hudAlignRightBtn)  m_hudAlignRightBtn->setIcon(getThemeIcon(":/icons/tool_align_right.svg"));
            if (m_hudAlignTopBtn)    m_hudAlignTopBtn->setIcon(getThemeIcon(":/icons/tool_align_top.svg"));
            if (m_hudAlignBottomBtn) m_hudAlignBottomBtn->setIcon(getThemeIcon(":/icons/tool_align_bottom.svg"));
            if (m_hudDistributeHBtn) m_hudDistributeHBtn->setIcon(getThemeIcon(":/icons/tool_distribute_h.svg"));
            if (m_hudDistributeVBtn) m_hudDistributeVBtn->setIcon(getThemeIcon(":/icons/tool_distribute_v.svg"));
        }
        const QColor shadowColor = isLight ? QColor(15, 23, 42, 34) : QColor(0, 0, 0, 88);
        for (QWidget* hud : {static_cast<QWidget*>(m_canvasHudTop), static_cast<QWidget*>(m_canvasHudBottom), static_cast<QWidget*>(m_canvasHudAlign)}) {
            if (hud) {
                if (auto* fx = qobject_cast<QGraphicsDropShadowEffect*>(hud->graphicsEffect())) {
                    fx->setColor(shadowColor);
                }
            }
        }
        updateCanvasHudInfo();
        updateAlignHudState();
        updateZoomHud();
    }

    updateGrid();
    updatePageFrame();
}

void SchematicEditor::updateGrid() {
    if (!m_scene) return;
    // Grid is now drawn directly in SchematicView::drawBackground() for performance.
    // Just clean up any legacy grid items that might still be in the scene.
    QList<QGraphicsItem*> items = m_scene->items();
    for (QGraphicsItem* item : items) {
        if (item->data(0).toString() == "grid") {
            m_scene->removeItem(item);
            delete item;
        }
    }
}

void SchematicEditor::updatePageFrame() {
    if (!m_scene) return;

    QMap<QString, QSize> sizes;
    sizes["A4"]     = QSize(2520, 1782);
    sizes["A3"]     = QSize(3564, 2520);
    sizes["A2"]     = QSize(5040, 3564);
    sizes["Letter"] = QSize(2400, 1850);
    sizes["Legal"]  = QSize(3000, 1850);

    QSize pageSize = sizes.value(m_currentPageSize, QSize(2520, 1782));

    qreal sceneMargin = 500;
    qreal halfW = pageSize.width()  / 2.0 + sceneMargin;
    qreal halfH = pageSize.height() / 2.0 + sceneMargin;
    m_scene->setSceneRect(-halfW, -halfH, halfW * 2, halfH * 2);

    // Auto-fill project name from file if not set
    if (m_titleBlock.projectName.isEmpty() && !m_currentFilePath.isEmpty()) {
        QFileInfo fi(m_currentFilePath);
        m_titleBlock.projectName = fi.completeBaseName();
    }
    if (m_titleBlock.date.isEmpty())
        m_titleBlock.date = QDate::currentDate().toString("yyyy-MM-dd");

    m_titleBlock.sheetNumber = QString::number(qMax(1, m_navigationStack.size() + 1));

    // Find page frame in this scene instead of relying on potentially dangling pointer
    m_pageFrame = nullptr;
    for (auto* item : m_scene->items()) {
        if (auto* pf = dynamic_cast<SchematicPageItem*>(item)) {
            m_pageFrame = pf;
            break;
        }
    }

    if (!m_pageFrame) {
        m_pageFrame = new SchematicPageItem(pageSize, m_titleBlock.projectName);
        m_pageFrame->setPageSizeName(m_currentPageSize.isEmpty() ? "A4" : m_currentPageSize);
        m_pageFrame->setTitleBlock(m_titleBlock);
        m_scene->addItem(m_pageFrame);
    } else {
        m_pageFrame->setPageSize(pageSize);
        m_pageFrame->setPageSizeName(m_currentPageSize.isEmpty() ? "A4" : m_currentPageSize);
        m_pageFrame->setTitleBlock(m_titleBlock);
    }
}
