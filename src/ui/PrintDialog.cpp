#include "ui/PrintDialog.h"

#include "app/Icons.h"
#include "app/Settings.h"
#include "core/PdfDocument.h"
#include "core/Tools.h"
#include "ui/Dialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPageSize>
#include <QPainter>
#include <QPrinter>
#include <QPrinterInfo>
#include <QPushButton>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace yeria {

PrintDialog::PrintDialog(PdfDocument* doc, int current, const QList<int>& pages, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setWindowTitle(tr("Print"));
    auto* lay = new QVBoxLayout(this);
    auto* row = new QHBoxLayout;
    lay->addLayout(row, 1);
    auto* left = new QVBoxLayout;
    row->addLayout(left, 1);

    // ---- which pages: the first thing, and large
    auto* which = new QGroupBox(tr("Which pages to print?"), this);
    auto* wl = new QVBoxLayout(which);
    m_pages = new PageSelector(doc->pageCount(), current, which, true);
    if (!pages.isEmpty()) m_pages->setRange(tools::formatPageRange(pages));
    wl->addWidget(m_pages);
    m_said = new QLabel(which);
    m_said->setWordWrap(true);
    QFont strong = m_said->font();
    strong.setBold(true);
    m_said->setFont(strong);
    wl->addWidget(m_said);
    left->addWidget(which);

    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_printer = new QComboBox(this);
    m_printer->addItems(QPrinterInfo::availablePrinterNames());
    form->addRow(tr("P&rinter:"), m_printer);
    m_copies = new QSpinBox(this);
    m_copies->setRange(1, 999);
    form->addRow(tr("&Copies:"), m_copies);
    m_collate = new QCheckBox(tr("Set after set (1, 2, 3, 1, 2, 3)"), this);
    m_collate->setChecked(true);
    form->addRow(QString(), m_collate);
    m_sides = new QComboBox(this);
    form->addRow(tr("&Sides of the paper:"), m_sides);
    m_paper = new QComboBox(this);
    form->addRow(tr("&Paper:"), m_paper);
    m_size = new QComboBox(this);
    m_size->addItems({tr("Fit to the paper"), tr("Original size")});
    form->addRow(tr("Si&ze:"), m_size);
    m_gray = new QCheckBox(tr("&Black and white"), this);
    form->addRow(QString(), m_gray);
    left->addLayout(form);
    left->addStretch();

    // ---- what will come out
    auto* right = new QVBoxLayout;
    row->addLayout(right);
    m_picture = new QLabel(this);
    m_picture->setFixedSize(300, 380);
    m_picture->setAlignment(Qt::AlignCenter);
    m_picture->setAccessibleName(tr("The page as it will be printed"));
    right->addWidget(m_picture, 0, Qt::AlignHCenter);
    auto* turn = new QHBoxLayout;
    m_before = new QToolButton(this);
    m_before->setIcon(Icons::get("chevron-up"));
    m_before->setToolTip(tr("Previous page"));
    m_before->setAccessibleName(tr("Previous page"));
    m_after = new QToolButton(this);
    m_after->setIcon(Icons::get("chevron-down"));
    m_after->setToolTip(tr("Next page"));
    m_after->setAccessibleName(tr("Next page"));
    m_which = new QLabel(this);
    turn->addStretch();
    turn->addWidget(m_before);
    turn->addWidget(m_which);
    turn->addWidget(m_after);
    turn->addStretch();
    right->addLayout(turn);
    right->addStretch();

    auto* box = new QDialogButtonBox(this);
    m_print = box->addButton(tr("Print"), QDialogButtonBox::AcceptRole);
    m_print->setIcon(Icons::get("printer"));
    m_print->setDefault(true);
    m_more = box->addButton(tr("More settings of the printer..."), QDialogButtonBox::ActionRole);
    m_more->setAutoDefault(false);
    QPushButton* cancel = box->addButton(tr("Cancel"), QDialogButtonBox::RejectRole);
    cancel->setAutoDefault(false);
    lay->addWidget(box);

    connect(box, &QDialogButtonBox::accepted, this, [this] {
        Settings::instance().raw().setValue("print/printer", m_printer->currentText());
        accept();
    });
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_more, &QPushButton::clicked, this, [this] {
        m_windows = true;
        accept();
    });
    connect(m_pages, &PageSelector::changed, this, [this] {
        m_shown = 0;
        refresh();
    });
    connect(m_before, &QToolButton::clicked, this, [this] { --m_shown, refresh(); });
    connect(m_after, &QToolButton::clicked, this, [this] { ++m_shown, refresh(); });
    connect(m_copies, &QSpinBox::valueChanged, this, [this] { refresh(); });
    connect(m_printer, &QComboBox::currentIndexChanged, this, [this] { printerChosen(); });
    connect(m_size, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
    connect(m_paper, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
    connect(m_gray, &QCheckBox::toggled, this, [this] { refresh(); });

    // the printer of the last time, or the usual one
    int at = m_printer->findText(Settings::instance().raw().value("print/printer").toString());
    if (at < 0) at = m_printer->findText(QPrinterInfo::defaultPrinterName());
    m_printer->setCurrentIndex(std::max(0, at));
    printerChosen();
    m_pages->setFocus();
}

void PrintDialog::printerChosen() {
    const QPrinterInfo info = QPrinterInfo::printerInfo(m_printer->currentText());
    m_paper->blockSignals(true);
    m_paper->clear();
    const auto sizes = info.supportedPageSizes();
    for (const QPageSize& s : sizes) m_paper->addItem(s.name(), int(s.id()));
    int at = m_paper->findText(info.defaultPageSize().name());
    if (at < 0) at = m_paper->findData(int(QPageSize::A4));
    m_paper->setCurrentIndex(std::max(0, at));
    m_paper->setEnabled(m_paper->count() > 0);
    m_paper->blockSignals(false);

    m_sides->clear();
    m_sides->addItem(tr("One side"), int(QPrinter::DuplexNone));
    const auto modes = info.supportedDuplexModes();
    if (modes.contains(QPrinter::DuplexLongSide) || modes.contains(QPrinter::DuplexAuto)) m_sides->addItem(tr("Both sides, turned like a book"), int(QPrinter::DuplexLongSide));
    if (modes.contains(QPrinter::DuplexShortSide)) m_sides->addItem(tr("Both sides, turned upwards"), int(QPrinter::DuplexShortSide));
    m_sides->setCurrentIndex(std::max(0, m_sides->findData(int(info.defaultDuplexMode()))));
    m_sides->setEnabled(m_sides->count() > 1);
    refresh();
}

QList<int> PrintDialog::pages() const {
    bool ok = false;
    const QList<int> p = m_pages->pages(&ok);
    return ok ? p : QList<int>();
}
bool PrintDialog::original() const { return m_size->currentIndex() == 1; }
bool PrintDialog::gray() const { return m_gray->isChecked(); }

void PrintDialog::refresh() {
    const QList<int> chosen = pages();
    const int copies = m_copies->value();
    m_collate->setEnabled(copies > 1 && chosen.size() > 1);
    // in words: what will really happen
    QString said;
    if (m_printer->count() == 0) said = tr("There is no printer on this computer.");
    else if (chosen.isEmpty()) said = tr("Write the numbers of the pages, for example: 23 or 5-8 or 1, 3, 7 (from 1 to %1).").arg(m_doc->pageCount());
    else if (chosen.size() == 1) said = tr("Only page %1 will be printed.").arg(chosen.first() + 1);
    else if (chosen.size() == m_doc->pageCount()) said = tr("The whole document will be printed: %1 pages.").arg(chosen.size());
    else said = tr("%1 pages will be printed: %2.").arg(chosen.size()).arg(tools::formatPageRange(chosen));
    if (copies > 1 && !chosen.isEmpty()) said += ' ' + tr("In %1 copies.").arg(copies);
    m_said->setText(said);
    m_print->setEnabled(!chosen.isEmpty() && m_printer->count() > 0);
    m_more->setEnabled(m_print->isEnabled());

    m_shown = std::clamp(m_shown, 0, std::max(0, int(chosen.size()) - 1));
    m_before->setEnabled(m_shown > 0);
    m_after->setEnabled(m_shown + 1 < chosen.size());
    if (chosen.isEmpty()) {
        m_which->clear();
        m_picture->clear();
        return;
    }
    const int page = chosen[m_shown];
    m_which->setText(tr("Page %1").arg(page + 1));
    // the paper, lying as the page does
    const QSizeF ps = m_doc->pageSize(page);
    QSizeF paper = QPageSize(QPageSize::PageSizeId(m_paper->currentData().isValid() ? m_paper->currentData().toInt() : int(QPageSize::A4))).size(QPageSize::Point);
    if (paper.isEmpty()) paper = QSizeF(595, 842);
    if ((ps.width() > ps.height()) != (paper.width() > paper.height())) paper.transpose();
    const double ratio = devicePixelRatioF();
    const QSizeF room(m_picture->width() - 12, m_picture->height() - 12);
    const double k = std::min(room.width() / paper.width(), room.height() / paper.height());
    QImage out((QSizeF(m_picture->size()) * ratio).toSize(), QImage::Format_ARGB32_Premultiplied);
    out.setDevicePixelRatio(ratio);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF sheet(QPointF((m_picture->width() - paper.width() * k) / 2, (m_picture->height() - paper.height() * k) / 2), paper * k);
    p.fillRect(sheet, Qt::white);
    p.setClipRect(sheet);
    const double z = original() ? 1.0 : std::min(paper.width() / ps.width(), paper.height() / ps.height()) * 0.97;
    const QSizeF size = ps * z * k;
    QImage img = m_doc->render(page, z * k * ratio, true);
    if (gray()) img = img.convertToFormat(QImage::Format_Grayscale8);
    p.drawImage(QRectF(sheet.center() - QPointF(size.width() / 2, size.height() / 2), size), img);
    p.setClipping(false);
    p.setPen(QPen(palette().color(QPalette::Mid), 1));
    p.drawRect(sheet);
    p.end();
    m_picture->setPixmap(QPixmap::fromImage(out));
}

void PrintDialog::setUp(QPrinter* printer) const {
    printer->setPrinterName(m_printer->currentText());
    if (m_paper->currentData().isValid()) {
        const auto sizes = QPrinterInfo::printerInfo(m_printer->currentText()).supportedPageSizes();
        if (const int i = m_paper->currentIndex(); i >= 0 && i < sizes.size()) printer->setPageSize(sizes[i]);
    }
    printer->setCopyCount(m_copies->value());
    printer->setCollateCopies(m_collate->isChecked());
    printer->setDuplex(QPrinter::DuplexMode(m_sides->currentData().toInt()));
    if (gray()) printer->setColorMode(QPrinter::GrayScale);
}

}  // namespace yeria
