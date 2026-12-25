#include "core/Niqqud.h"

#include <QFile>
#include <QHash>
#include <QMutex>
#include <QSaveFile>

#include <algorithm>

namespace yeria::niqqud {

namespace {

constexpr char16_t kShin = 0x05C1, kSin = 0x05C2, kDagesh = 0x05BC, kSheva = 0x05B0, kHatafSegol = 0x05B1, kHatafPatah = 0x05B2, kHatafKamatz = 0x05B3, kHiriq = 0x05B4, kTzere = 0x05B5, kSegol = 0x05B6,
                   kPatah = 0x05B7, kKamatz = 0x05B8, kHolam = 0x05B9, kKubutz = 0x05BB;
// the signs as the file writes them: a, b, c ...
constexpr char16_t kOrder[] = {kShin, kSin, kDagesh, kSheva, kHatafSegol, kHatafPatah, kHatafKamatz, kHiriq, kTzere, kSegol, kPatah, kKamatz, kHolam, kKubutz};

// sorted lines: "ספר i,j1812 h,ci474" - the signs of each letter, and how many times
QByteArray unpacked(const QString& file) {
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? qUncompress(f.readAll()) : QByteArray();
}
const QByteArray& table() {
    static const QByteArray t = unpacked(QStringLiteral(":/niqqud.dat"));
    return t;
}
// "לחדר <1סמוך,שבה >2השני": the words before it and after it that say which of its readings is meant
const QByteArray& neighbours() {
    static const QByteArray t = unpacked(QStringLiteral(":/niqqud-near.dat"));
    return t;
}
// the line of a word, without the word
QByteArray lineOf(const QByteArray& t, const QString& word) {
    const QByteArray want = word.toUtf8();
    qsizetype lo = 0, hi = t.size();
    while (lo < hi) {
        const qsizetype mid = (lo + hi) / 2, start = mid == 0 ? 0 : t.lastIndexOf('\n', mid - 1) + 1;
        qsizetype end = t.indexOf('\n', start);
        if (end < 0) end = t.size();
        const QByteArrayView line = QByteArrayView(t).mid(start, end - start);
        const qsizetype space = line.indexOf(' ');
        if (space < 0) return {};
        const int c = line.first(space).compare(want);
        if (c == 0) return line.mid(space + 1).toByteArray();
        if (c < 0) lo = end + 1;
        else hi = start;
    }
    return {};
}
// which reading, by the words beside it (-1: they do not say)
int byNeighbours(const QString& word, const QString& before, const QString& after) {
    if (before.isEmpty() && after.isEmpty()) return -1;
    const QByteArray b = before.toUtf8(), a = after.toUtf8();
    const auto parts = lineOf(neighbours(), word).split(' ');
    for (char side : {'<', '>'}) {
        const QByteArray& want = side == '<' ? b : a;
        if (want.isEmpty()) continue;
        for (const QByteArray& p : parts)
            if (p.size() > 2 && p[0] == side && p.mid(2).split(',').contains(want)) return p[1] - '0';
    }
    return -1;
}

struct Own {
    QMutex lock;
    QString file;
    QHash<QString, QStringList> words;
};
Own& own() {
    static Own o;
    return o;
}

QVector<QPair<QString, int>> lookUp(const QString& word) {
    QVector<QPair<QString, int>> out;
    const QByteArray line = lineOf(table(), word);
    if (line.isEmpty()) return out;
    for (const QByteArray& r : line.split(' ')) {
        QString w;
        int at = 0, n = 0;
        w += word[0];
        for (char k : r) {
            if (k == ',') {
                if (++at < word.size()) w += word[at];
            } else if (k >= '0' && k <= '9') n = n * 10 + (k - '0');
            else if (k >= 'a' && k - 'a' < int(std::size(kOrder))) w += QChar(kOrder[k - 'a']);
        }
        while (++at < word.size()) w += word[at];
        out << qMakePair(w, n);
    }
    return out;
}

bool guttural(QChar c) { return QStringLiteral("אהחער").contains(c); }

// the first letter and its signs
struct Head {
    QChar letter;
    QString signs, rest;
    explicit Head(const QString& w) : letter(w[0]) {
        int i = 1;
        while (i < w.size() && isSign(w[i])) signs += w[i++];
        rest = w.mid(i);
    }
    bool has(char16_t s) const { return signs.contains(QChar(s)); }
    QString with(bool dagesh) const {
        QString s = signs;
        s.remove(QChar(kDagesh));
        if (dagesh) {
            const int at = !s.isEmpty() && (s[0].unicode() == kShin || s[0].unicode() == kSin) ? 1 : 0;
            s.insert(at, QChar(kDagesh));
        }
        return letter + s + rest;
    }
};

// "the": ha with a patah and a dagesh after it; before some letters it is another vowel
QString definite(const QString& letter, const Head& h) {
    char16_t v = kPatah;
    bool dagesh = !guttural(h.letter);
    if (guttural(h.letter)) {
        if (QStringLiteral("אר").contains(h.letter)) v = kKamatz;
        else if (h.has(kKamatz) || h.has(kHatafKamatz)) v = kSegol;
        else if (h.letter == QChar(u'ע')) v = kKamatz;
    }
    if (h.letter == QChar(u'י') && h.has(kSheva)) dagesh = false;
    return letter + QChar(v) + h.with(dagesh);
}

QStringList withLetter(QChar p, const QString& w) {
    const Head h(w);
    const QString soft = h.with(false), letter(p);
    const char16_t hataf = h.has(kHatafPatah) ? kPatah : h.has(kHatafSegol) ? kSegol : h.has(kHatafKamatz) ? kKamatz : 0;
    switch (p.unicode()) {
    case u'ו':
        if (hataf) return {letter + QChar(hataf) + soft};
        if (h.has(kSheva) && h.letter == QChar(u'י')) return {letter + QChar(kHiriq) + h.letter + h.rest};
        if (h.has(kSheva) || QStringLiteral("במפ").contains(h.letter)) return {letter + QChar(kDagesh) + soft};
        return {letter + QChar(kSheva) + soft};
    case u'ה': return {definite(letter, h)};
    case u'ב':
    case u'כ':
    case u'ל': {
        const QString l = p == QChar(u'ל') ? letter : letter + QChar(kDagesh);
        QString plain = hataf ? l + QChar(hataf) + soft : h.has(kSheva) ? (h.letter == QChar(u'י') ? l + QChar(kHiriq) + h.letter + h.rest : l + QChar(kHiriq) + soft) : l + QChar(kSheva) + soft;
        return {plain, definite(l, h)};
    }
    case u'מ': return {guttural(h.letter) ? letter + QChar(kTzere) + soft : letter + QChar(kHiriq) + h.with(true)};
    case u'ש': return {letter + QChar(kShin) + QChar(kSegol) + h.with(!guttural(h.letter))};
    default: return {};
    }
}

QVector<QPair<QString, int>> withPrefixes(const QString& word, int depth) {
    if (word.size() < 3 || depth > 3 || !QStringLiteral("והבכלמש").contains(word[0])) return {};
    const QString rest = word.mid(1);
    QVector<QPair<QString, int>> inner = lookUp(rest);
    if (inner.isEmpty()) inner = withPrefixes(rest, depth + 1);
    QVector<QPair<QString, int>> out;
    for (const auto& [w, n] : std::as_const(inner))
        for (const QString& x : withLetter(word[0], w)) out << qMakePair(x, n);
    return out;
}

}  // namespace

bool isSign(QChar c) { return (c.unicode() >= 0x05B0 && c.unicode() <= 0x05BD) || c.unicode() == 0x05BF || c.unicode() == kShin || c.unicode() == kSin || c.unicode() == 0x05C7; }
bool isLetter(QChar c) { return c.unicode() >= 0x05D0 && c.unicode() <= 0x05EA; }

QString bare(const QString& word) {
    QString s = word;
    return s.removeIf([](QChar c) { return isSign(c); });
}

bool same(const QString& a, const QString& b) { return a.normalized(QString::NormalizationForm_D) == b.normalized(QString::NormalizationForm_D); }

QVector<Reading> readings(const QString& wordIn, bool* sure, const QString& before, const QString& after) {
    if (sure) *sure = false;
    const QString word = bare(wordIn);
    if (word.size() < 2 || !std::all_of(word.begin(), word.end(), isLetter)) return {};
    QVector<QPair<QString, int>> found = lookUp(word);
    bool known = !found.isEmpty();
    if (!known) found = withPrefixes(word, 0);
    const int said = known ? byNeighbours(word, before, after) : -1;
    if (said > 0 && said < found.size()) found.move(said, 0);
    QStringList mine;
    {
        QMutexLocker l(&own().lock);
        mine = own().words.value(word);
    }
    double all = 0;
    for (const auto& f : std::as_const(found)) all += f.second;
    QVector<Reading> out;
    // (what the person wrote comes first)
    for (const QString& m : std::as_const(mine)) out << Reading{m, out.isEmpty() ? 1.0 : 0.5};
    if (!known) std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& [w, n] : std::as_const(found))
        if (std::none_of(out.begin(), out.end(), [&w = w](const Reading& r) { return r.word == w; })) out << Reading{w, all > 0 ? n / all * (mine.isEmpty() ? 1.0 : 0.5) : 0};
    if (sure && !out.isEmpty()) *sure = !mine.isEmpty() ? mine.size() == 1 : said >= 0 || (known && out[0].share >= 0.9 && all >= 3);
    if (out.size() > 8) out.resize(8);
    return out;
}

QVector<QPair<int, int>> words(const QString& t) {
    QVector<QPair<int, int>> out;
    for (int i = 0; i < t.size();) {
        if (!isLetter(t[i])) {
            ++i;
            continue;
        }
        int e = i;
        bool initials = false;  // ד"ר, ר', תשפ"ז: no word
        while (e < t.size()) {
            if (isLetter(t[e]) || isSign(t[e])) ++e;
            else if (QStringLiteral("\"'״׳").contains(t[e]) && ((e + 1 < t.size() && isLetter(t[e + 1])) || t[e] == QChar(0x05F3) || t[e] == '\'')) initials = true, ++e;
            else break;
        }
        if (!initials) out << qMakePair(i, e - i);
        i = e;
    }
    return out;
}

QVector<Word> point(const QString& text) {
    QVector<Word> out;
    const auto all = words(text);
    // the word beside, when only a space is between them
    auto beside = [&](int i, int step) {
        const int k = i + step;
        if (k < 0 || k >= all.size()) return QString();
        const auto &l = all[std::min(i, k)], &r = all[std::max(i, k)];
        const QString between = text.mid(l.first + l.second, r.first - l.first - l.second);
        return between == QLatin1String(" ") || between == QStringLiteral("־") ? bare(text.mid(all[k].first, all[k].second)) : QString();
    };
    for (int i = 0; i < all.size(); ++i) {
        const auto [at, n] = all[i];
        const QString w = text.mid(at, n);
        if (n < 2 || std::any_of(w.begin(), w.end(), isSign)) continue;
        Word x;
        x.start = at;
        x.length = n;
        if (const auto r = readings(w, &x.sure, beside(i, -1), beside(i, 1)); !r.isEmpty()) x.pointed = r.first().word;
        out << x;
    }
    return out;
}

void setOwnFile(const QString& path) {
    Own& o = own();
    QMutexLocker l(&o.lock);
    o.file = path;
    o.words.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    for (const QString& w : QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts))
        if (const QString b = bare(w.trimmed()); b.size() > 1) o.words[b] << w.trimmed();
}

void learn(const QString& w) {
    // (all its letters but the last and the silent ones have a sign: it is finished)
    int letters = 0, without = 0;
    for (int i = 0; i < w.size(); ++i) {
        if (!isLetter(w[i])) continue;
        ++letters;
        if (!(i + 1 < w.size() && isSign(w[i + 1])) && !QStringLiteral("אהוי").contains(w[i])) ++without;
    }
    if (letters < 2 || without > 1 || w.size() == letters) return;
    for (const Reading& r : readings(w))
        if (same(r.word, w)) return;
    Own& o = own();
    QMutexLocker l(&o.lock);
    o.words[bare(w)] << w;
    if (o.file.isEmpty()) return;
    QStringList all;
    for (const QStringList& x : std::as_const(o.words)) all += x;
    all.sort();
    QSaveFile f(o.file);
    if (f.open(QIODevice::WriteOnly)) f.write(all.join('\n').toUtf8() + '\n'), f.commit();
}

}  // namespace yeria::niqqud
