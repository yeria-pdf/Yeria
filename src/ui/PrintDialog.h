// Yeria - the print window: which pages first of all, in plain words, with a picture of what will come out.
// (The window of Windows hides the pages, and people printed whole booklets for the sake of one page.)
#pragma once

#include <QDialog>
#include <QList>

class QCheckBox;
class QComboBox;
class QLabel;
class QPrinter;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace yeria {

class PageSelector;
class PdfDocument;

class PrintDialog : public QDialog {
    Q_OBJECT
public:
    // `pages`: chosen before (in the small pictures of the pages); empty: none
    PrintDialog(PdfDocument* doc, int current, const QList<int>& pages, QWidget* parent);

    QList<int> pages() const;
    void setUp(QPrinter* printer) const;  // as it was chosen here
    bool original() const;                // the size of the document, not of the paper
    bool gray() const;
    bool windowsToo() const { return m_windows; }  // "More settings": the window of Windows comes after this one

private:
    void printerChosen();
    void refresh();

    PdfDocument* m_doc;
    QComboBox *m_printer, *m_paper, *m_sides, *m_size;
    PageSelector* m_pages;
    QSpinBox* m_copies;
    QCheckBox *m_collate, *m_gray;
    QLabel *m_said, *m_picture, *m_which;
    QToolButton *m_before, *m_after;
    QPushButton *m_print, *m_more;
    int m_shown = 0;  // of the chosen pages, the one in the picture
    bool m_windows = false;
};

}  // namespace yeria
