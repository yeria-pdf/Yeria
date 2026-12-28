// PDF -> EPUB 3. The package has what older readers need too (toc.ncx).
#include "core/Epub.h"

#include "core/Accessibility.h"
#include "core/Layout.h"
#include "core/PdfDocument.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <QtCore/private/qzipwriter_p.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <functional>

namespace yeria::epub {

static QString tr(const char* s) { return QCoreApplication::translate("yeria::convert", s); }

namespace {

using layout::Block;

QString esc(const QString& s) {
    QString out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        const ushort u = c.unicode();
        if (u == '&') out += QLatin1String("&amp;");
        else if (u == '<') out += QLatin1String("&lt;");
        else if (u == '>') out += QLatin1String("&gt;");
        else if (u == '"') out += QLatin1String("&quot;");
        else if (u == '\n') out += QLatin1String("<br/>");
        else if (c.isHighSurrogate() && i + 1 < s.size() && s[i + 1].isLowSurrogate()) out += c, out += s[++i];
        else if (c.isSurrogate() || (u < 0x20 && u != '\t') || u >= 0xFFFE || (u >= 0x7F && u < 0xA0)) continue;  // (XML does not allow them)
        else out += c;
    }
    return out;
}
QString attr(const QString& s) { return esc(QString(s).replace('\n', ' ')); }

QString key(const QString& s) {
    QString k;
    for (QChar c : s.normalized(QString::NormalizationForm_KD))
        if (c.isLetterOrNumber()) k += c.toLower();
    return k;
}

// One paragraph, heading, item, table or picture of the book
struct Piece {
    enum Kind { Paragraph, Heading, Item, Table, Picture } kind = Paragraph;
    int level = 0;
    QString id;      // of a heading
    QString html;    // what is inside it (a table, a picture: all of it)
    QString words;   // of a heading, for the contents
    QString classes;
    QString marker;
    bool ordered = false, rtl = false;
    // for joining it with what goes on in the next page
    bool open = false;  // its last line goes to the edge, and no sentence ends in it
    double size = 0;
    qsizetype letters = 0;
};

struct Note {
    QString id, back, html, number;
    int piece = 0;  // where it is mentioned
    bool rtl = false;
};

struct Entry {  // of the contents
    QString title, target;
    int depth = 0, page = -1;
};

// The header, the footer and the numbers of the pages: they mean nothing in a book without pages
void dropRunning(QVector<layout::Page>& pages, const QList<int>& numbers) {
    static const QRegularExpression digits(QStringLiteral("\\d+")), onlyNumber(QStringLiteral("^[\\s\\-–—|.\\[(]*(?:(?:עמוד|עמ'|דף|page|стр\\.?)\\s*)?(?:\\d{1,4}|[ivxlc]{1,7}|[\\x{05D0}-\\x{05EA}]{1,3}['׳\"״]?[\\x{05D0}-\\x{05EA}]?)(?:\\s*(?:/|מתוך|of|из)\\s*\\d{1,4})?[\\s\\-–—|.\\])]*$"), QRegularExpression::CaseInsensitiveOption);
    for (int side = 0; side < 2; ++side) {
        auto inBand = [&](const Block& b, const layout::Page& p) {
            if (b.kind == Block::Kind::Table || b.background || b.lines > 2) return false;
            return side == 0 ? b.rect.bottom() < p.size.height() * 0.13 : b.rect.top() > p.size.height() * 0.87;
        };
        auto whole = [](const Block& b) { return (b.marker + ' ' + b.text).simplified(); };
        auto keyOf = [&](const Block& b) {
            const QString at = QStringLiteral(" @%1").arg(int(b.rect.center().y() / 14));
            if (b.kind == Block::Kind::Image) return QStringLiteral("image %1 %2").arg(int(b.rect.width() / 6)).arg(int(b.rect.height() / 6)) + at;
            const QString w = whole(b);
            return onlyNumber.match(w).hasMatch() ? QStringLiteral("number") + at : QString(w).replace(digits, QStringLiteral("#")) + at;
        };
        QHash<QString, int> count;
        for (const layout::Page& p : std::as_const(pages)) {
            QSet<QString> here;
            for (const Block& b : p.blocks)
                if (inBand(b, p)) here << keyOf(b);
            for (const QString& k : here) ++count[k];
        }
        // (the number of the page on a document of two pages too)
        const int enough = pages.size() < 3 ? 2 : 3;
        for (layout::Page& p : pages)
            p.blocks.removeIf([&](const Block& b) {
                if (!inBand(b, p)) return false;
                const QString k = keyOf(b);
                // (its own number, also when no other page has one)
                if (pages.size() > 1 && k.startsWith(QLatin1String("number")) && digits.match(whole(b)).captured().toInt() == numbers.value(int(&p - pages.data())) + 1) return true;
                if (count.value(k) >= enough) return pages.size() > 2 || k.startsWith(QLatin1String("number"));
                return false;
            });
    }
}

class Writer {
public:
    Writer(PdfDocument& doc, const QList<int>& pages) : m_doc(doc) {
        layout::Options opt;
        opt.drawings = true;
        m_pages = layout::analyze(doc, pages, opt);
        for (int i = 0; i < m_pages.size(); ++i) m_numbers << (pages.isEmpty() ? i : pages.value(i));
        m_body = layout::bodySize(m_pages) > 0 ? layout::bodySize(m_pages) : 11;
        dropRunning(m_pages, m_numbers);
        qint64 rtl = 0, all = 0;
        for (const auto& p : std::as_const(m_pages))
            for (const Block& b : p.blocks) {
                all += b.text.size();
                if (b.rtl) rtl += b.text.size();
            }
        m_rtl = rtl * 2 > all;
        m_letters = all;
    }

    void build() {
        m_outline = fromOutline();
        for (int n = 0; n < m_pages.size(); ++n) page(n);
        // the contents: the bookmarks of the PDF, or else its headings
        if (!m_outline.isEmpty()) m_contents = m_outline;
        else
            for (const Piece& p : std::as_const(m_pieces))
                if (p.kind == Piece::Heading) m_contents << Entry{p.words, p.id, p.level - 1};
        cut();
    }

    qint64 letters() const { return m_letters; }

    bool save(const QString& outPath, QString* error) {
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        {
            QZipWriter zip(&buf);
            // (the first file says what this is, and is not compressed)
            zip.setCompressionPolicy(QZipWriter::NeverCompress);
            zip.addFile(QStringLiteral("mimetype"), QByteArray("application/epub+zip"));
            zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
            for (const auto& [name, data] : package()) zip.addFile(name, data);
            zip.close();
        }
        buf.close();
        QSaveFile f(outPath);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
            if (error) *error = tr("Cannot write %1").arg(QDir::toNativeSeparators(outPath));
            return false;
        }
        return true;
    }

private:
    // The bookmarks: the words on the page that they name become headings
    QVector<Entry> fromOutline() {
        QVector<Entry> out;
        QHash<int, int> indexOf;
        for (int i = 0; i < m_numbers.size(); ++i) indexOf.insert(m_numbers[i], i);
        std::function<void(const QVector<OutlineNode>&, int)> walk = [&](const QVector<OutlineNode>& nodes, int depth) {
            for (const OutlineNode& n : nodes) {
                const int at = indexOf.value(n.page, -1);
                const QString want = key(n.title);
                if (at >= 0 && !want.isEmpty()) {
                    const double y = n.top >= 0 ? m_pages[at].size.height() - n.top : -1;
                    int best = -1;
                    double how = 1e9;
                    const auto& blocks = m_pages[at].blocks;
                    for (int i = 0; i < blocks.size(); ++i) {
                        const Block& b = blocks[i];
                        if (b.kind == Block::Kind::Image || b.kind == Block::Kind::Table || b.text.size() > 200 || m_named.contains({at, i})) continue;
                        const QString is = key(b.marker + b.text);
                        const bool same = is == want || (is.size() > 3 && want.contains(is) && is.size() * 2 > want.size()) || (want.size() > 3 && is.contains(want) && want.size() * 2 > is.size());
                        if (!same) continue;
                        const double off = (is == want ? 0 : 50) + (y >= 0 ? std::abs(b.rect.top() - y) : b.rect.top()) * 0.1;
                        if (off < how) how = off, best = i;
                    }
                    Entry e{n.title.simplified(), QStringLiteral("page-%1").arg(n.page + 1), depth, n.page};
                    if (best >= 0) {
                        e.target = QStringLiteral("h%1").arg(++m_heads);
                        m_named.insert({at, best}, e.target);
                        Block& b = m_pages[at].blocks[best];
                        b.kind = Block::Kind::Heading;
                        b.level = std::clamp(depth + 1, 1, 3);
                    }
                    out << e;
                }
                walk(n.children, depth + 1);
            }
        };
        walk(m_doc.outline(), 0);
        return out;
    }

    QString takeMarks() {  // where the pages of the PDF begin
        QString s;
        for (int n : std::as_const(m_marks)) s += QStringLiteral("<span epub:type=\"pagebreak\" role=\"doc-pagebreak\" id=\"page-%1\" aria-label=\"%1\"></span>").arg(n + 1);
        m_marks.clear();
        return s;
    }

    // The words with their looks and links. `notes`: the numbers of the notes at the foot of this page, and their places
    QString inline_(const QString& text, const QByteArray& look, bool bold, bool italic, const QHash<QString, int>& notes = {}) {
        static const QRegularExpression address(QStringLiteral("(https?://[^\\s<>\"\\x{05D0}-\\x{05EA}]+[^\\s<>\"\\x{05D0}-\\x{05EA}.,;:!?)\\]'])|((?<![\\w.@])www\\.[\\w-]+\\.[A-Za-z][\\w./?=&%-]*[\\w/])|([\\w.+-]+@[\\w-]+(?:\\.[\\w-]+)*\\.[A-Za-z]{2,})"));
        QVector<int> link(text.size(), 0);
        QStringList to{QString()};
        for (auto it = address.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            const QString w = m.captured();
            static const QRegularExpression plain(QStringLiteral("^[\\x21-\\x7e]+$"));
            if (!plain.match(w).hasMatch()) continue;
            to << (m.hasCaptured(3) ? QStringLiteral("mailto:") + w : m.hasCaptured(2) ? QStringLiteral("https://") + w : w);
            for (qsizetype i = m.capturedStart(); i < m.capturedEnd(); ++i) link[i] = int(to.size()) - 1;
        }
        const bool looks = look.size() == text.size();
        auto lookAt = [&](qsizetype i) { return looks ? int(uchar(look[i])) & 31 : bold ? int(layout::Bold) : 0; };
        QString out;
        for (qsizetype i = 0; i < text.size();) {
            qsizetype e = i + 1;
            while (e < text.size() && link[e] == link[i] && (lookAt(e) == lookAt(i) || (text[e].isSpace() && !(lookAt(i) & (layout::Raised | layout::Lowered | layout::Underlined))))) ++e;
            const QString w = text.mid(i, e - i);
            const int l = lookAt(i);
            QString s = esc(w);
            if (l & layout::Raised) {
                const QString number = w.trimmed();
                if (const auto n = notes.constFind(number); n != notes.cend() && m_notes[n.value()].back.isEmpty()) {
                    Note& note = m_notes[n.value()];
                    note.back = QStringLiteral("r") + note.id;
                    note.piece = int(m_pieces.size());
                    s = QStringLiteral("<a epub:type=\"noteref\" role=\"doc-noteref\" id=\"%1\" href=\"\x01%2\x01\">%3</a>").arg(note.back, note.id, s);
                }
                s = QStringLiteral("<sup>") + s + QStringLiteral("</sup>");
            } else if (l & layout::Lowered) s = QStringLiteral("<sub>") + s + QStringLiteral("</sub>");
            if (link[i]) s = QStringLiteral("<a href=\"%1\">").arg(attr(to[link[i]])) + s + QStringLiteral("</a>");
            else if (l & layout::Underlined && !w.trimmed().isEmpty()) s = QStringLiteral("<u>") + s + QStringLiteral("</u>");
            if (l & layout::Bold && !w.trimmed().isEmpty()) s = QStringLiteral("<b>") + s + QStringLiteral("</b>");
            out += s;
            i = e;
        }
        return italic && !out.isEmpty() ? QStringLiteral("<i>") + out + QStringLiteral("</i>") : out;
    }

    QString picture(const QImage& image, double part, const QString& alt = {}) {  // part: of the width of the text
        if (image.isNull()) return {};
        QByteArray png, jpg;
        QImage img = image;
        const bool large = img.width() * img.height() > 40000;
        bool solid = !img.hasAlphaChannel();
        if (!solid) {
            const QImage a = img.convertToFormat(QImage::Format_ARGB32);
            solid = true;
            for (int y = 0; y < a.height() && solid; ++y) {
                const QRgb* l = reinterpret_cast<const QRgb*>(a.constScanLine(y));
                solid = std::all_of(l, l + a.width(), [](QRgb c) { return qAlpha(c) == 255; });
            }
        }
        if (solid) img = img.convertToFormat(img.allGray() ? QImage::Format_Grayscale8 : QImage::Format_RGB32);
        if (large && solid) {
            QBuffer b(&jpg);
            b.open(QIODevice::WriteOnly);
            img.save(&b, "JPG", 85);
        }
        if (jpg.isEmpty() || img.width() * img.height() < 1500000) {
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            img.save(&b, "PNG");
        }
        const bool asJpg = !jpg.isEmpty() && (png.isEmpty() || jpg.size() < png.size() * 0.7);
        const QString name = QStringLiteral("images/picture-%1.%2").arg(m_media.size() + 1, 3, 10, QLatin1Char('0')).arg(QLatin1String(asJpg ? "jpg" : "png"));
        m_media << qMakePair(name, asJpg ? jpg : png);
        return QStringLiteral("<img src=\"%1\" alt=\"%2\" style=\"width:%3%\"/>").arg(name, attr(alt), QString::number(std::clamp(int(std::lround(part * 100)), 2, 100)));
    }

    QString table(const Block& t, double textWidth) {
        QString out = QStringLiteral("<table%1>").arg(t.rtl != m_rtl ? QStringLiteral(" dir=\"%1\"").arg(QLatin1String(t.rtl ? "rtl" : "ltr")) : QString());
        // the first row is the heads, when it is bold and the next one is not
        bool head = t.rows > 1, second = true;
        for (const auto& c : t.cells) {
            if (c.row == 0 && !c.text.trimmed().isEmpty()) head = head && c.bold;
            if (c.row == 1 && !c.text.trimmed().isEmpty()) second = second && c.bold;
        }
        head = head && !second;
        for (int r = 0; r < t.rows; ++r) {
            out += QStringLiteral("<tr>");
            QVector<const layout::TableCell*> row;
            for (const auto& c : t.cells)
                if (c.row == r) row << &c;
            std::sort(row.begin(), row.end(), [](auto* a, auto* b) { return a->col < b->col; });
            for (const layout::TableCell* c : std::as_const(row)) {
                const char* tag = head && r == 0 ? "th" : "td";
                QString a;
                if (c->colSpan > 1) a += QStringLiteral(" colspan=\"%1\"").arg(c->colSpan);
                if (c->rowSpan > 1) a += QStringLiteral(" rowspan=\"%1\"").arg(std::min(c->rowSpan, t.rows - r));
                if (c->centered) a += QStringLiteral(" class=\"c\"");
                const bool other = c->rtl != t.rtl && std::any_of(c->text.cbegin(), c->text.cend(), [](QChar x) { return x.isLetter(); });
                if (other) a += QStringLiteral(" dir=\"%1\"").arg(QLatin1String(c->rtl ? "rtl" : "ltr"));
                QString in = c->image.isNull() ? inline_(c->text, {}, c->bold && !(head && r == 0), false) : picture(c->image, 1.0, c->text);
                if (!c->image.isNull()) in.replace(QRegularExpression(QStringLiteral(" style=\"[^\"]*\"")), QStringLiteral(" style=\"width:%1em\"").arg(std::max(1.0, c->rect.width() * 0.9 / m_body), 0, 'f', 1));
                out += QStringLiteral("<%1%2>%3</%1>").arg(QLatin1String(tag), a, in);
            }
            if (row.isEmpty()) out += QStringLiteral("<td colspan=\"%1\"></td>").arg(std::max(1, t.cols));  // (all of it is covered from above)
            out += QStringLiteral("</tr>\n");
        }
        Q_UNUSED(textWidth)
        return out + QStringLiteral("</table>");
    }

    // A page of contents: its lines lead to pages, and here they lead to the places themselves, without the numbers
    bool contentsPage(int n) {
        QVector<LinkInfo> links = m_doc.links(m_numbers[n]);
        links.removeIf([](const LinkInfo& l) { return l.destPage < 0; });
        if (links.size() < 3) return false;
        const QVector<layout::Line> lines = layout::pageLines(m_doc, m_numbers[n]);
        struct Row {
            QString text;
            int to;
            bool rtl;
        };
        QVector<Row> rows;
        int others = 0;
        for (const auto& l : lines) {
            int to = -1;
            for (const LinkInfo& k : std::as_const(links))
                if (k.rect.top() < l.rect.center().y() && k.rect.bottom() > l.rect.center().y() && k.rect.intersects(l.rect)) to = k.destPage;
            static const QRegularExpression number(QStringLiteral("[\\s.…·_]*(?:(?<=[\\s.…·_])\\d{1,4})?\\s*$")), only(QStringLiteral("^[\\s.…·_\\d]*$"));
            if (only.match(l.text).hasMatch()) continue;  // (the number of a line, by itself)
            if (to >= 0) rows << Row{QString(l.text).remove(number).simplified(), to, l.rtl};
            else ++others;
        }
        if (rows.size() < 3 || others > 2 + rows.size() / 3) return false;
        for (const Block& b : std::as_const(m_pages[n].blocks))
            if (b.kind == Block::Kind::Heading && std::none_of(rows.cbegin(), rows.cend(), [&](const Row& r) { return key(r.text) == key(b.text); })) {
                Piece p;
                p.kind = Piece::Heading;
                p.level = std::clamp(b.level, 1, 3);
                p.rtl = b.rtl;
                p.id = QStringLiteral("h%1").arg(++m_heads);
                p.words = b.text.simplified();
                p.letters = b.text.size();
                p.html = takeMarks() + esc(p.words);
                m_pieces << p;
            }
        for (const Row& r : std::as_const(rows)) {
            QString target = QStringLiteral("page-%1").arg(r.to + 1);
            for (const Entry& e : std::as_const(m_outline))
                if (e.page == r.to && key(e.title) == key(r.text)) target = e.target;
            Piece p;
            p.rtl = r.rtl;
            p.letters = r.text.size();
            p.html = takeMarks() + QStringLiteral("<a href=\"\x01%1\x01\">%2</a>").arg(target, esc(r.text));
            m_pieces << p;
        }
        return true;
    }

    void page(int n) {
        const layout::Page& pg = m_pages[n];
        m_marks << m_numbers[n];
        if (contentsPage(n)) return;
        const auto& blocks = pg.blocks;
        double left = 1e9, right = 0, lowest = 0;
        qint64 letters = 0;
        for (const Block& b : blocks) {
            letters += b.text.size();
            if (b.background || b.kind == Block::Kind::Image) continue;
            left = std::min(left, b.rect.left());
            right = std::max(right, b.rect.right());
            lowest = std::max(lowest, b.rect.bottom());
        }
        const double textWidth = right > left ? right - left : pg.size.width();

        // ---- the notes at the foot of the page
        int notesFrom = int(blocks.size());
        static const QRegularExpression numbered(QStringLiteral("^\\s*[\\[(]?(\\d{1,3}|[*†‡]{1,3})[\\])]?[.:]?\\s*(?=\\S)")), number(QStringLiteral("^[\\[(]?(\\d{1,3}|[*†‡]{1,3})[\\])]?[.:]?$"));
        for (int i = int(blocks.size()) - 1; i >= 0; --i) {
            const Block& b = blocks[i];
            if ((b.kind != Block::Kind::Paragraph && b.kind != Block::Kind::ListItem) || b.size > m_body * 0.93 || b.rect.top() < pg.size.height() * 0.3 || b.stream > 0) break;
            if (b.kind == Block::Kind::ListItem ? number.match(b.marker).hasMatch() : numbered.match(b.text).hasMatch()) notesFrom = i;
        }
        QHash<QString, int> notes;
        const int firstNote = int(m_notes.size());
        for (int i = notesFrom; i < blocks.size(); ++i) {
            const Block& b = blocks[i];
            const auto m = b.kind == Block::Kind::ListItem ? number.match(b.marker) : numbered.match(b.text);
            if (m.hasMatch() && !notes.contains(m.captured(1))) {
                Note note;
                note.number = m.captured(1);
                note.id = QStringLiteral("n%1-%2").arg(m_numbers[n] + 1).arg(notes.size() + 1);
                note.rtl = b.rtl;
                note.piece = -1;
                const qsizetype skip = b.kind == Block::Kind::ListItem ? 0 : m.capturedLength();
                note.html = inline_(b.text.mid(skip), b.look.size() == b.text.size() ? b.look.mid(skip) : QByteArray(), b.bold, b.italic);
                notes.insert(note.number, int(m_notes.size()));
                m_notes << note;
            } else if (m_notes.size() > firstNote) m_notes.last().html += QStringLiteral("<br/>") + inline_((b.marker + ' ' + b.text).trimmed(), {}, b.bold, b.italic);
        }

        bool first = true;
        for (int i = 0; i < notesFrom; ++i) {
            const Block& b = blocks[i];
            if (b.kind == Block::Kind::Image) {
                if (b.background && letters > 20) continue;  // (the paper behind the words, or the scan that they were read from)
                Piece p;
                p.kind = Piece::Picture;
                p.html = takeMarks() + picture(b.image, b.rect.width() / std::max(1.0, std::max(textWidth, pg.size.width() * 0.6)));
                m_pieces << p;
                first = false;
                continue;
            }
            Piece p;
            p.rtl = b.rtl;
            p.size = b.size;
            p.letters = b.text.size();
            if (b.kind == Block::Kind::Table) {
                const QString marks = takeMarks();
                p.kind = Piece::Table;
                p.html = (marks.isEmpty() ? QString() : QStringLiteral("<div>") + marks + QStringLiteral("</div>\n")) + table(b, textWidth);
                m_pieces << p;
                first = false;
                continue;
            }
            if (b.text.trimmed().isEmpty() && b.marker.isEmpty()) continue;
            static const QRegularExpression ends(QStringLiteral("[.!?:;…][\"'”’״»)\\]\\s\\d]*$"));
            p.open = b.kind != Block::Kind::Heading && !b.centered && !ends.match(b.text).hasMatch() && (b.lines > 1 || b.rect.width() > textWidth * 0.8);
            // a paragraph that began on the page before
            if (first && b.kind == Block::Kind::Paragraph && !b.centered && !m_pieces.isEmpty()) {
                Piece& last = m_pieces.last();
                if ((last.kind == Piece::Paragraph || last.kind == Piece::Item) && last.open && last.rtl == b.rtl && std::abs(last.size - b.size) < 0.7 && b.text.trimmed().front().isLetterOrNumber() && !b.text.trimmed().front().isUpper()) {
                    first = false;
                    const int at = int(m_pieces.size()) - 1;
                    static const QRegularExpression broken(QStringLiteral("(?<=\\p{L})[-\\x{00AD}\\x{2010}]$"));
                    QString glue = QStringLiteral(" ");
                    if (broken.match(last.html).hasMatch()) {
                        if (b.text.trimmed().front().isLower()) last.html.chop(1);
                        glue.clear();
                    }
                    const QString marks = takeMarks();
                    const int noteCount = int(m_notes.size());
                    const QString more = inline_(b.text, b.look, b.bold, b.italic, notes);
                    for (int k = firstNote; k < noteCount; ++k)
                        if (m_notes[k].piece == int(m_pieces.size())) m_notes[k].piece = at;
                    m_pieces[at].html += marks.isEmpty() ? glue + more : glue + marks + more;
                    m_pieces[at].open = p.open;
                    m_pieces[at].letters += p.letters;
                    continue;
                }
            }
            first = false;
            QStringList classes;
            if (b.centered) classes << QStringLiteral("c");
            const QString marks = takeMarks();
            if (b.kind == Block::Kind::Heading) {
                p.kind = Piece::Heading;
                p.level = std::clamp(b.level, 1, 3);
                p.words = ((b.marker.isEmpty() ? QString() : b.marker + ' ') + b.text).simplified();
                p.id = m_named.value({n, i});
                if (p.id.isEmpty()) p.id = QStringLiteral("h%1").arg(++m_heads);
                QByteArray look = b.look;
                for (char& l : look) l &= ~(layout::Bold | layout::Underlined);
                p.html = marks + (b.marker.isEmpty() ? QString() : esc(b.marker) + ' ') + inline_(b.text, look, false, false, notes);
            } else {
                if (b.size > 0 && b.size < m_body * 0.86) classes << QStringLiteral("small");
                if (b.size > m_body * 1.25) classes << QStringLiteral("large");
                p.html = marks + inline_(b.text, b.look, b.bold, b.italic, notes);
                if (b.kind == Block::Kind::ListItem) p.kind = Piece::Item, p.marker = b.marker, p.ordered = b.ordered;
            }
            p.classes = classes.join(' ');
            m_pieces << p;
        }
        for (int k = firstNote; k < m_notes.size(); ++k)
            if (m_notes[k].piece < 0) m_notes[k].piece = std::max(0, int(m_pieces.size()) - 1);  // (nothing on the page mentions it)
        for (int k = firstNote; k < m_notes.size(); ++k) m_notes[k].piece = std::min(m_notes[k].piece, std::max(0, int(m_pieces.size()) - 1));
    }

    // Files: one for each chapter
    void cut() {
        if (!m_marks.isEmpty()) {  // empty pages at the end
            Piece p;
            p.html = takeMarks();
            m_pieces << p;
        }
        int count[5] = {};
        for (const Piece& p : std::as_const(m_pieces))
            if (p.kind == Piece::Heading) ++count[p.level];
        int level = 0;
        for (int l = 1; l <= 3 && !level; ++l)
            if (count[l] > 1) level = l;
        QVector<int> from{0};
        qsizetype letters = 0;
        for (int i = 1; i < m_pieces.size(); ++i) {
            letters += m_pieces[i - 1].html.size();
            const Piece& p = m_pieces[i];
            const bool chapter = p.kind == Piece::Heading && level && p.level <= level && m_pieces[i - 1].kind != Piece::Heading && letters > 0;
            // (and a long book without chapters: some readers cannot hold a very long file)
            const bool longOne = letters > 250000 && p.kind != Piece::Item && p.html.contains(QLatin1String("doc-pagebreak"));
            if (chapter || longOne) from << i, letters = 0;
        }
        for (int c = 0; c < from.size(); ++c) {
            const int a = from[c], e = c + 1 < from.size() ? from[c + 1] : int(m_pieces.size());
            const QString name = QStringLiteral("part-%1.xhtml").arg(c + 1, 3, 10, QLatin1Char('0'));
            QString title, x;
            for (int i = a; i < e; ++i) {
                const Piece& p = m_pieces[i];
                if (title.isEmpty() && p.kind == Piece::Heading) title = p.words;
                const QString dir = p.rtl != m_rtl && p.kind != Piece::Picture && p.letters > 0 ? QStringLiteral(" dir=\"%1\"").arg(QLatin1String(p.rtl ? "rtl" : "ltr")) : QString();
                const QString cls = p.classes.isEmpty() ? QString() : QStringLiteral(" class=\"%1\"").arg(p.classes);
                switch (p.kind) {
                case Piece::Heading: x += QStringLiteral("<h%1 id=\"%2\"%3%4>%5</h%1>\n").arg(p.level).arg(p.id, cls, dir, p.html); break;
                case Piece::Picture: x += QStringLiteral("<div class=\"picture\">%1</div>\n").arg(p.html); break;
                case Piece::Table: x += p.html + '\n'; break;
                case Piece::Item: {
                    // the items that follow one another are one list; its numbers stay as they are printed
                    static const QRegularExpression plainNumber(QStringLiteral("^(\\d{1,4})\\.$"));
                    const auto m = plainNumber.match(p.marker);
                    const bool counted = m.hasMatch();
                    const bool bullets = !p.ordered && std::none_of(p.marker.cbegin(), p.marker.cend(), [](QChar ch) { return ch.isLetterOrNumber(); });
                    x += counted ? QStringLiteral("<ol start=\"%1\"%2>\n").arg(m.captured(1)).arg(dir) : bullets ? QStringLiteral("<ul%1>\n").arg(dir) : QStringLiteral("<ul class=\"marks\"%1>\n").arg(dir);
                    int next = m.captured(1).toInt();
                    int k = i;
                    for (; k < e && m_pieces[k].kind == Piece::Item && m_pieces[k].rtl == p.rtl; ++k, ++next) {
                        const Piece& q = m_pieces[k];
                        const bool b2 = !q.ordered && std::none_of(q.marker.cbegin(), q.marker.cend(), [](QChar ch) { return ch.isLetterOrNumber(); });
                        const auto m2 = plainNumber.match(q.marker);
                        if (counted ? !m2.hasMatch() || m2.captured(1).toInt() != next : bullets ? !b2 : (b2 || m2.hasMatch())) break;
                        x += QStringLiteral("<li>") + (counted || bullets ? QString() : esc(q.marker) + ' ') + q.html + QStringLiteral("</li>\n");
                    }
                    x += counted ? QStringLiteral("</ol>\n") : QStringLiteral("</ul>\n");
                    i = k - 1;
                    break;
                }
                case Piece::Paragraph: x += QStringLiteral("<p%1%2>%3</p>\n").arg(cls, dir, p.html); break;
                }
            }
            // the notes of the chapter, at its end
            QString notes;
            for (const Note& n : std::as_const(m_notes)) {
                if (n.piece < a || n.piece >= e) continue;
                const QString mark = n.back.isEmpty() ? esc(n.number) : QStringLiteral("<a href=\"#%1\" role=\"doc-backlink\">%2</a>").arg(n.back, esc(n.number));
                notes += QStringLiteral("<aside epub:type=\"footnote\" role=\"doc-footnote\" id=\"%1\"%2><p>%3. %4</p></aside>\n").arg(n.id, n.rtl != m_rtl ? QStringLiteral(" dir=\"%1\"").arg(QLatin1String(n.rtl ? "rtl" : "ltr")) : QString(), mark, n.html);
            }
            if (!notes.isEmpty()) x += QStringLiteral("<section epub:type=\"footnotes\" class=\"notes\">\n<hr/>\n") + notes + QStringLiteral("</section>\n");
            static const QRegularExpression ids(QStringLiteral(" id=\"([^\"]+)\""));
            for (auto it = ids.globalMatch(x); it.hasNext();) m_fileOf.insert(it.next().captured(1), name);
            m_parts << Chapter{name, title, x};
        }
        static const QRegularExpression to(QStringLiteral("\x01([^\x01]+)\x01"));
        for (Chapter& c : m_parts)
            for (auto m = to.match(c.html); m.hasMatch(); m = to.match(c.html, m.capturedStart())) {
                const QString file = m_fileOf.value(m.captured(1), m_parts.first().name);
                if (!m_fileOf.contains(m.captured(1))) {
                    c.html.replace(m.capturedStart(), m.capturedLength(), file == c.name ? QStringLiteral("#") : file);
                    continue;
                }
                c.html.replace(m.capturedStart(), m.capturedLength(), (file == c.name ? QString() : file) + '#' + m.captured(1));
            }
    }

    QVector<QPair<QString, QByteArray>> package() {
        QString title = m_doc.metadata(QStringLiteral("Title")).simplified();
        static const QRegularExpression office(QStringLiteral("^Microsoft \\w+ - |\\.(docx?|pptx?|xlsx?|pdf|rtf|odt|indd|qxd)$"), QRegularExpression::CaseInsensitiveOption);
        title = title.remove(office).trimmed();
        if (title.isEmpty() || title.compare(QLatin1String("untitled"), Qt::CaseInsensitive) == 0) title = m_doc.filePath().isEmpty() ? m_doc.displayName() : QFileInfo(m_doc.filePath()).completeBaseName();
        if (title.isEmpty()) title = QStringLiteral("PDF");
        const QString author = m_doc.metadata(QStringLiteral("Author")).simplified();
        QString lang = access::guessLanguage(m_doc);
        if (lang.isEmpty()) lang = m_rtl ? QStringLiteral("he") : QStringLiteral("en");
        const QString dir = QLatin1String(m_rtl ? "rtl" : "ltr");
        const QString id = QStringLiteral("urn:uuid:") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        const QString contents = lang.startsWith(QLatin1String("he")) ? QStringLiteral("תוכן העניינים") : lang.startsWith(QLatin1String("ru")) ? QStringLiteral("Содержание") : QStringLiteral("Contents");

        QVector<QPair<QString, QByteArray>> files;
        files << qMakePair(QStringLiteral("META-INF/container.xml"), QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
                                                                                "<rootfile full-path=\"EPUB/book.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n"));
        QString manifest, spine;
        auto add = [&](const QString& name, const QByteArray& data, const QString& itemId, const char* type, const QString& more = {}) {
            files << qMakePair(QStringLiteral("EPUB/") + name, data);
            manifest += QStringLiteral("<item id=\"%1\" href=\"%2\" media-type=\"%3\"%4/>\n").arg(itemId, name, QLatin1String(type), more);
        };
        auto xhtml = [&](const QString& head, const QString& body) {
            return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\" lang=\"%1\" xml:lang=\"%1\" dir=\"%2\">\n"
                                  "<head>\n<meta charset=\"UTF-8\"/>\n<title>%3</title>\n<link rel=\"stylesheet\" type=\"text/css\" href=\"book.css\"/>\n</head>\n<body>\n")
                       .arg(lang, dir, head) + body + QStringLiteral("</body>\n</html>\n");
        };
        add(QStringLiteral("book.css"), QByteArray("body { margin: 0 4%; line-height: 1.5; }\n"
                                                   "h1, h2, h3 { line-height: 1.25; margin: 1.2em 0 .5em; page-break-after: avoid; break-after: avoid; }\n"
                                                   "h1 { font-size: 1.6em; }\nh2 { font-size: 1.3em; }\nh3 { font-size: 1.1em; }\n"
                                                   "p { margin: 0 0 .7em; }\n.c { text-align: center; }\n.small { font-size: .85em; }\n.large { font-size: 1.3em; }\n"
                                                   ".picture { margin: 1em 0; text-align: center; page-break-inside: avoid; break-inside: avoid; }\nimg { max-width: 100%; height: auto; }\n"
                                                   "table { border-collapse: collapse; margin: 1em 0; }\ntd, th { border: 1px solid #888; padding: .25em .5em; vertical-align: top; }\n"
                                                   "ul.marks { list-style-type: none; }\nsup, sub { line-height: 0; }\n.notes { font-size: .9em; margin-top: 2em; }\n"),
            QStringLiteral("css"), "text/css");
        // the first page is the picture of the cover
        if (!m_numbers.isEmpty()) {
            const QSizeF s = m_doc.pageSize(m_numbers.first());
            const double k = 1400 / std::max(100.0, std::max(s.width(), s.height()));
            const QImage look = m_doc.render(m_numbers.first(), k);
            if (!look.isNull()) {
                QImage white(look.size(), QImage::Format_RGB32);
                white.fill(Qt::white);
                QPainter p(&white);
                p.drawImage(0, 0, look);
                p.end();
                QByteArray jpg;
                QBuffer b(&jpg);
                b.open(QIODevice::WriteOnly);
                white.save(&b, "JPG", 82);
                add(QStringLiteral("images/cover.jpg"), jpg, QStringLiteral("cover"), "image/jpeg", QStringLiteral(" properties=\"cover-image\""));
            }
        }
        for (int i = 0; i < m_media.size(); ++i) add(m_media[i].first, m_media[i].second, QStringLiteral("picture%1").arg(i + 1), m_media[i].first.endsWith(QLatin1String("jpg")) ? "image/jpeg" : "image/png");
        for (int i = 0; i < m_parts.size(); ++i) {
            add(m_parts[i].name, xhtml(esc(m_parts[i].title.isEmpty() ? title : m_parts[i].title), m_parts[i].html).toUtf8(), QStringLiteral("part%1").arg(i + 1), "application/xhtml+xml");
            spine += QStringLiteral("<itemref idref=\"part%1\"/>\n").arg(i + 1);
        }

        // ---- the contents, twice: for the readers of today and for the old ones
        QVector<Entry> entries;
        for (const Entry& e : std::as_const(m_contents))
            if (m_fileOf.contains(e.target) && !e.title.trimmed().isEmpty()) entries << e;
        if (entries.isEmpty() && !m_parts.isEmpty()) entries << Entry{title, QString(), 0};
        auto place = [&](const Entry& e) { return e.target.isEmpty() ? m_parts.first().name : m_fileOf.value(e.target) + '#' + e.target; };
        QString list = QStringLiteral("<ol>\n"), points;
        QVector<int> open;  // the depths that are open
        int deepest = 1, point = 0;
        QHash<QString, int> order;  // (two names of one place have one number)
        bool inner = true;
        auto close = [&](int depth) {  // everything that is not above this depth
            inner = true;
            while (!open.isEmpty() && open.last() >= depth) {
                if (!inner) list += QStringLiteral("</ol>\n");
                open.removeLast();
                list += QStringLiteral("</li>\n");
                points += QStringLiteral("</navPoint>\n");
                inner = false;
            }
        };
        for (const Entry& e : std::as_const(entries)) {
            close(e.depth);
            if (inner && !open.isEmpty()) list += QStringLiteral("<ol>\n");
            open << e.depth;
            deepest = std::max(deepest, int(open.size()));
            list += QStringLiteral("<li><a href=\"%1\">%2</a>").arg(place(e), attr(e.title));
            const QString to = place(e);
            if (!order.contains(to)) order.insert(to, int(order.size()) + 1);
            points += QStringLiteral("<navPoint id=\"p%1\" playOrder=\"%2\">").arg(++point).arg(order.value(to)) + QStringLiteral("<navLabel><text>%1</text></navLabel><content src=\"%2\"/>").arg(attr(e.title), to);
        }
        close(-1);
        list += QStringLiteral("</ol>\n");
        QString pages;
        for (int n : std::as_const(m_numbers))
            if (const QString mark = QStringLiteral("page-%1").arg(n + 1); m_fileOf.contains(mark)) pages += QStringLiteral("<li><a href=\"%1#%2\">%3</a></li>\n").arg(m_fileOf.value(mark), mark).arg(n + 1);
        const QString nav = QStringLiteral("<nav epub:type=\"toc\" role=\"doc-toc\" id=\"toc\">\n<h1>%1</h1>\n").arg(contents) + list + QStringLiteral("</nav>\n") +
                            (pages.isEmpty() ? QString() : QStringLiteral("<nav epub:type=\"page-list\" role=\"doc-pagelist\" hidden=\"hidden\">\n<ol>\n") + pages + QStringLiteral("</ol>\n</nav>\n"));
        add(QStringLiteral("contents.xhtml"), xhtml(contents, nav).toUtf8(), QStringLiteral("contents"), "application/xhtml+xml", QStringLiteral(" properties=\"nav\""));
        add(QStringLiteral("toc.ncx"),
            (QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\" xml:lang=\"%1\">\n<head><meta name=\"dtb:uid\" content=\"%2\"/><meta name=\"dtb:depth\" content=\"%3\"/>"
                            "<meta name=\"dtb:totalPageCount\" content=\"0\"/><meta name=\"dtb:maxPageNumber\" content=\"0\"/></head>\n<docTitle><text>")
                 .arg(lang, id).arg(deepest) + esc(title) + QStringLiteral("</text></docTitle>\n<navMap>\n") + points + QStringLiteral("</navMap>\n</ncx>\n")).toUtf8(),
            QStringLiteral("ncx"), "application/x-dtbncx+xml");

        QString opf = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\" xml:lang=\"%1\" dir=\"%2\">\n"
                                     "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n<dc:identifier id=\"id\">%3</dc:identifier>\n<dc:title>").arg(lang, dir, id) + esc(title) + QStringLiteral("</dc:title>\n");
        if (!author.isEmpty()) opf += QStringLiteral("<dc:creator>") + esc(author) + QStringLiteral("</dc:creator>\n");
        opf += QStringLiteral("<dc:language>%1</dc:language>\n<meta property=\"dcterms:modified\">%2</meta>\n").arg(lang, QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ssZ")));
        opf += QStringLiteral("<meta name=\"cover\" content=\"cover\"/>\n</metadata>\n<manifest>\n") + manifest + QStringLiteral("</manifest>\n<spine toc=\"ncx\" page-progression-direction=\"%1\">\n").arg(dir) + spine + QStringLiteral("</spine>\n</package>\n");
        files << qMakePair(QStringLiteral("EPUB/book.opf"), opf.toUtf8());
        return files;
    }

    struct Chapter {
        QString name, title, html;
    };
    PdfDocument& m_doc;
    QVector<layout::Page> m_pages;
    QList<int> m_numbers, m_marks;
    double m_body = 11;
    bool m_rtl = false;
    qint64 m_letters = 0;
    int m_heads = 0;
    QHash<QPair<int, int>, QString> m_named;  // page and block -> the name of its heading
    QVector<Piece> m_pieces;
    QVector<Note> m_notes;
    QVector<Entry> m_outline, m_contents;
    QVector<QPair<QString, QByteArray>> m_media;
    QVector<Chapter> m_parts;
    QHash<QString, QString> m_fileOf;
};

}  // namespace

bool fromPdf(PdfDocument& doc, const QString& outPath, QString* error, const QList<int>& pages, int* letters) {
    Writer w(doc, pages);
    w.build();
    if (letters) *letters = int(std::min<qint64>(w.letters(), INT_MAX));
    return w.save(outPath, error);
}

}  // namespace yeria::epub
