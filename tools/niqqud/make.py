import bz2,re,collections,pickle,zlib,sys,itertools,glob,os
from build import *
from build import _u
sys.setrecursionlimit(10000)
BG='בגדכפת'
bare=lambda w:MARK.sub('',w)
CL=re.compile('[א-ת][ְ-ׇ]*')
def canon(w):
    w=w.replace(_u('5c7'),_u('5b8')).replace(_u('5ba'),_u('5b9'))
    # a holam that is kept on the letter before its vav goes to the vav
    w=re.sub('([\u05b0-\u05bc\u05c1\u05c2]*)\u05b9([\u05bc\u05c1\u05c2]*)\u05d5(?![\u05b0-\u05bc])',lambda x:x.group(1)+x.group(2)+'\u05d5\u05b9',w)
    # a shin has its dot; a letter that opens a word has its dagesh
    w=re.sub('ש(?![ׁׂ])','שׁ',w)
    if w[0] in BG and (len(w)<2 or w[1]!='ּ'): w=w[0]+'ּ'+w[1:]
    # kamatz of "kol"
    return order(w)
def wikt():
    c=collections.Counter()
    t=bz2.open('src/hewikt.xml.bz2','rt',encoding='utf-8').read()
    for w in TOK.findall(t):
        w=DROP.sub('',w)
        if '"' in w or "'" in w or '׳' in w or '״' in w or not good(w): continue
        c[order(w)]+=1
    return c
VOW='ְ-ֻ'
def variants(w):
    # the full spellings of a word, with their letters kept
    cl=CL.findall(w); n=len(cl); flags=[False,True]; out={}
    for hi,dbl in itertools.product(flags,flags):
        s=[]
        for i,c in enumerate(cl):
            nxt=cl[i+1] if i+1<n else ''
            L=c[0]
            if L=='י' and i==0 and 'ֵ' in c and dbl: s.append('י'); s.append(c); continue
            if 'ֻ' in c and nxt[:1]!='ו' and i+1<n: s.append(c.replace('ֻ','')); s.append('וּ'); continue
            if 'ֹ' in c and L!='ו' and nxt[:1]!='ו' and i+1<n and L not in 'א' and nxt[:1] not in 'א': s.append(c.replace('ֹ','')); s.append('וֹ'); continue
            if 'ִ' in c and hi and nxt and nxt[:1]!='י' and 'ּ' in nxt and not (i==0 and L in 'מ'): s.append(c); s.append('י'); continue
            if dbl and 0<i<n-1 and L in 'וי' and re.search('['+VOW+']',c) and 'ֹ' not in c and cl[i-1][0] not in 'וי' and nxt[:1] not in 'וי':
                if not (L=='ו' and c=='וּ'): s.append(L); s.append(c); continue
            s.append(c)
        v=''.join(s)
        if bare(v)!=bare(w): out[bare(v)]=v
    return out
if __name__=='__main__':
    total,tn,hold=pickle.load(open('counts.pkl','rb')); wk=wikt(); print('wiktionary',len(wk),'forms')
    D=collections.defaultdict(collections.Counter)
    for c,k in ((total,1),(tn,1),(wk,1)):
        for w,n in c.items(): D[bare(w)][canon(w)]+=n*k
    for w in open('mine.txt',encoding='utf-8').read().split():
        w=order(w); D[bare(w)][canon(w)]+=6
    # a reading that is another one with a sign left out is that one
    def clean(v):
        items=sorted(v.items(),key=lambda x:-x[1]); keep={}
        for w,n in items:
            cl=CL.findall(w); m=None
            for k in keep:
                ck=CL.findall(k)
                if all(set(a)<=set(b) for a,b in zip(cl,ck)): m=k; break
            if m: keep[m]+=n
            else: keep[w]=n
        t=sum(keep.values()); r=[(w,n) for w,n in keep.items() if n>=0.03*t and (n>1 or t<6)]
        return sorted(r,key=lambda x:-x[1])[:7] or [(items[0][0],items[0][1])]
    E={b:clean(v) for b,v in D.items()}
    F=collections.defaultdict(collections.Counter)
    for b,v in E.items():
        for w,n in v:
            for fb,fw in variants(w).items(): F[fb][fw]+=n
    added=0
    for b,v in F.items():
        if b in E:
            have=sum(n for _,n in E[b]); ext=[(w,n) for w,n in v.items() if n>3*have]
            if ext: E[b]=clean(collections.Counter(dict(E[b]))+collections.Counter(dict(ext)))
        elif sum(v.values())>1: E[b]=clean(v); added+=1
    # rare forms seen once are kept only when long enough to be words
    E={b:v for b,v in E.items() if sum(n for _,n in v)>1 or b in tn or len(b)>3}
    print('words',len(E),'full spellings added',added,'one reading',sum(len(v)==1 for v in E.values()))
    pickle.dump(E,open('E.pkl','wb'))
    ORD=''.join(_u(x) for x in '5c1 5c2 5bc 5b0 5b1 5b2 5b3 5b4 5b5 5b6 5b7 5b8 5b9 5bb'.split())
    def signs(w): # only the signs, by letters
        return ','.join(''.join(chr(ord('a')+ORD.index(x)) for x in c[1:] if x in ORD) for c in CL.findall(w)).rstrip(',')
    lines=[]
    import math
    for b in sorted(E): lines.append(b+' '+' '.join(signs(w)+str(min(9999,n)) for w,n in E[b]))
    raw='\n'.join(lines).encode('utf-8'); print('raw %.1f MB, packed %.2f MB'%(len(raw)/1e6,len(zlib.compress(raw,9))/1e6))
    open('words.txt','wb').write(raw)
