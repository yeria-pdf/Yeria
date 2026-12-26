#include "core/PageTexts.h"

#include <QHash>
#include <QMap>
#include <QSet>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numeric>

namespace yeria::layout {

QVector<SideText> sideTexts(QVector<LetterBox> letters, bool rtl, bool rough, double* gutter) {
    struct Box {
        int glyph;
        double l, r, y, size;  // y: the baseline
    };
    QVector<Box> bs;
    QMap<int, int> sizes;
    double x0 = 1e9, x1 = -1e9, y1 = 0;
    for (int i = 0; i < letters.size(); ++i) {
        const LetterBox& g = letters[i];
        bs.push_back({i, g.left, g.right, g.y, g.size});
        x0 = std::min(x0, g.left), x1 = std::max(x1, g.right), y1 = std::max(y1, g.y);
        ++sizes[qRound(g.size * 2)];
    }
    // (in a picture nothing is exact: the edges of the lines are a little here and there, and the paper is not quite straight)
    const double edge = rough ? 5.0 : 2.0, sameSize = rough ? 0.16 : 0.09, sameEdge = rough ? 6.0 : 3.0;
    if (bs.size() < 400 || x1 - x0 < 150 || x1 - x0 > 3000 || y1 > 4000) return {};
    int count = 0, half = 0;
    for (auto it = sizes.begin(); it != sizes.end() && half == 0; ++it)
        if ((count += it.value()) * 2 >= bs.size()) half = it.key();
    const double usual = std::clamp(half / 2.0, 4.0, 40.0);

    // ---- empty strips, from the top down: columns of points where no letter is
    const int w = int(x1 - x0) + 2, h = int(y1 + usual) + 2;
    QVector<QVector<bool>> ink(w, QVector<bool>(h, false));
    for (const Box& b : std::as_const(bs))
        for (int x = std::max(0, int(b.l - x0 + 0.3)); x <= std::min(w - 1, int(b.r - x0 - 0.3)); ++x)
            for (int y = std::max(0, int(b.y - b.size * 1.05)); y <= std::min(h - 1, int(b.y + b.size * 0.25)); ++y) ink[x][y] = true;
    struct Strip {
        double l, r;
        int top, bottom;
        bool open = true;
    };
    QVector<Strip> good;
    // (the second time short ones too: when it is clear that there are several texts, three lines side by side are enough)
    for (const bool sure : {true, false}) {
    if (!sure && good.size() < 2) break;
    const int least = int(usual * (sure ? 4.2 : rough ? 2.3 : 2.7));
    const int rowsLeast = sure ? 4 : 3;
    QVector<Strip> strips;
    for (int x = 0; x < w; ++x) {
        QVector<QPair<int, int>> runs;
        for (int y = 0; y < h;) {
            if (ink[x][y]) {
                ++y;
                continue;
            }
            int e = y;
            while (e < h && !ink[x][e]) ++e;
            if (e - y >= least) runs.push_back({y, e});
            y = e;
        }
        QVector<bool> taken(runs.size(), false);
        for (Strip& s : strips) {
            if (!s.open) continue;
            s.open = false;
            for (int k = 0; k < runs.size(); ++k) {
                const int t = std::max(s.top, runs[k].first), b = std::min(s.bottom, runs[k].second);
                if (b - t < least) continue;
                if (b - t < (s.bottom - s.top) * 0.95 && s.r - s.l >= usual * 0.45) continue;  // wide enough as it is: not made shorter
                s.top = t, s.bottom = b, s.r = x + 1, s.open = true;
                if (b - t > (runs[k].second - runs[k].first) * 0.8) taken[k] = true;
                break;
            }
        }
        for (int k = 0; k < runs.size(); ++k)
            if (!taken[k]) strips.push_back({double(x), double(x + 1), runs[k].first, runs[k].second, true});
    }
    // with lines on both sides, and an edge that they share: not a chance row of spaces
    std::sort(strips.begin(), strips.end(), [](const Strip& a, const Strip& b) { return (a.bottom - a.top) * std::min(a.r - a.l, 12.0) > (b.bottom - b.top) * std::min(b.r - b.l, 12.0); });
    for (Strip s : std::as_const(strips)) {
        if (s.r - s.l < usual * (sure ? 0.45 : rough ? 0.65 : 0.9) || good.size() > 40) continue;
        s.l += x0, s.r += x0;
        QMap<int, double> left, right;  // of each line: how far it goes to the strip
        for (const Box& b : std::as_const(bs)) {
            const double at = b.y - b.size * 0.4;
            if (at < s.top || at > s.bottom) continue;
            const int row = qRound(b.y / 2);
            if (b.r <= s.l + 1 && b.r > s.l - usual * 6) left[row] = std::max(left.value(row, -1e9), b.r);
            if (b.l >= s.r - 1 && b.l < s.r + usual * 6) right[row] = std::min(right.value(row, 1e9), b.l);
        }
        if (std::max(left.size(), right.size()) < rowsLeast || std::min(left.size(), right.size()) < (sure ? 4 : 2)) continue;
        const int top = std::max(left.firstKey(), right.firstKey()) * 2, bottom = std::min(left.lastKey(), right.lastKey()) * 2;
        // (one that goes down most of the page is sure also beside a few small lines: notes in a margin)
        const bool tall = s.bottom - s.top > h * 0.45;
        if (bottom - top < usual * (sure && !tall ? 3.2 : 1.8)) continue;
        auto share = [&](const QMap<int, double>& m) {
            QVector<double> v;
            for (auto it = m.begin(); it != m.end(); ++it)
                if (it.key() * 2 >= top - 2 && it.key() * 2 <= bottom + 2) v << it.value();
            if (v.size() < (sure && !tall ? 4 : 2)) return 0.0;
            int best = 0;
            for (double a : v) best = std::max(best, int(std::count_if(v.begin(), v.end(), [a, edge](double b) { return std::abs(a - b) < edge; })));
            return double(best) / v.size();
        };
        if (std::max(share(left), share(right)) < 0.65 || std::min(share(left), share(right)) < (sure ? 0.25 : 0.5)) continue;
        s.top = std::max(s.top, int(top - usual * 1.5));
        s.bottom = std::min(s.bottom, int(bottom + usual * 1.5));
        // (a short one parts only what is wide: in the middle of a column it is a row of spaces)
        if (!sure) {
            double l = x0, r = x1;
            for (const Strip& o : std::as_const(good)) {
                if (o.top > (top + bottom) / 2 || o.bottom < (top + bottom) / 2) continue;
                if (o.r <= s.l + 1) l = std::max(l, o.r);
                if (o.l >= s.r - 1) r = std::min(r, o.l);
            }
            if (r - l < (x1 - x0) * 0.5) continue;
        }
        // (a strip inside one that is there already)
        if (std::any_of(good.begin(), good.end(), [&](const Strip& o) { return std::min(o.bottom, s.bottom) - std::max(o.top, s.top) > 0.5 * (s.bottom - s.top) && s.l < o.r + usual * 2.5 && s.r > o.l - usual * 2.5; })) continue;
        {  // (what stands on one side of it has ended, or, in a picture, a spot of dust cuts it: it goes on as far as nothing stands in its middle)
            const int m = std::clamp(int((s.l + s.r) / 2 - x0), 0, w - 1);
            // (in a picture: in its middle. Of letters whose places are known: in all of it, or a space between two words would be a strip)
            const int from = rough ? m : std::clamp(int(std::ceil(s.l - x0)) + 1, 0, m), to = rough ? m : std::clamp(int(std::floor(s.r - x0)) - 1, m, w - 1);
            auto empty = [&](int y) {
                for (int x = from; x <= to; ++x)
                    if (ink[x][y]) return false;
                return true;
            };
            while (s.top > 0 && empty(s.top - 1)) --s.top;
            while (s.bottom < h - 1 && empty(s.bottom + 1)) ++s.bottom;
        }
        good << s;
    }
    for (int a = 0; a < good.size() && rough; ++a)
        for (int b = 0; b < good.size(); ++b) {
            if (a == b) continue;
            const double l = std::max(good[a].l, good[b].l), r = std::min(good[a].r, good[b].r);
            const int apart = good[b].top - good[a].bottom;
            if (r - l < 0.4 * std::min(good[a].r - good[a].l, good[b].r - good[b].l) || apart > usual * 2.6 || good[b].bottom <= good[a].bottom) continue;
            good[a].l = l, good[a].r = r, good[a].bottom = good[b].bottom, good[a].top = std::min(good[a].top, good[b].top);
            good.remove(b);
            a = -1;
            break;
        }
    }
    if (qEnvironmentVariableIsSet("YERIA_DEBUG_LAYOUT")) {
        fprintf(stderr, "letters %d, usual %.1f, %.0f-%.0f, strips %d\n", int(bs.size()), usual, x0, x1, int(good.size()));
        for (const Strip& t : std::as_const(good)) fprintf(stderr, "found %.0f-%.0f from %d to %d\n", t.l, t.r, t.top, t.bottom);
    }
    if (good.isEmpty()) return {};

    // ---- the pieces of lines between the strips
    struct Seg {
        double l = 1e9, r = -1e9, y = 0, size = 0, colL = 0, colR = 0;
        QVector<int> boxes;
        int words = 0, stream = -1;
        bool whole = false;  // no wide space inside, as between the cells of a table
    };
    QHash<int, QVector<int>> cells;  // which of the strips are to its left, at this height
    std::sort(bs.begin(), bs.end(), [](const Box& a, const Box& b) { return a.y < b.y; });
    QVector<Seg> segs;
    struct Open {
        QVector<int> key;
        int seg;
    };
    QVector<Open> rows;
    for (int i = 0; i < bs.size(); ++i) {
        const Box& b = bs[i];
        const double at = b.y - b.size * 0.4, x = (b.l + b.r) / 2;
        QVector<int> key;
        double colL = x0, colR = x1;
        for (int k = 0; k < good.size(); ++k) {
            if (at < good[k].top || at > good[k].bottom) continue;
            if ((good[k].l + good[k].r) / 2 < x) key << k + 1, colL = std::max(colL, good[k].r);
            else key << -k - 1, colR = std::min(colR, good[k].l);
        }
        int to = -1;
        for (int k = int(rows.size()) - 1; k >= 0 && k > int(rows.size()) - 14; --k) {
            const Seg& s = segs[rows[k].seg];
            if (std::abs(s.y - b.y) > 0.3 * std::max(s.size, b.size)) continue;
            // the same column: the same strips beside it (at the end of a strip a letter may be out of it)
            if (rows[k].key == key || (std::abs(s.colL - colL) < 1 && std::abs(s.colR - colR) < 1)) {
                to = rows[k].seg;
                break;
            }
        }
        if (to < 0) {
            Seg s;
            s.y = b.y, s.size = b.size, s.colL = colL, s.colR = colR;
            segs << s;
            to = int(segs.size()) - 1;
            rows.push_back({key, to});
        }
        Seg& s = segs[to];
        s.l = std::min(s.l, b.l), s.r = std::max(s.r, b.r);
        s.boxes << i;
    }
    // two texts that touch where there was no strip between them (a few lines): a space, and letters of another size after it
    if (!rough)
        for (int k = 0; k < segs.size(); ++k) {
            QVector<int> v = segs[k].boxes;
            if (v.size() < 8) continue;
            std::sort(v.begin(), v.end(), [&](int a, int b) { return bs[a].l < bs[b].l; });
            auto usualOf = [&](int from, int to) {
                QVector<double> z;
                for (int i = from; i < to; ++i) z << bs[v[i]].size;
                std::sort(z.begin(), z.end());
                return z[z.size() / 2];
            };
            double reach = bs[v[0]].r;
            for (int i = 1; i < v.size(); ++i) {
                const double gap = bs[v[i]].l - reach;
                if (i >= 4 && v.size() - i >= 4 && gap > 0.6 * std::max(bs[v[i]].size, bs[v[i - 1]].size)) {
                    const double a = usualOf(0, i), b = usualOf(i, int(v.size()));
                    if (std::max(a, b) > 1.2 * std::min(a, b)) {
                        Seg right = segs[k];
                        right.boxes = v.mid(i);
                        right.colL = right.l = bs[v[i]].l, right.size = b;
                        Seg& left = segs[k];
                        left.boxes = v.mid(0, i);
                        left.colR = left.r = reach, left.size = a;
                        segs << right;
                        break;
                    }
                }
                reach = std::max(reach, bs[v[i]].r);
            }
        }
    for (Seg& s : segs) {
        QMap<int, int> n;
        QSet<int> words;
        for (int i : std::as_const(s.boxes)) ++n[qRound(bs[i].size * 4)], words.insert(letters[bs[i].glyph].word);
        int most = 0;
        for (auto it = n.begin(); it != n.end(); ++it)
            if (it.value() > most) most = it.value(), s.size = it.key() / 4.0;
        s.words = int(words.size());
        std::sort(s.boxes.begin(), s.boxes.end(), [&](int a, int b) { return bs[a].l < bs[b].l; });
        double reach = s.l, gap = 0;
        for (int i : std::as_const(s.boxes)) gap = std::max(gap, bs[i].l - reach), reach = std::max(reach, bs[i].r);
        s.whole = gap < 2.2 * s.size;
    }
    std::sort(segs.begin(), segs.end(), [](const Seg& a, const Seg& b) { return a.y < b.y; });

    // ---- each text, down the page
    struct Text {
        QVector<int> segs;
        double l = 1e9, r = -1e9, top = 0, bottom = 0, size = 0;
        int letters = 0;
    };
    QVector<Text> texts;
    auto sizeAt = [&](const Text& t, bool end) {  // near its end, or its beginning
        QVector<double> v;
        for (int k = 0; k < std::min(7, int(t.segs.size())); ++k) v << segs[t.segs[end ? t.segs.size() - 1 - k : k]].size;
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    auto follow = [&](double most) {
        // pairs (a text that ends, one that begins under it) are joined, the nearest first
        for (int i = 0; i < segs.size(); ++i) {
            if (segs[i].stream >= 0) continue;
            Seg& b = segs[i];
            int best = -1;
            double score = 0;
            for (int t = 0; t < texts.size(); ++t) {
                const Seg& a = segs[texts[t].segs.last()];
                const double gap = b.y - a.y;
                if (gap < 0.6 * b.size || gap > most * b.size || std::min(std::abs(a.size - b.size), std::abs(sizeAt(texts[t], true) - b.size)) > sameSize * b.size) continue;
                const double shared = std::min(a.r, b.r) - std::max(a.l, b.l);
                if (shared < 0.3 * std::min(a.r - a.l, b.r - b.l)) continue;
                double v = shared / std::max(a.r - a.l, b.r - b.l);
                if (std::abs(a.r - b.r) < sameEdge) v += 2;
                if (std::abs(a.l - b.l) < sameEdge) v += 2;
                if (std::abs(a.colL - b.colL) < 3 && std::abs(a.colR - b.colR) < 3) v += 2;
                v -= gap / b.size * 0.3;
                // (a text whose last line is short has ended: the lines under it are of the other one)
                const double shortOf = rtl ? a.l - std::max(a.colL, texts[t].segs.size() > 1 ? segs[texts[t].segs[texts[t].segs.size() - 2]].l : a.colL) : std::min(a.colR, texts[t].segs.size() > 1 ? segs[texts[t].segs[texts[t].segs.size() - 2]].r : a.colR) - a.r;
                if (shortOf > 3 * b.size && (b.r - b.l) > (a.colR - a.colL) * 1.15) v -= 2.5;
                if (v < 1) continue;
                if (best < 0 || v > score) best = t, score = v;
            }
            if (best < 0) {
                texts << Text();
                best = int(texts.size()) - 1;
            }
            b.stream = best;
            texts[best].segs << i;
        }
    };
    follow(2.2);
    // the same text after an empty space
    for (bool again = true; again;) {
        again = false;
        for (int a = 0; a < texts.size() && !again; ++a)
            for (int b = 0; b < texts.size() && !again; ++b) {
                if (a == b || texts[a].segs.isEmpty() || texts[b].segs.isEmpty()) continue;
                const Seg &u = segs[texts[a].segs.last()], &v = segs[texts[b].segs.first()];
                const double gap = v.y - u.y;
                if (gap < 0.5 * v.size || gap > 6 * v.size || std::abs(sizeAt(texts[a], true) - sizeAt(texts[b], false)) > sameSize * v.size) continue;
                if (std::abs(u.colL - v.colL) > 4 && std::abs(u.colR - v.colR) > 4) continue;
                if (texts[a].segs.size() < 3 || texts[b].segs.size() < 3) continue;
                texts[a].segs += texts[b].segs;
                texts[b].segs.clear();
                again = true;
            }
    }
    QVector<Text> real;
    int inReal = 0;
    for (Text& t : texts) {
        if (t.segs.size() < 4) continue;
        QVector<double> steps;
        int words = 0, full = 0;
        for (int k = 0; k < t.segs.size(); ++k) {
            const Seg& s = segs[t.segs[k]];
            t.l = std::min(t.l, s.l), t.r = std::max(t.r, s.r);
            t.letters += int(s.boxes.size());
            t.size += s.size / t.segs.size();
            words += s.words;
            // (as wide as the lines beside it: where a column ends is not always known)
            QVector<double> beside7;
            for (int n = std::max(0, k - 3); n <= std::min(int(t.segs.size()) - 1, k + 3); ++n) beside7 << segs[t.segs[n]].r - segs[t.segs[n]].l;
            std::sort(beside7.begin(), beside7.end());
            full += s.whole && (s.r - s.l) > 0.8 * std::min(s.colR - s.colL, rough ? beside7[beside7.size() / 2] : 1e9);
            if (k > 0) steps << s.y - segs[t.segs[k - 1]].y;
        }
        t.top = segs[t.segs.first()].y, t.bottom = segs[t.segs.last()].y;
        std::sort(steps.begin(), steps.end());
        const double step = steps[steps.size() / 2];
        const auto even = std::count_if(steps.begin(), steps.end(), [step](double v) { return std::abs(v - step) < step * 0.25; });
        if (qEnvironmentVariableIsSet("YERIA_DEBUG_LAYOUT"))
            fprintf(stderr, "maybe %d lines size %.1f %.0f-%.0f at %.0f-%.0f: %d words, %d full, %d of %d even (%.1f)\n", int(t.segs.size()), t.size, t.l, t.r, t.top, t.bottom, words, full, int(even), int(steps.size()), step);
        // running text: words that fill the lines, one line under the other
        if (words < t.segs.size() * 3 || full < t.segs.size() * 0.5 || even < steps.size() * 0.6) continue;
        real << t;
        inReal += t.letters;
    }
    if (real.size() < 2 || inReal < bs.size() * 0.6) return {};
    auto beside = [](const Text& a, const Text& b) { return std::min(a.bottom, b.bottom) - std::max(a.top, b.top) > 3 * std::min(a.size, b.size) && (a.r < b.l + 60 || b.r < a.l + 60 || true); };
    int pairs = 0;
    for (int a = 0; a < real.size(); ++a)
        for (int b = a + 1; b < real.size(); ++b) pairs += beside(real[a], real[b]);
    if (pairs == 0) return {};
    // a table is not several texts: its rows go across all of its columns, and few of them fill their column
    {
        int rowsAcross = 0, all = 0, filled = 0;
        for (const Text& t : std::as_const(real))
            for (int i : t.segs) {
                ++all;
                filled += segs[i].r - segs[i].l > 0.9 * (segs[i].colR - segs[i].colL);
                rowsAcross += std::any_of(real.begin(), real.end(), [&](const Text& o) { return &o != &t && std::any_of(o.segs.begin(), o.segs.end(), [&](int k) { return std::abs(segs[k].y - segs[i].y) < 1.2; }); });
            }
        if (rowsAcross > all * 0.8 && filled < all * 0.7) return {};
    }
    if (qEnvironmentVariableIsSet("YERIA_DEBUG_LAYOUT")) {
        for (const Strip& s : std::as_const(good)) fprintf(stderr, "strip %.0f-%.0f from %d to %d\n", s.l, s.r, s.top, s.bottom);
        for (const Text& t : std::as_const(real)) fprintf(stderr, "text %d lines, size %.1f, %.0f-%.0f, %.0f to %.0f, %d letters\n", int(t.segs.size()), t.size, t.l, t.r, t.top, t.bottom, t.letters);
    }
    if (real.size() == 2) {
        // two columns far enough apart, each as wide all the way down, are read well without this
        const bool shaped = std::abs(real[0].size - real[1].size) > 0.1 * real[0].size || std::min(real[0].r, real[1].r) > std::max(real[0].l, real[1].l) + 10;
        double widest = 0;
        for (const Strip& s : std::as_const(good)) widest = std::max(widest, s.r - s.l);
        if (!shaped && widest > 2.4 * std::max(real[0].size, real[1].size)) return {};
        if (!shaped && std::min(real[0].segs.size(), real[1].segs.size()) < 8) return {};
        if (!shaped && gutter) *gutter = (good.first().l + good.first().r) / 2;
    }

    // ---- pieces that were left out: a few words cut off from their line, a last line of one word
    {
        QVector<bool> taken(segs.size(), false);
        for (const Text& t : std::as_const(real))
            for (int i : t.segs) taken[i] = true;
        for (int round = 0; round < 3; ++round)
            for (int i = 0; i < segs.size(); ++i) {
                if (taken[i]) continue;
                const Seg& q = segs[i];
                for (Text& t : real) {
                    int at = -1;
                    bool same = false;
                    const double z = t.size;
                    if (q.size > z * (rough ? 1.5 : 1.3) || q.size < z * (rough ? 0.6 : 0.7)) continue;
                    for (int n = 0; n < t.segs.size() && at < 0; ++n) {
                        const Seg& g = segs[t.segs[n]];
                        const double dy = q.y - g.y;
                        // the edges of the lines around it
                        double l = g.l, r = g.r;
                        for (int m = std::max(0, n - 2); m <= std::min(int(t.segs.size()) - 1, n + 2); ++m) l = std::min(l, segs[t.segs[m]].l), r = std::max(r, segs[t.segs[m]].r);
                        const bool inside = (q.l > g.colL - z && q.r < g.colR + z) || (q.l > l - z && q.r < r + z);
                        if (std::abs(dy) < 0.4 * z && std::max(q.l - g.r, g.l - q.r) < 2.2 * z && inside) at = n, same = true;
                        else if (dy > 0.6 * z && dy < 1.7 * z && q.l > l - z && q.r < r + z && (n + 1 == t.segs.size() ? q.l > g.l - z && q.r < g.r + z : segs[t.segs[n + 1]].y > q.y + 0.6 * z)) at = n;
                    }
                    if (at < 0) {
                        // a full line right over the first one
                        const Seg& g = segs[t.segs.first()];
                        const double dy = g.y - q.y;
                        if (dy < 0.6 * z || dy > 1.7 * z || q.l < g.l - z || q.r > g.r + z || q.r - q.l < 0.85 * (g.r - g.l)) continue;
                        t.segs.prepend(i);
                        t.top = q.y;
                        taken[i] = true;
                        break;
                    }
                    if (same) {
                        Seg& g = segs[t.segs[at]];
                        g.boxes += q.boxes;
                        g.l = std::min(g.l, q.l), g.r = std::max(g.r, q.r);
                    } else t.segs.insert(at + 1, i);
                    taken[i] = true;
                    break;
                }
            }
    }

    if (qEnvironmentVariableIsSet("YERIA_DEBUG_LAYOUT"))
        for (int i = 0; i < segs.size(); ++i)
            if (std::none_of(real.begin(), real.end(), [&](const Text& t) { return t.segs.contains(i); }))
                fprintf(stderr, "left out: %.0f-%.0f at %.1f, size %.1f, column %.0f-%.0f, %d letters\n", segs[i].l, segs[i].r, segs[i].y, segs[i].size, segs[i].colL, segs[i].colR, int(segs[i].boxes.size()));

    // ---- in the order they are read: the text that the others stand around, then from the right (on a Hebrew page)
    int main = -1;
    for (int k = 0; k < real.size(); ++k) {
        bool larger = true, amid = false, l = false, r = false;
        for (int o = 0; o < real.size(); ++o) {
            if (o == k) continue;
            larger = larger && real[k].size > real[o].size * 1.1;
            if (real[o].l < real[k].l - 10) l = true;
            if (real[o].r > real[k].r + 10) r = true;
        }
        amid = l || r;
        if (larger && amid && real[k].letters > bs.size() * (l && r ? 0.02 : 0.08)) main = k;
    }
    QVector<int> order;
    for (int k = 0; k < real.size(); ++k)
        if (k != main) order << k;
    // (around a text in the middle: the larger letters before the smaller ones, the commentaries before the notes in the margins)
    QVector<int> rank(real.size(), 0);
    if (main >= 0) {
        QVector<double> by;
        for (int k : std::as_const(order)) by << real[k].size;
        std::sort(by.begin(), by.end(), std::greater<double>());
        for (int k : std::as_const(order))
            for (int i = 1; i < by.size() && by[i] > real[k].size - 0.01; ++i) rank[k] += by[i - 1] > by[i] * 1.2;
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const Text &u = real[a], &v = real[b];
        if (rank[a] != rank[b]) return rank[a] < rank[b];
        const double at = rtl ? v.r - u.r : u.l - v.l;
        if (std::abs(at) > 12) return at < 0;
        const double other = rtl ? v.l - u.l : u.r - v.r;
        if (std::abs(other) > 60 && std::min(u.bottom, v.bottom) > std::max(u.top, v.top)) return other < 0;
        return u.top < v.top;
    });
    if (main >= 0) order.prepend(main);
    QVector<SideText> out;
    for (int k : std::as_const(order)) {
        SideText s;
        for (int i : std::as_const(real[k].segs)) {
            const Seg& g = segs[i];
            QVector<int> mine;
            for (int n : g.boxes) mine << bs[n].glyph;
            s.lines << mine;
            s.boxes << QRectF(QPointF(g.l, g.y - g.size * 0.85), QPointF(g.r, g.y + g.size * 0.25));
            // (its column ends where a line of another text stands beside it)
            double stopL = -1e9, stopR = 1e9;
            for (int o = 0; o < real.size(); ++o) {
                if (o == k) continue;
                for (int i2 : std::as_const(real[o].segs)) {
                    const Seg& q = segs[i2];
                    if (std::abs((q.y - q.size * 0.3) - (g.y - g.size * 0.3)) > 1.1 * std::max(q.size, g.size)) continue;
                    if (q.l > g.r) stopR = std::min(stopR, q.l - 0.4 * g.size);
                    if (q.r < g.l) stopL = std::max(stopL, q.r + 0.4 * g.size);
                }
            }
            if (rough) {
                // (no further than the lines beside it: a frame, or a stain, beside a text is not its place)
                const int n = int(s.columns.size());
                double l = g.l, r = g.r;
                for (int m = std::max(0, n - 3); m <= std::min(int(real[k].segs.size()) - 1, n + 3); ++m) l = std::min(l, segs[real[k].segs[m]].l), r = std::max(r, segs[real[k].segs[m]].r);
                s.columns << qMakePair(std::min(g.l, std::max({l, g.colL, stopL})), std::max(g.r, std::min({r, g.colR, stopR})));
                continue;
            }
            const double colL = g.colL <= x0 + 0.5 ? std::max(x0, real[k].l) : g.colL, colR = g.colR >= x1 - 0.5 ? std::min(x1, real[k].r) : g.colR;
            s.columns << qMakePair(std::min(g.l, std::max(colL, stopL)), std::max(g.r, std::min(colR, stopR)));
        }
        out << s;
    }
    return out;
}

// ===================================================================== the same, of a picture
namespace {

struct Spot {  // a letter, or a piece of one
    int l, t, r, b;  // (the last points belong to it)
    int points = 0;
    int w() const { return r - l + 1; }
    int h() const { return b - t + 1; }
};

// The dark pieces of the page. The paper may be grey, and darker at one side: a point is ink when it is darker than what is around it
QVector<Spot> spotsOf(const QImage& page) {
    const QImage g = page.convertToFormat(QImage::Format_Grayscale8);
    const int w = g.width(), h = g.height(), around = std::max(12, w / 45);
    QVector<qint64> sum((w + 1) * (h + 1), 0);
    for (int y = 0; y < h; ++y) {
        const uchar* p = g.constScanLine(y);
        qint64 row = 0;
        for (int x = 0; x < w; ++x) {
            row += p[x];
            sum[(y + 1) * (w + 1) + x + 1] = sum[y * (w + 1) + x + 1] + row;
        }
    }
    struct Run {
        int x0, x1, id;
    };
    QVector<int> parent;
    std::function<int(int)> root = [&](int i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    QVector<Spot> spots;
    QVector<Run> above, here;
    for (int y = 0; y < h; ++y) {
        const uchar* p = g.constScanLine(y);
        const int t = std::max(0, y - around), b = std::min(h, y + around + 1);
        here.clear();
        int from = -1;
        for (int x = 0; x <= w; ++x) {
            bool ink = false;
            if (x < w) {
                const int l = std::max(0, x - around), r = std::min(w, x + around + 1);
                const qint64 s = sum[b * (w + 1) + r] - sum[t * (w + 1) + r] - sum[b * (w + 1) + l] + sum[t * (w + 1) + l];
                ink = double(p[x]) * (b - t) * (r - l) < s * 0.80;
            }
            if (ink && from < 0) from = x;
            if (!ink && from >= 0) here << Run{from, x - 1, -1}, from = -1;
        }
        int k = 0;
        for (Run& r : here) {
            while (k < above.size() && above[k].x1 < r.x0 - 1) ++k;
            for (int q = k; q < above.size() && above[q].x0 <= r.x1 + 1; ++q) {
                const int a = root(above[q].id);
                if (r.id < 0) r.id = a;
                else if (root(r.id) != a) parent[a] = root(r.id);
            }
            if (r.id < 0) r.id = int(parent.size()), parent << r.id, spots << Spot{r.x0, y, r.x1, y, 0};
            Spot& s = spots[r.id];
            s.l = std::min(s.l, r.x0), s.r = std::max(s.r, r.x1), s.t = std::min(s.t, y), s.b = std::max(s.b, y), s.points += r.x1 - r.x0 + 1;
        }
        above = here;
    }
    for (int i = 0; i < spots.size(); ++i)
        if (const int a = root(i); a != i) {
            Spot &s = spots[a], &o = spots[i];
            s.l = std::min(s.l, o.l), s.r = std::max(s.r, o.r), s.t = std::min(s.t, o.t), s.b = std::max(s.b, o.b), s.points += o.points;
            o.points = 0;
        }
    spots.erase(std::remove_if(spots.begin(), spots.end(), [](const Spot& s) { return s.points == 0; }), spots.end());
    return spots;
}

}  // namespace

QVector<SideText> sideTexts(const QImage& page, bool rtl, double* gutter) {
    if (page.width() < 300 || page.height() < 300) return {};
    // small enough to be quick, large enough for the small letters of the margins
    const double k = std::min(1.0, 2600.0 / std::max(page.width(), page.height()));
    const QImage img = k < 1 ? page.scaled(qRound(page.width() * k), qRound(page.height() * k), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : page;
    QVector<Spot> spots = spotsOf(img);
    QMap<int, int> heights;
    for (const Spot& s : std::as_const(spots))
        if (s.h() >= 5 && s.h() < img.height() / 25 && s.w() < img.width() / 12) heights[s.h()] += 1;
    int all = 0, half = 0, usual = 0;
    for (int n : std::as_const(heights)) all += n;
    for (auto it = heights.begin(); it != heights.end() && !usual; ++it)
        if ((half += it.value()) * 2 >= all) usual = it.key();
    if (all < 400 || usual < 5) return {};
    // pictures, frames and dust are not letters
    spots.erase(std::remove_if(spots.begin(), spots.end(), [&](const Spot& s) { return s.h() < usual * 0.35 || s.h() > usual * 3.2 || s.w() > usual * 9 || s.points < 5; }), spots.end());
    // the line that a letter stands on, and its size, from the letters beside it
    const int cell = std::max(8, usual * 4);
    QHash<QPair<int, int>, QVector<int>> grid;
    auto middleY = [&](const Spot& s) { return (s.t + s.b) / 2; };
    for (int i = 0; i < spots.size(); ++i) grid[{spots[i].l / cell, middleY(spots[i]) / cell}] << i;
    const double unit = 600.0 / img.width();
    QVector<LetterBox> letters;
    for (int i = 0; i < spots.size(); ++i) {
        const Spot& s = spots[i];
        QVector<int> tall, feet;
        for (int gx = -1; gx <= 1; ++gx)
            for (int gy = -1; gy <= 1; ++gy)
                for (int n : grid.value({s.l / cell + gx, middleY(s) / cell + gy}))
                    if (std::abs(middleY(spots[n]) - middleY(s)) < usual * 0.75 && std::abs(spots[n].l - s.l) < cell) tall << spots[n].h();
        std::sort(tall.begin(), tall.end());
        // (letters of one height; a yod and a comma are smaller, a lamed larger)
        const double h = std::max(double(usual) * 0.6, double(tall[std::min(int(tall.size()) - 1, int(tall.size()) * 6 / 10)]));
        for (int gx = -1; gx <= 1; ++gx)
            for (int gy = -1; gy <= 1; ++gy)
                for (int n : grid.value({s.l / cell + gx, middleY(s) / cell + gy}))
                    if (std::abs(middleY(spots[n]) - middleY(s)) < h * 0.8 && std::abs(spots[n].l - s.l) < cell && spots[n].h() > h * 0.75 && spots[n].h() < h * 1.3) feet << spots[n].b;
        std::sort(feet.begin(), feet.end());
        const double y = feet.isEmpty() ? s.b : feet[feet.size() / 2];
        letters << LetterBox{s.l * unit, (s.r + 1) * unit, (y + 1) * unit, h * 1.7 * unit, i / 3};
    }
    QVector<SideText> out = sideTexts(letters, rtl, true, gutter);
    const double back = 1 / unit / k;
    if (gutter && *gutter > 0) *gutter *= back;
    for (SideText& t : out) {
        for (int l = 0; l < t.lines.size(); ++l) {
            QRectF r;
            for (int n : std::as_const(t.lines[l])) r = r.united(QRectF(spots[n].l, spots[n].t, spots[n].w(), spots[n].h()));
            t.boxes[l] = QRectF(r.topLeft() / k, r.size() / k);
            t.columns[l] = {t.columns[l].first * back, t.columns[l].second * back};
        }
        t.lines.clear();
    }
    return out;
}

}  // namespace yeria::layout
