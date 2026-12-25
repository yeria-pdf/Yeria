import re,os,sys,glob,collections,pickle,random
from multiprocessing import Pool
def _u(x): return chr(int(x,16))
V='ְ-ׇּׁׂ'
H=_u('5d0')+'-'+_u('5ea')+_u('591')+'-'+_u('5bd')+_u('5bf')+_u('5c1')+_u('5c2')+_u('5c4')+_u('5c5')+_u('5c7')
TOK=re.compile('['+H+']+(?:["'+_u('5f4')+"'"+_u('5f3')+']['+H+']+)*')
DROP=re.compile('[֑-ֽֿ֯׀׃-׆]')
MARK=re.compile('['+V+']')
def order(w):
    out=[];i=0
    while i<len(w):
        j=i+1
        while j<len(w) and 'ְ'<=w[j]<='ׇ': j+=1
        m=w[i+1:j]
        out.append(w[i]+''.join(sorted(set(m),key=lambda c:(0 if c in 'ׁׂ' else 1 if c=='ּ' else 2,c)))); i=j
    return ''.join(out)
def good(w):
    # every letter but the last (and silent ones) has a sign, or its vowel is in the vav after it
    b=MARK.sub('',w)
    if len(b)<2: return False
    cl=re.findall('['+_u('5d0')+'-'+_u('5ea')+']['+V+']*',w); ok=0; signs=0
    vav=_u('5d5'); full=(vav+_u('5b9'),vav+_u('5bc'))
    for i,c in enumerate(cl):
        signs+=len(c)>1
        nxt=cl[i+1] if i+1<len(cl) else ''
        bare1=c[0]+''.join(x for x in c[1:] if x in _u('5bc')+_u('5c1')+_u('5c2'))
        if len(c)>1 and c!=bare1: ok+=1
        elif nxt in full: ok+=1
        elif c in full: ok+=1
        elif c[0] in _u('5d0')+_u('5d4')+vav+_u('5d9') and len(c)==1: ok+=1
        elif i==len(cl)-1: ok+=1
    return signs>0 and ok==len(cl)
def one(f):
    try: t=open(f,encoding='utf-8',errors='ignore').read()
    except OSError: return {}
    L=len(re.findall('[א-ת]',t)); M=len(re.findall('[ְ-ֻ]',t))
    if L<50 or M<0.45*L: return {}
    c=collections.Counter()
    for w in TOK.findall(t):
        w=DROP.sub('',w).replace(_u('5ba'),_u('5b9'))
        if '"' in w or '״' in w or "'" in w or '׳' in w: continue
        if good(w): c[order(w)]+=1
    return c
def tanakh():
    c=collections.Counter()
    for f in glob.glob('src/morphhb/wlc/*.xml'):
        t=open(f,encoding='utf-8').read()
        for w in re.findall('<w [^>]*>(.*?)</w>',t):
            w=DROP.sub('',re.sub('<[^>]*>','',w).replace('/',''))
            for x in TOK.findall(w):
                if good(x): c[order(x)]+=1
    return c
if __name__=='__main__':
    files=sorted(os.path.join(r,f) for r,_,fs in os.walk('src/by/txt') for f in fs if f.endswith('.txt')); random.seed(1); random.shuffle(files)
    print(len(files),'files')
    with Pool(12) as p: res=p.map(one,files,chunksize=50)
    used=[i for i,r in enumerate(res) if r]; print(len(used),'pointed files')
    hold=set(used[::20]); total=collections.Counter()
    for i in used:
        if i not in hold: total.update(res[i])
    tn=tanakh(); print('tanakh words',sum(tn.values()),'forms',len(tn)); 
    print('books words',sum(total.values()),'forms',len(total))
    pickle.dump((total,tn,[files[i] for i in hold]),open('counts.pkl','wb'))
    bare=lambda w:MARK.sub('',w)
    d=collections.defaultdict(collections.Counter)
    for c in (total,tn):
        for w,n in c.items(): d[bare(w)][w]+=n
    print('bare forms',len(d),'more than one:',sum(len(v)>1 for v in d.values()))
