# Words beside a word that say which of its readings is meant ("לחדר המדרגות"): only where they change the usual choice
import collections, pickle, os, sys, zlib, struct
from multiprocessing import Pool
from build import *
from make import canon, bare


def seqs(f):
    out = []
    for line in open(f, encoding='utf-8', errors='ignore').read().split('\n'):
        s = []
        for w in TOK.findall(line):
            w = DROP.sub('', w)
            if '"' in w or "'" in w or not good(w):
                s.append(None)
                continue
            s.append(canon(order(w)))
        if s: out.append(s)
    return out


def big(fs):
    P, N = collections.Counter(), collections.Counter()
    for f in fs:
        for s in seqs(f):
            for a, b in zip(s, s[1:]):
                if a and b: P[(bare(a), b)] += 1; N[(bare(b), a)] += 1
    return P, N


def table(E, pairs, least, part):
    by = collections.defaultdict(dict)
    for (o, w), n in pairs.items():
        b = bare(w)
        if b in E and len(E[b]) > 1: by[(b, o)][w] = by[(b, o)].get(w, 0) + n
    out = {}
    for (b, o), c in by.items():
        words = [w for w, _ in E[b]]; t = sum(n for w, n in c.items() if w in words)
        if t < least: continue
        w, n = max(((w, n) for w, n in c.items() if w in words), key=lambda x: x[1])
        if n >= part * t:
            i = words.index(w)
            # (also when it is the usual one: then it is sure)
            share = E[b][0][1] / sum(k for _, k in E[b])
            if i > 0 or (share < 0.9 and n >= 0.9 * t and t >= 5): out[(b, o)] = i
    return out


if __name__ == '__main__':
    E = pickle.load(open('E.pkl', 'rb')); hold = pickle.load(open('counts.pkl', 'rb'))[2]
    hs = set(hold)
    files = [os.path.join(r, f) for r, _, fs in os.walk('src/by/txt') for f in fs if f.endswith('.txt')]
    files = [f for f in files if f not in hs]
    P, N = collections.Counter(), collections.Counter()
    with Pool(12) as p:
        for a, b in p.imap_unordered(big, [files[i::48] for i in range(48)]): P.update(a); N.update(b)
    test = [s for f in hold for s in seqs(f)]
    for least, part in ((2, 0.7), (3, 0.6), (4, 0.65)):
        A, B = table(E, P, least, part), table(E, N, least, part)
        n = ok0 = ok = 0
        for s in test:
            for i, w in enumerate(s):
                if not w or bare(w) not in E: continue
                b = bare(w); v = E[b]; n += 1; ok0 += v[0][0] == w
                pv = A.get((b, bare(s[i - 1]))) if i and s[i - 1] else None
                nx = B.get((b, bare(s[i + 1]))) if i + 1 < len(s) and s[i + 1] else None
                k = pv if pv is not None else nx if nx is not None else 0
                ok += v[k][0] == w
        lines = collections.defaultdict(lambda: collections.defaultdict(list))
        for t, m in ((A, '<'), (B, '>')):
            for (b, o), i in t.items(): lines[b][m + str(i)].append(o)
        raw = '\n'.join(b + ' ' + ' '.join(k + ','.join(sorted(v)) for k, v in sorted(lines[b].items())) for b in sorted(lines)).encode()
        print(least, part, 'alone %.1f%% with neighbours %.1f%%' % (100 * ok0 / n, 100 * ok / n), len(A), len(B), 'packed %.2f MB' % (len(zlib.compress(raw, 9)) / 1e6))
        open('near-%d.txt' % least, 'wb').write(raw)
