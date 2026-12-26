#include "core/ComposeFrom.h"

#include "core/Compose.h"
#include "core/Layout.h"
#include "core/PdfDocument.h"
#include "core/TextEdit.h"

#include <QColor>
#include <QDir>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace yeria::compose {

namespace {

using layout::Block;

constexpr double kMm = 72 / 25.4;

// The signs of the text (Compose.h) that stand for themselves
QString plain(const QString& text, bool cell = false) {
    QString out;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == '_') {  // (a line to write on stays as it is)
            int n = 1;
            while (i + n < text.size() && text[i + n] == '_') ++n;
            if (n >= 4) {
                out += QString(n, '_');
                i += n - 1;
                continue;
            }
        }
        if (QStringLiteral("\\*_${[").contains(c) || (cell && (c == '|' || c == '}'))) out += '\\';
        if (cell && c == '\n') out += QStringLiteral("<br>");
        else out += c;
    }
    return out;
}

// ... with the bold and the underlined words in it. `whole`: how all of it looks (is said once for the paragraph)
QString marked(const Block& b, bool wholeBold) {
    if (b.look.size() != b.text.size()) return plain(b.text);
    QString out;
    for (int i = 0; i < b.text.size();) {
        // words that look the same, together; the spaces at the ends stay outside
        auto look = [&](int k) { return b.look[k] & (layout::Underlined | (wholeBold ? 0 : layout::Bold)); };
        int e = i + 1;
        while (e < b.text.size() && (b.text[e].isSpace() || look(e) == look(i))) ++e;
        while (e > i + 1 && b.text[e - 1].isSpace()) --e;
        const QString words = plain(b.text.mid(i, e - i));
        const QString sign = QString(look(i) & layout::Bold ? "**" : "") + (look(i) & layout::Underlined ? "__" : "");
        QString back = sign;
        std::reverse(back.begin(), back.end());
        out += b.text[i].isSpace() ? words : sign + words + back;
        i = e;
    }
    return out;
}

bool looksLikeSign(const QString& line) {  // words that would be read as signs at the beginning of a line
    static const QRegularExpression re(QStringLiteral("^\\s*(?:#{1,4}\\s|[-•]\\s|\\(?\\d{1,3}[.)]\\s|[\\x{05D0}-\\x{05EA}]{1,3}[.)]\\s|[a-zA-Z][.)]\\s|\\||:::|```|---|!|[-•]$)"));
    return re.match(line).hasMatch();
}

QString number(double v) { return QString::number(std::round(v * 10) / 10); }

// "Phone 03-0000000 | office@example.com" on a Hebrew line looks the same with the number last ("office@.. | 03-.."), and is
// read so from the page. The number comes first: next to its word, as it was typed.
void numbersFirst(Block& b) {
    if (!b.rtl) return;
    static const QRegularExpression row(QStringLiteral("(?<!\\S)[!-{}~]+(?: [|•·] [!-{}~]+)+(?!\\S)"));
    const bool looks = b.look.size() == b.text.size();
    for (auto it = row.globalMatch(b.text); it.hasNext();) {
        const auto m = it.next();
        struct Part {
            QString text;
            QByteArray look;
        };
        QVector<Part> parts;  // words and the signs between them
        int at = int(m.capturedStart());
        for (const QString& w : m.captured().split(' ')) {
            parts << Part{w, looks ? b.look.mid(at, w.size()) : QByteArray()};
            at += int(w.size()) + 1;
        }
        auto isNumber = [](const QString& w) { return !w.isEmpty() && (w[0].isDigit() || w[0] == '+' || w[0] == '*') && std::none_of(w.begin(), w.end(), [](QChar c) { return c.isLetter(); }); };
        QVector<Part> now;
        int left = int(parts.size());
        while (left > 2 && isNumber(parts[left - 1].text)) now << parts[left - 1] << parts[left - 2], left -= 2;
        if (now.isEmpty() || isNumber(parts[0].text)) continue;
        for (int i = 0; i < left; ++i) now << parts[i];
        QString text;
        QByteArray look;
        for (const Part& p : std::as_const(now)) {
            if (!text.isEmpty()) text += ' ', look += char(0);
            text += p.text;
            look += p.look;
        }
        b.text.replace(m.capturedStart(), m.capturedLength(), text);
        if (looks) b.look.replace(m.capturedStart(), m.capturedLength(), look);
    }
}

// A paragraph as the analysis gives it may be several short lines that ended on purpose (a greeting, and the name under
// it): the next line's first word had place in them. They are paragraphs of their own, or lines of one ("\n").
QVector<Block> apart(const Block& b, const QVector<layout::Line>& all, double left, double right) {
    if (b.lines < 2 || (b.kind != Block::Kind::Paragraph && b.kind != Block::Kind::ListItem)) return {b};
    QVector<const layout::Line*> mine;
    for (const auto& l : all)
        if (b.rect.adjusted(-2, -2, 2, 2).contains(l.rect.center()) && !l.words.isEmpty()) mine << &l;
    std::sort(mine.begin(), mine.end(), [](auto* x, auto* y) { return x->baseline < y->baseline; });
    if (mine.size() < 2) return {b};
    // where each line begins in the text
    QVector<int> at{0};
    int from = 0;
    for (int i = 1; i < mine.size(); ++i) {
        const int k = int(b.text.indexOf(mine[i]->words.first().text, from + int(mine[i - 1]->text.size() * 0.7)));
        if (k < 1 || !b.text[k - 1].isSpace()) return {b};
        at << k;
        from = k;
    }
    QVector<Block> out;
    Block now = b;
    int begin = 0;
    auto close = [&](int end, int firstLine, int lastLine) {
        now.text = b.text.mid(begin, end - begin);
        now.look = b.look.size() == b.text.size() ? b.look.mid(begin, end - begin) : QByteArray();
        for (int i = firstLine + 1; i <= lastLine; ++i)
            if (at[i] < 0) now.text[-at[i] - 1 - begin] = '\n';
        while (!now.text.isEmpty() && now.text.back().isSpace()) now.text.chop(1), now.look.chop(now.look.isEmpty() ? 0 : 1);
        now.rect = mine[firstLine]->rect;
        for (int i = firstLine; i <= lastLine; ++i) now.rect = now.rect.united(mine[i]->rect);
        now.lines = lastLine - firstLine + 1;
        out << now;
    };
    int firstLine = 0;
    double widest = 0;
    for (auto* l : mine) widest = std::max(widest, l->rect.width());
    const double room = widest < (right - left) * 0.6 ? right - left : widest;
    static const QRegularExpression clause(QStringLiteral("^\\d{1,3}(?:\\.\\d{1,3})+\\.?$"));  // "2.1."
    for (int i = 1; i < mine.size(); ++i) {
        const layout::Line &u = *mine[i - 1], &l = *mine[i];
        const bool numbered = clause.match(l.words.first().text).hasMatch();
        if (!numbered && room - u.rect.width() < l.words.first().rect.width() + b.size * 1.2) continue;  // the line was full
        const int k = at[i];
        if (numbered || (b.kind == Block::Kind::Paragraph && l.baseline - u.baseline > b.size * 1.6)) {
            close(k, firstLine, i - 1);
            begin = k;
            firstLine = i;
        } else at[i] = -k;  // the space before it becomes the end of a line
    }
    close(int(b.text.size()), firstLine, int(mine.size()) - 1);
    return out;
}

double middle(QVector<double> v, double other) {
    if (v.isEmpty()) return other;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace

QString fromPages(PdfDocument& doc, const QString& dir) {
    layout::Options opt;
    opt.images = true;
    opt.minImageSize = 12;
    opt.drawings = true;
    QVector<layout::Page> pages = layout::analyze(doc, {}, opt);
    if (pages.isEmpty()) return {};
    QVector<QVector<layout::Line>> lineOf;
    for (int p = 0; p < pages.size(); ++p) {
        const QVector<layout::Line> lines = layout::pageLines(doc, p);
        double left = 1e9, right = -1e9;
        for (const auto& l : lines) left = std::min(left, l.rect.left()), right = std::max(right, l.rect.right());
        lineOf << lines;
        QVector<Block> all;
        for (const Block& b : std::as_const(pages[p].blocks))
            if (b.stream > 0) all << b;
            else all += apart(b, lines, left, right);
        for (Block& b : all) numbersFirst(b);
        pages[p].blocks = all;
    }

    // ---- a page of the Talmud: a text in the middle, and two around it
    if (pages.first().streams >= 3) {
        const layout::Page& page = pages.first();
        QMap<int, int> letters;
        QMap<int, QRectF> where;
        for (const Block& b : page.blocks)
            if (b.stream > 0) letters[b.stream] += int(b.text.size()), where[b.stream] = where[b.stream].united(b.rect);
        // (the first is read first, then the two around it from the right, and then the notes in the margins)
        QVector<int> others;
        for (int k : {2, 3})
            if (letters.contains(k)) others << k;
        const bool talmud = others.size() >= 2 && where[1].left() > std::min(where[others[0]].left(), where[others[1]].left()) - 2 && where[1].right() < std::max(where[others[0]].right(), where[others[1]].right()) + 2;
        if (talmud) {
            const QVector<int> three{1, others[0], others[1]};
            QString text[3], head, rest;
            QVector<const Block*> sides;
            double size[3] = {0, 0, 0}, top = 1e9;
            for (const Block& b : page.blocks)
                if (three.contains(b.stream)) top = std::min(top, b.rect.top());
            // the notes in the margins: at the right those that stand beside Rashi, at the left those beside Tosafot
            struct Margin {
                QString title, text;
                double size = 0;
            } margin[2];
            double mainLeft = 1e9, mainRight = -1e9;
            for (int k : three) mainLeft = std::min(mainLeft, where[k].left()), mainRight = std::max(mainRight, where[k].right());
            for (const Block& b : page.blocks) {  // (from the top)
                if (b.kind == Block::Kind::Image || b.kind == Block::Kind::Table || b.text.trimmed().isEmpty() || three.contains(b.stream)) continue;
                const double x = b.rect.center().x();
                if (x < mainRight && x > mainLeft) continue;
                sides << &b;
            }
            std::stable_sort(sides.begin(), sides.end(), [](const Block* a, const Block* b) { return a->rect.top() < b->rect.top(); });
            for (const Block* b : std::as_const(sides)) {
                Margin& m = margin[b->rect.center().x() > mainRight ? 0 : 1];
                const QString plainWords = plain(b->text.simplified());
                if (b->stream == 0 && b->lines == 1 && m.text.isEmpty() && b->rect.top() < top + b->size * 2) m.title += (m.title.isEmpty() ? QString() : QStringLiteral(" ")) + plainWords;
                else if (b->stream == 0 && b->lines == 1 && b->centered && plainWords.size() > 3) m.text += QStringLiteral("\n\n### ") + plainWords;
                else {
                    QString words = marked(*b, false);
                    if (b->kind == Block::Kind::ListItem) words.prepend(b->marker + ' ');
                    if (looksLikeSign(words)) words.prepend(QStringLiteral("{/}"));
                    m.text += QStringLiteral("\n\n") + words;
                    if (m.size == 0) m.size = b->size;
                }
            }
            for (int p = 0; p < pages.size(); ++p)
                for (const Block& b : std::as_const(pages[p].blocks)) {
                    if (b.kind == Block::Kind::Image || b.kind == Block::Kind::Table || b.text.trimmed().isEmpty()) continue;
                    if (p == 0 && sides.contains(&b)) continue;
                    const int k = int(three.indexOf(b.stream));
                    QString words = marked(b, false);
                    if (b.kind == Block::Kind::ListItem) words.prepend(b.marker + ' ');
                    if (looksLikeSign(words)) words.prepend(QStringLiteral("{/}"));
                    if (k >= 0 && b.stream > 0) {
                        text[k] += (text[k].isEmpty() ? QString() : QStringLiteral("\n\n")) + words;
                        if (size[k] == 0) size[k] = b.size;
                    } else if (p == 0 && b.rect.bottom() <= top + 2) head += (head.isEmpty() ? QString() : QStringLiteral("   ")) + plain(b.text.simplified());
                    else rest += QStringLiteral("\n\n") + words;
                }
            Parts parts;
            parts.set(QStringLiteral("lang"), QStringLiteral("he"));
            const QRectF all = where[1].united(where[others[0]]).united(where[others[1]]);
            const QSizeF paper = page.size;
            parts.set(QStringLiteral("page"), QStringLiteral("%1x%2").arg(qRound(paper.width() / kMm)).arg(qRound(paper.height() / kMm)));
            auto mm = [](double v) { return QString::number(qRound(std::clamp(v / kMm, 8.0, 60.0))); };
            parts.set(QStringLiteral("margins"), QStringList{mm(all.top()), mm(paper.width() - all.right()), QStringLiteral("14"), mm(all.left())}.join(' '));
            QString font;
            int widest = 0;
            for (auto it = page.fonts.begin(); it != page.fonts.end(); ++it)
                if (const QString f = textedit::installedFamily(it.key()); !f.isEmpty() && it.value() > widest && !f.contains(QLatin1String("Rashi"))) widest = it.value(), font = f;
            // (a font of a few words is not the font of the page)
            int allLetters = 0;
            for (int n : page.fonts) allLetters += n;
            parts.set(QStringLiteral("font"), font.isEmpty() || widest < allLetters / 5 ? QStringLiteral("David") : font);
            parts.set(QStringLiteral("size"), number(size[0]));
            if (!head.isEmpty()) parts.set(QStringLiteral("header-center"), head);
            parts.set(QStringLiteral("header-size"), number(size[0]));
            parts.set(QStringLiteral("header-color"), QStringLiteral("#000000"));
            const QString letter = rashiFont().isEmpty() ? QString() : QStringLiteral("font=\"%1\" ").arg(rashiFont());
            parts.body = QStringLiteral("::: gemara גמרא {size=%1}\n%2\n:::\n\n::: rashi רש\"י {%3size=%4}\n%5\n:::\n\n::: tosafot תוספות {%3size=%6}\n%7\n:::\n")
                             .arg(number(size[0]), text[0], letter, number(size[1]), text[1], number(size[2]), text[2]);
            for (int m = 0; m < 2; ++m) {
                if (margin[m].text.trimmed().isEmpty() && margin[m].title.isEmpty()) continue;
                parts.body += QStringLiteral("\n::: ") + (m == 0 ? QStringLiteral("mesoret ") : QStringLiteral("ein ")) + margin[m].title;
                if (margin[m].size > 0) parts.body += QStringLiteral(" {size=") + number(margin[m].size) + '}';
                parts.body += '\n' + margin[m].text.trimmed() + QStringLiteral("\n:::\n");
            }
            // what has no place on such a page, after it
            if (!rest.trimmed().isEmpty()) parts.body += QStringLiteral("\n---page---\n\n::: small\n") + rest.trimmed() + QStringLiteral("\n:::\n");
            return join(parts);
        }
    }

    // ---- the paper, and what is at its foot
    struct Item {
        const Block* b = nullptr;  // null: a line across the page
        QRectF rect;
        int page = 0;
    };
    QVector<Item> items;
    QMap<QString, QString> foot;  // "footer-right": words
    QString frame;
    QStringList footWords;
    double footTop = 0;
    const QSizeF paper = pages.first().size;
    QHash<QString, int> fonts;
    int rtl = 0, ltr = 0;
    for (int p = 0; p < pages.size(); ++p) {
        const layout::Page& page = pages[p];
        for (auto it = page.fonts.begin(); it != page.fonts.end(); ++it) fonts[it.key()] += it.value();
        QVector<Item> here;
        for (const Block& b : page.blocks) {
            if (b.background || (b.kind != Block::Kind::Image && b.kind != Block::Kind::Table && b.text.trimmed().isEmpty())) continue;
            here << Item{&b, b.rect, p};
            if (b.kind != Block::Kind::Image) (b.rtl ? rtl : ltr) += int(b.text.size());
        }
        QVector<QLineF> across, down;
        layout::pageRuleLines(doc, p, &across, &down);
        QVector<double> tall;  // the long lines from top to bottom at the left: a frame around the page, of one line or two
        for (const QLineF& l : std::as_const(down))
            if (std::abs(l.dy()) > page.size.height() * 0.7 && l.x1() < page.size.width() * 0.3 && std::none_of(tall.begin(), tall.end(), [&](double x) { return std::abs(x - l.x1()) < 1.2; })) tall << l.x1();
        if (p == 0 && !tall.isEmpty()) frame = tall.size() > 1 ? QStringLiteral("double") : QStringLiteral("line");
        for (const QLineF& l : layout::pageRules(doc, p)) {
            const QRectF r = QRectF(l.p1(), l.p2()).normalized();
            if (r.width() < page.size.width() * 0.5) continue;
            if (!tall.isEmpty() && (r.top() < page.size.height() * 0.1 || r.top() > page.size.height() * 0.88)) continue;
            const bool inside = std::any_of(here.begin(), here.end(), [&](const Item& i) { return i.b && i.rect.adjusted(-2, -3, 2, 3).contains(r.center()); });  // (of a table, or under words)
            if (!inside) here << Item{nullptr, r, p};
        }
        std::stable_sort(here.begin(), here.end(), [](const Item& a, const Item& b) { return a.rect.top() < b.rect.top() - 2; });
        // the last lines of the page, far from the rest: they are said once, for all the pages
        int from = int(here.size());
        for (int i = int(here.size()) - 1, n = 0; i > 0 && n < 4 && here[i].rect.top() > page.size.height() * 0.85 && here[i].b && here[i].b->kind != Block::Kind::Table; --i, ++n)
            if (here[i].rect.top() - here[i - 1].rect.bottom() > 18) {
                from = i;
                break;
            }
        // on the next pages only what stood there on the first one (but for the number)
        static const QRegularExpression digits(QStringLiteral("\\d+"));
        QStringList words;
        for (int i = from; i < here.size(); ++i) words << here[i].b->text.simplified().remove(digits);
        if (p == 0) footWords = words;
        else if (words != footWords) from = int(here.size());
        if (from < here.size()) {
            if (foot.isEmpty()) {
                footTop = here[from].rect.top();
                const double w = page.size.width();
                for (int i = from; i < here.size(); ++i) {
                    if (!here[i].b || here[i].b->kind == Block::Kind::Image) continue;
                    // "1", "page 1 of 4": the number of the page
                    static const QRegularExpression only(QStringLiteral("^[-–\\s]*1[-–\\s]*$")), of(QStringLiteral("((?:עמוד|דף|[Pp]age)\\s+(?:מס'?\\s+)?)1(\\s*(?:מתוך|of|/)\\s*)\\d+"));
                    QString words = here[i].b->text.simplified();
                    if (only.match(words).hasMatch()) words = QStringLiteral("{page}");
                    else words = plain(words).replace(of, QStringLiteral("\\1{page}\\2{pages}"));
                    const double c = here[i].rect.center().x();
                    QString& place = foot[std::abs(c - w / 2) < w * 0.12 ? QStringLiteral("footer-center") : c > w / 2 ? QStringLiteral("footer-right") : QStringLiteral("footer-left")];
                    place += (place.isEmpty() ? QString() : QStringLiteral(" | ")) + words;
                }
            }
            here.resize(from);
        }
        // the head of the first page that comes again on the next ones
        if (p > 0)
            here.erase(std::remove_if(here.begin(), here.end(), [&](const Item& i) {
                           return i.rect.bottom() < page.size.height() * 0.25 && std::any_of(items.begin(), items.end(), [&](const Item& a) {
                                      return a.page == 0 && !a.b == !i.b && std::abs(a.rect.top() - i.rect.top()) < 3 && std::abs(a.rect.left() - i.rect.left()) < 3 && (!a.b || a.b->text == i.b->text);
                                  });
                       }), here.end());
        items += here;
    }
    if (items.isEmpty() && foot.isEmpty()) return {};

    double left = 1e9, right = -1e9, top = 1e9, bottom = 0;
    QHash<int, int> sizes;
    QVector<double> leadings, gaps;
    for (const Item& i : std::as_const(items)) {
        if (i.b && i.b->kind == Block::Kind::Image && i.rect.width() > paper.width() * 0.9) continue;  // (from edge to edge)
        left = std::min(left, i.rect.left());
        right = std::max(right, i.rect.right());
        top = std::min(top, i.rect.top());
        bottom = std::max(bottom, i.rect.bottom());
        if (!i.b || i.b->kind == Block::Kind::Image || i.b->kind == Block::Kind::Table) continue;
        sizes[qRound(i.b->size * 2)] += int(i.b->text.size());
        if (i.b->lines > 1 && i.b->leading > 0 && i.b->size > 0) leadings << i.b->leading / i.b->size;
    }
    if (right <= left) left = 57, right = paper.width() - 57;
    int most = 24, letters = 0;
    for (auto it = sizes.begin(); it != sizes.end(); ++it)
        if (it.value() > letters || (it.value() == letters && it.key() < most)) letters = it.value(), most = it.key();
    const double size = std::clamp(most / 2.0, 6.0, 30.0);
    const double leading = std::clamp(middle(leadings, 1.35), 1.0, 2.5);
    // from the letters of one paragraph to those of the next, over what the lines take by themselves
    const double between = (leading - 0.95) * size;
    for (int k = 1; k < items.size(); ++k)
        if (items[k].page == items[k - 1].page && items[k].b && items[k - 1].b && items[k].b->kind == Block::Kind::Paragraph && items[k - 1].b->kind == Block::Kind::Paragraph)
            if (const double g = items[k].rect.top() - items[k - 1].rect.bottom() - between; g > -size) gaps << std::max(0.0, g);
    std::sort(gaps.begin(), gaps.end());  // (a rather small one: larger spaces are said where they are)
    const double space = std::clamp(gaps.isEmpty() ? 6.0 : gaps[gaps.size() / 4], 0.0, 12.0);
    // (words seldom reach both edges in a short letter: the sides are then taken alike)
    double marginRight = paper.width() - right, marginLeft = left;
    const bool he = rtl >= ltr;
    if (marginLeft > marginRight * 1.3 && he) marginLeft = marginRight;
    if (marginRight > marginLeft * 1.3 && !he) marginRight = marginLeft;
    right = paper.width() - marginRight;
    left = marginLeft;

    Parts parts;
    parts.set(QStringLiteral("lang"), he ? QStringLiteral("he") : QStringLiteral("en"));
    const double w = paper.width() / kMm, h = paper.height() / kMm;
    parts.set(QStringLiteral("page"), std::abs(w - 210) < 2 && std::abs(h - 297) < 2 ? QStringLiteral("A4") : QStringLiteral("%1x%2").arg(qRound(w)).arg(qRound(h)));
    auto mm = [](double v, double least, double greatest) { return QString::number(qRound(std::clamp(v / kMm, least, greatest))); };
    const double under = foot.isEmpty() ? std::clamp(paper.height() - bottom, 36.0, 72.0) : paper.height() - footTop + 14;
    parts.set(QStringLiteral("margins"), QStringList{mm(top - size * 0.3, 5, 60), mm(marginRight, 5, 60), mm(under, 10, 60), mm(marginLeft, 5, 60)}.join(' '));
    QString font;
    int widest = 0;
    for (auto it = fonts.begin(); it != fonts.end(); ++it)
        if (const QString f = textedit::installedFamily(it.key()); !f.isEmpty() && it.value() > widest) widest = it.value(), font = f;
    if (!font.isEmpty()) parts.set(QStringLiteral("font"), font);
    parts.set(QStringLiteral("size"), number(size));
    parts.set(QStringLiteral("leading"), QString::number(std::round(leading * 100) / 100));
    parts.set(QStringLiteral("space"), number(space));
    // even on both sides: when the long paragraphs end together
    const bool even = std::count_if(items.begin(), items.end(), [&](const Item& i) { return i.b && i.b->lines > 2 && i.rect.width() > (right - left) * 0.985; }) > 0;
    parts.set(QStringLiteral("justify"), even ? QStringLiteral("yes") : QStringLiteral("no"));
    for (auto it = foot.begin(); it != foot.end(); ++it) parts.set(it.key(), it.value());
    if (foot.isEmpty()) parts.set(QStringLiteral("footer-center"), QStringLiteral(" "));  // (none: else the number of the page is put there)
    else if (pages.size() > 1) parts.set(QStringLiteral("first-header"), QStringLiteral("yes"));
    if (!frame.isEmpty()) parts.set(QStringLiteral("frame"), frame);
    // the numbers of a list, and lines across the page, in their colour (and not in that of a document of Yeria's)
    QColor accent(Qt::black);
    for (const Item& i : std::as_const(items))
        if (i.b && i.b->kind == Block::Kind::ListItem) {
            const textedit::TextLine l = textedit::lineAt(doc, i.page, QPointF(i.rect.center().x(), i.rect.top() + i.b->size * 0.6), true);
            if (!l.wordLooks.isEmpty()) accent = (l.rtl ? l.wordLooks.last() : l.wordLooks.first()).color;
            break;
        }
    parts.set(QStringLiteral("accent"), accent.isValid() ? accent.name() : QStringLiteral("#000000"));

    // ---- what is written
    const double centre = (left + right) / 2, room = right - left;
    auto side = [&](const QRectF& r) -> QString {
        if (r.width() > room * 0.85) return {};
        const double atStart = he ? right - r.right() : r.left() - left, atEnd = he ? r.left() - left : right - r.right();
        if (std::abs(r.center().x() - centre) < 7 && atStart > 12) return QStringLiteral("center");
        return atEnd < 7 && atStart > room * 0.2 ? QStringLiteral("end") : QString();
    };
    const bool headings = pages.size() > 3;  // (a letter keeps its look; in a report they are needed for the contents)
    QHash<int, QImage> seen;
    auto pageSeen = [&](int p) -> const QImage& {
        if (!seen.contains(p)) seen.insert(p, doc.render(p, 1.0, false));
        return seen[p];
    };
    auto wordIn = [&](int p, const QRectF& r) {
        for (const auto& l : std::as_const(lineOf[p]))
            for (const auto& w : l.words)
                if (r.contains(w.rect.center())) return w.rect.center();
        return r.center();
    };
    QString body;
    int pictures = 0;
    bool wasItem = false;
    for (int k = 0; k < items.size(); ++k) {
        const Item& i = items[k];
        QStringList o;
        const bool newPage = k > 0 && items[k - 1].page != i.page;
        if (newPage && items[k - 1].rect.bottom() < paper.height() * 0.6) body += QStringLiteral("\n\n---page---");
        const bool item = i.b && i.b->kind == Block::Kind::ListItem;
        QString text;
        if (!i.b) text = QStringLiteral("---");
        else if (i.b->kind == Block::Kind::Image) {
            if (i.b->image.isNull()) continue;
            const QString name = QStringLiteral("picture-%1.png").arg(++pictures);
            if (!i.b->image.save(QDir(dir).filePath(name), "PNG")) continue;
            const double c = i.rect.center().x();
            const QString al = std::abs(c - centre) < room * 0.08 ? QString() : (c > centre) == he ? QStringLiteral(" align=start") : QStringLiteral(" align=end");
            text = QStringLiteral("![](%1){width=%2mm%3}").arg(name, QString::number(qRound(std::min(i.rect.width(), room) / kMm)), al);
        } else if (i.b->kind == Block::Kind::Table) {
            const Block& t = *i.b;
            o << QStringLiteral("border=") + (t.ruled ? QStringLiteral("all") : QStringLiteral("none")) << QStringLiteral("zebra=no");
            if (std::abs(t.size - size) > 0.4 && t.size > 4) o << QStringLiteral("size=") + number(t.size);
            QStringList widths;
            for (double v : t.colWidths) widths << QString::number(std::max(1, qRound(v / 5)));
            if (widths.size() == t.cols && t.cols > 1) o << QStringLiteral("widths=\"") + widths.join(' ') + '"';
            QStringList rows;
            for (int r = 0; r < t.rows; ++r) {
                QString row = QStringLiteral("|");
                for (const auto& c : t.cells) {
                    if (c.row != r) continue;
                    QStringList co;
                    if (c.colSpan > 1) co << QStringLiteral("cols=%1").arg(c.colSpan);
                    if (c.rowSpan > 1) co << QStringLiteral("rows=%1").arg(c.rowSpan);
                    if (c.centered) co << QStringLiteral("align=center");
                    if (c.bold) co << QStringLiteral("b");
                    if (!c.rect.isEmpty()) {  // the colour behind it, and that of its words
                        const QImage& img = pageSeen(i.page);
                        const QPoint at(qRound(c.rect.left() + 3), qRound(c.rect.top() + 3)), at2(qRound(c.rect.right() - 3), qRound(c.rect.top() + 3));
                        if (img.valid(at) && img.valid(at2) && img.pixel(at) == img.pixel(at2) && QColor(img.pixel(at)).lightness() < 252) co << QStringLiteral("fill=") + QColor(img.pixel(at)).name();
                        const textedit::TextLine l = c.text.trimmed().isEmpty() ? textedit::TextLine() : textedit::lineAt(doc, i.page, wordIn(i.page, c.rect), true);
                        if (l.valid() && l.color.isValid() && l.color.lightness() > 25) co << QStringLiteral("color=") + l.color.name();
                    }
                    row += (co.isEmpty() ? QString() : QStringLiteral("{:") + co.join(' ') + '}') + ' ' + plain(c.text.trimmed(), true) + QStringLiteral(" |");
                }
                rows << (row == QLatin1String("|") ? QStringLiteral("| |") : row);
            }
            text = rows.join('\n');
        } else {
            const Block& b = *i.b;
            const int boldLetters = b.look.size() == b.text.size() ? int(std::count_if(b.look.begin(), b.look.end(), [](char c) { return c & layout::Bold; })) : 0;
            const bool bold = b.bold || boldLetters > b.text.size() * 0.95;
            text = marked(b, bold).replace('\n', QLatin1String("\\\n"));
            // (the colour is that of its first line)
            const textedit::TextLine l = textedit::lineAt(doc, i.page, QPointF(i.rect.center().x(), i.rect.top() + b.size * 0.6), true);
            const QColor ink = l.valid() && l.color.isValid() ? l.color : QColor(Qt::black);
            if (headings && b.kind == Block::Kind::Heading) {
                text = QString(std::clamp(b.level, 1, 3), '#') + ' ' + text;
                if (const QString s = side(i.rect); !s.isEmpty()) o << QStringLiteral("align=") + s;
                o << QStringLiteral("size=") + number(b.size);
                if (ink.lightness() > 25 && ink.lightness() < 235) o << QStringLiteral("color=") + ink.name();
            } else {
                if (const QString s = item ? QString() : side(i.rect); !s.isEmpty()) o << QStringLiteral("align=") + s;
                if (std::abs(b.size - size) > 0.4) o << QStringLiteral("size=") + number(b.size);
                if (bold) o << QStringLiteral("b");
                if (ink.lightness() > 25 && ink.lightness() < 235) o << QStringLiteral("color=") + ink.name();
                if (item) {
                    static const QRegularExpression known(QStringLiteral("^\\(?(?:\\d{1,3}|[a-zA-Z]|[\\x{05D0}-\\x{05EA}]{1,3})[.)]$"));
                    text = (known.match(b.marker).hasMatch() ? b.marker : QStringLiteral("-")) + ' ' + text;
                } else if (looksLikeSign(text)) text.prepend(QStringLiteral("{/}"));
            }
        }
        // an empty space that is larger than usual
        if (k > 0 && !newPage && i.b)
            if (const double g = i.rect.top() - items[k - 1].rect.bottom() - between - space; g > 2.5) o << QStringLiteral("before=") + QString::number(qRound(std::min(g, 400.0)));
        if (item && wasItem && o.size() == 1 && o.first().startsWith(QLatin1String("before="))) o.clear();  // (one list)
        if (!body.isEmpty()) body += item && wasItem && o.isEmpty() ? QStringLiteral("\n") : QStringLiteral("\n\n");
        if (!o.isEmpty()) body += '{' + o.join(' ') + QStringLiteral("}\n");
        body += text;
        wasItem = item;
    }
    if (body.trimmed().isEmpty() && foot.isEmpty()) return {};
    parts.body = body + '\n';
    return join(parts);
}

}  // namespace yeria::compose
