// ===== File: pcb/dialogs/pdf_viewer_dialog.cpp =====
/*
  * Copyright 2026 Janada Sroor
  * SPDX-License-Identifier: Apache-2.0
  */
#include "pdf_viewer_dialog.h"
#include "theme_manager.h"
#include "pcb_dialog_style.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QResizeEvent>
#include <QScrollArea>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QPixmap>

#ifdef VIOSPICE_HAS_QT_PDF
#include <QtPdf/QPdfDocument>
#include <QtPdf/QPdfDocumentRenderOptions>
#endif

PdfViewerDialog::PdfViewerDialog(const QString& filePath, QWidget* parent)
    : QDialog(parent)
    , m_pdfPath(filePath)
{
    setWindowTitle(QStringLiteral("PDF Viewer"));
    resize(1000, 760);
    if (PCBTheme* theme = ThemeManager::theme()) { theme->applyToWidget(this); }

    setupUI();
    loadPdf(filePath);
}

PdfViewerDialog::~PdfViewerDialog()
{
#ifdef VIOSPICE_HAS_QT_PDF
    if (m_document) {
        disconnect(m_document, nullptr, this, nullptr);
        m_document->close();
        delete m_document;
        m_document = nullptr;
    }
#endif
}

void PdfViewerDialog::setupUI()
{
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(4, 4, 4, 4);
    mainLayout->setSpacing(4);

    QToolBar* toolbar = new QToolBar(this);
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setIconSize(QSize(16, 16));
    const QColor iconCol = ThemeManager::theme() ? ThemeManager::theme()->textColor() : QColor("#d8d8dc");

#ifdef VIOSPICE_HAS_QT_PDF
    m_document = new QPdfDocument();

    QAction* prevBtn = toolbar->addAction(QStringLiteral("< Prev"));
    connect(prevBtn, &QAction::triggered, this, [this]() {
        if (!m_document) {
            return;
        }

        if (m_currentPage > 0) {
            --m_currentPage;
            renderCurrentPage();
        }
    });

    QAction* nextBtn = toolbar->addAction(QStringLiteral("Next >"));
    connect(nextBtn, &QAction::triggered, this, [this]() {
        if (!m_document) {
            return;
        }

        if (m_currentPage + 1 < m_document->pageCount()) {
            ++m_currentPage;
            renderCurrentPage();
        }
    });

    m_pageInfoLabel = new QLabel(QStringLiteral("Page 0 of 0"), this);
    toolbar->addWidget(m_pageInfoLabel);

    toolbar->addSeparator();

    QAction* zoomOutBtn = toolbar->addAction(
        PcbDialogStyle::tintedIcon(QStringLiteral(":/icons/view_zoom_out.svg"), iconCol, 16),
        QStringLiteral("Zoom Out"));
    connect(zoomOutBtn, &QAction::triggered, this, &PdfViewerDialog::onZoomOut);

    QAction* zoomInBtn = toolbar->addAction(
        PcbDialogStyle::tintedIcon(QStringLiteral(":/icons/view_zoom_in.svg"), iconCol, 16),
        QStringLiteral("Zoom In"));
    connect(zoomInBtn, &QAction::triggered, this, &PdfViewerDialog::onZoomIn);

    QAction* fitBtn = toolbar->addAction(
        PcbDialogStyle::tintedIcon(QStringLiteral(":/icons/view_zoom_components.svg"), iconCol, 16),
        QStringLiteral("Fit Page"));
    connect(fitBtn, &QAction::triggered, this, &PdfViewerDialog::onZoomFit);

    QAction* actualBtn = toolbar->addAction(QStringLiteral("100%"));
    connect(actualBtn, &QAction::triggered, this, &PdfViewerDialog::onZoomActualSize);

    m_zoomLabel = new QLabel(QStringLiteral("Fit"), this);
    m_zoomLabel->setFixedWidth(60);
    m_zoomLabel->setAlignment(Qt::AlignCenter);
    toolbar->addWidget(m_zoomLabel);

    toolbar->addSeparator();

    QAction* openExtBtn = toolbar->addAction(QStringLiteral("Open External"));
    connect(openExtBtn, &QAction::triggered, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_pdfPath));
    });

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->setAlignment(Qt::AlignCenter);
    m_scrollArea->setBackgroundRole(QPalette::Dark);

    m_imageLabel = new QLabel(m_scrollArea);
    m_imageLabel->setAlignment(Qt::AlignCenter);
    m_imageLabel->setBackgroundRole(QPalette::Base);
    m_imageLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    m_scrollArea->setWidget(m_imageLabel);

    connect(m_document, &QPdfDocument::pageCountChanged, this, [this]() {
        if (m_currentPage >= m_document->pageCount()) {
            m_currentPage = qMax(0, m_document->pageCount() - 1);
        }

        updatePageInfo();
        renderCurrentPage();
    });

    mainLayout->addWidget(toolbar);
    mainLayout->addWidget(m_scrollArea, 1);
#else
    QAction* openExtBtn = toolbar->addAction(QStringLiteral("Open External"));
    connect(openExtBtn, &QAction::triggered, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_pdfPath));
        accept();
    });

    mainLayout->addWidget(toolbar);

    m_fallbackLabel = new QLabel(
        QStringLiteral("QtPdf is not available in this build.\nUse Open External to view the PDF."),
        this);
    m_fallbackLabel->setAlignment(Qt::AlignCenter);
    mainLayout->addWidget(m_fallbackLabel, 1);
#endif
}

void PdfViewerDialog::loadPdf(const QString& filePath)
{
    QFileInfo fi(filePath);
    if (!fi.exists()) {
        QMessageBox::warning(this,
                             QStringLiteral("PDF Viewer"),
                             QStringLiteral("File not found:\n%1").arg(filePath));
        reject();
        return;
    }

#ifdef VIOSPICE_HAS_QT_PDF
    if (!m_document) {
        reject();
        return;
    }

    const QPdfDocument::Error err = m_document->load(filePath);
    if (err != QPdfDocument::Error::None) {
        QMessageBox::warning(this,
                             QStringLiteral("PDF Viewer"),
                             QStringLiteral("Failed to load PDF:\n%1").arg(filePath));
        QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
        reject();
        return;
    }

    m_currentPage = 0;
    m_fitToWindow = true;
    m_zoomFactor = 1.0;

    setWindowTitle(QStringLiteral("PDF Viewer — %1").arg(fi.fileName()));

    updatePageInfo();
    updateZoomLabel();
    renderCurrentPage();
#else
    setWindowTitle(QStringLiteral("PDF Viewer — %1").arg(fi.fileName()));
#endif
}

void PdfViewerDialog::onZoomIn()
{
#ifdef VIOSPICE_HAS_QT_PDF
    m_fitToWindow = false;
    m_zoomFactor = qMin(m_zoomFactor * 1.2, 8.0);
    updateZoomLabel();
    renderCurrentPage();
#endif
}

void PdfViewerDialog::onZoomOut()
{
#ifdef VIOSPICE_HAS_QT_PDF
    m_fitToWindow = false;
    m_zoomFactor = qMax(m_zoomFactor / 1.2, 0.1);
    updateZoomLabel();
    renderCurrentPage();
#endif
}

void PdfViewerDialog::onZoomFit()
{
#ifdef VIOSPICE_HAS_QT_PDF
    m_fitToWindow = true;
    updateZoomLabel();
    renderCurrentPage();
#endif
}

void PdfViewerDialog::onZoomActualSize()
{
#ifdef VIOSPICE_HAS_QT_PDF
    m_fitToWindow = false;
    m_zoomFactor = 1.0;
    updateZoomLabel();
    renderCurrentPage();
#endif
}

void PdfViewerDialog::updatePageInfo()
{
#ifdef VIOSPICE_HAS_QT_PDF
    if (m_pageInfoLabel && m_document) {
        const int total = m_document->pageCount();
        const int current = total > 0 ? (m_currentPage + 1) : 0;
        m_pageInfoLabel->setText(QStringLiteral("Page %1 of %2").arg(current).arg(total));
    }
#endif
}

void PdfViewerDialog::updateZoomLabel()
{
#ifdef VIOSPICE_HAS_QT_PDF
    if (!m_zoomLabel) {
        return;
    }

    if (m_fitToWindow) {
        m_zoomLabel->setText(QStringLiteral("Fit"));
    } else {
        m_zoomLabel->setText(QStringLiteral("%1%").arg(qRound(m_zoomFactor * 100.0)));
    }
#endif
}

void PdfViewerDialog::renderCurrentPage()
{
#ifdef VIOSPICE_HAS_QT_PDF
    if (!m_document || !m_imageLabel || !m_scrollArea || m_document->pageCount() <= 0) {
        return;
    }

    const QSizeF pagePoints = m_document->pagePointSize(m_currentPage);
    if (pagePoints.isEmpty()) {
        return;
    }

    const qreal dpr = devicePixelRatioF();

    QSize logicalSize;

    if (m_fitToWindow) {
        QSize viewportSize = m_scrollArea->viewport()->size() - QSize(16, 16);
        viewportSize.setWidth(qMax(16, viewportSize.width()));
        viewportSize.setHeight(qMax(16, viewportSize.height()));

        const qreal sx = viewportSize.width() / qMax(1.0, pagePoints.width());
        const qreal sy = viewportSize.height() / qMax(1.0, pagePoints.height());
        const qreal fitScale = qMax(0.1, qMin(sx, sy));

        logicalSize = QSize(qMax(1, qRound(pagePoints.width() * fitScale)),
                            qMax(1, qRound(pagePoints.height() * fitScale)));
    } else {
        logicalSize = QSize(qMax(1, qRound(pagePoints.width() * m_zoomFactor)),
                            qMax(1, qRound(pagePoints.height() * m_zoomFactor)));
    }

    QSize pixelSize(qMax(1, qRound(logicalSize.width() * dpr)),
                    qMax(1, qRound(logicalSize.height() * dpr)));

    QPdfDocumentRenderOptions options;
    QImage image = m_document->render(m_currentPage, pixelSize, options);

    if (image.isNull()) {
        m_imageLabel->setText(QStringLiteral("Failed to render PDF page."));
        m_imageLabel->resize(logicalSize);
        return;
    }

    image.setDevicePixelRatio(dpr);

    m_imageLabel->setText(QString());
    m_imageLabel->setPixmap(QPixmap::fromImage(image));
    m_imageLabel->resize(logicalSize);
#endif
}

void PdfViewerDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);

#ifdef VIOSPICE_HAS_QT_PDF
    if (m_fitToWindow) {
        renderCurrentPage();
    }
#endif
}

