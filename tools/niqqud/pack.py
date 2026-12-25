# puts the two lists where Yeria takes them from: pack.py FOLDER
import struct,sys,zlib
for a,b in (('words.txt','niqqud.dat'),('near-2.txt','niqqud-near.dat')):
    raw=open(a,'rb').read(); open(sys.argv[1]+'/'+b,'wb').write(struct.pack('>I',len(raw))+zlib.compress(raw,9))
