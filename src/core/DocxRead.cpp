// Word (.docx) -> PDF by Yeria itself: for a computer without Office, and for a file that Office gave back empty. The words,
// the headings, lists, tables, pictures and footnotes are kept; the exact look of the pages is not.
#include "core/Epub.h"

#include "core/Compose.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QXmlStreamReader>

#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <algorithm>
#include <cmath>
#include <functional>

namespace yeria::epub {

namespace {

constexpr qint64 kMost = 120'000'000;  // of one part, unpacked

QString val(const QXmlStreamReader& x, const char* name = "val") {
    for (const auto& a : x.attributes())
        if (a.name() == QLatin1String(name)) return a.value().toString();
    return {};
}
bool on(const QXmlStreamReader& x) {
    const QString v = val(x);
    return v.isEmpty() || (v != QLatin1String("0") && v != QLatin1String("false") && v != QLatin1String("none") && v != QLatin1String("off"));
}
QString esc(const QString& s) {
    QString o = s.toHtmlEscaped();
    o.removeIf([](QChar c) { return c.unicode() < 0x20; });
    return o;
}

class Docx {
public:
    explicit Docx(const QString& path) : m_zip(path) {
        if (m_zip.status() == QZipReader::NoError)
            for (const auto& f : m_zip.fileInfoList())
                if (f.isFile) m_files.insert(f.filePath, f.size);
        relations(QStringLiteral("_rels/.rels"), &m_top);
        m_main = QStringLiteral("word/document.xml");
        for (const auto& r : std::as_const(m_top))
            if (r.type.endsWith(QLatin1String("/officeDocument"))) m_main = r.target.startsWith('/') ? r.target.mid(1) : r.target;
        m_dir = m_main.contains('/') ? m_main.section('/', 0, -2) + '/' : QString();
        styles();
        numbering();
    }
    bool ok() const { return m_files.contains(m_main); }

    // The words of the document, as a page of an e-book (Epub.h knows how to read it)
    QString html() {
        QString out = part(m_main);
        QString head;
        for (const Rel& r : std::as_const(m_rels[m_main]))
            if (r.id == m_header) head = part(at(r.target));  // (a letter has its logo there)
        for (const Rel& r : std::as_const(m_rels[m_main]))
            if (r.id == m_footer) footer = plain(part(at(r.target)));
        QString notes;
        if (!m_notes.isEmpty())
            for (const Rel& r : std::as_const(m_rels[m_main]))
                if (r.type.endsWith(QLatin1String("/footnotes")) || r.type.endsWith(QLatin1String("/endnotes"))) notes += part(at(r.target));
        return head + out + notes;
    }
    QByteArray data(const QString& name) {
        const auto it = m_files.constFind(name);
        return it == m_files.cend() || it.value() > kMost ? QByteArray() : m_zip.fileData(name);
    }

    QSet<QString> pictures;
    QString footer, font;
    double size = 0;                      // points, of ordinary text
    double page[2] = {0, 0}, margins[4] = {0, 0, 0, 0};  // mm; top right bottom left
    qint64 letters = 0;

private:
    struct Rel {
        QString id, type, target;
    };
    struct Style {
        QString base, font;
        int level = 0;  // of a heading
        double size = 0;
        QString numId;
        int bold = -1, italic = -1;
        QString align;
    };

    struct Level {
        QString kind = QStringLiteral("bullet"), text;
        int start = 1;
        QString number(int n) const {
            if (kind.startsWith(QLatin1String("hebrew"))) return compose::hebrewNumber(n);
            if ((kind == QLatin1String("lowerLetter") || kind == QLatin1String("upperLetter")) && n <= 26) return QString(QChar((kind[0] == 'l' ? 'a' : 'A') + n - 1));
            if (kind == QLatin1String("lowerRoman") || kind == QLatin1String("upperRoman")) {
                static const std::pair<int, const char*> of[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"}, {50, "l"}, {40, "xl"}, {10, "x"}, {9, "ix"}, {5, "v"}, {4, "iv"}, {1, "i"}};
                QString s;
                for (const auto& [v, l] : of)
                    for (; n >= v; n -= v) s += QLatin1String(l);
                return kind[0] == 'u' ? s.toUpper() : s;
            }
            return QString::number(n);
        }
    };

    QString at(const QString& target) const { return target.startsWith('/') ? target.mid(1) : QDir::cleanPath(m_dir + target); }

    void relations(const QString& name, QVector<Rel>* to) {
        QXmlStreamReader x(data(name));
        while (!x.atEnd())
            if (x.readNext() == QXmlStreamReader::StartElement && x.name() == QLatin1String("Relationship")) *to << Rel{val(x, "Id"), val(x, "Type"), val(x, "Target")};
    }

    void styles() {
        QXmlStreamReader x(data(m_dir + QStringLiteral("styles.xml")));
        QString id;
        bool defaults = false;
        while (!x.atEnd()) {
            const auto t = x.readNext();
            if (t == QXmlStreamReader::EndElement && x.name() == QLatin1String("docDefaults")) defaults = false;
            if (t != QXmlStreamReader::StartElement) continue;
            const QStringView n = x.name();
            if (n == QLatin1String("docDefaults")) defaults = true;
            else if (n == QLatin1String("style")) {
                id = val(x, "styleId");
                if (val(x, "type") == QLatin1String("paragraph") && val(x, "default") == QLatin1String("1")) m_normal = id;
            } else if (n == QLatin1String("name") && !id.isEmpty()) {
                const QString name = val(x).toLower();
                if (name.startsWith(QLatin1String("heading ")) && name.size() == 9) m_styles[id].level = std::clamp(name.mid(8).toInt(), 1, 4);
                else if (name == QLatin1String("title")) m_styles[id].level = 1;
            } else if (n == QLatin1String("basedOn")) m_styles[id].base = val(x);
            else if (n == QLatin1String("outlineLvl") && !id.isEmpty() && val(x).toInt() < 9) m_styles[id].level = std::clamp(val(x).toInt() + 1, 1, 4);
            else if (n == QLatin1String("numId")) m_styles[id].numId = val(x);
            else if (n == QLatin1String("jc")) m_styles[id].align = val(x);
            else if (n == QLatin1String("b")) m_styles[id].bold = on(x);
            else if (n == QLatin1String("i")) m_styles[id].italic = on(x);
            else if (n == QLatin1String("sz") || n == QLatin1String("szCs")) (defaults ? size : m_styles[id].size) = val(x).toDouble() / 2;
            else if (n == QLatin1String("rFonts")) {
                const QString f = val(x, "cs").isEmpty() ? val(x, "ascii") : val(x, "cs");
                if (!f.isEmpty()) (defaults ? font : m_styles[id].font) = f;
            }
        }
        if (const Style s = m_styles.value(m_normal); !m_normal.isEmpty()) {
            if (s.size > 0) size = s.size;
            if (!s.font.isEmpty()) font = s.font;
        }
    }
    // What a style says, or the one that it is made from
    template <class T>
    T said(QString id, T Style::* what, T nothing) const {
        for (int k = 0; k < 12 && !id.isEmpty(); ++k) {
            const auto it = m_styles.constFind(id);
            if (it == m_styles.cend()) break;
            if (it.value().*what != nothing) return it.value().*what;
            id = it.value().base;
        }
        return nothing;
    }

    void numbering() {
        QXmlStreamReader x(data(m_dir + QStringLiteral("numbering.xml")));
        QHash<QString, QHash<int, Level>> kinds;
        QString abs, num;
        int level = 0;
        while (!x.atEnd()) {
            if (x.readNext() != QXmlStreamReader::StartElement) continue;
            if (x.name() == QLatin1String("abstractNum")) abs = val(x, "abstractNumId");
            else if (x.name() == QLatin1String("lvl")) level = val(x, "ilvl").toInt();
            else if (x.name() == QLatin1String("numFmt") && num.isEmpty()) kinds[abs][level].kind = val(x);
            else if (x.name() == QLatin1String("lvlText") && num.isEmpty()) kinds[abs][level].text = val(x);
            else if (x.name() == QLatin1String("start") && num.isEmpty()) kinds[abs][level].start = val(x).toInt();
            else if (x.name() == QLatin1String("num")) num = val(x, "numId");
            else if (x.name() == QLatin1String("abstractNumId") && !num.isEmpty()) m_lists[num] = kinds.value(val(x));
        }
    }

    static QString plain(QString h) {
        static const QRegularExpression tags(QStringLiteral("<[^>]*>"));
        QString s = h.replace(QLatin1String("</p>"), QLatin1String("\n")).remove(tags).trimmed();
        s.replace(QLatin1String("&lt;"), QLatin1String("<")).replace(QLatin1String("&gt;"), QLatin1String(">")).replace(QLatin1String("&quot;"), QLatin1String("\"")).replace(QLatin1String("&amp;"), QLatin1String("&"));
        return s.split('\n', Qt::SkipEmptyParts).join(QStringLiteral(" | ")).simplified();
    }

    struct Look {
        bool bold = false, italic = false, underline = false, hidden = false;
        QString place;  // superscript, subscript
    };

    QString part(const QString& name) {
        if (!m_rels.contains(name)) {
            QVector<Rel> r;
            relations((name.contains('/') ? name.section('/', 0, -2) + '/' : QString()) + QStringLiteral("_rels/") + name.section('/', -1) + QStringLiteral(".rels"), &r);
            m_rels.insert(name, r);
        }
        m_now = name;
        QXmlStreamReader x(data(name));
        x.readNextStartElement();
        QString out;
        body(x, out);
        closeLists(out, 0);
        return out;
    }

    void closeLists(QString& out, int to) {
        while (m_open.size() > to) out += QStringLiteral("</") + m_open.takeLast() + '>';
    }

    // Everything inside the element that is open, up to its end
    void body(QXmlStreamReader& x, QString& out) {
        while (!x.atEnd()) {
            const auto t = x.readNext();
            if (t == QXmlStreamReader::EndElement) return;
            if (t != QXmlStreamReader::StartElement) continue;
            const QStringView n = x.name();
            if (n == QLatin1String("p")) paragraph(x, out);
            else if (n == QLatin1String("tbl")) closeLists(out, 0), table(x, out);
            else if (n == QLatin1String("sectPr")) section(x);
            else if (n == QLatin1String("footnote") || n == QLatin1String("endnote")) {
                const QString id = (n == QLatin1String("footnote") ? QStringLiteral("f") : QStringLiteral("e")) + val(x, "id");
                if (!m_notes.contains(id)) {
                    x.skipCurrentElement();
                    continue;
                }
                closeLists(out, 0);
                QString in;
                body(x, in);
                closeLists(in, 0);
                out += QStringLiteral("<aside epub:type=\"footnote\" id=\"%1\">%2</aside>").arg(id, in);
            } else if (n == QLatin1String("sdtPr") || n == QLatin1String("Fallback") || n == QLatin1String("del") || n == QLatin1String("moveFrom")) x.skipCurrentElement();
            else body(x, out);  // (body, sdt, sdtContent, ins, customXml, AlternateContent, Choice ...)
        }
    }

    void section(QXmlStreamReader& x) {
        while (!x.atEnd()) {
            const auto t = x.readNext();
            if (t == QXmlStreamReader::EndElement && x.name() == QLatin1String("sectPr")) return;
            if (t != QXmlStreamReader::StartElement) continue;
            auto mm = [&](const char* a) { return val(x, a).toDouble() / 1440 * 25.4; };
            if (x.name() == QLatin1String("pgSz")) page[0] = mm("w"), page[1] = mm("h");
            else if (x.name() == QLatin1String("pgMar")) margins[0] = mm("top"), margins[1] = mm("right"), margins[2] = mm("bottom"), margins[3] = mm("left");
            else if (x.name() == QLatin1String("headerReference") && (m_header.isEmpty() || val(x, "type") == QLatin1String("first"))) m_header = val(x, "id");
            else if (x.name() == QLatin1String("footerReference") && (m_footer.isEmpty() || val(x, "type") == QLatin1String("default"))) m_footer = val(x, "id");
        }
    }

    void paragraph(QXmlStreamReader& x, QString& out) {
        QString style, align, numId, words, after;
        int level = 0;
        bool newPage = false;
        QString link;
        std::function<void()> inside = [&] {
            while (!x.atEnd()) {
                const auto t = x.readNext();
                if (t == QXmlStreamReader::EndElement) return;
                if (t != QXmlStreamReader::StartElement) continue;
                const QStringView n = x.name();
                if (n == QLatin1String("pPr")) {
                    int depth = 1;
                    while (!x.atEnd() && depth > 0) {
                        const auto u = x.readNext();
                        if (u == QXmlStreamReader::EndElement) --depth;
                        if (u != QXmlStreamReader::StartElement) continue;
                        if (x.name() == QLatin1String("sectPr")) {  // (reads its own end)
                            section(x);
                            newPage = false;
                            after += QStringLiteral("<div style=\"page-break-before:always\"></div>");
                            continue;
                        }
                        if (x.name() == QLatin1String("rPr")) {
                            x.skipCurrentElement();
                            continue;
                        }
                        ++depth;
                        if (x.name() == QLatin1String("pStyle")) style = val(x);
                        else if (x.name() == QLatin1String("jc")) align = val(x);
                        else if (x.name() == QLatin1String("numId")) numId = val(x);
                        else if (x.name() == QLatin1String("ilvl")) level = val(x).toInt();
                        else if (x.name() == QLatin1String("pageBreakBefore")) newPage = on(x);
                    }
                } else if (n == QLatin1String("r")) run(x, words, after, link, style);
                else if (n == QLatin1String("hyperlink")) {
                    const QString id = val(x, "id");
                    for (const Rel& r : std::as_const(m_rels[m_now]))
                        if (r.id == id && !id.isEmpty()) link = r.target;
                    inside();
                    link.clear();
                } else if (n == QLatin1String("t") || n == QLatin1String("v")) {  // the letters of a formula
                    const QString s = x.readElementText(QXmlStreamReader::SkipChildElements);
                    letters += s.size();
                    words += esc(s);
                } else if (n == QLatin1String("del") || n == QLatin1String("moveFrom") || n == QLatin1String("Fallback") || n == QLatin1String("sdtPr") || n == QLatin1String("rPr")) x.skipCurrentElement();
                else inside();
            }
        };
        inside();

        const int heading = said(style, &Style::level, 0);
        if (numId.isEmpty()) numId = said(style, &Style::numId, QString());
        if (align.isEmpty()) align = said(style, &Style::align, QString());
        const bool item = heading == 0 && !numId.isEmpty() && numId != QLatin1String("0") && !words.trimmed().isEmpty();
        const QString css = (align == QLatin1String("center") ? QStringLiteral("text-align:center;") : QString()) + (newPage ? QStringLiteral("page-break-before:always;") : QString());
        const QString attr = css.isEmpty() ? QString() : QStringLiteral(" style=\"%1\"").arg(css);
        if (item) {
            level = std::clamp(level, 0, 5);
            const QHash<int, Level> list = m_lists.value(numId);
            const Level how = list.value(level);
            // (a list goes on counting after a paragraph between its items)
            for (auto it = m_count.begin(); it != m_count.end();) it = it.key().section('/', 0, 0) == numId && it.key().section('/', 1).toInt() > level ? m_count.erase(it) : std::next(it);
            const QString counted = numId + '/' + QString::number(level);
            const int number = m_count.contains(counted) ? ++m_count[counted] : *m_count.insert(counted, how.start);
            const bool bullet = how.kind == QLatin1String("bullet") || how.kind == QLatin1String("none");
            if (!bullet && (how.kind != QLatin1String("decimal") || how.text != QStringLiteral("%%1.").arg(level + 1))) {
                // "א." "(3)" "2.1": as it is written there
                closeLists(out, 0);
                QString label = how.text;
                for (int k = 0; k <= level; ++k) label.replace('%' + QString::number(k + 1), list.value(k).number(m_count.value(numId + '/' + QString::number(k), list.value(k).start)));
                out += QStringLiteral("<p") + attr + '>' + esc(label) + ' ' + words + QStringLiteral("</p>");
            } else {
                const QString tag = bullet ? QStringLiteral("ul") : QStringLiteral("ol");
                closeLists(out, level + 1);
                if (m_open.size() == level + 1 && m_open.last() != tag) closeLists(out, level);
                while (m_open.size() <= level) {
                    out += '<' + tag + (!bullet && m_open.size() == level && number > 1 ? QStringLiteral(" start=\"%1\"").arg(number) : QString()) + '>';
                    m_open << tag;
                }
                out += QStringLiteral("<li>") + words + QStringLiteral("</li>");
            }
        } else {
            closeLists(out, 0);
            const QString tag = heading > 0 && !words.trimmed().isEmpty() ? QStringLiteral("h%1").arg(heading) : QStringLiteral("p");
            out += '<' + tag + attr + '>' + words + QStringLiteral("</") + tag + '>';
        }
        if (!after.isEmpty()) closeLists(out, 0), out += after;
    }

    void run(QXmlStreamReader& x, QString& words, QString& after, const QString& link, const QString& style) {
        Look k;
        k.bold = said(style, &Style::bold, -1) == 1;
        k.italic = said(style, &Style::italic, -1) == 1;
        QString in;
        std::function<void()> inside = [&] {
            while (!x.atEnd()) {
                const auto t = x.readNext();
                if (t == QXmlStreamReader::EndElement) return;
                if (t != QXmlStreamReader::StartElement) continue;
                const QStringView n = x.name();
                if (n == QLatin1String("rPr")) {
                    int depth = 1;
                    while (!x.atEnd() && depth > 0) {
                        const auto u = x.readNext();
                        if (u == QXmlStreamReader::EndElement) --depth;
                        if (u != QXmlStreamReader::StartElement) continue;
                        ++depth;
                        if (x.name() == QLatin1String("b") || x.name() == QLatin1String("bCs")) k.bold = on(x);
                        else if (x.name() == QLatin1String("i") || x.name() == QLatin1String("iCs")) k.italic = on(x);
                        else if (x.name() == QLatin1String("u")) k.underline = on(x);
                        else if (x.name() == QLatin1String("vanish")) k.hidden = on(x);
                        else if (x.name() == QLatin1String("vertAlign")) k.place = val(x);
                    }
                } else if (n == QLatin1String("t")) {
                    const QString s = x.readElementText(QXmlStreamReader::SkipChildElements);
                    letters += s.trimmed().size();
                    in += esc(s);
                } else if (n == QLatin1String("tab")) in += QStringLiteral("&#8195;"), x.skipCurrentElement();
                else if (n == QLatin1String("noBreakHyphen")) in += '-', x.skipCurrentElement();
                else if (n == QLatin1String("sym")) in += QChar(val(x, "char").toUShort(nullptr, 16)), x.skipCurrentElement();
                else if (n == QLatin1String("br") || n == QLatin1String("cr")) {
                    if (val(x, "type") == QLatin1String("page")) after += QStringLiteral("<div style=\"page-break-before:always\"></div>");
                    else in += QStringLiteral("<br/>");
                    x.skipCurrentElement();
                } else if (n == QLatin1String("footnoteReference") || n == QLatin1String("endnoteReference")) {
                    const QString id = (n == QLatin1String("footnoteReference") ? QStringLiteral("f") : QStringLiteral("e")) + val(x, "id");
                    m_notes << id;
                    in += QStringLiteral("<a href=\"#%1\">%2</a>").arg(id).arg(m_notes.size());
                    k.place.clear();
                    x.skipCurrentElement();
                } else if (n == QLatin1String("extent")) {
                    m_wide = val(x, "cx").toDouble() / 914400 * 96;  // of the picture that follows, in the points of a page of HTML
                    x.skipCurrentElement();
                } else if (n == QLatin1String("blip") || n == QLatin1String("imagedata")) {
                    const QString id = val(x, n == QLatin1String("blip") ? "embed" : "id");
                    for (const Rel& r : std::as_const(m_rels[m_now]))
                        if (r.id == id && !id.isEmpty() && m_files.contains(at(r.target))) pictures << at(r.target), in += QStringLiteral("<img src=\"/%1\"%2/>").arg(at(r.target).toHtmlEscaped(), m_wide > 2 ? QStringLiteral(" width=\"%1\"").arg(int(std::lround(m_wide))) : QString());
                    x.skipCurrentElement();
                } else if (n == QLatin1String("txbxContent")) {  // a frame with words of its own: after the paragraph
                    const QStringList open = std::exchange(m_open, {});
                    QString box;
                    body(x, box);
                    closeLists(box, 0);
                    m_open = open;
                    after += box;
                } else if (n == QLatin1String("Fallback") || n == QLatin1String("instrText") || n == QLatin1String("delText")) x.skipCurrentElement();
                else inside();
            }
        };
        inside();
        if (in.isEmpty() || k.hidden) return;
        if (k.place == QLatin1String("superscript")) in = QStringLiteral("<sup>") + in + QStringLiteral("</sup>");
        else if (k.place == QLatin1String("subscript")) in = QStringLiteral("<sub>") + in + QStringLiteral("</sub>");
        if (k.bold) in = QStringLiteral("<b>") + in + QStringLiteral("</b>");
        if (k.italic) in = QStringLiteral("<i>") + in + QStringLiteral("</i>");
        if (k.underline && link.isEmpty()) in = QStringLiteral("<u>") + in + QStringLiteral("</u>");
        if (!link.isEmpty()) in = QStringLiteral("<a href=\"%1\">").arg(link.toHtmlEscaped()) + in + QStringLiteral("</a>");
        words += in;
    }

    void table(QXmlStreamReader& x, QString& out) {
        struct Cell {
            QString in;
            int cols = 1, rows = 1, col = 0;
            bool goesOn = false;  // a part of the cell above it
        };
        QVector<QVector<Cell>> rows;
        std::function<void(int)> inside = [&](int where) {  // 0 the table, 1 a row, 2 a cell
            while (!x.atEnd()) {
                const auto t = x.readNext();
                if (t == QXmlStreamReader::EndElement) return;
                if (t != QXmlStreamReader::StartElement) continue;
                const QStringView n = x.name();
                if (n == QLatin1String("tr")) rows << QVector<Cell>(), inside(1);
                else if (n == QLatin1String("tc") && !rows.isEmpty()) {
                    Cell c;
                    if (!rows.last().isEmpty()) c.col = rows.last().last().col + rows.last().last().cols;
                    rows.last() << c;
                    inside(2);
                } else if (where == 2 && n == QLatin1String("gridSpan")) rows.last().last().cols = std::max(1, val(x).toInt()), x.skipCurrentElement();
                else if (where == 2 && n == QLatin1String("vMerge")) rows.last().last().goesOn = val(x) != QLatin1String("restart"), x.skipCurrentElement();
                else if (where == 2 && n == QLatin1String("p")) {
                    const QStringList open = std::exchange(m_open, {});
                    QString in;
                    paragraph(x, in);
                    closeLists(in, 0);
                    m_open = open;
                    rows.last().last().in += in;
                } else if (where == 2 && n == QLatin1String("tbl")) {
                    QString in;
                    table(x, in);
                    rows.last().last().in += in;
                } else if (n == QLatin1String("tblPr") || n == QLatin1String("tblGrid") || n == QLatin1String("trPr") || n == QLatin1String("sdtPr") || n == QLatin1String("Fallback") || n == QLatin1String("del")) x.skipCurrentElement();
                else inside(where);
            }
        };
        inside(0);
        for (int r = int(rows.size()) - 1; r > 0; --r)
            for (const Cell& c : std::as_const(rows[r]))
                if (c.goesOn)
                    for (Cell& up : rows[r - 1])
                        if (up.col == c.col) up.rows += c.rows;
        out += QStringLiteral("<table>");
        for (int r = 0; r < rows.size(); ++r) {
            out += QStringLiteral("<tr>");
            for (const Cell& c : std::as_const(rows[r])) {
                if (c.goesOn && r > 0) continue;
                out += QStringLiteral("<td colspan=\"%1\" rowspan=\"%2\">").arg(c.cols).arg(c.rows) + c.in + QStringLiteral("</td>");
            }
            out += QStringLiteral("</tr>");
        }
        out += QStringLiteral("</table>");
    }

    QZipReader m_zip;
    QHash<QString, qint64> m_files;
    QVector<Rel> m_top;
    QHash<QString, QVector<Rel>> m_rels;
    QHash<QString, Style> m_styles;
    QHash<QString, QHash<int, Level>> m_lists;
    QHash<QString, int> m_count;
    QStringList m_open;  // the lists that are open, from the outer one
    QStringList m_notes;
    double m_wide = 0;
    QString m_main, m_dir, m_now, m_header, m_footer, m_normal;
};

}  // namespace

qint64 docxLetters(const QString& path) {
    Docx d(path);
    if (!d.ok()) return -1;
    d.html();
    return d.letters + (d.pictures.isEmpty() ? 0 : 1);
}

bool docxToPdf(const QString& path, const QString& outPdf, QString* error) {
    Docx d(path);
    if (!d.ok()) return false;
    const QString html = d.html();
    if (html.isEmpty()) return false;
    // as an e-book of one page: the reader of e-books does the rest
    QTemporaryDir dir;
    const QString book = dir.filePath(QStringLiteral("book.epub"));
    {
        QZipWriter zip(book);
        zip.addFile(QStringLiteral("META-INF/container.xml"), QByteArray("<container><rootfiles><rootfile full-path=\"book.opf\"/></rootfiles></container>"));
        zip.addFile(QStringLiteral("book.opf"), (QStringLiteral("<package xmlns:dc=\"dc\"><metadata><dc:title>%1</dc:title></metadata><manifest><item id=\"a\" href=\"a.xhtml\" media-type=\"application/xhtml+xml\"/></manifest><spine><itemref idref=\"a\"/></spine></package>")
                                                     .arg(QFileInfo(path).completeBaseName().toHtmlEscaped())).toUtf8());
        zip.addFile(QStringLiteral("a.xhtml"), (QStringLiteral("<html><body>") + html + QStringLiteral("</body></html>")).toUtf8());
        for (const QString& p : std::as_const(d.pictures)) zip.addFile(p, d.data(p));
        zip.close();
    }
    const QString source = toSource(book, dir.path(), error);
    if (source.isEmpty()) return false;
    compose::Parts parts = compose::split(source);
    if (d.page[0] > 50 && d.page[1] > 50) parts.set(QStringLiteral("page"), QStringLiteral("%1x%2").arg(d.page[0], 0, 'f', 1).arg(d.page[1], 0, 'f', 1));
    else parts.set(QStringLiteral("page"), QStringLiteral("A4"));
    if (d.margins[1] > 3 && d.margins[3] > 3 && d.margins[1] + d.margins[3] < d.page[0] * 0.7)
        parts.set(QStringLiteral("margins"), QStringLiteral("%1 %2 %3 %4").arg(std::clamp(d.margins[0], 8.0, 60.0), 0, 'f', 0).arg(d.margins[1], 0, 'f', 0).arg(std::clamp(d.margins[2], 12.0, 60.0), 0, 'f', 0).arg(d.margins[3], 0, 'f', 0));
    else parts.set(QStringLiteral("margins"), QStringLiteral("22 20 22 20"));
    parts.set(QStringLiteral("size"), QString::number(d.size >= 7 && d.size <= 30 ? d.size : 12));
    if (!d.font.isEmpty() && QFontDatabase::hasFamily(d.font)) parts.set(QStringLiteral("font"), d.font);
    parts.set(QStringLiteral("justify"), QStringLiteral("no"));
    const bool words = std::any_of(d.footer.cbegin(), d.footer.cend(), [](QChar c) { return c.isLetter(); });
    parts.set(QStringLiteral("footer-center"), words ? QString(d.footer).remove('{').remove('}').left(200) : QStringLiteral("{page}"));
    if (words) parts.set(QStringLiteral("first-header"), QString());
    return write(compose::join(parts), dir.path(), outPdf, error);
}

}  // namespace yeria::epub
