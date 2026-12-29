#include "core/Convert.h"

#include "core/Compose.h"
#include "core/Epub.h"
#include "core/Layout.h"
#include "core/PdfDocument.h"

#include <QBuffer>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QSet>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStringConverter>
#include <QTemporaryDir>
#include <QTextLayout>
#include <QTextOption>
#include <QXmlStreamReader>

#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <algorithm>
#include <functional>
#include <cmath>

namespace yeria::convert {

static QString tr(const char* s) { return QCoreApplication::translate("yeria::convert", s); }

static QString xml(const QString& s) {
    QString out = s.toHtmlEscaped();
    // characters XML 1.0 does not allow
    out.removeIf([](QChar c) { return c.unicode() < 0x20 && c != '\t' && c != '\n' && c != '\r'; });
    return out;
}

// ===================================================================== PDF -> Word
namespace {

// Splits text into runs of one direction (Word wants right-to-left runs marked).
QVector<QPair<QString, bool>> directionRuns(const QString& text, bool paraRtl) {
    QVector<QPair<QString, bool>> runs;
    bool cur = paraRtl;
    QString buf;
    // "V(t) [V]": a bracket that was opened among the English words closes among them
    auto closes = [](const QString& b) {
        const qsizetype kind = QStringLiteral(")]}").indexOf(b.back());
        if (kind < 0) return false;
        const QChar open = QStringLiteral("([{")[kind];
        int depth = 0;
        for (qsizetype i = b.size() - 1; i > 0; --i) {
            if (b[i] == b.back()) ++depth;
            else if (b[i] == open && --depth == 0) return true;  // (after a letter; what opens the run was taken by the Hebrew)
        }
        return false;
    };
    for (QChar c : text) {
        const auto d = c.direction();
        const bool strongR = d == QChar::DirR || d == QChar::DirAL;
        const bool strongL = d == QChar::DirL;
        if ((strongR && !cur) || (strongL && cur)) {
            // spaces and punctuation after a run against the paragraph direction belong to the
            // paragraph direction (else Word shows them on the wrong side of an English word)
            QString carry;
            if (cur != paraRtl)
                while (!buf.isEmpty() && !buf.back().isLetterOrNumber() && !closes(buf)) {
                    carry.prepend(buf.back());
                    buf.chop(1);
                }
            if (!buf.isEmpty()) runs.push_back({buf, cur});
            if (!carry.isEmpty()) runs.push_back({carry, paraRtl});
            buf.clear();
            cur = strongR;
        }
        buf += c;
    }
    QString carry;  // (also at the end: "... of B.")
    if (cur != paraRtl)
        while (!buf.isEmpty() && !buf.back().isLetterOrNumber() && !QStringLiteral(")]}%").contains(buf.back())) {
            carry.prepend(buf.back());
            buf.chop(1);
        }
    if (!buf.isEmpty()) runs.push_back({buf, cur});
    if (!carry.isEmpty()) runs.push_back({carry, paraRtl});
    return runs;
}

// `font`, `width` (percent): of a text with a font of its own
QString runXml(const QString& text, bool rtl, bool bold, bool italic, double size, char look = 0, const QString& font = {}, int width = 100) {
    QString rpr;
    if (!font.isEmpty()) rpr += QStringLiteral("<w:rFonts w:ascii=\"%1\" w:hAnsi=\"%1\" w:cs=\"%1\"/>").arg(xml(font));
    if (bold) rpr += QStringLiteral("<w:b/><w:bCs/>");
    if (italic) rpr += QStringLiteral("<w:i/><w:iCs/>");
    if (width != 100) rpr += QStringLiteral("<w:w w:val=\"%1\"/>").arg(width);
    if (size > 0) {
        const int hp = std::max(2, int(std::lround(size * 2)));
        rpr += QStringLiteral("<w:sz w:val=\"%1\"/><w:szCs w:val=\"%1\"/>").arg(hp);
    }
    if (look & layout::Underlined) rpr += QStringLiteral("<w:u w:val=\"single\"/>");
    if (look & layout::Lowered) rpr += QStringLiteral("<w:vertAlign w:val=\"subscript\"/>");
    else if (look & layout::Raised) rpr += QStringLiteral("<w:vertAlign w:val=\"superscript\"/>");
    if (rtl) rpr += QStringLiteral("<w:rtl/>");
    return QStringLiteral("<w:r><w:rPr>%1</w:rPr><w:t xml:space=\"preserve\">%2</w:t></w:r>").arg(rpr, xml(text));
}

// The font of Rashi's letters has nothing but letters: the other signs are of the font of the text in the middle. (A run with a sign
// that its font does not have is shown whole in some other font.)
QString squareFont() {
    static const QString font = QFontDatabase::hasFamily(QStringLiteral("David")) ? QStringLiteral("David") : QStringLiteral("Times New Roman");
    return font;
}
bool ofRashi(QChar c) { return c.isSpace() || (c.unicode() >= 0x5B0 && c.unicode() <= 0x5EA); }

// A text with its bold, underlined and lowered letters
QString textXml(const QString& text, const QByteArray& look, bool rtl, bool bold, bool italic, double size, const QString& font = {}, int width = 100) {
    QString out;
    int at = 0;
    const bool known = look.size() == text.size() && !look.isEmpty();
    for (const auto& run : directionRuns(text, rtl)) {
        const int end = at + int(run.first.size());
        while (at < end) {
            int k = at + 1;
            const bool rashi = !font.isEmpty() && font == compose::rashiFont();
            while (k < end && (!known || look[k] == look[at]) && (!rashi || ofRashi(text[k]) == ofRashi(text[at]))) ++k;
            const char l = known ? look[at] : char(bold ? layout::Bold : 0);
            out += runXml(text.mid(at, k - at), run.second, (l & layout::Bold) != 0, italic, size, l, rashi && !ofRashi(text[at]) ? squareFont() : font, width);
            at = k;
        }
    }
    return out;
}

// ---- a page of several texts side by side (a page of Gemara): each is a chain of text boxes that stand where its lines stood,
// and goes on from box to box, as in the program it was written in

// A box of words on the page (points). `chain`, `link`: which text it shows, and which of its boxes it is (the first holds the words)
QString boxXml(int id, int chain, int link, const QRectF& r, const QString& content) {
    const auto emu = [](double pt) { return QString::number(qint64(std::llround(pt * 12700))); };
    const QString words = link == 0 ? QStringLiteral("<wps:txbx id=\"%1\"><w:txbxContent>").arg(chain % 60000 + 1) + content + QStringLiteral("</w:txbxContent></wps:txbx>")
                                    : QStringLiteral("<wps:linkedTxbx id=\"%1\" seq=\"%2\"/>").arg(chain % 60000 + 1).arg(link);
    return QStringLiteral("<w:r><mc:AlternateContent><mc:Choice Requires=\"wps\"><w:drawing>"
                          "<wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\" relativeHeight=\"%1\" behindDoc=\"0\" locked=\"0\" "
                          "layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>"
                          "<wp:positionH relativeFrom=\"page\"><wp:posOffset>").arg(id) + emu(r.x()) +
           QStringLiteral("</wp:posOffset></wp:positionH><wp:positionV relativeFrom=\"page\"><wp:posOffset>") + emu(r.y()) +
           QStringLiteral("</wp:posOffset></wp:positionV><wp:extent cx=\"") + emu(r.width()) + QStringLiteral("\" cy=\"") + emu(r.height()) +
           QStringLiteral("\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/><wp:wrapNone/><wp:docPr id=\"%1\" name=\"Text %1\"/><wp:cNvGraphicFramePr/>"
                          "<a:graphic><a:graphicData uri=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"><wps:wsp><wps:cNvSpPr txBox=\"1\"/>"
                          "<wps:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"").arg(id) + emu(r.width()) + QStringLiteral("\" cy=\"") + emu(r.height()) +
           QStringLiteral("\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/><a:ln><a:noFill/></a:ln></wps:spPr>") + words +
           QStringLiteral("<wps:bodyPr wrap=\"square\" lIns=\"0\" tIns=\"0\" rIns=\"0\" bIns=\"0\" anchor=\"t\" anchorCtr=\"0\"><a:noAutofit/></wps:bodyPr>"
                          "</wps:wsp></a:graphicData></a:graphic></wp:anchor></w:drawing></mc:Choice></mc:AlternateContent></w:r>");
}

// How many lines the words take, one after the other in columns of these widths (the last one goes on)
int linesOf(const QVector<const layout::Block*>& blocks, const QString& family, double size, const QVector<double>& widths, double each) {
    int n = 0;
    for (const layout::Block* b : blocks) {
        QFont f(family);
        f.setPixelSize(int(std::lround(size * 20)));  // (large, so that nothing is rounded)
        f.setHintingPreference(QFont::PreferNoHinting);
        f.setBold(b->bold && b->look.isEmpty());
        QTextLayout t(b->marker.isEmpty() ? b->text : b->marker + ' ' + b->text, f);
        QTextOption o;
        o.setTextDirection(b->rtl ? Qt::RightToLeft : Qt::LeftToRight);
        t.setTextOption(o);
        if (b->look.size() == b->text.size()) {
            const int from = int(t.text().size() - b->text.size());
            QList<QTextLayout::FormatRange> bold;
            for (int i = 0; i < b->look.size(); ++i) {
                if (!(b->look[i] & layout::Bold)) continue;
                if (!bold.isEmpty() && bold.last().start + bold.last().length == from + i) {
                    ++bold.last().length;
                    continue;
                }
                QTextLayout::FormatRange r;
                r.start = from + i;
                r.length = 1;
                r.format.setFontWeight(QFont::Bold);
                bold << r;
            }
            t.setFormats(bold);
        }
        t.beginLayout();
        for (;;) {
            QTextLine l = t.createLine();
            if (!l.isValid()) break;
            l.setLineWidth(widths[std::min(n, int(widths.size()) - 1)] * each * 20);
            ++n;
        }
        t.endLayout();
    }
    return n;
}

// The letters of one of the texts: the largest that end where they ended, `size` in half points and `width` in percent
struct Fit {
    double size = 0;
    int width = 100;
};
Fit fitText(const QVector<const layout::Block*>& blocks, const QString& family, const layout::SideShape& s) {
    QVector<double> widths;
    for (const auto& p : s.parts)
        for (int i = 0; i < p.lines; ++i) widths << p.right - p.left;
    if (widths.isEmpty()) return {s.size, 100};
    const int have = int(widths.size());
    auto fits = [&](double size, int percent) { return linesOf(blocks, family, size, widths, 0.985 * 100 / percent) <= have; };
    Fit best{std::max(3.0, std::floor(s.size * 2) / 2), 80};
    int away = 1000;
    for (double size = std::floor(std::min(s.leading * 0.98, s.size * 1.3) * 2) / 2; size >= std::max(3.0, s.size * 0.6); size -= 0.5) {
        if (!fits(size, 88)) continue;
        int low = 88, high = 106;
        while (low < high) {
            const int m = (low + high + 1) / 2;
            if (fits(size, m)) low = m;
            else high = m - 1;
        }
        if (std::abs(low - 100) < away) best = {size, low}, away = std::abs(low - 100);
        if (low >= 100) break;
    }
    return best;
}

// The page. `begin`: what its first paragraph begins with; `id`: numbers of the boxes, `rashi`: such letters are written in it
QString textsPageXml(const layout::Page& page, const QString& begin, int& id, bool* rashi, const std::function<QString(const layout::Block&, const QRectF&)>& other) {
    QString boxes, behind;
    const QString square = squareFont();
    auto paragraph = [](const layout::Block& b, const QString& font, const Fit& fit, double leading, const char* side) {
        QString ppr;
        if (b.rtl) ppr += QStringLiteral("<w:bidi/>");
        ppr += QStringLiteral("<w:spacing w:before=\"0\" w:after=\"0\" w:line=\"%1\" w:lineRule=\"exact\"/><w:jc w:val=\"%2\"/>").arg(int(std::lround(leading * 20))).arg(QLatin1String(side));
        const QString head = b.marker.isEmpty() ? QString() : b.marker + ' ';
        const QByteArray look = b.look.size() == b.text.size() && !b.look.isEmpty() ? QByteArray(int(head.size()), b.look[0]) + b.look : QByteArray();
        return QStringLiteral("<w:p><w:pPr>%1</w:pPr>").arg(ppr) + textXml(head + b.text, look, b.rtl, b.bold, false, fit.size, font, fit.width) + QStringLiteral("</w:p>");
    };
    for (int k = 0; k < page.texts.size(); ++k) {
        const layout::SideShape& s = page.texts[k];
        QVector<const layout::Block*> mine;
        bool hebrew = false;
        for (const layout::Block& b : page.blocks)
            if (b.stream == k + 1 && b.kind != layout::Block::Kind::Image && b.kind != layout::Block::Kind::Table) mine << &b, hebrew = hebrew || b.rtl;
        if (mine.isEmpty() || s.parts.isEmpty()) continue;
        QString font = square;
        if (hebrew && s.family.contains(QStringLiteral("rashi"), Qt::CaseInsensitive) && !compose::rashiFont().isEmpty()) font = compose::rashiFont(), *rashi = true;
        else if (QFontDatabase::hasFamily(s.family) && !s.family.isEmpty()) font = s.family;
        const Fit fit = fitText(mine, font, s);
        QString words;
        for (const layout::Block* b : std::as_const(mine)) words += paragraph(*b, font, fit, s.leading, b->centered && b->lines == 1 ? "center" : "both");
        const int chain = ++id;
        for (int p = 0; p < s.parts.size(); ++p) {
            const auto& part = s.parts[p];
            const double top = part.first - s.leading * 0.8;
            // (the last one has room for a line more: Word may break a line in another place)
            const double height = part.lines * s.leading + s.leading * (p + 1 == s.parts.size() ? 1.4 : 0.35);
            boxes += boxXml(p == 0 ? chain : ++id, chain, p, QRectF(part.left, top, part.right - part.left, height), words);
        }
    }
    // what is in none of them: the head of the page, notes, pictures, each where it stood
    for (const layout::Block& b : page.blocks) {
        if (b.stream > 0) continue;
        if (b.kind == layout::Block::Kind::Image) {
            behind += other(b, b.rect);
            continue;
        }
        const double leading = b.leading > 0 ? b.leading : std::max(b.rect.height(), b.size * 1.12);
        const int chain = ++id;
        if (b.kind == layout::Block::Kind::Table) {
            boxes += boxXml(chain, chain, 0, b.rect.adjusted(-6, 0, 6, 8), other(b, b.rect) + QStringLiteral("<w:p/>"));
            continue;
        }
        Fit fit{std::max(3.0, std::floor(b.size * 2) / 2), 100};
        if (b.lines == 1) {  // as wide as it was
            QFont f(square);
            f.setPixelSize(100);
            f.setBold(b.bold);
            const double width = QFontMetricsF(f).horizontalAdvance(b.marker.isEmpty() ? b.text : b.marker + ' ' + b.text) * fit.size / 100;
            if (width > 1) fit.width = std::clamp(int(std::floor(b.rect.width() / width * 100)), 60, 110);
        }
        const double more = b.lines == 1 ? b.rect.width() * 0.2 + 6 : b.rect.width() * 0.03 + 1;
        const QRectF r(b.rect.left() - (b.lines == 1 || b.centered ? more / 2 : b.rtl ? more : 0), b.lines == 1 ? b.rect.bottom() - leading * 1.05 : b.rect.top(), b.rect.width() + more, b.lines * leading + leading * 0.4);
        boxes += boxXml(chain, chain, 0, r, paragraph(b, square, fit, leading, b.lines == 1 || b.centered ? "center" : "start"));
    }
    return QStringLiteral("<w:p><w:pPr>%1<w:spacing w:before=\"0\" w:after=\"0\" w:line=\"20\" w:lineRule=\"exact\"/></w:pPr>").arg(begin) + boxes + QStringLiteral("</w:p>") + behind;
}

// A font that goes with the file: its first letters are mixed with the key, as the format asks
QByteArray mixedFont(QByteArray font, const QByteArray& key) {
    QByteArray k = QByteArray::fromHex(QByteArray(key).replace('-', ""));
    std::reverse(k.begin(), k.end());
    for (int i = 0; i < 32 && i < font.size(); ++i) font[i] = char(font[i] ^ k[i % 16]);
    return font;
}

// A picture behind the text, placed on the page where it was (a background of a designed page);
// in a paragraph of its own that takes no room.
QString backgroundXml(int id, const QString& relId, const QRectF& r) {
    const qint64 x = qint64(r.x() * 12700), y = qint64(r.y() * 12700), cx = qint64(r.width() * 12700), cy = qint64(r.height() * 12700);
    return QStringLiteral(
               "<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"20\" w:lineRule=\"exact\"/></w:pPr><w:r><w:drawing>"
               "<wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\" relativeHeight=\"0\" behindDoc=\"1\" locked=\"0\" "
               "layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>"
               "<wp:positionH relativeFrom=\"page\"><wp:posOffset>%1</wp:posOffset></wp:positionH>"
               "<wp:positionV relativeFrom=\"page\"><wp:posOffset>%2</wp:posOffset></wp:positionV>"
               "<wp:extent cx=\"%3\" cy=\"%4\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/><wp:wrapNone/>"
               "<wp:docPr id=\"%5\" name=\"Picture %5\"/><wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>"
               "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
               "<pic:pic><pic:nvPicPr><pic:cNvPr id=\"%5\" name=\"image%5.png\"/><pic:cNvPicPr/></pic:nvPicPr>"
               "<pic:blipFill><a:blip r:embed=\"%6\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
               "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%3\" cy=\"%4\"/></a:xfrm>"
               "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
               "</a:graphicData></a:graphic></wp:anchor></w:drawing></w:r></w:p>")
        .arg(x)
        .arg(y)
        .arg(cx)
        .arg(cy)
        .arg(id)
        .arg(relId);
}

// A picture beside the words of a paragraph, `dy` below its top; it moves with the paragraph.
QString besideRun(int id, const QString& relId, const QRectF& r, double dy) {
    QString x = backgroundXml(id, relId, QRectF(r.x(), 0, r.width(), r.height()));
    x.replace(QStringLiteral("behindDoc=\"1\""), QStringLiteral("behindDoc=\"0\""));
    x.replace(QStringLiteral("<wp:positionV relativeFrom=\"page\"><wp:posOffset>0<"), QStringLiteral("<wp:positionV relativeFrom=\"paragraph\"><wp:posOffset>%1<").arg(qint64(dy * 12700)));
    const qsizetype from = x.indexOf(QLatin1String("<w:r>"));
    return x.mid(from, x.lastIndexOf(QLatin1String("</w:p>")) - from);
}

QString imageRun(int id, const QString& relId, double wPt, double hPt) {
    const qint64 cx = qint64(wPt * 12700), cy = qint64(hPt * 12700);  // EMU
    return QStringLiteral(
               "<w:r><w:rPr><w:sz w:val=\"2\"/></w:rPr><w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
               "<wp:extent cx=\"%1\" cy=\"%2\"/><wp:docPr id=\"%3\" name=\"Picture %3\"/>"
               "<wp:cNvGraphicFramePr><a:graphicFrameLocks noChangeAspect=\"1\"/></wp:cNvGraphicFramePr>"
               "<a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
               "<pic:pic><pic:nvPicPr><pic:cNvPr id=\"%3\" name=\"image%3.png\"/><pic:cNvPicPr/></pic:nvPicPr>"
               "<pic:blipFill><a:blip r:embed=\"%4\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
               "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%1\" cy=\"%2\"/></a:xfrm>"
               "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>"
               "</a:graphicData></a:graphic></wp:inline></w:drawing></w:r>")
        .arg(cx)
        .arg(cy)
        .arg(id)
        .arg(relId);
}

// A cell covering grid position (row, col), or null.
const layout::TableCell* cellAt(const layout::Block& t, int row, int col, bool* starts) {
    for (const layout::TableCell& c : t.cells)
        if (row >= c.row && row < c.row + c.rowSpan && col >= c.col && col < c.col + c.colSpan) {
            if (starts) *starts = row == c.row && col == c.col;
            return &c;
        }
    return nullptr;
}

// `picture`: adds a picture to the file and gives the run that shows it
QString tableXml(const layout::Block& t, double textWidth, double indent, double body, const std::function<QString(const QImage&, double, double)>& picture) {
    double total = 0;
    for (double w : t.colWidths) total += w;
    const double scale = total > textWidth && total > 0 ? textWidth / total : 1.0;
    QVector<int> tw;
    for (double w : t.colWidths) tw << std::max(240, int(w * scale * 20));
    int sum = 0;
    for (int w : tw) sum += w;
    const QString border = t.ruled ? QStringLiteral("w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"") : QStringLiteral("w:val=\"nil\"");
    QString out = QStringLiteral("<w:tbl><w:tblPr>%1<w:tblW w:w=\"%2\" w:type=\"dxa\"/>%4<w:tblBorders>"
                                 "<w:top %3/><w:left %3/><w:bottom %3/><w:right %3/><w:insideH %3/><w:insideV %3/></w:tblBorders>"
                                 "<w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"80\" w:type=\"dxa\"/><w:right w:w=\"80\" w:type=\"dxa\"/>"
                                 "</w:tblCellMar><w:tblLook w:val=\"04A0\" w:firstRow=\"1\" w:lastRow=\"0\" w:firstColumn=\"0\" w:lastColumn=\"0\" "
                                 "w:noHBand=\"1\" w:noVBand=\"1\"/></w:tblPr><w:tblGrid>")
                      .arg(t.rtl ? QStringLiteral("<w:bidiVisual/>") : QString())
                      .arg(sum)
                      .arg(border)
                      .arg(indent > 4 && indent * 20 + sum < textWidth * 20 + 200 ? QStringLiteral("<w:tblInd w:w=\"%1\" w:type=\"dxa\"/>").arg(int(indent * 20)) : QString());
    for (int w : tw) out += QStringLiteral("<w:gridCol w:w=\"%1\"/>").arg(w);
    out += QStringLiteral("</w:tblGrid>");
    const double size = std::abs(t.size - body) < 0.6 || t.size <= 0 ? 0 : t.size;
    for (int r = 0; r < t.rows; ++r) {
        // a bold first row is the header: Word repeats it on every page
        bool header = r == 0 && t.rows > 2;
        for (const layout::TableCell& c : t.cells)
            if (c.row == 0 && !c.text.isEmpty() && !c.bold) header = false;
        out += header ? QStringLiteral("<w:tr><w:trPr><w:tblHeader/></w:trPr>") : QStringLiteral("<w:tr>");
        for (int col = 0; col < t.cols;) {
            bool starts = false;
            const layout::TableCell* c = cellAt(t, r, col, &starts);
            const int span = c ? c->colSpan : 1;
            int width = 0;
            for (int k = col; k < col + span && k < tw.size(); ++k) width += tw[k];
            QString tcPr = QStringLiteral("<w:tcW w:w=\"%1\" w:type=\"dxa\"/>").arg(width);
            if (span > 1) tcPr += QStringLiteral("<w:gridSpan w:val=\"%1\"/>").arg(span);
            if (c && c->rowSpan > 1) tcPr += starts ? QStringLiteral("<w:vMerge w:val=\"restart\"/>") : QStringLiteral("<w:vMerge/>");
            out += QStringLiteral("<w:tc><w:tcPr>%1</w:tcPr>").arg(tcPr);
            if (c && starts && !c->image.isNull()) {  // a formula
                const double k = std::min(1.0, (width / 20.0 - 9) / std::max(1.0, c->rect.width()));
                out += QStringLiteral("<w:p><w:pPr><w:spacing w:before=\"20\" w:after=\"20\"/><w:jc w:val=\"center\"/></w:pPr>") +
                       picture(c->image, c->rect.width() * k, c->rect.height() * k) + QStringLiteral("</w:p></w:tc>");
                col += span;
                continue;
            }
            const QStringList paras = c && starts ? c->text.split('\n') : QStringList{QString()};
            for (const QString& para : paras) {
                const bool rtl = c ? c->rtl : t.rtl;
                out += QStringLiteral("<w:p><w:pPr>%1<w:spacing w:before=\"20\" w:after=\"20\"/>%2</w:pPr>")
                           .arg(rtl ? QStringLiteral("<w:bidi/>") : QString(), c && c->centered ? QStringLiteral("<w:jc w:val=\"center\"/>") : QString());
                for (const auto& run : directionRuns(para, rtl)) out += runXml(run.first, run.second, c && c->bold, false, size);
                out += QStringLiteral("</w:p>");
            }
            out += QStringLiteral("</w:tc>");
            col += span;
        }
        out += QStringLiteral("</w:tr>");
    }
    return out + QStringLiteral("</w:tbl>");
}

// Writes an Office (zip) package; replaces outPath only when everything was written.
bool writePackage(const QString& outPath, const QVector<QPair<QString, QByteArray>>& files, QString* error) {
    const QString tmpPath = outPath + QStringLiteral(".part");
    {
        QZipWriter zip(tmpPath);
        if (zip.status() != QZipWriter::NoError) {
            if (error) *error = tr("Cannot write %1").arg(QDir::toNativeSeparators(outPath));
            return false;
        }
        zip.setCompressionPolicy(QZipWriter::AutoCompress);
        for (const auto& f : files) zip.addFile(f.first, f.second);
        zip.close();
        if (zip.status() != QZipWriter::NoError) {
            if (error) *error = tr("Cannot write %1").arg(QDir::toNativeSeparators(outPath));
            QFile::remove(tmpPath);
            return false;
        }
    }
    QFile::remove(outPath);
    if (!QFile::rename(tmpPath, outPath)) {
        if (error) *error = tr("Cannot write %1").arg(QDir::toNativeSeparators(outPath));
        QFile::remove(tmpPath);
        return false;
    }
    return true;
}

}  // namespace

namespace {

// Lists keep the numbers of the document: "ב." stays "ב.", and a list that begins at 4 begins at 4.
class Numbering {
public:
    // the id of the list this item belongs to (0: the marker is not of a kind Word can count)
    int listFor(const QString& marker, double indent) {
        const QString m = marker.trimmed();
        if (m.isEmpty()) return 0;
        const QChar tail = m.back();
        const QString body = m.chopped(1);
        QString format;
        int n = 0;
        if (tail != '.' && tail != ')') return bulletList(m);
        bool number = false;
        n = body.toInt(&number);
        if (number) format = QStringLiteral("decimal");
        else if (body.size() == 1 && body[0] >= 'a' && body[0] <= 'z') {
            format = QStringLiteral("lowerLetter");
            n = body[0].unicode() - 'a' + 1;
        } else if (body.size() == 1 && body[0] >= 'A' && body[0] <= 'Z') {
            format = QStringLiteral("upperLetter");
            n = body[0].unicode() - 'A' + 1;
        } else if ((n = hebrew(body)) > 0) format = QStringLiteral("hebrew1");
        if (format.isEmpty() || n <= 0) return 0;
        // the next item of a list that is still open; a list of another kind may be inside it
        for (int i = int(m_open.size()) - 1; i >= 0; --i)
            if (m_open[i].format == format && m_open[i].tail == tail && m_open[i].next == n && std::abs(m_open[i].indent - indent) < 25) {
                ++m_open[i].next;
                m_open.resize(i + 1);  // what was inside it has ended
                return m_open[i].id;
            }
        List l{int(m_lists.size()) + 1, format, tail, n, n + 1, indent};
        m_lists << l;
        for (int i = int(m_open.size()) - 1; i >= 0; --i)
            if (m_open[i].format == format && m_open[i].tail == tail) m_open.remove(i);
        m_open << l;
        return l.id;
    }
    QString xml() const {
        QString abstracts, nums;
        for (const List& l : m_lists) {
            const QString text = l.format == QLatin1String("bullet") ? QString(l.tail) : QStringLiteral("%1") + l.tail;
            abstracts += QStringLiteral("<w:abstractNum w:abstractNumId=\"") + QString::number(l.id) + QStringLiteral("\"><w:lvl w:ilvl=\"0\"><w:start w:val=\"") +
                         QString::number(l.start) + QStringLiteral("\"/><w:numFmt w:val=\"") + l.format + QStringLiteral("\"/><w:lvlText w:val=\"") + text +
                         QStringLiteral("\"/><w:lvlJc w:val=\"start\"/><w:pPr><w:ind w:start=\"567\" w:hanging=\"425\"/></w:pPr></w:lvl></w:abstractNum>");
            nums += QStringLiteral("<w:num w:numId=\"%1\"><w:abstractNumId w:val=\"%1\"/></w:num>").arg(l.id);
        }
        return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                              "<w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">") +
               abstracts + nums + QStringLiteral("</w:numbering>");
    }

private:
    struct List {
        int id;
        QString format;
        QChar tail;
        int start, next;
        double indent;
    };
    // א=1 ... י=10, יא=11 ... טו, טז, כ=20 ...
    static int hebrew(const QString& s) {
        static const QString letters = QStringLiteral("אבגדהוזחטיכלמנסעפצקרשת");
        static const int value[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 200, 300, 400};
        int sum = 0, before = 1000;
        for (QChar c : s) {
            const qsizetype i = letters.indexOf(c);
            if (i < 0 || value[i] >= before) return 0;
            before = value[i];
            sum += before;
        }
        return s.size() == 2 && before >= 10 ? 0 : sum;  // ("של" is a word)
    }
    int bulletList(const QString& m) {
        const QChar c = m[0] == '*' || m[0] == '-' || m[0].unicode() == 0x2013 || m[0].unicode() == 0x2014 ? m[0] : QChar(0x2022);
        for (const List& l : std::as_const(m_lists))
            if (l.format == QLatin1String("bullet") && l.tail == c) return l.id;
        m_lists << List{int(m_lists.size()) + 1, QStringLiteral("bullet"), c, 1, 1, 0};
        return m_lists.last().id;
    }
    QVector<List> m_lists, m_open;
};

// What stands at the top or the bottom of most pages: the header and the footer.
struct Repeated {
    QVector<layout::Block> top, bottom;
};
QString repeatKey(const layout::Block& b, int pageNumber) {
    if (b.kind == layout::Block::Kind::Image) return QStringLiteral("image %1 %2").arg(int(b.rect.width() / 6)).arg(int(b.rect.height() / 6));
    QString k = b.marker + b.text;
    // the page's own number may differ; any other number ("continued on page 3") must be the same
    const QRegularExpression own(QStringLiteral("(?<!\\d)%1(?!\\d)").arg(pageNumber));
    return k.replace(own, QStringLiteral("#"));
}
Repeated takeRepeated(QVector<layout::Page>& pages, const QList<int>& numbers) {
    Repeated out;
    if (pages.size() < 3) return out;
    for (int side = 0; side < 2; ++side) {
        auto inBand = [&](const layout::Block& b, const layout::Page& p) {
            if (b.kind == layout::Block::Kind::Table || b.background) return false;
            return side == 0 ? b.rect.bottom() < p.size.height() * 0.13 : b.rect.top() > p.size.height() * 0.87;
        };
        // at the same height on at least two thirds of the pages
        QHash<QString, int> count;
        auto keyOf = [&](const layout::Block& b, int page) { return repeatKey(b, (numbers.isEmpty() ? page : numbers.value(page)) + 1) + QStringLiteral(" @%1").arg(int(b.rect.center().y() / 12)); };
        for (int n = 0; n < pages.size(); ++n) {
            const layout::Page& p = pages[n];
            QSet<QString> here;
            for (const layout::Block& b : p.blocks)
                if (inBand(b, p)) here << keyOf(b, n);
            for (const QString& k : here) ++count[k];
        }
        QSet<QString> kept;
        for (layout::Page& p : pages)
            for (int i = int(p.blocks.size()) - 1; i >= 0; --i) {
                const layout::Block b = p.blocks[i];
                if (!inBand(b, p) || count.value(keyOf(b, int(&p - pages.data()))) * 3 < pages.size() * 2 || count.value(keyOf(b, int(&p - pages.data()))) < 3) continue;
                p.blocks.remove(i);
                const QString key = keyOf(b, int(&p - pages.data()));
                if (kept.contains(key)) continue;
                kept << key;
                layout::Block c = b;
                c.level = int(&p - pages.data());  // (the page it was on, for the page number)
                (side == 0 ? out.top : out.bottom).prepend(c);
            }
    }
    return out;
}

}  // namespace

// The whole page smaller, with all that is on it
static void resize(layout::Page& p, double k) {
    auto rect = [k](QRectF& r) { r = QRectF(r.topLeft() * k, r.size() * k); };
    p.size *= k;
    if (p.gutter > 0) p.gutter *= k;
    for (layout::Block& b : p.blocks) {
        rect(b.rect);
        rect(b.column);
        b.size *= k;
        b.leading *= k;
        for (double& w : b.colWidths) w *= k;
        for (layout::TableCell& c : b.cells) rect(c.rect);
    }
    for (layout::SideShape& t : p.texts) {
        t.size *= k;
        t.leading *= k;
        for (auto& a : t.parts) a.left *= k, a.right *= k, a.first *= k, a.last *= k;
    }
}

bool pdfToDocx(PdfDocument& doc, const QString& outPath, QString* error, const QList<int>& pages) {
    layout::Options opt;
    opt.drawings = true;
    QVector<layout::Page> laid = layout::analyze(doc, pages, opt);
    // (some scanners make pages of a metre, and Word has none larger than 56 cm: the pages become ordinary ones)
    for (const layout::Page& p : std::as_const(laid))
        if (std::max(p.size.width(), p.size.height()) > 1580) {
            double longest = 0;
            for (const layout::Page& q : std::as_const(laid)) longest = std::max({longest, q.size.width(), q.size.height()});
            for (layout::Page& q : laid) resize(q, 842 / longest);
            break;
        }
    const double body = layout::bodySize(laid) > 0 ? layout::bodySize(laid) : 11;
    QSizeF pageSize = laid.isEmpty() ? QSizeF(595, 842) : laid.first().size;
    if (pageSize.isEmpty()) pageSize = QSizeF(595, 842);
    const Repeated repeated = takeRepeated(laid, pages);

    // the margins of the document itself: as far as its text goes on nearly all the pages
    double left = 1e9, right = 1e9, top = 1e9, bottom = 1e9;
    {
        QVector<double> ls, rs, ts, bs;
        for (const layout::Page& p : std::as_const(laid)) {
            double l = 1e9, r = 1e9, t = 1e9, b = 1e9;
            for (const layout::Block& k : p.blocks) {
                if (k.background) continue;
                l = std::min(l, k.rect.left());
                r = std::min(r, p.size.width() - k.rect.right());
                t = std::min(t, k.rect.top());
                b = std::min(b, p.size.height() - k.rect.bottom());
            }
            if (l > 1e8) continue;
            ls << l;
            rs << r;
            ts << t;
            bs << b;
        }
        auto low = [](QVector<double> v) {
            if (v.isEmpty()) return 56.0;
            std::sort(v.begin(), v.end());
            return v[v.size() / 10];
        };
        left = std::clamp(low(ls), 28.0, 90.0);
        right = std::clamp(low(rs), 28.0, 90.0);
        top = std::clamp(low(ts), 34.0, 100.0);
        bottom = std::clamp(low(bs) - 30, 20.0, 60.0);  // (some room: the lines of Word do not break in the same places)
    }
    for (const QVector<layout::Block>* part : {&repeated.top, &repeated.bottom})
        for (const layout::Block& b : *part)
            if (b.kind != layout::Block::Kind::Image) {
                left = std::max(28.0, std::min(left, b.rect.left()));
                right = std::max(28.0, std::min(right, pageSize.width() - b.rect.right()));
            }
    const double textWidth = pageSize.width() - left - right;

    int rtlChars = 0, allChars = 0;
    for (const auto& p : laid)
        for (const auto& b : p.blocks) {
            allChars += b.text.size();
            if (b.rtl) rtlChars += b.text.size();
        }
    const bool docRtl = rtlChars * 2 > allChars;

    struct Media {
        QString first;      // relId
        QByteArray second;  // the file
        const char* kind;
    };
    QVector<Media> media;
    int imageId = 0;
    Numbering numbering_;
    auto addMedia = [&](const QImage& img) {
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        // (pictures come with room for transparency, also when nothing in them is transparent)
        auto seeThrough = [](const QImage& i) {
            if (!i.hasAlphaChannel()) return false;
            const QImage a = i.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < a.height(); ++y) {
                const QRgb* line = reinterpret_cast<const QRgb*>(a.constScanLine(y));
                if (std::any_of(line, line + a.width(), [](QRgb c) { return qAlpha(c) < 255; })) return true;
            }
            return false;
        };
        const bool large = img.width() * img.height() > 40000, solid = large && !seeThrough(img);
        QImage kept = solid ? img.convertToFormat(QImage::Format_RGB32) : img;
        // a scanned page (a scanner leaves a little colour in the gray)
        auto nearlyGray = [](const QImage& i) {
            int coloured = 0;
            for (int y = 0; y < i.height(); ++y) {
                const QRgb* line = reinterpret_cast<const QRgb*>(i.constScanLine(y));
                for (int x = 0; x < i.width(); ++x) {
                    const int r = qRed(line[x]), g = qGreen(line[x]), b = qBlue(line[x]);
                    coloured += std::max({r, g, b}) - std::min({r, g, b}) > 16;
                }
            }
            return coloured < i.width() * i.height() / 2000;
        };
        const bool gray = solid && nearlyGray(kept);
        if (gray) {
            kept = kept.convertToFormat(QImage::Format_Grayscale8);
            // a few shades, clean white and full black are enough for letters, and a third of the size
            for (int y = 0; y < kept.height(); ++y) {
                uchar* line = kept.scanLine(y);
                for (int x = 0; x < kept.width(); ++x) line[x] = line[x] > 225 ? 255 : line[x] < 40 ? 0 : uchar(std::min(255, (line[x] + 17) / 34 * 34));
            }
        }
        const char* kind = "png";
        QByteArray jpg;
        if (solid) {  // photographs: as JPEG, when that saves much
            QBuffer to(&jpg);
            to.open(QIODevice::WriteOnly);
            (gray ? img.convertToFormat(QImage::Format_Grayscale8) : kept).save(&to, "JPG", 85);
        }
        // (a large picture in colour is never smaller as PNG, and takes long to write)
        if (jpg.isEmpty() || gray || kept.width() * kept.height() < 400000) kept.save(&buf, "PNG");
        if (!jpg.isEmpty() && (png.isEmpty() || jpg.size() < png.size() * 0.7)) {
            png = jpg;
            kind = "jpeg";
        }
        ++imageId;
        media.push_back({QStringLiteral("rIdImg%1").arg(imageId), png, kind});
        return media.last().first;
    };
    const std::function<QString(const QImage&, double, double)> picture = [&](const QImage& img, double w, double h) {
        const QString rel = addMedia(img);
        return imageRun(imageId, rel, w, h);
    };

    // short pieces on one row ("Name:      Date:") are one paragraph, with a tab stop where each begins
    auto besideInRow = [](const layout::Block& a, const layout::Block& b) {
        if (a.kind == layout::Block::Kind::Image || a.kind == layout::Block::Kind::Table || b.kind == layout::Block::Kind::Image || b.kind == layout::Block::Kind::Table) return false;
        if (a.lines > 1 || b.lines > 1) return false;
        const double shared = std::min(a.rect.bottom(), b.rect.bottom()) - std::max(a.rect.top(), b.rect.top());
        return shared > 0.6 * std::min(a.rect.height(), b.rect.height()) && (a.rtl ? b.rect.right() < a.rect.left() : b.rect.left() > a.rect.right());
    };
    auto rowTabs = [&](const layout::Block& first, const QVector<layout::Block>& all, int next) {
        QString t;
        for (; next < all.size() && besideInRow(first, all[next]); ++next) {
            const double at = first.rtl ? pageSize.width() - right - all[next].rect.right() : all[next].rect.left() - left;
            t += QStringLiteral("<w:tab w:val=\"start\" w:pos=\"%1\"/>").arg(int(std::max(0.0, at) * 20));
        }
        return t.isEmpty() ? QString() : QStringLiteral("<w:tabs>") + t + QStringLiteral("</w:tabs>");
    };

    QString bodyXml;
    bool lastTable = false;  // Word needs a paragraph between two tables and at the end
    int boxId = 100000;
    bool rashi = false, boxes = false;
    for (int pi = 0; pi < laid.size(); ++pi) {
        bool newPage = pi > 0;  // the first paragraph of a page begins it
        if (laid[pi].streams > 1 && !laid[pi].texts.isEmpty()) {
            boxes = true;
            bodyXml += textsPageXml(laid[pi], newPage ? QStringLiteral("<w:pageBreakBefore/>") : QString(), boxId, &rashi, [&](const layout::Block& b, const QRectF& r) {
                if (b.kind == layout::Block::Kind::Table) return tableXml(b, r.width(), 0, body, picture);
                const QString rel = addMedia(b.image);
                return backgroundXml(imageId, rel, r);
            });
            lastTable = false;
            continue;
        }
        // in a page of two columns, a block stands in from the edge of its own column
        double secondLeft = 1e9, firstRight = -1e9;
        const double gutter = laid[pi].gutter;
        if (gutter > 0)
            for (const layout::Block& b : laid[pi].blocks) {
                if (b.rect.left() > gutter) secondLeft = std::min(secondLeft, b.rect.left());
                if (b.rect.right() < gutter) firstRight = std::max(firstRight, b.rect.right());
            }
        auto fromStart = [&](const layout::Block& b, bool rtl) {
            // (several texts side by side are written one after the other, over the whole width)
            if (b.stream > 0) return std::max(0.0, rtl ? b.column.right() - b.rect.right() : b.rect.left() - b.column.left());
            if (rtl) return (gutter > 0 && b.rect.right() < gutter ? firstRight : pageSize.width() - right) - b.rect.right();
            return b.rect.left() - (gutter > 0 && b.rect.left() > gutter ? secondLeft : left);
        };
        double above = top;     // where what was written so far ends, on the PDF's page
        const QVector<layout::Block>& blocks = laid[pi].blocks;
        double lowest = 0;
        for (const layout::Block& b : blocks)
            if (!b.background) lowest = std::max(lowest, b.rect.bottom());
        // a picture with words beside it belongs to the paragraph nearest to its top
        QHash<int, QVector<int>> beside;
        QSet<int> placed;
        for (int i = 0; i < blocks.size(); ++i) {
            if (blocks[i].kind != layout::Block::Kind::Image || blocks[i].background) continue;
            int best = -1;
            for (int k = 0; k < blocks.size(); ++k) {
                const layout::Block& t = blocks[k];
                if (t.kind == layout::Block::Kind::Image || t.kind == layout::Block::Kind::Table) continue;
                const double shared = std::min(t.rect.bottom(), blocks[i].rect.bottom()) - std::max(t.rect.top(), blocks[i].rect.top());
                if (shared < 0.4 * std::min(t.rect.height(), blocks[i].rect.height())) continue;
                if (t.rect.left() < blocks[i].rect.right() - 3 && t.rect.right() > blocks[i].rect.left() + 3) continue;
                if (best < 0 || std::abs(t.rect.top() - blocks[i].rect.top()) < std::abs(blocks[best].rect.top() - blocks[i].rect.top())) best = k;
            }
            // (a piece of a row that goes on another paragraph's line is not written by itself)
            if (best > 0 && besideInRow(blocks[best - 1], blocks[best])) --best;
            if (best < 0) continue;
            beside[best] << i;
            placed << i;
        }
        // a full page: the empty spaces give way, and the pictures a little, rather than two lines going
        // over to a page of their own
        const double full = (lowest - top) / std::max(1.0, pageSize.height() - top - bottom);
        const double squeeze = full > 0.9 ? 0.6 : full > 0.8 ? 0.8 : 1.0;
        const double shrink = full > 0.9 ? 0.93 : 1.0;
        for (int bi = 0; bi < blocks.size(); ++bi) {
            const layout::Block& b = blocks[bi];
            if (placed.contains(bi)) continue;
            if ((gutter > 0 || laid[pi].streams > 0) && b.rect.top() < above - body * 3) above = b.rect.top() - body * (b.stream > 0 ? 1.6 : 1);  // (the next column, the next text)
            if (b.stream > 0 && bi > 0 && blocks[bi - 1].stream == 0) above = std::max(above, b.rect.top() - body * 1.6);
            // the space above it, as it was (without what the lines themselves take)
            double gap = std::clamp(b.rect.top() - above, 0.0, pageSize.height() * 0.3) * squeeze;
            // (the room of a picture that hangs beside an earlier paragraph is not given up)
            for (int i : std::as_const(placed))
                if (blocks[i].rect.top() < b.rect.top() - 3 && blocks[i].rect.bottom() > above + 3) gap = std::max(gap, std::min(blocks[i].rect.bottom(), b.rect.top()) - above + 2);
            const QString begin = newPage ? QStringLiteral("<w:pageBreakBefore/>") : QString();
            QString spacing = QStringLiteral("<w:spacing w:before=\"%1\" w:after=\"0\"/>").arg(int(std::lround(gap * 20)));
            if (b.kind != layout::Block::Kind::Image && b.kind != layout::Block::Kind::Table) {
                const double line = b.leading > 0 ? b.leading : std::max(b.rect.height(), b.size * 1.12);
                spacing = QStringLiteral("<w:spacing w:before=\"%1\" w:after=\"0\" w:line=\"%2\" w:lineRule=\"exact\"/>").arg(int(std::lround(gap * 20))).arg(int(std::lround(line * 20)));
            }
            above = std::max(above, b.rect.bottom());
            if (b.kind == layout::Block::Kind::Table) {
                if (lastTable || newPage) bodyXml += QStringLiteral("<w:p><w:pPr>%1<w:spacing w:before=\"0\" w:after=\"0\" w:line=\"120\" w:lineRule=\"exact\"/></w:pPr></w:p>").arg(begin);
                if (gap > 3 && !lastTable && !newPage)
                    bodyXml += QStringLiteral("<w:p><w:pPr><w:spacing w:before=\"0\" w:after=\"0\" w:line=\"%1\" w:lineRule=\"exact\"/></w:pPr></w:p>").arg(int(std::lround(gap * 20)));
                bodyXml += tableXml(b, textWidth, fromStart(b, b.rtl), body, picture);
                lastTable = true;
                newPage = false;
                continue;
            }
            lastTable = false;
            if (b.kind == layout::Block::Kind::Image) {
                QImage pic = b.image;
                if (b.background) {
                    // the text over a picture becomes black in Word: a dark picture is made pale
                    // (like Word's "washout"), so the words stay readable and the design still shows
                    const QImage small = pic.scaled(64, 64, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
                    double sum = 0;
                    for (int y = 0; y < small.height(); ++y)
                        for (int x = 0; x < small.width(); ++x) sum += qGray(small.pixel(x, y));
                    const double mean = sum / (small.width() * small.height());
                    if (mean < 170) {
                        pic = pic.convertToFormat(QImage::Format_ARGB32);
                        const double keep = 0.25;  // a quarter of the picture, the rest white
                        for (int y = 0; y < pic.height(); ++y) {
                            auto* row = reinterpret_cast<QRgb*>(pic.scanLine(y));
                            for (int x = 0; x < pic.width(); ++x) {
                                const QRgb c = row[x];
                                row[x] = qRgba(int(255 - (255 - qRed(c)) * keep), int(255 - (255 - qGreen(c)) * keep),
                                               int(255 - (255 - qBlue(c)) * keep), qAlpha(c));
                            }
                        }
                    }
                    if (newPage) bodyXml += QStringLiteral("<w:p><w:pPr>%1<w:spacing w:before=\"0\" w:after=\"0\" w:line=\"20\" w:lineRule=\"exact\"/></w:pPr></w:p>").arg(begin);
                    newPage = false;
                    const QString rel = addMedia(pic);
                    bodyXml += backgroundXml(imageId, rel, b.rect);
                    above = bi == 0 ? top : above;
                    continue;
                }
                if (b.rect.width() > pageSize.width() * 0.98 && b.rect.height() > pageSize.height() * 0.98) {
                    const QString rel = addMedia(pic);
                    bodyXml += QStringLiteral("<w:p><w:pPr>%1</w:pPr></w:p>").arg(begin) + backgroundXml(imageId, rel, b.rect);
                    newPage = false;
                    continue;
                }
                // pictures side by side stay side by side, in one paragraph
                QVector<const layout::Block*> row{&b};
                double wide = b.rect.width();
                while (bi + 1 < blocks.size() && blocks[bi + 1].kind == layout::Block::Kind::Image && !blocks[bi + 1].background && !placed.contains(bi + 1)) {
                    const layout::Block& n = blocks[bi + 1];
                    const double shared = std::min(n.rect.bottom(), b.rect.bottom()) - std::max(n.rect.top(), b.rect.top());
                    const bool beside = std::all_of(row.cbegin(), row.cend(), [&](const layout::Block* o) { return o->rect.right() <= n.rect.left() + 3 || n.rect.right() <= o->rect.left() + 3; });
                    if (!beside || shared < 0.5 * std::min(n.rect.height(), b.rect.height())) break;
                    row << &n;
                    wide += n.rect.width() + 12;
                    above = std::max(above, n.rect.bottom());
                    ++bi;
                }
                std::sort(row.begin(), row.end(), [](const layout::Block* x, const layout::Block* y) { return x->rect.left() < y->rect.left(); });
                const double k = std::min(shrink, textWidth / std::max(1.0, wide));
                QString runs;
                for (const layout::Block* o : std::as_const(row)) {
                    if (!runs.isEmpty()) runs += QStringLiteral("<w:r><w:t xml:space=\"preserve\">   </w:t></w:r>");
                    runs += picture(o == &b ? pic : o->image, o->rect.width() * k, o->rect.height() * k);
                }
                layout::Block all = b;
                for (const layout::Block* o : std::as_const(row)) all.rect = all.rect.united(o->rect);
                bodyXml += QStringLiteral("<w:p><w:pPr>%1%2%3<w:rPr><w:sz w:val=\"2\"/><w:szCs w:val=\"2\"/></w:rPr></w:pPr>%4</w:p>").arg(begin, spacing, QStringLiteral("<w:ind w:left=\"%1\"/>").arg(int(std::clamp(all.rect.left() - (gutter > 0 && all.rect.left() > gutter ? secondLeft : left), 0.0, std::max(0.0, textWidth - wide * k)) * 20)), runs);
                newPage = false;
                continue;
            }
            QString ppr;
            double size = b.size;
            QString text = b.text;
            QString numbered;
            if (b.kind == layout::Block::Kind::Heading) {
                ppr += QStringLiteral("<w:pStyle w:val=\"Heading%1\"/>").arg(b.level);
            } else if (b.kind == layout::Block::Kind::ListItem) {
                const double indent = fromStart(b, b.rtl);
                const int list = numbering_.listFor(b.marker, indent);
                ppr += QStringLiteral("<w:pStyle w:val=\"ListParagraph\"/>");
                if (list > 0) numbered = QStringLiteral("<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"%1\"/></w:numPr>").arg(list);
                else text = b.marker + ' ' + text;
            }
            if (std::abs(size - body) < 0.6 && b.kind != layout::Block::Kind::Heading) size = 0;  // running text: the style's size
            ppr += begin + numbered;
            ppr += rowTabs(b, blocks, bi + 1);
            if (b.rtl) ppr += QStringLiteral("<w:bidi/>");
            ppr += spacing;
            if (b.kind == layout::Block::Kind::ListItem) {
                const double indent = std::clamp(fromStart(b, b.rtl), 0.0, textWidth * 0.5);
                ppr += QStringLiteral("<w:ind w:start=\"%1\" w:hanging=\"425\"/>").arg(int(indent * 20) + 425);
            } else if (!b.centered) {
                // text that stands in from the edge (an instruction beside its title)
                const double indent = fromStart(b, b.rtl);
                const bool row = bi + 1 < blocks.size() && besideInRow(b, blocks[bi + 1]);
                const int start = indent > 18 && indent < textWidth * 0.8 ? int(indent * 20) : 0;
                if (start || row || b.lines == 1) ppr += QStringLiteral("<w:ind w:start=\"%1\" w:end=\"%2\"/>").arg(start).arg(row || b.lines == 1 ? -400 : 0);
            }
            if (b.centered) ppr += QStringLiteral("<w:jc w:val=\"center\"/>");
            const bool boldStart = !b.look.isEmpty() && (b.look[0] & layout::Bold);
            if (b.kind == layout::Block::Kind::ListItem && boldStart) ppr += QStringLiteral("<w:rPr><w:b/><w:bCs/></w:rPr>");  // (its number too)
            bodyXml += QStringLiteral("<w:p><w:pPr>%1</w:pPr>").arg(ppr);
            for (int i : beside.value(bi)) {
                const QString rel = addMedia(blocks[i].image);
                bodyXml += besideRun(imageId, rel, blocks[i].rect, blocks[i].rect.top() - b.rect.top() + gap);  // (Word counts from above the space before)
            }
            bodyXml += textXml(text, b.look, b.rtl, b.bold, b.italic, size);
            while (bi + 1 < blocks.size() && besideInRow(b, blocks[bi + 1])) {
                const layout::Block& n = blocks[++bi];
                bodyXml += QStringLiteral("<w:r><w:tab/></w:r>") + textXml(n.marker.isEmpty() ? n.text : n.marker + ' ' + n.text, n.marker.isEmpty() ? n.look : QByteArray(), b.rtl, n.bold, n.italic, std::abs(n.size - body) < 0.6 ? 0 : n.size);
                above = std::max(above, n.rect.bottom());
            }
            bodyXml += QStringLiteral("</w:p>");
            newPage = false;
        }
        if (newPage) bodyXml += QStringLiteral("<w:p><w:pPr><w:pageBreakBefore/></w:pPr></w:p>");  // an empty page
    }
    if (lastTable) bodyXml += QStringLiteral("<w:p/>");

    // ---- header and footer
    const QString partNs = QStringLiteral(
        "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
        "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
        "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"");
    const int bodyImages = int(media.size());
    auto partXml = [&](const char* tag, const QVector<layout::Block>& blocks) {
        QString x;
        int lastText = -1;
        for (int i = 0; i < blocks.size(); ++i) {
            const layout::Block& b = blocks[i];
            if (b.kind == layout::Block::Kind::Image) {
                const QString rel = addMedia(b.image);
                x += backgroundXml(imageId, rel, b.rect);
                continue;
            }
            const bool goesOn = lastText >= 0 && besideInRow(blocks[lastText], b);
            const bool rtl = goesOn ? blocks[lastText].rtl : b.rtl;
            const QString pageNumber = QString::number((pages.isEmpty() ? b.level : pages.value(b.level)) + 1);
            QString text = b.marker.isEmpty() ? b.text : b.marker + ' ' + b.text;
            if (goesOn) x.chop(6);  // "</w:p>"
            else lastText = i;
            if (goesOn) x += QStringLiteral("<w:r><w:tab/></w:r>");
            else {
                const double indent = std::max(0.0, b.rtl ? pageSize.width() - right - b.rect.right() : b.rect.left() - left);
                x += QStringLiteral("<w:p><w:pPr>%1%2<w:spacing w:before=\"0\" w:after=\"0\"/>%3</w:pPr>")
                         .arg(rowTabs(b, blocks, i + 1), b.rtl ? QStringLiteral("<w:bidi/>") : QString(), b.centered ? QStringLiteral("<w:jc w:val=\"center\"/>") : QStringLiteral("<w:ind w:start=\"%1\" w:end=\"-500\"/>").arg(int(indent * 20)));
            }
            // the page's own number counts by itself
            static const QRegularExpression digits(QStringLiteral("\\d+"));
            int at = -1, len = 0;
            for (auto it = digits.globalMatch(text); it.hasNext();) {
                const auto m = it.next();
                if (m.captured() == pageNumber) {
                    at = int(m.capturedStart());
                    len = int(m.capturedLength());
                }
            }
            auto words = [&](const QString& t) {
                for (const auto& run : directionRuns(t, rtl)) x += runXml(run.first, run.second, b.bold, b.italic, b.size);
            };
            if (at >= 0) {
                words(text.left(at));
                x += QStringLiteral("<w:fldSimple w:instr=\" PAGE \"><w:r><w:rPr><w:sz w:val=\"%1\"/><w:szCs w:val=\"%1\"/></w:rPr><w:t>%2</w:t></w:r></w:fldSimple>")
                         .arg(int(std::lround(b.size * 2)))
                         .arg(pageNumber);
                words(text.mid(at + len));
            } else words(text);
            x += QStringLiteral("</w:p>");
        }
        return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:") + QLatin1String(tag) + ' ' + partNs + '>' + x + QStringLiteral("</w:") + QLatin1String(tag) + '>';
    };
    const QString headerXml = repeated.top.isEmpty() ? QString() : partXml("hdr", repeated.top);
    const int headerImages = int(media.size());
    const QString footerXml = repeated.bottom.isEmpty() ? QString() : partXml("ftr", repeated.bottom);
    const int twW = int(pageSize.width() * 20), twH = int(pageSize.height() * 20);
    auto tw = [](double pt) { return QString::number(int(std::lround(pt * 20))); };
    double headerAt = 20, footerAt = 20;
    if (!repeated.top.isEmpty()) headerAt = std::clamp(repeated.top.first().rect.top(), 10.0, 60.0);
    for (const layout::Block& b : repeated.bottom) footerAt = std::clamp(pageSize.height() - b.rect.bottom(), 10.0, 60.0);
    const QString sect = QStringLiteral("<w:sectPr>") + (headerXml.isEmpty() ? QString() : QStringLiteral("<w:headerReference w:type=\"default\" r:id=\"rIdHeader\"/>")) +
                         (footerXml.isEmpty() ? QString() : QStringLiteral("<w:footerReference w:type=\"default\" r:id=\"rIdFooter\"/>")) +
                         QStringLiteral("<w:pgSz w:w=\"%1\" w:h=\"%2\"/>").arg(twW).arg(twH) + QStringLiteral("<w:pgMar w:top=\"") + tw(top) + QStringLiteral("\" w:right=\"") + tw(right) +
                         QStringLiteral("\" w:bottom=\"") + tw(bottom) + QStringLiteral("\" w:left=\"") + tw(left) + QStringLiteral("\" w:header=\"") + tw(headerAt) +
                         QStringLiteral("\" w:footer=\"") + tw(footerAt) + QStringLiteral("\" w:gutter=\"0\"/>") + (docRtl ? QStringLiteral("<w:bidi/>") : QString()) +
                         QStringLiteral("</w:sectPr>");

    const QString ns = QStringLiteral(
        "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
        "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" "
        "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
        "xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\" "
        "xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\" "
        "xmlns:wps=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"");
    const QString document = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:document %1><w:body>%2%3</w:body></w:document>")
                                 .arg(ns, bodyXml, sect);

    const int bodyHp = int(std::lround(body * 2));
    // the font most of the text is in, when this computer has it (else one close to it)
    QString font = docRtl || rtlChars * 5 > allChars ? QStringLiteral("Arial") : QStringLiteral("Calibri");
    {
        QHash<QString, int> all;
        for (const layout::Page& p : std::as_const(laid))
            for (auto it = p.fonts.cbegin(); it != p.fonts.cend(); ++it) all[it.key()] += it.value();
        int most = 0;
        QString name;
        for (auto it = all.cbegin(); it != all.cend(); ++it)
            if (it.value() > most) {
                most = it.value();
                name = it.key();
            }
        if (!name.isEmpty() && QFontDatabase::hasFamily(name)) font = name;
    }
    // another font than the document's is wider or narrower: its letters are drawn a little closer, so
    // that lines and pages break where they did
    int letterWidth = 100;
    {
        QVector<double> ratio;
        for (const layout::Page& p : std::as_const(laid))
            for (const layout::Block& b : p.blocks) {
                if (b.lines != 1 || b.text.size() < 18 || b.size <= 0 || b.kind == layout::Block::Kind::Image || b.kind == layout::Block::Kind::Table) continue;
                QFont f(font);
                f.setPixelSize(100);
                f.setBold(b.bold);
                const double width = QFontMetricsF(f).horizontalAdvance((b.marker.isEmpty() ? QString() : b.marker + ' ') + b.text) * b.size / 100;
                if (width > 10) ratio << b.rect.width() / width;
            }
        if (ratio.size() >= 5) {
            std::sort(ratio.begin(), ratio.end());
            letterWidth = std::clamp(int(std::floor(ratio[ratio.size() / 2] * 100)), 82, 104);
            if (letterWidth >= 98) letterWidth = 100;
        }
    }
    auto heading = [&](int level, double factor) {
        return QStringLiteral("<w:style w:type=\"paragraph\" w:styleId=\"Heading%1\"><w:name w:val=\"heading %1\"/><w:basedOn w:val=\"Normal\"/>"
                              "<w:next w:val=\"Normal\"/><w:qFormat/><w:pPr>"
                              "<w:outlineLvl w:val=\"%2\"/></w:pPr><w:rPr><w:b/><w:bCs/><w:sz w:val=\"%3\"/><w:szCs w:val=\"%3\"/></w:rPr></w:style>")
            .arg(level)
            .arg(level - 1)
            .arg(int(std::lround(bodyHp * factor)));
    };
    const QString styles =
        QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                       "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
                       "<w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"%1\" w:hAnsi=\"%1\" w:cs=\"%1\" w:eastAsia=\"%1\"/>"
                       "%6<w:sz w:val=\"%2\"/><w:szCs w:val=\"%2\"/><w:lang w:val=\"en-US\" w:bidi=\"he-IL\"/></w:rPr></w:rPrDefault>"
                       "<w:pPrDefault><w:pPr><w:spacing w:after=\"0\" w:line=\"247\" w:lineRule=\"auto\"/></w:pPr></w:pPrDefault></w:docDefaults>"
                       "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/><w:qFormat/></w:style>"
                       "%3%4%5"
                       "<w:style w:type=\"paragraph\" w:styleId=\"ListParagraph\"><w:name w:val=\"List Paragraph\"/><w:basedOn w:val=\"Normal\"/>"
                       "<w:pPr><w:ind w:start=\"720\"/><w:contextualSpacing/></w:pPr></w:style>"
                       "</w:styles>")
            .arg(font)
            .arg(bodyHp)
            .arg(heading(1, 1.8), heading(2, 1.45), heading(3, 1.2), letterWidth == 100 ? QString() : QStringLiteral("<w:w w:val=\"%1\"/>").arg(letterWidth));
    const QString numbering = numbering_.xml();
    QString docRels = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rIdStyles\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "<Relationship Id=\"rIdNum\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/>");
    if (!headerXml.isEmpty()) docRels += QStringLiteral("<Relationship Id=\"rIdHeader\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/header\" Target=\"header1.xml\"/>");
    if (!footerXml.isEmpty()) docRels += QStringLiteral("<Relationship Id=\"rIdFooter\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer\" Target=\"footer1.xml\"/>");
    auto imageRels = [&](int from, int to) {
        QString r;
        for (int i = from; i < to; ++i)
            r += QStringLiteral("<Relationship Id=\"%1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/image\" "
                                "Target=\"media/image%2.%3\"/>")
                     .arg(media[i].first)
                     .arg(i + 1)
                     .arg(QLatin1String(media[i].kind));
        return r;
    };
    if (boxes)
        docRels += QStringLiteral("<Relationship Id=\"rIdSettings\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings\" Target=\"settings.xml\"/>"
                                  "<Relationship Id=\"rIdFonts\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/fontTable\" Target=\"fontTable.xml\"/>");
    docRels += imageRels(0, bodyImages) + QStringLiteral("</Relationships>");
    auto partRels = [&](int from, int to) {
        return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">") +
               imageRels(from, to) + QStringLiteral("</Relationships>");
    };
    QString contentTypes = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Default Extension=\"png\" ContentType=\"image/png\"/><Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>"
        "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
        "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
        "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>"
        "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>"
        "</Types>");
    for (const char* part : {"header", "footer"})
        if (!(part[0] == 'h' ? headerXml : footerXml).isEmpty())
            contentTypes.replace(QStringLiteral("</Types>"), QStringLiteral("<Override PartName=\"/word/%11.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.%1+xml\"/></Types>")
                                                                 .replace(QStringLiteral("%1"), QLatin1String(part)));
    if (boxes)
        contentTypes.replace(QStringLiteral("</Types>"), QStringLiteral("<Default Extension=\"odttf\" ContentType=\"application/vnd.openxmlformats-officedocument.obfuscatedFont\"/>"
                                                                        "<Override PartName=\"/word/settings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml\"/>"
                                                                        "<Override PartName=\"/word/fontTable.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.fontTable+xml\"/></Types>"));
    const QString rootRels = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
        "</Relationships>");
    const QString title = doc.metadata(QStringLiteral("Title"));
    const QString core = QStringLiteral(
                             "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                             "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
                             "xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>%1</dc:title><dc:creator>Yeria</dc:creator></cp:coreProperties>")
                             .arg(xml(title));

    QVector<QPair<QString, QByteArray>> files{
        {QStringLiteral("[Content_Types].xml"), contentTypes.toUtf8()},
        {QStringLiteral("_rels/.rels"), rootRels.toUtf8()},
        {QStringLiteral("docProps/core.xml"), core.toUtf8()},
        {QStringLiteral("word/document.xml"), document.toUtf8()},
        {QStringLiteral("word/styles.xml"), styles.toUtf8()},
        {QStringLiteral("word/numbering.xml"), numbering.toUtf8()},
        {QStringLiteral("word/_rels/document.xml.rels"), docRels.toUtf8()},
    };
    if (!headerXml.isEmpty()) {
        files.push_back({QStringLiteral("word/header1.xml"), headerXml.toUtf8()});
        files.push_back({QStringLiteral("word/_rels/header1.xml.rels"), partRels(bodyImages, headerImages).toUtf8()});
    }
    if (!footerXml.isEmpty()) {
        files.push_back({QStringLiteral("word/footer1.xml"), footerXml.toUtf8()});
        files.push_back({QStringLiteral("word/_rels/footer1.xml.rels"), partRels(headerImages, int(media.size())).toUtf8()});
    }
    if (boxes) {
        // the letters of Rashi go with the file: hardly any computer has them
        QString fonts, fontRels;
        if (rashi && compose::rashiFont() == QStringLiteral("Yeria Rashi")) {
            const char* keys[] = {"6F1C2A70-5B1E-4C0D-9E53-2D7A41C8B301", "6F1C2A70-5B1E-4C0D-9E53-2D7A41C8B302"};
            const char* names[] = {"Regular", "Bold"};
            for (int i = 0; i < 2; ++i) {
                QFile f(QStringLiteral(":/fonts/YeriaRashi-%1.ttf").arg(QLatin1String(names[i])));
                if (!f.open(QIODevice::ReadOnly)) continue;
                files.push_back({QStringLiteral("word/fonts/font%1.odttf").arg(i + 1), mixedFont(f.readAll(), keys[i])});
                fonts += QStringLiteral("<w:embed%1 r:id=\"rId%2\" w:fontKey=\"{%3}\"/>").arg(QLatin1String(names[i])).arg(i + 1).arg(QLatin1String(keys[i]));
                fontRels += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/font\" Target=\"fonts/font%1.odttf\"/>").arg(i + 1);
            }
            fonts = QStringLiteral("<w:font w:name=\"Yeria Rashi\"><w:altName w:val=\"Guttman Rashi\"/><w:charset w:val=\"B1\"/><w:family w:val=\"auto\"/><w:pitch w:val=\"variable\"/>") + fonts + QStringLiteral("</w:font>");
        }
        const QString head = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n");
        files.push_back({QStringLiteral("word/fontTable.xml"), (head + QStringLiteral("<w:fonts xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">") + fonts + QStringLiteral("</w:fonts>")).toUtf8()});
        files.push_back({QStringLiteral("word/_rels/fontTable.xml.rels"), (head + QStringLiteral("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">") + fontRels + QStringLiteral("</Relationships>")).toUtf8()});
        files.push_back({QStringLiteral("word/settings.xml"), (head + QStringLiteral("<w:settings xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">") + (fonts.isEmpty() ? QString() : QStringLiteral("<w:embedTrueTypeFonts/>")) +
                                                               QStringLiteral("<w:compat><w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat></w:settings>")).toUtf8()});
    }
    for (int i = 0; i < media.size(); ++i) files.push_back({QStringLiteral("word/media/image%1.%2").arg(i + 1).arg(QLatin1String(media[i].kind)), media[i].second});
    return writePackage(outPath, files, error);
}

// ===================================================================== PDF -> Excel
namespace {

QString columnName(int c) {  // 0 -> A, 26 -> AA
    QString s;
    for (++c; c > 0; c = (c - 1) / 26) s.prepend(QChar('A' + (c - 1) % 26));
    return s;
}

// "1,234.50" -> 1234.5 shown as "#,##0.00"; keeps codes with leading zeros (phone numbers,
// ID numbers) as text. format: 0 = general, else 1 + thousands * 5 + decimals (see numberFormats)
bool cellNumber(const QString& text, QString* value, int* format) {
    QString t = text.trimmed();
    static const QRegularExpression re(QStringLiteral("^-?(\\d{1,3}(,\\d{3})+|\\d+)(\\.\\d+)?$"));
    if (t.isEmpty() || t.size() > 15 || !re.match(t).hasMatch()) return false;
    const bool thousands = t.contains(',');
    t.remove(',');
    const QString digits = t.startsWith('-') ? t.mid(1) : t;
    if (digits.size() > 1 && digits.startsWith('0') && !digits.startsWith(QLatin1String("0."))) return false;
    const int dot = t.indexOf('.');
    const int decimals = dot < 0 ? 0 : std::min(4, int(t.size() - dot - 1));
    *value = t;
    *format = !thousands && decimals == 0 ? 0 : 1 + (thousands ? 5 : 0) + decimals;
    return true;
}

// number formats 1..10 (custom ids 164..173): plain or with thousands, 0..4 decimals
QString numberFormats() {
    QString out = QStringLiteral("<numFmts count=\"10\">");
    for (int k = 0; k < 10; ++k) {
        QString code = k >= 5 ? QStringLiteral("#,##0") : QStringLiteral("0");
        if (k % 5) code += '.' + QString(k % 5, '0');
        out += QStringLiteral("<numFmt numFmtId=\"%1\" formatCode=\"%2\"/>").arg(164 + k).arg(code);
    }
    return out + QStringLiteral("</numFmts>");
}

// cell styles: index = format * 8 + (bold 1, wrapped 2, borders 4)
QString cellFormats() {
    QString out = QStringLiteral("<cellXfs count=\"88\">");
    for (int i = 0; i < 88; ++i) {
        const int fmt = i / 8, flags = i % 8;
        QString attrs = QStringLiteral("numFmtId=\"%1\" fontId=\"%2\" fillId=\"0\" borderId=\"%3\" xfId=\"0\"")
                            .arg(fmt ? 163 + fmt : 0)
                            .arg(flags & 1 ? 1 : 0)
                            .arg(flags & 4 ? 1 : 0);
        if (fmt) attrs += QStringLiteral(" applyNumberFormat=\"1\"");
        if (flags & 1) attrs += QStringLiteral(" applyFont=\"1\"");
        if (flags & 4) attrs += QStringLiteral(" applyBorder=\"1\"");
        out += flags & 2 ? QStringLiteral("<xf %1 applyAlignment=\"1\"><alignment wrapText=\"1\" vertical=\"top\"/></xf>").arg(attrs)
                         : QStringLiteral("<xf %1/>").arg(attrs);
    }
    return out + QStringLiteral("</cellXfs>");
}

bool sameColumns(const layout::Block& a, const layout::Block& b) {
    if (a.cols != b.cols || a.colWidths.size() != b.colWidths.size()) return false;
    for (int i = 0; i < a.colWidths.size(); ++i)
        if (std::abs(a.colWidths[i] - b.colWidths[i]) > 6) return false;
    return true;
}

QStringList rowTexts(const layout::Block& t, int row) {
    QStringList out;
    for (int c = 0; c < t.cols; ++c) {
        bool starts = false;
        const layout::TableCell* cell = cellAt(t, row, c, &starts);
        out << (cell && starts ? cell->text : QString());
    }
    return out;
}

}  // namespace

bool pdfToXlsx(PdfDocument& doc, const QString& outPath, QString* error, const QList<int>& pages, int* tableCount) {
    layout::Options opt;
    opt.images = false;
    const QVector<layout::Page> laid = layout::analyze(doc, pages, opt);
    // a table that goes on over the next page continues on the same sheet (its repeated header dropped)
    struct Sheet {
        QVector<layout::Block> parts;
        bool rtl = false;
    };
    QVector<Sheet> sheets;
    // (page headers, footers and page numbers around it do not count: only real text does)
    auto isText = [](const layout::Block& x) { return x.kind != layout::Block::Kind::Table && x.text.size() > 40; };
    bool tableEndsPage = false;  // nothing but a table at the end of the previous page
    for (const layout::Page& p : laid) {
        bool textBefore = false;
        for (const layout::Block& b : p.blocks) {
            if (b.kind != layout::Block::Kind::Table) {
                textBefore = textBefore || isText(b);
                continue;
            }
            if (!sheets.isEmpty() && tableEndsPage && !textBefore && sameColumns(sheets.last().parts.last(), b)) sheets.last().parts.push_back(b);
            else sheets.push_back({{b}, b.rtl});
            tableEndsPage = false;
            textBefore = true;  // a second table on the page starts its own sheet
        }
        int last = -1;
        for (int i = 0; i < p.blocks.size(); ++i)
            if (p.blocks[i].kind == layout::Block::Kind::Table || isText(p.blocks[i])) last = i;
        tableEndsPage = last >= 0 && p.blocks[last].kind == layout::Block::Kind::Table;
    }
    const int found = sheets.size();
    if (tableCount) *tableCount = found;
    if (sheets.isEmpty()) {
        // no tables: every piece of text on its own row
        layout::Block t;
        t.kind = layout::Block::Kind::Table;
        t.cols = 1;
        t.colWidths = {400};
        int rtl = 0, all = 0;
        for (const layout::Page& p : laid)
            for (const layout::Block& b : p.blocks) {
                if (b.text.isEmpty()) continue;
                layout::TableCell c;
                c.row = t.rows++;
                c.text = b.text;
                c.bold = b.kind == layout::Block::Kind::Heading;
                c.rtl = b.rtl;
                all += b.text.size();
                if (b.rtl) rtl += b.text.size();
                t.cells.push_back(c);
            }
        t.rtl = rtl * 2 > all;
        sheets.push_back({{t}, t.rtl});
    }

    QVector<QPair<QString, QByteArray>> files;
    QString wbSheets, wbRels, types;
    for (int si = 0; si < sheets.size(); ++si) {
        const Sheet& sh = sheets[si];
        const layout::Block& first = sh.parts.first();
        QString data, merges;
        int outRow = 0;
        QStringList header;
        for (int pi = 0; pi < sh.parts.size(); ++pi) {
            const layout::Block& t = sh.parts[pi];
            for (int r = 0; r < t.rows; ++r) {
                const QStringList texts = rowTexts(t, r);
                if (pi == 0 && r == 0) header = texts;
                else if (pi > 0 && r == 0 && texts == header) continue;  // the header again on the next page
                QString cells;
                for (int col = 0; col < t.cols; ++col) {
                    bool starts = false;
                    const layout::TableCell* c = cellAt(t, r, col, &starts);
                    if (!c || (!starts && !t.ruled)) continue;
                    const QString ref = columnName(col) + QString::number(outRow + 1);
                    const QString border = t.ruled ? QStringLiteral(" s=\"4\"") : QString();
                    if (!starts) {  // covered by a merged cell: only its border
                        cells += QStringLiteral("<c r=\"%1\"%2/>").arg(ref, border);
                        continue;
                    }
                    if (c->rowSpan > 1 || c->colSpan > 1)
                        merges += QStringLiteral("<mergeCell ref=\"%1:%2\"/>").arg(ref, columnName(col + c->colSpan - 1) + QString::number(outRow + c->rowSpan));
                    if (c->text.isEmpty()) {
                        if (t.ruled) cells += QStringLiteral("<c r=\"%1\"%2/>").arg(ref, border);
                        continue;
                    }
                    QString num;
                    int format = 0;
                    const bool number = cellNumber(c->text, &num, &format);
                    const int style = (number ? format * 8 : 0) + (c->bold ? 1 : 0) + (c->text.contains('\n') ? 2 : 0) + (t.ruled ? 4 : 0);
                    const QString s = style ? QStringLiteral(" s=\"%1\"").arg(style) : QString();
                    if (number) cells += QStringLiteral("<c r=\"%1\"%2><v>%3</v></c>").arg(ref, s, num);
                    else
                        cells += QStringLiteral("<c r=\"%1\"%2 t=\"inlineStr\"><is><t xml:space=\"preserve\">%3</t></is></c>").arg(ref, s, xml(c->text));
                }
                data += QStringLiteral("<row r=\"%1\">%2</row>").arg(outRow + 1).arg(cells);
                ++outRow;
            }
        }
        QString cols;
        for (int c = 0; c < first.colWidths.size(); ++c) {
            // Excel widths are in characters of about 5.25 points
            const double w = std::clamp(first.colWidths[c] / 5.25 + 1, 6.0, 80.0);
            cols += QStringLiteral("<col min=\"%1\" max=\"%1\" width=\"%2\" customWidth=\"1\"/>").arg(c + 1).arg(w, 0, 'f', 1);
        }
        const QString sheetXml =
            QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                           "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                           "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                           "<sheetPr><pageSetUpPr fitToPage=\"1\"/></sheetPr>"
                           "<sheetViews><sheetView workbookViewId=\"0\"%1/></sheetViews><sheetFormatPr defaultRowHeight=\"15\"/>"
                           "<cols>%2</cols><sheetData>%3</sheetData>%4"
                           "<pageMargins left=\"0.5\" right=\"0.5\" top=\"0.6\" bottom=\"0.6\" header=\"0.3\" footer=\"0.3\"/>"
                           "<pageSetup paperSize=\"9\" fitToWidth=\"1\" fitToHeight=\"0\"/></worksheet>")
                .arg(sh.rtl ? QStringLiteral(" rightToLeft=\"1\"") : QString(), cols, data,
                     merges.isEmpty() ? QString() : QStringLiteral("<mergeCells>%1</mergeCells>").arg(merges));
        files.push_back({QStringLiteral("xl/worksheets/sheet%1.xml").arg(si + 1), sheetXml.toUtf8()});
        const QString name = found == 0 ? tr("Text") : tr("Table %1").arg(si + 1);
        wbSheets += QStringLiteral("<sheet name=\"%1\" sheetId=\"%2\" r:id=\"rId%2\"/>").arg(xml(name)).arg(si + 1);
        wbRels += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
                                 "Target=\"worksheets/sheet%1.xml\"/>")
                      .arg(si + 1);
        types += QStringLiteral("<Override PartName=\"/xl/worksheets/sheet%1.xml\" "
                                "ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>")
                     .arg(si + 1);
    }
    const int styleRel = sheets.size() + 1;
    wbRels += QStringLiteral("<Relationship Id=\"rId%1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>")
                  .arg(styleRel);
    files.push_back({QStringLiteral("[Content_Types].xml"),
                     QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                    "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                                    "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
                                    "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
                                    "%1</Types>")
                         .arg(types)
                         .toUtf8()});
    files.push_back({QStringLiteral("_rels/.rels"),
                     QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                       "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                       "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
                                       "Target=\"xl/workbook.xml\"/></Relationships>")});
    files.push_back({QStringLiteral("xl/workbook.xml"),
                     QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                    "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                                    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                                    "<bookViews><workbookView/></bookViews><sheets>%1</sheets></workbook>")
                         .arg(wbSheets)
                         .toUtf8()});
    files.push_back({QStringLiteral("xl/_rels/workbook.xml.rels"),
                     QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">%1</Relationships>")
                         .arg(wbRels)
                         .toUtf8()});
    // styles: number format * 8 + (bold 1, wrapped 2, borders 4 for a table drawn with lines)
    files.push_back({QStringLiteral("xl/styles.xml"),
                     QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                    "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">%1"
                                    "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Arial\"/></font>"
                                    "<font><b/><sz val=\"11\"/><name val=\"Arial\"/></font></fonts>"
                                    "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
                                    "<borders count=\"2\"><border><left/><right/><top/><bottom/><diagonal/></border>"
                                    "<border><left style=\"thin\"><color auto=\"1\"/></left><right style=\"thin\"><color auto=\"1\"/></right>"
                                    "<top style=\"thin\"><color auto=\"1\"/></top><bottom style=\"thin\"><color auto=\"1\"/></bottom><diagonal/></border></borders>"
                                    "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>%2"
                                    "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>")
                         .arg(numberFormats(), cellFormats())
                         .toUtf8()});
    return writePackage(outPath, files, error);
}

// ===================================================================== Markdown helpers
namespace {

QString mdEscapeStart(const QString& line) {
    // keep running text from turning into Markdown syntax
    static const QRegularExpression re(QStringLiteral("^(#{1,6}\\s|>|[-+*]\\s|\\d+[.)]\\s|={3,}|-{3,})"));
    return re.match(line).hasMatch() ? QLatin1Char('\\') + line : line;
}

QString mdCell(QString s) {
    s.replace('|', QLatin1String("\\|"));
    s.replace('\n', QLatin1String("<br>"));
    return s.trimmed();
}

QString mdTable(const QVector<QStringList>& rows) {
    if (rows.isEmpty()) return {};
    int cols = 0;
    for (const auto& r : rows) cols = std::max(cols, int(r.size()));
    if (cols == 0) return {};
    QString out;
    for (int i = 0; i < rows.size(); ++i) {
        QStringList cells;
        for (int c = 0; c < cols; ++c) cells << mdCell(c < rows[i].size() ? rows[i][c] : QString());
        out += QStringLiteral("| ") + cells.join(QStringLiteral(" | ")) + QStringLiteral(" |\n");
        if (i == 0) {
            QStringList sep;
            for (int c = 0; c < cols; ++c) sep << QStringLiteral("---");
            out += QStringLiteral("| ") + sep.join(QStringLiteral(" | ")) + QStringLiteral(" |\n");
        }
    }
    return out;
}

}  // namespace

QString pdfToMarkdown(PdfDocument& doc, const QList<int>& pages, const QString& imageDir, const QString& mdDir) {
    layout::Options opt;
    opt.images = !imageDir.isEmpty();
    const QVector<layout::Page> laid = layout::analyze(doc, pages, opt);
    QStringList parts;
    int img = 0;
    for (int pi = 0; pi < laid.size(); ++pi) {
        if (pi > 0) parts << QStringLiteral("<!-- page %1 -->").arg((pages.isEmpty() ? pi : pages.value(pi)) + 1);
        int number = 0;
        for (const layout::Block& b : laid[pi].blocks) {
            switch (b.kind) {
            case layout::Block::Kind::Heading: parts << QString(b.level, '#') + ' ' + b.text; number = 0; break;
            case layout::Block::Kind::ListItem:
                parts << (b.ordered ? QStringLiteral("%1. ").arg(++number) : QStringLiteral("- ")) + b.text;
                break;
            case layout::Block::Kind::Image: {
                QDir().mkpath(imageDir);
                const QString file = QDir(imageDir).filePath(QStringLiteral("image%1.png").arg(++img));
                if (b.image.save(file, "PNG")) {
                    const QString rel = mdDir.isEmpty() ? QDir::fromNativeSeparators(file) : QDir(mdDir).relativeFilePath(file);
                    parts << QStringLiteral("![](%1)").arg(rel);
                }
                number = 0;
                break;
            }
            case layout::Block::Kind::Table: {
                QVector<QStringList> rows;
                for (int r = 0; r < b.rows; ++r) {
                    QStringList cells;
                    for (int c = 0; c < b.cols; ++c) {
                        bool starts = false;
                        const layout::TableCell* cell = cellAt(b, r, c, &starts);
                        cells << (cell && starts ? cell->text : QString());
                    }
                    rows.push_back(cells);
                }
                parts << mdTable(rows).trimmed();
                number = 0;
                break;
            }
            default: parts << mdEscapeStart(b.text); number = 0; break;
            }
        }
    }
    // list items of one list stay together; everything else is separated by a blank line
    QString out;
    for (int i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            static const QRegularExpression item(QStringLiteral("^(- |\\d+\\. )"));
            const bool tight = item.match(parts[i]).hasMatch() && item.match(parts[i - 1]).hasMatch();
            out += tight ? QStringLiteral("\n") : QStringLiteral("\n\n");
        }
        out += parts[i];
    }
    return out + '\n';
}

// ===================================================================== Word -> Markdown
namespace {

bool flagOn(const QXmlStreamReader& x) {
    const QString v = x.attributes().value(QLatin1String("w:val")).toString();
    return v.isEmpty() || (v != QLatin1String("0") && v != QLatin1String("false") && v != QLatin1String("none"));
}

QHash<QString, QString> relationships(QZipReader& zip, const QString& relsPath) {
    QHash<QString, QString> out;
    QXmlStreamReader x(zip.fileData(relsPath));
    while (!x.atEnd())
        if (x.readNext() == QXmlStreamReader::StartElement && x.name() == QLatin1String("Relationship"))
            out.insert(x.attributes().value(QLatin1String("Id")).toString(), x.attributes().value(QLatin1String("Target")).toString());
    return out;
}

}  // namespace

QString docxToMarkdown(const QString& path, QString* error) {
    QZipReader zip(path);
    const QByteArray docXml = zip.fileData(QStringLiteral("word/document.xml"));
    if (docXml.isEmpty()) {
        if (error) *error = tr("This is not a Word document (.docx), or it is damaged.");
        return {};
    }
    // styles: id -> heading level (0 = none)
    QHash<QString, int> headingLevel;
    {
        QXmlStreamReader x(zip.fileData(QStringLiteral("word/styles.xml")));
        QString id;
        while (!x.atEnd()) {
            if (x.readNext() != QXmlStreamReader::StartElement) continue;
            if (x.name() == QLatin1String("style")) id = x.attributes().value(QLatin1String("w:styleId")).toString();
            else if (x.name() == QLatin1String("name") && !id.isEmpty()) {
                const QString n = x.attributes().value(QLatin1String("w:val")).toString().toLower();
                static const QRegularExpression h(QStringLiteral("^heading (\\d)$"));
                if (auto m = h.match(n); m.hasMatch()) headingLevel[id] = std::clamp(m.captured(1).toInt(), 1, 6);
                else if (n == QLatin1String("title")) headingLevel[id] = 1;
                else if (n == QLatin1String("subtitle")) headingLevel[id] = 2;
            } else if (x.name() == QLatin1String("outlineLvl") && !id.isEmpty() && !headingLevel.contains(id)) {
                headingLevel[id] = std::clamp(x.attributes().value(QLatin1String("w:val")).toInt() + 1, 1, 6);
            }
        }
    }
    // numbering: numId -> (level -> ordered?)
    QHash<QString, QHash<int, bool>> ordered;
    {
        QXmlStreamReader x(zip.fileData(QStringLiteral("word/numbering.xml")));
        QHash<QString, QHash<int, bool>> abstracts;
        QString abs, num;
        int lvl = 0;
        while (!x.atEnd()) {
            if (x.readNext() != QXmlStreamReader::StartElement) continue;
            const auto a = x.attributes();
            if (x.name() == QLatin1String("abstractNum")) abs = a.value(QLatin1String("w:abstractNumId")).toString();
            else if (x.name() == QLatin1String("lvl")) lvl = a.value(QLatin1String("w:ilvl")).toInt();
            else if (x.name() == QLatin1String("numFmt") && !abs.isEmpty())
                abstracts[abs][lvl] = a.value(QLatin1String("w:val")) != QLatin1String("bullet") && a.value(QLatin1String("w:val")) != QLatin1String("none");
            else if (x.name() == QLatin1String("num")) num = a.value(QLatin1String("w:numId")).toString();
            else if (x.name() == QLatin1String("abstractNumId") && !num.isEmpty())
                ordered[num] = abstracts.value(a.value(QLatin1String("w:val")).toString());
        }
    }
    const QHash<QString, QString> rels = relationships(zip, QStringLiteral("word/_rels/document.xml.rels"));

    QStringList blocks;
    QXmlStreamReader x(docXml);
    // paragraph state
    QString para, style, numId, link;
    int ilvl = 0;
    bool inPara = false, bold = false, italic = false, inRunProps = false;
    // tables (one level; nested tables are flattened into their cell)
    int tableDepth = 0;
    QVector<QStringList> rows;
    QStringList row;
    QString cell;
    QHash<QString, int> counters;

    auto styled = [&](const QString& t) {
        if (t.trimmed().isEmpty()) return t;
        QString s = t;
        if (bold && italic) return QStringLiteral("***") + s + QStringLiteral("***");
        if (bold) return QStringLiteral("**") + s + QStringLiteral("**");
        if (italic) return QLatin1Char('*') + s + QLatin1Char('*');
        return s;
    };
    while (!x.atEnd()) {
        const auto tok = x.readNext();
        const QStringView n = x.name();
        if (tok == QXmlStreamReader::StartElement) {
            if (n == QLatin1String("tbl")) {
                if (tableDepth++ == 0) rows.clear();
            } else if (n == QLatin1String("tr") && tableDepth == 1) {
                row.clear();
            } else if (n == QLatin1String("tc") && tableDepth == 1) {
                cell.clear();
            } else if (n == QLatin1String("p")) {
                inPara = true;
                para.clear();
                style.clear();
                numId.clear();
                ilvl = 0;
            } else if (n == QLatin1String("pStyle")) {
                style = x.attributes().value(QLatin1String("w:val")).toString();
            } else if (n == QLatin1String("numId")) {
                numId = x.attributes().value(QLatin1String("w:val")).toString();
            } else if (n == QLatin1String("ilvl")) {
                ilvl = x.attributes().value(QLatin1String("w:val")).toInt();
            } else if (n == QLatin1String("r")) {
                bold = italic = false;
            } else if (n == QLatin1String("rPr")) {
                inRunProps = true;
            } else if (inRunProps && n == QLatin1String("b")) {
                bold = flagOn(x);
            } else if (inRunProps && n == QLatin1String("i")) {
                italic = flagOn(x);
            } else if (n == QLatin1String("t") && inPara) {
                para += styled(x.readElementText());
            } else if (n == QLatin1String("tab") && inPara) {
                para += QLatin1Char('\t');
            } else if ((n == QLatin1String("br") || n == QLatin1String("cr")) && inPara) {
                para += tableDepth ? QStringLiteral("\n") : QStringLiteral("  \n");
            } else if (n == QLatin1String("hyperlink")) {
                const QString id = x.attributes().value(QLatin1String("r:id")).toString();
                link = rels.value(id);
                if (!link.isEmpty()) para += QLatin1Char('[');
            }
        } else if (tok == QXmlStreamReader::EndElement) {
            if (n == QLatin1String("rPr")) {
                inRunProps = false;
            } else if (n == QLatin1String("hyperlink")) {
                if (!link.isEmpty()) para += QStringLiteral("](%1)").arg(link);
                link.clear();
            } else if (n == QLatin1String("p")) {
                inPara = false;
                // merge "**a****b**" produced by adjacent bold runs
                para.replace(QLatin1String("****"), QString());
                QString text = para.trimmed();
                if (tableDepth > 0) {
                    if (!cell.isEmpty() && !text.isEmpty()) cell += '\n';
                    cell += text;
                    continue;
                }
                if (text.isEmpty()) continue;
                if (const int h = headingLevel.value(style); h > 0) {
                    text.remove(QLatin1String("**"));
                    blocks << QString(h, '#') + ' ' + text;
                } else if (!numId.isEmpty() && numId != QLatin1String("0")) {
                    const bool isOrdered = ordered.value(numId).value(ilvl, false);
                    const QString indent(2 * ilvl, ' ');
                    const QString key = numId + '/' + QString::number(ilvl);
                    blocks << indent + (isOrdered ? QStringLiteral("%1. ").arg(++counters[key]) : QStringLiteral("- ")) + text;
                } else {
                    blocks << mdEscapeStart(text);
                }
            } else if (n == QLatin1String("tc") && tableDepth == 1) {
                row << cell;
            } else if (n == QLatin1String("tr") && tableDepth == 1) {
                rows << row;
            } else if (n == QLatin1String("tbl")) {
                if (--tableDepth == 0) blocks << mdTable(rows).trimmed();
            }
        }
    }
    QString out;
    static const QRegularExpression item(QStringLiteral("^\\s*(- |\\d+\\. )"));
    for (int i = 0; i < blocks.size(); ++i) {
        if (i > 0) out += item.match(blocks[i]).hasMatch() && item.match(blocks[i - 1]).hasMatch() ? QStringLiteral("\n") : QStringLiteral("\n\n");
        out += blocks[i];
    }
    return out + '\n';
}

// ===================================================================== Excel -> Markdown
namespace {

int columnIndex(const QString& ref) {  // "BC12" -> 54
    int col = 0;
    for (QChar c : ref) {
        if (!c.isLetter()) break;
        col = col * 26 + (c.toUpper().unicode() - 'A' + 1);
    }
    return col - 1;
}

QString resolveTarget(const QString& base, const QString& target) {  // relative to the part's folder
    if (target.startsWith('/')) return target.mid(1);
    return QDir::cleanPath(base + '/' + target);
}

}  // namespace

QString xlsxToMarkdown(const QString& path, QString* error) {
    QZipReader zip(path);
    const QByteArray wb = zip.fileData(QStringLiteral("xl/workbook.xml"));
    if (wb.isEmpty()) {
        if (error) *error = tr("This is not an Excel workbook (.xlsx), or it is damaged.");
        return {};
    }
    QStringList shared;
    {
        QXmlStreamReader x(zip.fileData(QStringLiteral("xl/sharedStrings.xml")));
        QString cur;
        bool inSi = false;
        while (!x.atEnd()) {
            const auto t = x.readNext();
            if (t == QXmlStreamReader::StartElement && x.name() == QLatin1String("si")) {
                inSi = true;
                cur.clear();
            } else if (t == QXmlStreamReader::StartElement && x.name() == QLatin1String("t") && inSi) {
                cur += x.readElementText();
            } else if (t == QXmlStreamReader::StartElement && x.name() == QLatin1String("rPh")) {
                x.skipCurrentElement();  // phonetic hints
            } else if (t == QXmlStreamReader::EndElement && x.name() == QLatin1String("si")) {
                shared << cur;
                inSi = false;
            }
        }
    }
    const QHash<QString, QString> rels = relationships(zip, QStringLiteral("xl/_rels/workbook.xml.rels"));
    QVector<QPair<QString, QString>> sheets;  // name, part
    {
        QXmlStreamReader x(wb);
        while (!x.atEnd())
            if (x.readNext() == QXmlStreamReader::StartElement && x.name() == QLatin1String("sheet"))
                sheets.push_back({x.attributes().value(QLatin1String("name")).toString(),
                                  resolveTarget(QStringLiteral("xl"), rels.value(x.attributes().value(QLatin1String("r:id")).toString()))});
    }
    QStringList out;
    for (const auto& sh : sheets) {
        QMap<int, QMap<int, QString>> grid;
        QXmlStreamReader x(zip.fileData(sh.second));
        int r = -1, c = 0;
        QString type, value;
        bool inCell = false;
        while (!x.atEnd()) {
            const auto t = x.readNext();
            if (t == QXmlStreamReader::StartElement) {
                if (x.name() == QLatin1String("row")) {
                    r = x.attributes().value(QLatin1String("r")).toInt() - 1;
                    c = 0;
                } else if (x.name() == QLatin1String("c")) {
                    const QString ref = x.attributes().value(QLatin1String("r")).toString();
                    if (!ref.isEmpty()) c = columnIndex(ref);
                    type = x.attributes().value(QLatin1String("t")).toString();
                    value.clear();
                    inCell = true;
                } else if (inCell && (x.name() == QLatin1String("v") || x.name() == QLatin1String("t"))) {
                    value += x.readElementText();
                }
            } else if (t == QXmlStreamReader::EndElement && x.name() == QLatin1String("c")) {
                QString shown = value;
                if (type == QLatin1String("s")) shown = shared.value(value.toInt());
                else if (type == QLatin1String("b")) shown = value == QLatin1String("1") ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
                if (!shown.isEmpty() && r >= 0) grid[r][c] = shown;
                ++c;
                inCell = false;
            }
        }
        if (grid.isEmpty()) continue;
        int maxCol = 0;
        for (const auto& row : std::as_const(grid))
            if (!row.isEmpty()) maxCol = std::max(maxCol, row.lastKey());
        QVector<QStringList> rows;
        int prev = grid.firstKey() - 1;
        for (auto it = grid.cbegin(); it != grid.cend(); ++it) {
            for (int gap = prev + 1; gap < it.key() && rows.size() > 0; ++gap) rows << QStringList();  // keep empty rows inside the table
            QStringList cells;
            for (int col = 0; col <= maxCol; ++col) cells << it.value().value(col);
            rows << cells;
            prev = it.key();
        }
        out << QStringLiteral("## ") + sh.first + QStringLiteral("\n\n") + mdTable(rows).trimmed();
    }
    return out.join(QStringLiteral("\n\n")) + '\n';
}

// ===================================================================== PowerPoint -> Markdown
QString pptxToMarkdown(const QString& path, QString* error) {
    QZipReader zip(path);
    const QByteArray pres = zip.fileData(QStringLiteral("ppt/presentation.xml"));
    if (pres.isEmpty()) {
        if (error) *error = tr("This is not a PowerPoint presentation (.pptx), or it is damaged.");
        return {};
    }
    const QHash<QString, QString> rels = relationships(zip, QStringLiteral("ppt/_rels/presentation.xml.rels"));
    QStringList slides;
    {
        QXmlStreamReader x(pres);
        while (!x.atEnd())
            if (x.readNext() == QXmlStreamReader::StartElement && x.name() == QLatin1String("sldId"))
                slides << resolveTarget(QStringLiteral("ppt"), rels.value(x.attributes().value(QLatin1String("r:id")).toString()));
    }
    QStringList out;
    for (int i = 0; i < slides.size(); ++i) {
        QStringList parts{QStringLiteral("<!-- Slide number: %1 -->").arg(i + 1)};
        QXmlStreamReader x(zip.fileData(slides[i]));
        bool isTitle = false, inTable = false;
        QString para;
        QStringList shapeParas;
        QVector<QStringList> rows;
        QStringList row;
        QString cell;
        while (!x.atEnd()) {
            const auto t = x.readNext();
            const QStringView n = x.name();
            if (t == QXmlStreamReader::StartElement) {
                if (n == QLatin1String("sp")) {
                    isTitle = false;
                    shapeParas.clear();
                } else if (n == QLatin1String("ph")) {
                    const auto type = x.attributes().value(QLatin1String("type"));
                    isTitle = type == QLatin1String("title") || type == QLatin1String("ctrTitle");
                } else if (n == QLatin1String("tbl")) {
                    inTable = true;
                    rows.clear();
                } else if (n == QLatin1String("tr")) {
                    row.clear();
                } else if (n == QLatin1String("tc")) {
                    cell.clear();
                } else if (n == QLatin1String("p")) {
                    para.clear();
                } else if (n == QLatin1String("t")) {
                    para += x.readElementText();
                } else if (n == QLatin1String("br")) {
                    para += ' ';
                }
            } else if (t == QXmlStreamReader::EndElement) {
                if (n == QLatin1String("p")) {
                    if (inTable) {
                        if (!cell.isEmpty() && !para.trimmed().isEmpty()) cell += '\n';
                        cell += para.trimmed();
                    } else if (!para.trimmed().isEmpty()) {
                        shapeParas << para.trimmed();
                    }
                } else if (n == QLatin1String("tc")) {
                    row << cell;
                } else if (n == QLatin1String("tr")) {
                    rows << row;
                } else if (n == QLatin1String("tbl")) {
                    inTable = false;
                    parts << mdTable(rows).trimmed();
                } else if (n == QLatin1String("sp")) {
                    if (isTitle && !shapeParas.isEmpty()) parts << QStringLiteral("# ") + shapeParas.join(' ');
                    else
                        for (const QString& s : std::as_const(shapeParas)) parts << mdEscapeStart(s);
                }
            }
        }
        out << parts.join(QStringLiteral("\n\n"));
    }
    return out.join(QStringLiteral("\n\n")) + '\n';
}

// ===================================================================== dispatch
QStringList markdownInputSuffixes() {
    return {QStringLiteral("pdf"), QStringLiteral("docx"), QStringLiteral("xlsx"), QStringLiteral("pptx"), QStringLiteral("epub"),
            QStringLiteral("csv"), QStringLiteral("txt"), QStringLiteral("md")};
}

QString toMarkdown(const QString& path, QString* error, const QByteArray& pdfPassword) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("docx")) return docxToMarkdown(path, error);
    if (suffix == QLatin1String("xlsx")) return xlsxToMarkdown(path, error);
    if (suffix == QLatin1String("pptx")) return pptxToMarkdown(path, error);
    if (suffix == QLatin1String("epub")) return epub::toMarkdown(path, error);
    if (suffix == QLatin1String("pdf")) {
        PdfDocument::OpenStatus st;
        auto doc = PdfDocument::open(path, pdfPassword, &st);
        if (!doc) {
            if (error) *error = st == PdfDocument::OpenStatus::PasswordRequired ? tr("The PDF is protected with a password.") : tr("Cannot open %1").arg(path);
            return {};
        }
        return pdfToMarkdown(*doc);
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = tr("Cannot open %1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    const QByteArray data = f.readAll();
    auto dec = QStringDecoder::decoderForHtml(data);
    QString text = dec.isValid() ? QString(dec(data)) : QString::fromUtf8(data);
    if (suffix == QLatin1String("csv")) {
        QVector<QStringList> rows;
        for (const QString& line : text.split('\n', Qt::SkipEmptyParts)) {
            QStringList cells;
            QString cur;
            bool quoted = false;
            for (int i = 0; i < line.size(); ++i) {
                const QChar c = line[i];
                if (c == '"') {
                    if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
                        cur += '"';
                        ++i;
                    } else {
                        quoted = !quoted;
                    }
                } else if ((c == ',' || c == ';' || c == '\t') && !quoted) {
                    cells << cur;
                    cur.clear();
                } else if (c != '\r') {
                    cur += c;
                }
            }
            cells << cur;
            rows << cells;
        }
        return mdTable(rows);
    }
    return text;  // txt and md are already plain text
}

// ===================================================================== Office -> PDF
OfficeApp officeAppFor(const QString& path) {
    const QString s = QFileInfo(path).suffix().toLower();
    static const QStringList word{"doc", "docx", "docm", "dot", "dotx", "rtf", "odt", "wpd", "txt", "htm", "html", "mht", "xml"};
    static const QStringList excel{"xls", "xlsx", "xlsm", "xlsb", "ods", "csv"};
    static const QStringList ppt{"ppt", "pptx", "pptm", "pps", "ppsx", "odp"};
    if (word.contains(s)) return OfficeApp::Word;
    if (excel.contains(s)) return OfficeApp::Excel;
    if (ppt.contains(s)) return OfficeApp::PowerPoint;
    return OfficeApp::None;
}

QStringList officeSuffixes() {
    return {"doc", "docx", "docm", "rtf", "odt", "txt", "htm", "html", "xls", "xlsx", "xlsm", "xlsb", "ods", "csv", "ppt", "pptx", "pptm", "pps", "ppsx", "odp", "epub"};
}

static QString libreOffice() {
    if (qEnvironmentVariableIsSet("YERIA_TEST_NO_OFFICE")) return {};
    for (const QString& base : {qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)")}) {
        const QString p = base + QStringLiteral("/LibreOffice/program/soffice.exe");
        if (!base.isEmpty() && QFileInfo::exists(p)) return p;
    }
    return {};
}

static bool msOffice(OfficeApp app) {
    if (qEnvironmentVariableIsSet("YERIA_TEST_NO_OFFICE")) return false;
    const char* prog = app == OfficeApp::Word ? "Word.Application" : app == OfficeApp::Excel ? "Excel.Application" : "PowerPoint.Application";
    QSettings reg(QStringLiteral("HKEY_CLASSES_ROOT\\%1\\CLSID").arg(QLatin1String(prog)), QSettings::NativeFormat);
    return !reg.value(QStringLiteral("Default")).toString().isEmpty();
}

bool officeAvailable(OfficeApp app) { return app != OfficeApp::None && (msOffice(app) || !libreOffice().isEmpty()); }

// Not one mark on any of its pages
static bool isBlank(const QString& pdf) {
    PdfDocument::OpenStatus st;
    auto d = PdfDocument::open(pdf, {}, &st);
    if (!d) return true;
    for (int p = 0; p < d->pageCount(); ++p) {
        if (!d->pageText(p).trimmed().isEmpty()) return false;
        const QImage i = d->render(p, 0.7).convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < i.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(i.constScanLine(y));
            if (std::any_of(l, l + i.width(), [](QRgb c) { return qAlpha(c) > 20 && qGray(c) < 245; })) return false;
        }
    }
    return true;
}

static bool byOffice(const QString& in, const QString& outPdf, QString* error, int timeoutMs);

bool officeToPdf(const QString& in, const QString& outPdf, QString* error, int timeoutMs, bool* ownReading) {
    if (ownReading) *ownReading = false;
    const QFileInfo fi(in);
    if (fi.exists() && fi.size() == 0) {  // (Word opens such a file as a new, empty document)
        if (error) *error = tr("The file is empty (0 bytes). Perhaps it was not downloaded to the end: download it again.");
        return false;
    }
    const QString kind = fi.suffix().toLower();
    const bool docx = kind == QLatin1String("docx") || kind == QLatin1String("docm");
    QString why;
    const bool done = byOffice(in, outPdf, &why, timeoutMs);
    if (done && (officeAppFor(in) != OfficeApp::Word || !isBlank(outPdf))) return true;
    // Office is not there, or it made an empty page of a file that has something in it
    const qint64 letters = docx ? epub::docxLetters(in) : -1;
    if (letters > 0 && !why.contains(tr("The file is protected with a password. Open it in Office, remove the password and try again."))) {
        const QString own = outPdf + QStringLiteral(".own.pdf");
        const bool read = epub::docxToPdf(in, own) && !isBlank(own);
        if (read) QFile::remove(outPdf);
        const bool put = read && QFile::rename(own, outPdf);
        QFile::remove(own);
        if (put) {
            if (ownReading) *ownReading = true;
            return true;
        }
    }
    if (done && docx) return true;  // (it is really empty)
    if (done) why = tr("Word gave back an empty page. Open the file in Word, and if it is not empty there, save it as .docx and try again.");
    QFile::remove(outPdf);
    if (error) *error = why;
    return false;
}

static bool byOffice(const QString& in, const QString& outPdf, QString* error, int timeoutMs) {
    if (QFileInfo(in).suffix().compare(QLatin1String("epub"), Qt::CaseInsensitive) == 0) return epub::toPdf(in, outPdf, error);  // (needs no Office)
    const OfficeApp app = officeAppFor(in);
    if (app == OfficeApp::None) {
        if (error) *error = tr("This file type cannot be converted to PDF.");
        return false;
    }
    if (!QFileInfo::exists(in)) {
        if (error) *error = tr("Cannot open %1").arg(QDir::toNativeSeparators(in));
        return false;
    }
    QFile::remove(outPdf);
    if (msOffice(app)) {
        // Office automation through PowerShell. The paths travel in environment variables,
        // never inside the script text. The application is closed only if this conversion
        // started it (a document the user has open is never touched). AutomationSecurity 3: macros in
        // the file never run (a file opened by a program would otherwise be trusted).
        static const char* script = R"PS(
$ErrorActionPreference = 'Stop'
$in = $env:YERIA_IN; $out = $env:YERIA_OUT; $kind = $env:YERIA_KIND
switch ($kind) {
  'word' {
    $before = @(Get-Process winword -ErrorAction SilentlyContinue | ForEach-Object { $_.Id })
    $app = New-Object -ComObject Word.Application
    $mine = @(Get-Process winword -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Id } | ForEach-Object { $_.Id })
    if ($mine.Count -eq 1) { [Console]::Out.WriteLine('pid:' + $mine[0]); [Console]::Out.Flush() }
    $app.Visible = $false; $app.DisplayAlerts = 0
    $was = $app.AutomationSecurity; $app.AutomationSecurity = 3
    try {
      $d = $app.Documents.Open($in, $false, $true, $false, 'yeria-no-password')
      # the headings become bookmarks, and the structure is kept for screen readers
      $d.ExportAsFixedFormat($out, 17, $false, 0, 0, 1, 1, 0, $true, $true, 1, $true, $true, $false)
    } finally { if ($d) { try { $d.Close(0) } catch {} }; $app.AutomationSecurity = $was; if ($app.Documents.Count -eq 0) { $app.Quit() } }
  }
  'excel' {
    $app = New-Object -ComObject Excel.Application
    $app.Visible = $false; $app.DisplayAlerts = $false
    $was = $app.AutomationSecurity; $app.AutomationSecurity = 3
    try {
      $wb = $app.Workbooks.Open($in, 0, $true, [Type]::Missing, 'yeria-no-password')
      # A sheet that is wider than the paper is cut into strips, a table on one page and the end of its chart on another.
      # It is turned on its side and made to fit the width; what the person set in the file is left alone.
      foreach ($ws in $wb.Worksheets) {
        try {
          if ($ws.Visible -ne -1) { continue }
          $ps = $ws.PageSetup
          if ($ps.Zoom -is [bool]) { continue }
          $u = $ws.UsedRange
          $w = $u.Left + $u.Width; $h = $u.Top + $u.Height
          foreach ($sh in $ws.Shapes) { $w = [Math]::Max($w, $sh.Left + $sh.Width); $h = [Math]::Max($h, $sh.Top + $sh.Height) }
          if ($ps.PrintArea) { $a = $ws.Range($ps.PrintArea); $w = $a.Width; $h = $a.Height }
          $short = 595; $long = 842
          if ($ps.PaperSize -eq 8) { $short = 842; $long = 1191 }
          if ($ps.PaperSize -eq 1) { $short = 612; $long = 792 }
          $sides = $ps.LeftMargin + $ps.RightMargin
          $now = if ($ps.Orientation -eq 2) { $long } else { $short }
          if ($w * $ps.Zoom / 100 -le $now - $sides) { continue }
          $ps.Orientation = 2
          $room = $long - $sides
          $ps.Zoom = $false
          # (smaller than two fifths cannot be read: a very wide sheet takes more pages)
          $ps.FitToPagesWide = [int][Math]::Max(1, [Math]::Ceiling($w * 0.4 / $room))
          $ps.FitToPagesTall = $false
        } catch {}
      }
      $wb.ExportAsFixedFormat(0, $out)
    } finally { if ($wb) { try { $wb.Close($false) } catch {} }; $app.AutomationSecurity = $was; if ($app.Workbooks.Count -eq 0) { $app.Quit() } }
  }
  'powerpoint' {
    $app = New-Object -ComObject PowerPoint.Application
    $was = $app.AutomationSecurity; $app.AutomationSecurity = 3
    try {
      $p = $app.Presentations.Open($in, -1, 0, 0)
      $p.SaveAs($out, 32)
    } finally { if ($p) { try { $p.Close() } catch {} }; $app.AutomationSecurity = $was; if ($app.Presentations.Count -eq 0) { $app.Quit() } }
  }
}
)PS";
        QProcess ps;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("YERIA_IN"), QDir::toNativeSeparators(QFileInfo(in).absoluteFilePath()));
        env.insert(QStringLiteral("YERIA_OUT"), QDir::toNativeSeparators(QFileInfo(outPdf).absoluteFilePath()));
        env.insert(QStringLiteral("YERIA_KIND"), app == OfficeApp::Word ? QStringLiteral("word") : app == OfficeApp::Excel ? QStringLiteral("excel") : QStringLiteral("powerpoint"));
        ps.setProcessEnvironment(env);
        ps.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= 0x08000000; });  // CREATE_NO_WINDOW: no console flashes
        // -EncodedCommand avoids every quoting problem
        const QString s = QString::fromLatin1(script);
        const QByteArray utf16(reinterpret_cast<const char*>(s.utf16()), s.size() * 2);
        ps.start(QStringLiteral("powershell.exe"),
                 {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                  QStringLiteral("-EncodedCommand"), QString::fromLatin1(utf16.toBase64())});
        const bool finished = ps.waitForFinished(timeoutMs);
        if (!finished) {
            static const QRegularExpression pid(QStringLiteral("pid:(\\d+)"));
            const auto m = pid.match(QString::fromLatin1(ps.readAllStandardOutput()));
            ps.kill();
            ps.waitForFinished(3000);
            if (m.hasMatch()) QProcess::execute(QStringLiteral("taskkill"), {QStringLiteral("/F"), QStringLiteral("/PID"), m.captured(1)});  // (the one that was started here, with no window)
        }
        if (finished && ps.exitCode() == 0 && QFileInfo(outPdf).size() > 0) return true;
        if (error) {
            QString msg = QString::fromLocal8Bit(ps.readAllStandardError()).trimmed();
            if (!finished) msg = tr("Microsoft Office did not finish in time.");
            else if (msg.contains(QLatin1String("password"), Qt::CaseInsensitive)) msg = tr("The file is protected with a password. Open it in Office, remove the password and try again.");
            *error = tr("Microsoft Office could not convert the file.") + (msg.isEmpty() ? QString() : QStringLiteral("\n\n") + msg.left(600));
        }
        if (libreOffice().isEmpty()) return false;
    }
    const QString soffice = libreOffice();
    if (soffice.isEmpty()) {
        if (error && error->isEmpty())
            *error = tr("To convert Office files, Microsoft Office or the free LibreOffice must be installed.");
        return false;
    }
    QTemporaryDir tmp;
    QProcess lo;
    lo.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= 0x08000000; });  // CREATE_NO_WINDOW
    lo.start(soffice, {QStringLiteral("--headless"), QStringLiteral("--norestore"), QStringLiteral("--convert-to"), QStringLiteral("pdf"),
                       QStringLiteral("--outdir"), tmp.path(), in});
    if (!lo.waitForFinished(timeoutMs)) {
        lo.kill();
        if (error) *error = tr("LibreOffice did not finish in time.");
        return false;
    }
    const QString produced = QDir(tmp.path()).filePath(QFileInfo(in).completeBaseName() + QStringLiteral(".pdf"));
    if (!QFile::exists(produced) || !QFile::copy(produced, outPdf)) {
        if (error) *error = tr("LibreOffice could not convert the file.");
        return false;
    }
    return true;
}

}  // namespace yeria::convert
