// EPUB -> a text of core/Compose.h (and from it a PDF), and EPUB -> Markdown.
#include "core/Epub.h"

#include "core/Compose.h"
#include "core/QpdfTools.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringConverter>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFrame>
#include <QTextList>
#include <QTextTable>
#include <QUrl>
#include <QXmlStreamReader>

#include <QtCore/private/qzipreader_p.h>

#include <algorithm>
#include <functional>

namespace yeria::epub {

static QString tr(const char* s) { return QCoreApplication::translate("yeria::convert", s); }

namespace {

constexpr qint64 kMostText = 40'000'000, kMostPicture = 120'000'000;  // of one file in the book, unpacked

struct Run {
    QString text;
    bool bold = false, italic = false, underline = false, raised = false, lowered = false;
    QString link;   // "https://..." or "file#place" in the book
    QString image;  // a file in the book, instead of a text
    double width = 0;  // of the picture, when it is said: millimetres
};

struct Part {
    enum Kind { Paragraph, Heading, Item, Table, Picture, Rule, Space, Break, Contents } kind = Paragraph;
    int level = 0;   // of a heading 1..4, of an item 0..
    QString marker;  // of an item: "-", "3."
    char align = 0;  // c centre, e end
    bool strong = false;  // all of it is bold or large: perhaps a heading that is not called one
    QVector<Run> runs;
    QStringList ids;      // the places in the book that it is known by: "file#place"
    QString file;         // that it is in
    QString image, alt;
    double width = 0;
    struct Cell {
        QVector<Run> runs;
        int cols = 1, rows = 1;
        bool bold = false;
    };
    QVector<QVector<Cell>> rows;
    int headRows = 0;
    QString id;           // a heading that a link leads to
    QString words() const {
        QString s;
        for (const Run& r : runs) s += r.text;
        return s.simplified();
    }
};

struct TocEntry {
    QString title, place;  // "file" or "file#place"
    int depth = 0;
};

QString cleanPath(const QString& base, const QString& target) {  // `target` as it is written in the file `base`
    const QString dir = base.contains('/') ? base.section('/', 0, -2) + '/' : QString();
    QString p = QUrl::fromPercentEncoding(target.toUtf8());
    p = QDir::cleanPath(p.startsWith('/') ? p.mid(1) : dir + p);
    return p;
}

// Nothing but the style sheets of the book: no other file, and nothing from the network
class BookPage : public QTextDocument {
public:
    std::function<QString(const QString&)> sheet;

protected:
    QVariant loadResource(int type, const QUrl& name) override { return type == QTextDocument::StyleSheetResource && sheet ? QVariant(sheet(name.toString())) : QVariant(); }
};

class Book {
public:
    explicit Book(const QString& path) : m_zip(path) {
        if (m_zip.status() == QZipReader::NoError)
            for (const auto& f : m_zip.fileInfoList())
                if (f.isFile) m_files.insert(f.filePath, f.size);
        for (auto it = m_files.cbegin(); it != m_files.cend(); ++it) m_lower.insert(it.key().toLower(), it.key());
    }

    bool open(QString* error) {
        auto fail = [&](const QString& why) {
            if (error) *error = why;
            return false;
        };
        const QString broken = tr("This is not an e-book (EPUB), or it is damaged.");
        QXmlStreamReader c(data(QStringLiteral("META-INF/container.xml"), kMostText));
        while (!c.atEnd() && m_opf.isEmpty())
            if (c.readNext() == QXmlStreamReader::StartElement && c.name() == QLatin1String("rootfile")) m_opf = c.attributes().value(QLatin1String("full-path")).toString();
        if (m_opf.isEmpty())  // (a book without its container: the package itself)
            for (auto it = m_files.cbegin(); it != m_files.cend(); ++it)
                if (it.key().endsWith(QLatin1String(".opf"), Qt::CaseInsensitive)) m_opf = it.key();
        const QByteArray opf = data(m_opf, kMostText);
        if (opf.isEmpty()) return fail(broken);
        readPackage(opf);
        if (m_spine.isEmpty()) return fail(broken);
        // only fonts may be scrambled in a book that is open to all
        QXmlStreamReader e(data(QStringLiteral("META-INF/encryption.xml"), kMostText));
        while (!e.atEnd())
            if (e.readNext() == QXmlStreamReader::StartElement && e.name() == QLatin1String("CipherReference")) {
                const QString uri = QUrl::fromPercentEncoding(e.attributes().value(QLatin1String("URI")).toString().toUtf8());
                if (m_spine.contains(uri)) return fail(tr("This e-book is protected against copying (DRM), and can be opened only in the program or the reader that it was bought for."));
            }
        readContents();
        return true;
    }

    QVector<Part> parts() {
        QVector<Part> all;
        qint64 before = 0;
        for (const QString& file : std::as_const(m_spine)) {
            const QString html = text(file);
            if (html.isEmpty()) continue;
            QVector<Part> here = read(file, html);
            // a book is cut into files where a chapter begins, or only because it is long
            const bool goesOn = before > 100000 && !here.isEmpty() && here.first().kind == Part::Paragraph && !here.first().strong && !m_tocOf.contains(file);
            before = html.size();
            if (here.isEmpty()) continue;
            if (!all.isEmpty() && !goesOn) {
                Part b;
                b.kind = Part::Break;
                all << b;
            }
            all += here;
        }
        headings(all);
        notes(all);
        tidy(all);
        return all;
    }

    QByteArray data(const QString& name, qint64 most) {
        auto it = m_files.constFind(name);
        if (it == m_files.cend()) it = m_files.constFind(m_lower.value(name.toLower()));
        if (it == m_files.cend() || it.value() > most) return {};
        return m_zip.fileData(it.key());
    }

    QString title, author, language, cover;
    QHash<QString, QVector<Run>> footnotes;  // "file#place" -> its words

private:
    QString text(const QString& name) {
        const QByteArray d = data(name, kMostText);
        if (d.isEmpty()) return {};
        if (d.startsWith("\xFF\xFE") || d.startsWith("\xFE\xFF")) return QStringDecoder(QStringDecoder::Utf16)(d);
        QStringDecoder utf(QStringDecoder::Utf8);
        QString s = utf(d);
        if (utf.hasError()) {  // (a book must be in UTF-8; the old ones say what they are)
            static const QRegularExpression said(QStringLiteral("(?:encoding|charset)\\s*=\\s*[\"']?\\s*([\\w-]+)"), QRegularExpression::CaseInsensitiveOption);
            const auto m = said.match(QString::fromLatin1(d.left(1000)));
            QStringDecoder other(m.captured(1).toLatin1().constData());
            s = other.isValid() && m.captured(1).compare(QLatin1String("utf-8"), Qt::CaseInsensitive) != 0 ? QString(other(d)) : QString::fromLocal8Bit(d);
        }
        return s;
    }

    static QString withoutNames(QString s) {  // &nbsp; and the like, that XML does not know
        static const QRegularExpression name(QStringLiteral("&(?!amp;|lt;|gt;|quot;|apos;|#)(\\w+);"));
        for (auto m = name.match(s); m.hasMatch(); m = name.match(s, m.capturedStart() + 1)) {
            QString said = QTextDocumentFragment::fromHtml(m.captured()).toPlainText();
            if (said == m.captured() || said.isEmpty()) said = QStringLiteral(" ");
            s.replace(m.capturedStart(), m.capturedLength(), said.toHtmlEscaped());
        }
        return s;
    }

    void readPackage(const QByteArray& opf) {
        struct Item {
            QString path, type, properties;
        };
        QHash<QString, Item> items;
        QString coverId, ncxId;
        QStringList order;
        QXmlStreamReader x(opf);
        while (!x.atEnd()) {
            if (x.readNext() != QXmlStreamReader::StartElement) continue;
            const auto a = x.attributes();
            const QStringView n = x.name();
            if (n == QLatin1String("title") && title.isEmpty()) title = x.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
            else if (n == QLatin1String("creator")) {
                const QString who = x.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
                if (!who.isEmpty()) author += (author.isEmpty() ? QString() : QStringLiteral(", ")) + who;
            } else if (n == QLatin1String("language") && language.isEmpty()) language = x.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
            else if (n == QLatin1String("meta") && a.value(QLatin1String("name")) == QLatin1String("cover")) coverId = a.value(QLatin1String("content")).toString();
            else if (n == QLatin1String("item")) {
                const Item i{cleanPath(m_opf, a.value(QLatin1String("href")).toString()), a.value(QLatin1String("media-type")).toString(), a.value(QLatin1String("properties")).toString()};
                items.insert(a.value(QLatin1String("id")).toString(), i);
                if (i.properties.split(' ').contains(QLatin1String("cover-image"))) cover = i.path;
                if (i.properties.split(' ').contains(QLatin1String("nav"))) m_nav = i.path;
                if (i.type == QLatin1String("application/x-dtbncx+xml")) m_ncx = i.path;
            } else if (n == QLatin1String("spine")) ncxId = a.value(QLatin1String("toc")).toString();
            else if (n == QLatin1String("itemref")) order << a.value(QLatin1String("idref")).toString();
            else if (n == QLatin1String("reference") && a.value(QLatin1String("type")) == QLatin1String("toc")) m_contentsPage = cleanPath(m_opf, a.value(QLatin1String("href")).toString().section('#', 0, 0));
        }
        if (cover.isEmpty() && items.value(coverId).type.startsWith(QLatin1String("image/"))) cover = items.value(coverId).path;
        if (items.contains(ncxId)) m_ncx = items.value(ncxId).path;
        QSet<QString> seen;
        for (const QString& id : std::as_const(order)) {
            const Item i = items.value(id);
            if (i.path.isEmpty() || seen.contains(i.path) || i.type.startsWith(QLatin1String("image/"))) continue;
            seen << i.path;
            m_spine << i.path;
        }
    }

    void readContents() {
        QVector<TocEntry> nav, ncx;
        if (!m_nav.isEmpty()) {
            QXmlStreamReader x(withoutNames(text(m_nav)));
            int lists = 0, inNav = 0;
            while (!x.atEnd()) {
                const auto t = x.readNext();
                if (t == QXmlStreamReader::StartElement) {
                    if (x.name() == QLatin1String("nav")) {
                        QString kind;
                        for (const auto& a : x.attributes())
                            if (a.name() == QLatin1String("type") || a.name() == QLatin1String("role")) kind += a.value().toString() + ' ';
                        if (kind.contains(QLatin1String("toc"))) inNav = 1, lists = 0;
                    } else if (inNav && x.name() == QLatin1String("ol")) ++lists;
                    else if (inNav && x.name() == QLatin1String("a")) {
                        const QString href = x.attributes().value(QLatin1String("href")).toString();
                        const QString said = x.readElementText(QXmlStreamReader::IncludeChildElements).simplified();
                        if (!href.isEmpty()) nav << TocEntry{said, placeOf(m_nav, href), std::max(0, lists - 1)};
                    }
                } else if (t == QXmlStreamReader::EndElement) {
                    if (x.name() == QLatin1String("nav")) inNav = 0;
                    else if (inNav && x.name() == QLatin1String("ol")) --lists;
                }
            }
        }
        if (nav.isEmpty() && !m_ncx.isEmpty()) {
            QXmlStreamReader x(withoutNames(text(m_ncx)));
            int depth = -1;
            bool map = false;
            QString said;
            while (!x.atEnd()) {
                const auto t = x.readNext();
                if (t == QXmlStreamReader::StartElement) {
                    if (x.name() == QLatin1String("navMap")) map = true;
                    else if (x.name() == QLatin1String("navPoint")) ++depth;
                    else if (map && x.name() == QLatin1String("text")) said = x.readElementText().simplified();
                    else if (map && x.name() == QLatin1String("content")) ncx << TocEntry{said, placeOf(m_ncx, x.attributes().value(QLatin1String("src")).toString()), std::max(0, depth)};
                } else if (t == QXmlStreamReader::EndElement) {
                    if (x.name() == QLatin1String("navPoint")) --depth;
                    else if (x.name() == QLatin1String("navMap")) map = false;
                }
            }
        }
        m_toc = nav.isEmpty() ? ncx : nav;
        for (const TocEntry& e : std::as_const(m_toc)) m_tocOf.insert(e.place.section('#', 0, 0));
    }

    static QString placeOf(const QString& base, const QString& href) {
        const QString file = href.section('#', 0, 0), place = QUrl::fromPercentEncoding(href.section('#', 1).toUtf8());
        return (file.isEmpty() ? base : cleanPath(base, file)) + (place.isEmpty() ? QString() : '#' + place);
    }

    // What Qt's reader of HTML does not know, in words that it does
    QString prepared(QString s, const QString& file) {
        static const QRegularExpression pictureInDrawing(QStringLiteral("<svg\\b.*?</svg\\s*>"), QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption),
            href(QStringLiteral("<image\\b[^>]*?\\bhref\\s*=\\s*([\"'])(.*?)\\1"), QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption),
            blocks(QStringLiteral("<(/?)(?:section|article|aside|header|footer|main|figure|figcaption|hgroup|details|summary)\\b"), QRegularExpression::CaseInsensitiveOption),
            nav(QStringLiteral("<(/?)nav\\b"), QRegularExpression::CaseInsensitiveOption),
            closed(QStringLiteral("<(a|p|div|span|i|b|em|strong|title|script|style|td|th|li|h[1-6]|small|sup|sub)\\b([^<>]*?)/>"), QRegularExpression::CaseInsensitiveOption),
            unseen(QStringLiteral("<(script|title|rt|rp|audio|video)\\b.*?</\\1\\s*>"), QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption),
            note(QStringLiteral("<[a-z]\\w*\\b[^<>]*(?:epub:type|role)\\s*=\\s*[\"'][^\"']*(?:footnote|rearnote|endnote)(?!s|-?ref)[^\"']*[\"'][^<>]*>"), QRegularExpression::CaseInsensitiveOption),
            id(QStringLiteral("\\bid\\s*=\\s*[\"']([^\"']+)[\"']"), QRegularExpression::CaseInsensitiveOption);
        s = withoutHidden(points(s), file);
        s.replace(closed, QStringLiteral("<\\1\\2></\\1>"));
        s.remove(unseen);
        for (auto it = note.globalMatch(s); it.hasNext();)
            if (const auto m = id.match(it.next().captured()); m.hasMatch()) m_noteIds.insert(file + '#' + m.captured(1));
        for (auto m = pictureInDrawing.match(s); m.hasMatch(); m = pictureInDrawing.match(s, m.capturedStart() + 1)) {
            QString pictures;
            for (auto it = href.globalMatch(m.captured()); it.hasNext();) pictures += QStringLiteral("<img src=\"%1\"/>").arg(it.next().captured(2));
            s.replace(m.capturedStart(), m.capturedLength(), pictures.isEmpty() ? QStringLiteral(" ") : pictures);
        }
        s.replace(blocks, QStringLiteral("<\\1div"));
        s.replace(nav, QStringLiteral("<\\1div"));
        return s;
    }

    // "1.8em", "180%": Qt reads only sizes in points (what is inside something large is not counted twice)
    static QString points(QString css) {
        static const QRegularExpression size(QStringLiteral("(font-size\\s*:\\s*)([\\d.]+)(em|rem|%)"), QRegularExpression::CaseInsensitiveOption);
        for (auto m = size.match(css); m.hasMatch(); m = size.match(css, m.capturedStart() + 1)) {
            const double v = m.captured(2).toDouble() * (m.captured(3) == QLatin1String("%") ? 0.12 : 12);
            css.replace(m.capturedStart(), m.capturedLength(), m.captured(1) + QString::number(std::clamp(v, 4.0, 60.0), 'f', 1) + QStringLiteral("pt"));
        }
        return css;
    }

    // What the book keeps but does not show ("display: none")
    QString withoutHidden(QString s, const QString& file) {
        static const QRegularExpression link(QStringLiteral("<link\\b[^>]*\\bhref\\s*=\\s*[\"']([^\"']+\\.css)[\"'][^>]*>"), QRegularExpression::CaseInsensitiveOption),
            own(QStringLiteral("<style\\b[^>]*>(.*?)</style"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption),
            rule(QStringLiteral("([^{}]+)\\{[^{}]*\\bdisplay\\s*:\\s*none\\b[^{}]*\\}"), QRegularExpression::CaseInsensitiveOption), one(QStringLiteral("^\\s*(?:[a-z][\\w-]*)?\\.([\\w-]+)\\s*$"), QRegularExpression::CaseInsensitiveOption);
        QString css;
        for (auto it = link.globalMatch(s); it.hasNext();) css += sheet(file, it.next().captured(1)) + '\n';
        for (auto it = own.globalMatch(s); it.hasNext();) css += it.next().captured(1) + '\n';
        QStringList hidden;
        for (auto it = rule.globalMatch(css); it.hasNext();)
            for (const QString& w : it.next().captured(1).split(','))
                if (const auto m = one.match(w); m.hasMatch()) hidden << QRegularExpression::escape(m.captured(1));
        const QString classes = hidden.isEmpty() ? QString() : QStringLiteral("|\\sclass\\s*=\\s*[\"'](?:[^\"']*\\s)?(?:%1)(?:\\s[^\"']*)?[\"']").arg(hidden.join('|'));
        const QRegularExpression tag(QStringLiteral("<([a-z][\\w:]*)\\b(?=[^<>]*(?:\\sstyle\\s*=\\s*[\"'][^\"']*display\\s*:\\s*none|\\shidden(?=[\\s=/>])%1))[^<>]*>").arg(classes), QRegularExpression::CaseInsensitiveOption);
        for (auto m = tag.match(s); m.hasMatch(); m = tag.match(s, m.capturedStart())) {
            qsizetype end = m.capturedEnd();
            static const QStringList alone{QStringLiteral("img"), QStringLiteral("br"), QStringLiteral("hr"), QStringLiteral("input"), QStringLiteral("meta"), QStringLiteral("link")};
            if (!m.captured().endsWith(QLatin1String("/>")) && !alone.contains(m.captured(1).toLower())) {
                const QRegularExpression same(QStringLiteral("<(/?)%1\\b[^<>]*>").arg(QRegularExpression::escape(m.captured(1))), QRegularExpression::CaseInsensitiveOption);
                int depth = 1;
                for (auto k = same.match(s, end); k.hasMatch() && depth > 0; k = same.match(s, end)) {
                    end = k.capturedEnd();
                    depth += !k.captured(1).isEmpty() ? -1 : k.captured().endsWith(QLatin1String("/>")) ? 0 : 1;
                }
                if (depth > 0) end = m.capturedEnd();  // (it is not closed: only the tag)
            }
            s.remove(m.capturedStart(), end - m.capturedStart());
        }
        return s;
    }

    QString sheet(const QString& file, const QString& name) {
        const QString path = cleanPath(file, name);
        if (const auto it = m_sheets.constFind(path); it != m_sheets.cend()) return it.value();
        QString css = text(path);
        static const QRegularExpression at(QStringLiteral("@(?:namespace|charset|import)[^;]*;|@font-face\\s*\\{[^}]*\\}|@page[^{]*\\{[^}]*\\}"));
        css.remove(at);
        css = points(css);
        return *m_sheets.insert(path, css);
    }

    static double sizeOf(const QTextCharFormat& f) {
        if (f.hasProperty(QTextFormat::FontPixelSize)) return f.intProperty(QTextFormat::FontPixelSize) * 0.75;
        const double pt = f.fontPointSize() > 0 ? f.fontPointSize() : 12;
        static const double step[] = {0.75, 0.88, 1, 1.2, 1.5, 2, 2.4};  // <font size>, "large"
        return f.hasProperty(QTextFormat::FontSizeAdjustment) ? pt * step[std::clamp(f.intProperty(QTextFormat::FontSizeAdjustment) + 2, 0, 6)] : pt;
    }

    // The runs of a paragraph; its pictures come out as runs too
    QVector<Run> runsOf(const QTextBlock& b, const QString& file, QStringList* ids) {
        QVector<Run> out;
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            const QTextCharFormat c = f.charFormat();
            for (const QString& id : c.anchorNames()) *ids << file + '#' + id;
            Run r;
            r.bold = c.fontWeight() >= QFont::DemiBold;
            r.italic = c.fontItalic();
            r.raised = c.verticalAlignment() == QTextCharFormat::AlignSuperScript;
            r.lowered = c.verticalAlignment() == QTextCharFormat::AlignSubScript;
            const QString to = c.anchorHref();
            if (!to.isEmpty()) {
                static const QRegularExpression outside(QStringLiteral("^(?:https?|mailto):"), QRegularExpression::CaseInsensitiveOption), scheme(QStringLiteral("^[a-z][a-z0-9+.-]*:"), QRegularExpression::CaseInsensitiveOption);
                r.link = outside.match(to).hasMatch() ? to : scheme.match(to).hasMatch() ? QString() : placeOf(file, to);
            } else r.underline = c.fontUnderline();
            if (c.isImageFormat()) {
                const QTextImageFormat i = c.toImageFormat();
                const QString alt = c.property(QTextFormat::ImageAltText).toString().simplified();
                r.image = cleanPath(file, i.name());
                r.width = i.width() > 0 ? i.width() * 25.4 / 96 : 0;
                r.text = alt;
                if (!alt.isEmpty() && alt.size() <= 3 && b.length() > 4) r.image.clear();  // (a first letter that is drawn)
                for (int k = 0; k < f.length(); ++k) out << r;
                continue;
            }
            r.text = f.text();
            r.text.replace(QChar::LineSeparator, '\n').replace(QChar::Nbsp, ' ').remove(QChar(0xAD)).remove(QChar::ObjectReplacementCharacter);
            if (!r.text.isEmpty()) out << r;
        }
        return out;
    }

    void paragraph(const QTextBlock& b, const QString& file, QStringList& waiting, QVector<Part>& out) {
        const QTextBlockFormat f = b.blockFormat();
        if (!out.isEmpty() && f.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysBefore) out << Part{Part::Break};
        QStringList ids;
        const QVector<Run> runs = runsOf(b, file, &ids);
        ids = std::exchange(waiting, {}) + ids;
        Part p;
        p.file = file;
        p.ids = ids;
        const auto al = f.alignment();
        const bool rtl = b.textDirection() == Qt::RightToLeft;
        p.align = al & Qt::AlignHCenter ? 'c' : (al & Qt::AlignRight && !rtl && f.hasProperty(QTextFormat::BlockAlignment)) ? 'e' : 0;
        if (const QTextList* l = b.textList(); l && f.headingLevel() == 0 && l->format().style() != QTextListFormat::ListStyleUndefined) {
            const auto style = l->format().style();
            p.kind = Part::Item;
            p.level = std::clamp(l->format().indent() - 1, 0, 4);
            const int n = l->itemNumber(b) + std::max(0, l->format().start());
            const bool letters = (style == QTextListFormat::ListLowerAlpha || style == QTextListFormat::ListUpperAlpha) && n <= 26;
            p.marker = style > QTextListFormat::ListDecimal ? QStringLiteral("-") : letters ? QString(QChar((style == QTextListFormat::ListLowerAlpha ? 'a' : 'A') + n - 1)) + '.' : QStringLiteral("%1.").arg(n);
        } else if (f.headingLevel() > 0) p.kind = Part::Heading, p.level = std::min(f.headingLevel(), 4);
        // is it perhaps a heading? all of it large, or bold and larger
        double small = 1e9;
        bool allBold = true;
        for (auto it = b.begin(); !it.atEnd(); ++it)
            if (!it.fragment().text().trimmed().isEmpty() && !it.fragment().charFormat().isImageFormat()) {
                small = std::min(small, sizeOf(it.fragment().charFormat()));
                allBold = allBold && it.fragment().charFormat().fontWeight() >= QFont::DemiBold;
            }
        const int words = int(b.text().simplified().size());
        p.strong = words > 0 && words < 90 && small < 1e8 && (small > 17.5 || (allBold && small > 14));
        // the pictures in it stand by themselves
        QVector<Run> now;
        bool first = true;
        auto flush = [&] {
            trim(now);
            if (now.isEmpty()) return;
            Part q = p;
            q.runs = std::exchange(now, {});
            if (!first) q.ids.clear(), q.kind = p.kind == Part::Item ? Part::Paragraph : p.kind;
            first = false;
            out << q;
        };
        for (const Run& r : runs) {
            if (r.image.isEmpty()) {
                now << r;
                continue;
            }
            flush();
            Part q;
            q.kind = Part::Picture;
            q.file = file;
            q.image = r.image;
            q.width = r.width;
            q.alt = r.text;
            if (first) q.ids = ids;
            first = false;
            out << q;
        }
        flush();
        if (first) {
            waiting = ids;  // (an empty paragraph: its name is for what comes after it)
            if (b.text().contains(QChar::Nbsp) && !out.isEmpty() && out.last().kind != Part::Space && out.last().kind != Part::Break) out << Part{Part::Space};
        }
        if (f.hasProperty(QTextFormat::BlockTrailingHorizontalRulerWidth)) out << Part{Part::Rule};
        if (f.pageBreakPolicy() & QTextFormat::PageBreak_AlwaysAfter) out << Part{Part::Break};
    }

    static void trim(QVector<Run>& runs) {
        auto space = [](const Run& r) { return r.text.trimmed().isEmpty(); };
        while (!runs.isEmpty() && space(runs.first())) runs.removeFirst();
        while (!runs.isEmpty() && space(runs.last())) runs.removeLast();
        if (runs.isEmpty()) return;
        while (runs.first().text.front().isSpace()) runs.first().text.remove(0, 1);
        while (runs.last().text.back().isSpace()) runs.last().text.chop(1);
    }

    void table(QTextTable* t, const QString& file, QStringList& waiting, QVector<Part>& out) {
        int longest = 0;
        for (int r = 0; r < t->rows(); ++r)
            for (int c = 0; c < t->columns(); ++c) {
                const QTextTableCell cell = t->cellAt(r, c);
                int n = 0;
                for (auto it = cell.begin(); !it.atEnd(); ++it) n += it.currentFrame() ? 2000 : it.currentBlock().length();
                longest = std::max(longest, n);
            }
        if (t->columns() < 2 || longest > 900) {  // only a frame around ordinary text
            for (int r = 0; r < t->rows(); ++r)
                for (int c = 0; c < t->columns(); ++c)
                    if (const QTextTableCell cell = t->cellAt(r, c); cell.row() == r && cell.column() == c) walk(cell.begin(), file, waiting, out);
            return;
        }
        Part p;
        p.kind = Part::Table;
        p.file = file;
        p.headRows = t->format().headerRowCount();
        QVector<Part> after;
        QStringList ids = std::exchange(waiting, {});
        for (int r = 0; r < t->rows(); ++r) {
            QVector<Part::Cell> row;
            for (int c = 0; c < t->columns(); ++c) {
                const QTextTableCell cell = t->cellAt(r, c);
                if (cell.row() != r || cell.column() != c) continue;
                Part::Cell k;
                k.cols = cell.columnSpan();
                k.rows = cell.rowSpan();
                for (auto it = cell.begin(); !it.atEnd(); ++it) {
                    if (!it.currentBlock().isValid()) continue;
                    QVector<Run> runs = runsOf(it.currentBlock(), file, &ids);
                    for (const Run& x : std::as_const(runs))
                        if (!x.image.isEmpty()) {
                            Part q;
                            q.kind = Part::Picture;
                            q.file = file;
                            q.image = x.image;
                            q.alt = x.text;
                            after << q;
                        }
                    runs.removeIf([](const Run& x) { return !x.image.isEmpty(); });
                    trim(runs);
                    if (runs.isEmpty()) continue;
                    if (!k.runs.isEmpty()) k.runs.last().text += '\n';
                    k.runs += runs;
                }
                k.bold = !k.runs.isEmpty() && std::all_of(k.runs.cbegin(), k.runs.cend(), [](const Run& x) { return x.bold; });
                row << k;
            }
            p.rows << row;
        }
        p.ids = ids;
        if (p.headRows == 0 && p.rows.size() > 1 && std::all_of(p.rows[0].cbegin(), p.rows[0].cend(), [](const Part::Cell& c) { return c.bold || c.runs.isEmpty(); }) &&
            !std::all_of(p.rows[1].cbegin(), p.rows[1].cend(), [](const Part::Cell& c) { return c.bold || c.runs.isEmpty(); }))
            p.headRows = 1;
        if (std::any_of(p.rows.cbegin(), p.rows.cend(), [](const auto& row) { return std::any_of(row.cbegin(), row.cend(), [](const Part::Cell& c) { return !c.runs.isEmpty(); }); })) out << p;
        out += after;
    }

    void walk(QTextFrame::iterator it, const QString& file, QStringList& waiting, QVector<Part>& out) {
        for (; !it.atEnd(); ++it) {
            if (QTextFrame* f = it.currentFrame()) {
                if (auto* t = qobject_cast<QTextTable*>(f)) table(t, file, waiting, out);
                else walk(f->begin(), file, waiting, out);
            } else if (it.currentBlock().isValid()) paragraph(it.currentBlock(), file, waiting, out);
        }
    }

    QVector<Part> read(const QString& file, const QString& html) {
        BookPage page;
        page.sheet = [this, file](const QString& name) { return sheet(file, name); };
        page.setUndoRedoEnabled(false);
        QFont f;
        f.setPointSizeF(12);
        page.setDefaultFont(f);
        page.setHtml(prepared(html, file));
        QVector<Part> out;
        QStringList waiting;
        walk(page.rootFrame()->begin(), file, waiting, out);
        if (!waiting.isEmpty() && !out.isEmpty()) out.last().ids += waiting;
        // the page of the contents: page numbers instead of links
        if (file == m_nav || file == m_contentsPage) {
            const int linked = int(std::count_if(out.cbegin(), out.cend(), [](const Part& p) { return std::any_of(p.runs.cbegin(), p.runs.cend(), [](const Run& r) { return !r.link.isEmpty(); }); }));
            const int written = int(std::count_if(out.cbegin(), out.cend(), [](const Part& p) { return !p.runs.isEmpty(); }));
            if (linked >= 2 && linked * 10 >= written * 7) {
                QVector<Part> now;
                for (const Part& p : std::as_const(out)) {
                    if (std::any_of(p.runs.cbegin(), p.runs.cend(), [](const Run& r) { return !r.link.isEmpty(); })) break;
                    now << p;
                    if (now.last().kind == Part::Heading) now.last().strong = true, now.last().level = -1;  // (it is not in the contents itself)
                }
                Part c;
                c.kind = Part::Contents;
                c.file = file;
                return now << c;
            }
        }
        return out;
    }

    static QString key(const QString& s) {  // for comparing titles
        QString k;
        for (QChar c : s.normalized(QString::NormalizationForm_KD))
            if (c.isLetterOrNumber()) k += c.toLower();
        return k;
    }

    void headings(QVector<Part>& all) {
        QHash<QString, int> placeOfId, beginOf;
        for (int i = 0; i < all.size(); ++i) {
            for (const QString& id : std::as_const(all[i].ids)) placeOfId.insert(id, i);
            if (!all[i].file.isEmpty() && !beginOf.contains(all[i].file)) beginOf.insert(all[i].file, i);
        }
        QSet<int> fromToc;
        for (const TocEntry& e : std::as_const(m_toc)) {
            const int at = placeOfId.value(e.place, beginOf.value(e.place.section('#', 0, 0), -1));
            const QString want = key(e.title);
            if (at < 0 || want.isEmpty()) continue;
            // the title itself, or what stands there and is short enough to be one
            int found = -1, title = -1;
            QString joined;
            for (int k = at, seen = 0; k < all.size() && seen < 6 && all[k].file == all[at].file; ++k) {
                const Part& p = all[k];
                if (p.kind != Part::Paragraph && p.kind != Part::Heading && p.kind != Part::Item) continue;
                ++seen;
                const QString is = key(p.words());
                if (is.isEmpty() || p.words().size() > 160) continue;
                if (title < 0 && p.kind == Part::Heading) title = k;
                if (is == want || (is.size() > 3 && want.contains(is)) || (want.size() > 3 && is.contains(want) && is.size() < want.size() * 2 + 20) || (want.size() <= 3 && is == want)) {
                    found = k;
                    break;
                }
            }
            if (found < 0) found = title;
            if (found < 0 || fromToc.contains(found)) continue;
            fromToc << found;
            all[found].kind = Part::Heading;
            all[found].level = std::clamp(e.depth + 1, 1, 3);
        }
        // headings that the contents do not mention stand under the ones that they do
        int now = 0, own = 0;
        for (int i = 0; i < all.size(); ++i) {
            Part& p = all[i];
            if (p.kind != Part::Heading || p.level < 0) continue;
            if (fromToc.contains(i)) now = p.level, own = 0;
            else if (now > 0) {
                if (own == 0) own = p.level;
                p.level = std::clamp(now + 1 + std::max(0, p.level - own), 1, 4);
            }
        }
        // a book whose headings are only large letters
        if (std::count_if(all.cbegin(), all.cend(), [](const Part& p) { return p.kind == Part::Heading; }) < 3)
            for (Part& p : all)
                if (p.kind == Part::Paragraph && p.strong) {
                    const QString w = p.words();
                    if (std::any_of(w.cbegin(), w.cend(), [](QChar c) { return c.isLetterOrNumber(); })) p.kind = Part::Heading, p.level = 1;
                }
        // "Chapter 1" and its name on the next line are one heading
        for (int i = int(all.size()) - 1; i > 0; --i)
            if (all[i].kind == Part::Heading && all[i - 1].kind == Part::Heading && all[i].level > 0 && (all[i].level == all[i - 1].level || (fromToc.contains(i - 1) && !fromToc.contains(i) && key(titleAt(all, i - 1)).contains(key(all[i].words()))))) {
                if (all[i].file != all[i - 1].file || fromToc.contains(i) || all[i].words().size() + all[i - 1].words().size() > 120) continue;
                all[i - 1].runs.last().text += '\n';
                all[i - 1].runs += all[i].runs;
                all[i - 1].ids += all[i].ids;
                all.remove(i);
            }
    }
    QString titleAt(const QVector<Part>& all, int i) const {
        for (const TocEntry& e : m_toc)
            if (all[i].ids.contains(e.place) || e.place == all[i].file) return e.title;
        return {};
    }

    // "1" that leads to "1. The words of the note": a real footnote. The words leave the place where they stood.
    void notes(QVector<Part>& all) {
        QHash<QString, int> at;
        for (int i = 0; i < all.size(); ++i)
            for (const QString& id : std::as_const(all[i].ids)) at.insert(id, i);
        static const QRegularExpression mark(QStringLiteral("^[\\[(]?\\s*(\\d{1,4}|[*†‡§]{1,3}|[a-z]|[\\x{05D0}-\\x{05EA}]{1,3}[\"'׳״]?[\\x{05D0}-\\x{05EA}]?)\\s*[\\])]?\\.?$"));
        QHash<int, QString> noteAt;  // the part where a note begins -> its place
        QHash<int, QString> marks;
        for (int i = 0; i < all.size(); ++i) {
            if (all[i].kind == Part::Heading) continue;
            for (const Run& r : std::as_const(all[i].runs)) {
                if (r.link.isEmpty() || !at.contains(r.link)) continue;
                const int to = at.value(r.link);
                const auto m = mark.match(r.text.trimmed());
                if (to <= i || !m.hasMatch() || all[to].kind == Part::Heading || all[to].kind == Part::Table || all[to].runs.isEmpty()) continue;
                const QString words = all[to].words();
                static const QRegularExpression open(QStringLiteral("^[\\s\\[(^]*"));
                const bool said = QString(words).remove(open).startsWith(m.captured(1)) || all[to].marker.startsWith(m.captured(1));
                const bool back = std::any_of(all[to].runs.cbegin(), all[to].runs.cend(), [&](const Run& x) { return !x.link.isEmpty() && at.value(x.link, -1) == i; });
                if (!said && !back && !m_noteIds.contains(r.link)) continue;
                if (!noteAt.contains(to)) noteAt.insert(to, r.link), marks.insert(to, m.captured(1));
            }
        }
        QSet<int> gone;
        for (auto it = noteAt.cbegin(); it != noteAt.cend(); ++it) {
            const int i = it.key();
            // more paragraphs of the same note: as far as the next one
            int e = i + 1;
            while (e < all.size() && e < i + 12 && !noteAt.contains(e) && all[e].kind == Part::Paragraph && all[e].file == all[i].file) ++e;
            if (e >= all.size() || !noteAt.contains(e)) e = i + 1;
            QVector<Run> words;
            for (int k = i; k < e; ++k) {
                if (!words.isEmpty()) words.last().text += '\n';
                words += all[k].runs;
                gone << k;
            }
            // without its number, and the arrow that leads back
            words.removeIf([&](const Run& r) { return !r.link.isEmpty() && at.contains(r.link) && (at.value(r.link) < i) && r.text.trimmed().size() <= 6; });
            const QRegularExpression number(QStringLiteral("^[\\s\\[(]*%1[\\s\\]).:]*").arg(QRegularExpression::escape(marks.value(i))));
            trim(words);
            if (!words.isEmpty()) words.first().text.remove(number);
            trim(words);
            if (!words.isEmpty() && words.first().raised) words.first().raised = false;
            static const QRegularExpression dots(QStringLiteral("^[\\s\\]).:]+(?=\\S)"));
            if (!words.isEmpty()) words.first().text.remove(dots);
            trim(words);
            for (const QString& id : std::as_const(all[i].ids)) footnotes.insert(id, words);
        }
        if (gone.isEmpty()) return;
        QVector<Part> left;
        for (int i = 0; i < all.size(); ++i) {
            if (gone.contains(i)) continue;
            // the heading "Notes" and the line above them, with nothing under them now
            const bool leads = all[i].kind == Part::Heading || all[i].kind == Part::Rule || (all[i].kind == Part::Paragraph && all[i].words().size() < 20);
            int k = i + 1;
            while (k < all.size() && (all[k].kind == Part::Rule || all[k].kind == Part::Space)) ++k;
            if (leads && gone.contains(k)) {
                while (k < all.size() && gone.contains(k)) ++k;
                if (k >= all.size() || all[k].kind == Part::Break || all[k].kind == Part::Heading) continue;
            }
            left << all[i];
        }
        all = left;
    }

    void tidy(QVector<Part>& all) {
        // headings that something leads to get a name
        QHash<QString, int> at;
        for (int i = 0; i < all.size(); ++i)
            if (all[i].kind == Part::Heading)
                for (const QString& id : std::as_const(all[i].ids)) at.insert(id, i);
        QHash<QString, int> begin;
        for (int i = 0; i < all.size(); ++i)
            if (!all[i].file.isEmpty() && !begin.contains(all[i].file)) begin.insert(all[i].file, i);
        int n = 0;
        for (Part& p : all)
            for (Run& r : p.runs) {
                if (r.link.isEmpty() || r.link.contains(QLatin1String("://")) || r.link.startsWith(QLatin1String("mailto:"), Qt::CaseInsensitive) || footnotes.contains(r.link)) continue;
                int to = at.value(r.link, -1);
                if (to < 0 && !r.link.contains('#')) to = begin.value(r.link, -1);
                if (to < 0 || all[to].kind != Part::Heading) {
                    r.link.clear();
                    continue;
                }
                if (all[to].id.isEmpty()) all[to].id = QStringLiteral("place-%1").arg(++n);
                r.link = '#' + all[to].id;
            }
        // one new page is enough, and none at the beginning and at the end; no empty space around it
        QVector<Part> out;
        for (const Part& p : std::as_const(all)) {
            if (p.kind == Part::Break) {
                while (!out.isEmpty() && (out.last().kind == Part::Space)) out.removeLast();
                if (out.isEmpty() || out.last().kind == Part::Break) continue;
            }
            if (p.kind == Part::Space && (out.isEmpty() || out.last().kind == Part::Break || out.last().kind == Part::Heading)) continue;
            out << p;
        }
        while (!out.isEmpty() && (out.last().kind == Part::Break || out.last().kind == Part::Space)) out.removeLast();
        all = out;
    }

    QZipReader m_zip;
    QHash<QString, qint64> m_files;
    QHash<QString, QString> m_lower, m_sheets;
    QString m_opf, m_nav, m_ncx, m_contentsPage;
    QStringList m_spine;
    QVector<TocEntry> m_toc;
    QSet<QString> m_tocOf, m_noteIds;
};

// ------------------------------------------------------------------ the words with their signs
QString smallDigits(const QString& s, bool raised) {  // "2" above the line
    static const QString up = QStringLiteral("⁰¹²³⁴⁵⁶⁷⁸⁹"), down = QStringLiteral("₀₁₂₃₄₅₆₇₈₉");
    if (s.isEmpty() || !std::all_of(s.begin(), s.end(), [](QChar c) { return c >= '0' && c <= '9'; })) return s;
    QString out;
    for (QChar c : s) out += (raised ? up : down)[c.unicode() - '0'];
    return out;
}

QString signsOut(const QString& text, bool cell) {
    QString out;
    for (QChar c : text) {
        if (QStringLiteral("\\*_${[").contains(c) || (cell && (c == '|' || c == '}'))) out += '\\';
        out += c;
    }
    return out;
}

bool looksLikeSign(const QString& line) {
    static const QRegularExpression re(QStringLiteral("^\\s*(?:#{1,4}\\s|[-•]\\s|\\(?\\d{1,3}[.)]\\s|[\\x{05D0}-\\x{05EA}]{1,3}[.)]\\s|[a-zA-Z][.)]\\s|\\||:::|```|---|!|[-•]$)"));
    return re.match(line).hasMatch();
}

// words in the signs of core/Compose.h; a new line in them is "\n"
QString written(const QVector<Run>& runs, const Book& book, bool cell, bool plain, bool inNote = false) {
    QString out;
    for (qsizetype i = 0; i < runs.size(); ++i) {
        Run r = runs[i];
        while (i + 1 < runs.size() && runs[i + 1].bold == r.bold && runs[i + 1].italic == r.italic && runs[i + 1].underline == r.underline && runs[i + 1].raised == r.raised && runs[i + 1].lowered == r.lowered && runs[i + 1].link == r.link) r.text += runs[++i].text;
        if (!r.link.isEmpty() && book.footnotes.contains(r.link)) {
            if (inNote) continue;
            QString note = written(book.footnotes.value(r.link), book, false, false, true).replace('\n', ' ').simplified();
            if (note.count('[') != note.count(']')) note.remove(QStringLiteral("\\[")).remove(']');
            if (cell) out += QStringLiteral(" (") + note + ')';
            else {
                while (!out.isEmpty() && out.back() == ' ') out.chop(1);
                out += QStringLiteral("^[") + note + ']';
            }
            continue;
        }
        if (r.raised || r.lowered) r.text = smallDigits(r.text, r.raised);
        // the spaces stay outside of the signs
        qsizetype a = 0, e = r.text.size();
        while (a < e && r.text[a].isSpace()) ++a;
        while (e > a && r.text[e - 1].isSpace()) --e;
        const QString before = r.text.left(a), after = r.text.mid(e), in = r.text.mid(a, e - a);
        if (in.isEmpty()) {
            out += r.text;
            continue;
        }
        QString words;
        if (!r.link.isEmpty() && !in.contains(']') && !in.contains('[')) {
            QString to = r.link;
            to.replace(' ', QLatin1String("%20")).replace(')', QLatin1String("%29"));
            words = '[' + QString(in).replace('\n', ' ') + QStringLiteral("](") + to + ')';
        } else words = signsOut(in, cell);
        const bool bold = r.bold && !plain;
        if (bold || r.italic || r.underline) {
            QStringList o;
            if (bold) o << QStringLiteral("b");
            if (r.italic) o << QStringLiteral("i");
            if (r.underline) o << QStringLiteral("u");
            words = o.size() == 1 && bold && !words.startsWith('*') && !words.endsWith('*') && !words.endsWith('\\') ? QStringLiteral("**") + words + QStringLiteral("**") : '{' + o.join(' ') + '}' + words + QStringLiteral("{/}");
        }
        out += before + words + after;
    }
    static const QRegularExpression spaces(QStringLiteral("[ \\t]{2,}")), around(QStringLiteral(" *\\n *"));
    return out.replace(spaces, QStringLiteral(" ")).replace(around, QStringLiteral("\n"));
}

QString linesOf(const QString& words, const QString& next) {
    QStringList l = words.split('\n');
    for (QString& s : l)
        if (looksLikeSign(s)) s.prepend(QStringLiteral("{/}"));
    return l.join(QStringLiteral("\\\n") + next);
}

}  // namespace

QString toSource(const QString& path, const QString& dir, QString* error) {
    Book book(path);
    if (!book.open(error)) return {};
    const QVector<Part> parts = book.parts();

    // the language that it is really in (it is often not the one that is written)
    qint64 rtl = 0, latin = 0;
    for (const Part& p : parts)
        for (const Run& r : p.runs)
            for (QChar c : r.text) {
                const auto d = c.direction();
                if (d == QChar::DirR || d == QChar::DirAL) ++rtl;
                else if (d == QChar::DirL) ++latin;
            }
    QString lang = book.language.section('-', 0, 0).toLower();
    static const QStringList fromRight{QStringLiteral("he"), QStringLiteral("iw"), QStringLiteral("ar"), QStringLiteral("yi"), QStringLiteral("fa"), QStringLiteral("ur")};
    if (rtl > latin && !fromRight.contains(lang)) lang = QStringLiteral("he");
    if (rtl <= latin && fromRight.contains(lang) && latin > 100) lang = QStringLiteral("en");
    static const QRegularExpression code(QStringLiteral("^[a-z]{2,3}$"));
    if (lang == QLatin1String("iw")) lang = QStringLiteral("he");
    if (!code.match(lang).hasMatch()) lang = rtl > latin ? QStringLiteral("he") : QStringLiteral("en");

    // ---- its pictures
    QHash<QString, QString> saved;
    auto picture = [&](const QString& file) -> QString {
        if (const auto it = saved.constFind(file); it != saved.cend()) return it.value();
        const QByteArray d = book.data(file, kMostPicture);
        QString name;
        if (!d.isEmpty()) {
            QBuffer b;
            b.setData(d);
            b.open(QIODevice::ReadOnly);
            const QByteArray kind = QImageReader::imageFormat(&b);
            static const QStringList kinds{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("bmp"), QStringLiteral("gif"), QStringLiteral("webp"), QStringLiteral("svg"), QStringLiteral("tiff")};
            if (kinds.contains(QString::fromLatin1(kind))) {
                name = QStringLiteral("picture-%1.%2").arg(saved.size() + 1, 3, 10, QLatin1Char('0')).arg(QString::fromLatin1(kind));
                QFile f(QDir(dir).filePath(name));
                if (!f.open(QIODevice::WriteOnly) || f.write(d) != d.size()) name.clear();
            }
        }
        saved.insert(file, name);
        return name;
    };
    auto pictureLine = [&](const QString& file, const QString& alt, const QString& width = {}) {
        const QString name = picture(file);
        if (name.isEmpty()) return QString();
        QStringList o;
        if (!width.isEmpty()) o << QStringLiteral("width=") + width;
        QString said = alt;
        said.remove('"').remove('{').remove('}');
        if (!said.isEmpty()) o << QStringLiteral("alt=\"") + said + '"';
        return QStringLiteral("![](") + name + ')' + (o.isEmpty() ? QString() : '{' + o.join(' ') + '}');
    };

    compose::Parts src;
    src.set(QStringLiteral("title"), (book.title.isEmpty() ? QFileInfo(path).completeBaseName() : book.title).simplified());
    src.set(QStringLiteral("author"), book.author);
    src.set(QStringLiteral("lang"), lang);
    src.set(QStringLiteral("page"), QStringLiteral("A5"));
    src.set(QStringLiteral("margins"), QStringLiteral("18 16 18 16"));
    src.set(QStringLiteral("size"), QStringLiteral("11.5"));
    src.set(QStringLiteral("justify"), QStringLiteral("yes"));
    src.set(QStringLiteral("footer-center"), QStringLiteral("{page}"));
    src.set(QStringLiteral("first-header"), QStringLiteral("no"));

    QStringList out;
    auto add = [&](const QString& s, bool tight = false) {
        if (s.isEmpty()) return;
        if (tight && !out.isEmpty()) out.last() += '\n' + s;
        else out << s;
    };
    // the picture of the cover, when the book does not begin with it
    if (!book.cover.isEmpty()) {
        bool shown = false;
        for (int i = 0; i < parts.size() && i < 12 && !shown; ++i) shown = parts[i].kind == Part::Picture;
        if (!shown)
            if (const QString line = pictureLine(book.cover, book.title, QStringLiteral("200mm")); !line.isEmpty()) add(line), add(QStringLiteral("---page---"));
    }
    bool item = false;
    for (int i = 0; i < parts.size(); ++i) {
        const Part& p = parts[i];
        const bool wasItem = std::exchange(item, p.kind == Part::Item);
        switch (p.kind) {
        case Part::Break: add(QStringLiteral("---page---")); break;
        case Part::Rule: add(QStringLiteral("---")); break;
        case Part::Space: add(QStringLiteral("[space 5mm]")); break;
        case Part::Contents: add(QStringLiteral("[toc]")); break;
        case Part::Picture: add(pictureLine(p.image, p.alt, p.image == book.cover ? QStringLiteral("200mm") : p.width > 1 ? QString::number(p.width, 'f', 1) + QStringLiteral("mm") : QString())); break;
        case Part::Heading: {
            QString words = written(p.runs, book, false, true).replace('\n', QLatin1String("<br>"));
            QStringList o;
            if (!p.id.isEmpty()) o << QStringLiteral("id=") + p.id;
            if (p.level < 0) o << QStringLiteral("quiet");
            if (o.isEmpty() && words.endsWith('}')) o << QStringLiteral("keep");
            if (p.align == 'c') o << QStringLiteral("align=center");
            add(QString(p.level < 0 ? 1 : p.level, '#') + ' ' + words + (o.isEmpty() ? QString() : QStringLiteral(" {") + o.join(' ') + '}'));
            break;
        }
        case Part::Item: {
            const QString in(2 * p.level, ' ');
            add(in + p.marker + ' ' + linesOf(written(p.runs, book, false, false), in + QStringLiteral("  ")), wasItem);
            break;
        }
        case Part::Table: {
            QString t;
            for (int r = 0; r < p.rows.size(); ++r) {
                QString row = QStringLiteral("|");
                for (const Part::Cell& c : p.rows[r]) {
                    QStringList o;
                    if (c.cols > 1) o << QStringLiteral("cols=%1").arg(c.cols);
                    if (c.rows > 1) o << QStringLiteral("rows=%1").arg(c.rows);
                    row += (o.isEmpty() ? QString() : QStringLiteral("{:") + o.join(' ') + '}') + ' ' + written(c.runs, book, true, r < p.headRows).replace('\n', QLatin1String("<br>")) + QStringLiteral(" |");
                }
                t += (t.isEmpty() ? QString() : QStringLiteral("\n")) + row;
                if (r + 1 == p.headRows) {
                    int n = 0;
                    for (const Part::Cell& c : p.rows[r]) n += c.cols;
                    t += QStringLiteral("\n|") + QStringLiteral("---|").repeated(std::max(1, n));
                }
            }
            add(t);
            break;
        }
        case Part::Paragraph: {
            const QString words = linesOf(written(p.runs, book, false, false), QString());
            if (words.trimmed().isEmpty()) break;
            add((p.align == 'c' ? QStringLiteral("{align=center}\n") : p.align == 'e' ? QStringLiteral("{align=end}\n") : QString()) + words);
            break;
        }
        }
    }
    if (out.isEmpty()) {
        if (error) *error = tr("There is no text in this e-book.");
        return {};
    }
    src.body = out.join(QStringLiteral("\n\n")) + '\n';
    return compose::join(src);
}

bool toPdf(const QString& path, const QString& outPdf, QString* error) {
    if (!QFileInfo::exists(path)) {
        if (error) *error = tr("Cannot open %1").arg(QDir::toNativeSeparators(path));
        return false;
    }
    QTemporaryDir dir;
    const QString source = toSource(path, dir.path(), error);
    return !source.isEmpty() && write(source, dir.path(), outPdf, error);
}

bool write(const QString& source, const QString& dir, const QString& outPdf, QString* error) {
    compose::Options o;
    o.baseDir = dir;
    o.byName = true;
    const compose::Result r = compose::write(source, o);
    if (!r.ok()) {
        if (error) *error = tr("The file could not be turned into a PDF.") + (r.problems.isEmpty() ? QString() : QStringLiteral("\n\n") + r.problems.first().text);
        return false;
    }
    // (a book has hundreds of pages, and the notes about them take more room than the words)
    qpdftools::OptimizeOptions small;
    small.compressionLevel = 6;
    const qpdftools::Result packed = qpdftools::optimize(r.pdf, {}, small);
    const QByteArray& pdf = packed.ok() && packed.data.size() < r.pdf.size() ? packed.data : r.pdf;
    QSaveFile f(outPdf);
    if (!f.open(QIODevice::WriteOnly) || f.write(pdf) != pdf.size() || !f.commit()) {
        if (error) *error = tr("Cannot write %1").arg(QDir::toNativeSeparators(outPdf));
        return false;
    }
    return true;
}

QString toMarkdown(const QString& path, QString* error) {
    Book book(path);
    if (!book.open(error)) return {};
    const QVector<Part> parts = book.parts();
    QStringList out, notes;
    auto said = [&](const QVector<Run>& runs, bool cell, bool plain) {
        QString s;
        for (const Run& r : runs) {
            if (!r.link.isEmpty() && book.footnotes.contains(r.link)) {
                QString words;
                for (const Run& n : book.footnotes.value(r.link)) words += n.text;
                notes << QStringLiteral("[^%1]: %2").arg(notes.size() + 1).arg(words.simplified());
                s += QStringLiteral("[^%1]").arg(notes.size());
                continue;
            }
            const QString in = r.text.trimmed();
            if (in.isEmpty()) {
                s += r.text;
                continue;
            }
            const qsizetype a = r.text.indexOf(in);
            const QString sign = plain ? QString() : QString(r.bold ? "**" : "") + (r.italic ? "*" : "");
            QString back = sign;
            std::reverse(back.begin(), back.end());
            const QString words = r.link.contains(QLatin1String("://")) ? '[' + in + QStringLiteral("](") + r.link + ')' : in;
            s += r.text.left(a) + sign + words + back + r.text.mid(a + in.size());
        }
        s.replace(QLatin1String("****"), QString());
        if (cell) s.replace('|', QLatin1String("\\|"));
        return s.replace('\n', cell || plain ? QLatin1String("<br>") : QLatin1String("  \n"));
    };
    bool item = false;
    for (const Part& p : parts) {
        const bool wasItem = std::exchange(item, p.kind == Part::Item);
        QString s;
        if (p.kind == Part::Heading) s = QString(std::max(1, p.level), '#') + ' ' + said(p.runs, false, true).replace(QLatin1String("<br>"), QLatin1String(" - "));
        else if (p.kind == Part::Item) s = QString(2 * p.level, ' ') + p.marker + ' ' + said(p.runs, false, false);
        else if (p.kind == Part::Rule) s = QStringLiteral("---");
        else if (p.kind == Part::Paragraph) {
            static const QRegularExpression sign(QStringLiteral("^(#{1,6}\\s|>|[-+*]\\s|\\d+[.)]\\s|={3,}|-{3,})"));
            s = said(p.runs, false, false);
            if (sign.match(s).hasMatch()) s.prepend('\\');
        } else if (p.kind == Part::Table) {
            for (int r = 0; r < p.rows.size(); ++r) {
                int n = 0;
                QString row = QStringLiteral("|");
                for (const Part::Cell& c : p.rows[r]) row += ' ' + said(c.runs, true, false) + QStringLiteral(" |") + QStringLiteral("  |").repeated(c.cols - 1), n += c.cols;
                s += (r ? QStringLiteral("\n") : QString()) + row;
                if (r == 0) s += QStringLiteral("\n|") + QStringLiteral(" --- |").repeated(std::max(1, n));
            }
        }
        if (s.trimmed().isEmpty()) continue;
        if (wasItem && item && !out.isEmpty()) out.last() += '\n' + s;
        else out << s;
    }
    if (!notes.isEmpty()) out << notes.join('\n');
    return out.join(QStringLiteral("\n\n")) + '\n';
}

}  // namespace yeria::epub
