// Yeria - several texts side by side on one page: a page of the Talmud (the Gemara, Rashi and Tosafot around it, notes in
// the margins), narrow columns of a newspaper. The empty strips between them are found, and each text is followed down the
// page by the size of its letters and by the edge that its lines share.
// From the letters of a page (core/Layout), or from the picture of a scanned page (for reading it, core/Ocr).
#pragma once

#include <QImage>
#include <QPair>
#include <QRectF>
#include <QVector>

namespace yeria::layout {

struct LetterBox {
    double left = 0, right = 0;
    double y = 0;      // the line that it stands on
    double size = 0;   // of the font
    int word = 0;
};

struct SideText {
    QVector<QVector<int>> lines;               // from the top; the letters of each (numbers of the LetterBoxes)
    QVector<QRectF> boxes;                     // where each line stands
    QVector<QPair<double, double>> columns;    // the left and the right edge of the column there
};

// Points of a page about 600 wide. In the order in which they are read; empty: there is one text (or a table).
// `rough`: of a picture, nothing is exact. `gutter`: the middle between two plain columns, when that is what they are.
QVector<SideText> sideTexts(QVector<LetterBox> letters, bool rtl, bool rough = false, double* gutter = nullptr);

// Of a scanned page: the lines and the columns in points of the picture (`letters` are not said)
QVector<SideText> sideTexts(const QImage& page, bool rtl, double* gutter = nullptr);

}  // namespace yeria::layout
