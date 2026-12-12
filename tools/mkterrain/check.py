import zlib,struct,sys,json,random,math
from PIL import Image
import numpy as np
def inf(b):
    assert b[:2]==b'\x11\x73'; o=zlib.decompressobj(-15); r=o.decompress(b[5:]); assert len(r)==int.from_bytes(b[2:5],'big'); return r,len(b)-len(o.unused_data)
def readbg(path):
    d=open(path,'rb').read(); infl,s1c,pc=struct.unpack('>III',d[:12]); prim,used=inf(d[12:12+pc]); assert used<=pc and len(prim)==infl
    base=0x0f000000; P=struct.unpack('>6I',prim[:24]); assert P[0]==0 and P[5]==0
    ro=P[1]-base; ent=[]; i=0
    while True:
        u,x,y,z=struct.unpack('>Ifff',prim[ro+i*0x14:ro+i*0x14+16])
        if i>0 and u==0: break
        ent.append((u,x,y,z)); i+=1
    nr=len(ent)-2
    cmds=P[3]-base; ncmd=prim[cmds]
    po=P[2]-base; ports=[]; j=0
    while True:
        v,r1,r2,f=struct.unpack('>HhhB',prim[po+j*8:po+j*8+7])
        if v==0: break
        ports.append((v,r1,r2,f)); j+=1
    vo=po+(len(ports)+1)*8; vl=[]
    while prim[vo]:
        c=prim[vo]; vl.append([struct.unpack('>3f',prim[vo+4+12*q:vo+16+12*q]) for q in range(c)]); vo+=4+12*c
    var=infl-pc-0xc; blocks={}
    for r in range(1,nr+1):
        off=ent[r][0]-base-var; ln=ent[r+1][0]-ent[r][0]
        b,used=inf(d[off:off+ln]); assert used<=ln,(r,used,ln)
        hv=struct.unpack('>4I4h',b[:24]); blocks[r]=(len(b),hv,b[24:32].hex())
    s2=s1c+0xc; s2i,s2c=struct.unpack('>HH',d[s2:s2+4]); tex,_=inf(d[s2+4:s2+4+s2c]); assert len(tex)==(s2i&0x7fff)
    s3=s2+s2c+4; s3i,s3c=struct.unpack('>HH',d[s3:s3+4]); sec3,_=inf(d[s3+4:s3+4+s3c]); assert len(sec3)==(s3i&0x7fff)==nr*15,(len(sec3),nr)
    box={}
    for r in range(1,nr+1):
        bb=struct.unpack('>6h',sec3[(r-1)*12:r*12]); x,y,z=ent[r][1:]
        box[r]=(bb[0]+x,bb[1]+y,bb[2]+z,bb[3]+x,bb[4]+y,bb[5]+z)
    glen=struct.unpack('>%dH'%nr,sec3[nr*12:nr*14])
    assert s3+4+s3c<=len(d) and len(d)-(s3+4+s3c)<16
    return dict(nr=nr,ports=ports,vl=vl,box=box,blocks=blocks,glen=glen,ntex=len(tex)//2,size=len(d))
def readtiles(path):
    d,_=inf(open(path,'rb').read()); n=struct.unpack('>I',d[:4])[0]; offs=struct.unpack('>%dI'%(n+1),d[4:8+4*n])
    assert offs[0]==8+4*n and list(offs)==sorted(offs) and len(d)-offs[-1]<16
    rooms={}
    for r in range(n):
        p=offs[r]; L=[]
        while p<offs[r+1]:
            t,k,fl,ft,a,b,c,e,f,g,fc=struct.unpack('>BBHH6BH',d[p:p+14]); assert t==0
            v=[struct.unpack('>3h',d[p+14+6*i:p+20+6*i]) for i in range(k)]; L.append((fl,ft,(a,b,c,e,f,g),fc,v)); p+=14+6*k
        assert p==offs[r+1]; rooms[r]=L
    return n,rooms
def readpads(path,strict=True):
    d,_=inf(open(path,'rb').read()); np_,nc,w,g,c=struct.unpack('>iiIII',d[:20]); o=struct.unpack('>H',d[20:22])[0]
    ph=struct.unpack('>I',d[o:o+4])[0]; pos=struct.unpack('>3h',d[o+4:o+10])
    assert c<=len(d) and (not strict or (struct.unpack('>i',d[w:w+4])[0]==-1 and d[g:g+12]==bytes(12)))
    return np_,nc,ph>>14,(ph>>4)&0x3ff,pos
if __name__=='__main__':
    if sys.argv[1]=='real':
        for f in sys.argv[2:]:
            if f.endswith('.seg'): b=readbg(f); print(f.split('/')[-1],'rooms',b['nr'],'portals',len(b['ports']),'tex',b['ntex'],'ok')
            elif 'tiles' in f: n,r=readtiles(f); print(f.split('/')[-1],'slots',n,'tiles',sum(map(len,r.values())),'ok')
            else: print(f.split('/')[-1],readpads(f,False))
        sys.exit()
    out,png,side=sys.argv[1:4]; cfg=json.load(open(side)); W=cfg['width'];C=cfg['cell'];K=cfg['chunk'];N=W//C;nc=W//K
    b=readbg(out+'/bg_fojoterrain.seg'); n,rooms=readtiles(out+'/bg_fojoterrain_tilesZ'); pads=readpads(out+'/bg_fojoterrain_padsZ')
    assert b['nr']==nc*nc and n==nc*nc+1 and rooms[0]==[]
    assert len(b['ports'])==2*nc*(nc-1)==len(b['vl']) and [p[0] for p in b['ports']]==list(range(1,len(b['ports'])+1))
    # independent height sampling
    img=np.array(Image.open(png)).astype(float)
    def H(i,j):
        u=i/N*(img.shape[1]-1); v=j/N*(img.shape[0]-1); x0=int(u);y0=int(v);x1=min(x0+1,img.shape[1]-1);y1=min(y0+1,img.shape[0]-1);fx=u-x0;fy=v-y0
        g=(img[y0,x0]*(1-fx)+img[y0,x1]*fx)*(1-fy)+(img[y1,x0]*(1-fx)+img[y1,x1]*fx)*fy
        return cfg['low']+g/65535*(cfg['high']-cfg['low'])
    nt=0; fl={}; worst=0
    for r in range(1,n):
        assert len(rooms[r])==2*(K//C)**2,(r,len(rooms[r])); bx=b['box'][r]
        for (f,ft,mm,fc,v) in rooms[r]:
            nt+=1; fl[f]=fl.get(f,0)+1; assert ft==cfg['floortype'] and fc==int(cfg['floorcol'],0) and len(v)==3
            for (x,y,z) in v:
                assert bx[0]<=x<=bx[3] and bx[2]<=z<=bx[5] and bx[1]<y<bx[4],(r,v,bx)
                i=(x+W//2)/C; j=(z+W//2)/C; assert i==int(i) and j==int(j); worst=max(worst,abs(H(int(i),int(j))-y))
            for a in range(3):
                assert v[mm[a]][a]==min(q[a] for q in v) and v[mm[3+a]][a]==max(q[a] for q in v)
            w=sum((v[k][2]-v[(k+1)%3][2])*(v[k][0]+v[(k+1)%3][0]) for k in range(3)); assert w>0
    print('tiles',nt,'flags',{hex(k):v for k,v in fl.items()},'worst height error vs image',round(worst,3))
    # portals: each joins two rooms whose boxes share that plane
    for (vi,r1,r2,f) in b['ports']:
        pv=b['vl'][vi-1]; xs={p[0] for p in pv}; zs={p[2] for p in pv}; A=b['box'][r1];B=b['box'][r2]
        if len(xs)==1: x=xs.pop(); assert A[3]==x==B[0] and A[2]==B[2]==min(zs) and A[5]==max(zs)
        else: z=zs.pop(); assert len(zs)==0 and A[5]==z==B[2] and A[0]==B[0]==min(xs) and A[3]==max(xs)
    # the engine's walk: point -> rooms by box -> tiles of those rooms -> floor under the point
    random.seed(1); miss=0; err=0; seam=0
    def ground(x,z):
        gx=(x+W/2)/C; gz=(z+W/2)/C; i=min(int(gx),N-1); j=min(int(gz),N-1); fx=gx-i; fz=gz-j
        a,bb,c,d=round(H(i,j)),round(H(i+1,j)),round(H(i+1,j+1)),round(H(i,j+1))
        return a+fx*(bb-a)+fz*(c-bb) if fx>=fz else a+fz*(d-a)+fx*(c-d)
    pts=[(random.uniform(-W/2+1,W/2-1),random.uniform(-W/2+1,W/2-1)) for _ in range(4000)]
    pts+=[(-W/2+K*i, random.uniform(-W/2+1,W/2-1)) for i in range(1,nc) for _ in range(20)]  # on chunk seams
    pts+=[(-W/2+K*i,-W/2+K*j) for i in range(1,nc) for j in range(1,nc)]                      # four-corner points
    for (x,z) in pts:
        rs=[r for r,bx in b['box'].items() if bx[0]<=x<=bx[3] and bx[2]<=z<=bx[5]]
        if len(rs)>1: seam+=1
        best=None
        for r in rs:
            for (f,ft,mm,fc,v) in rooms[r]:
                (x1,y1,z1),(x2,y2,z2),(x3,y3,z3)=v; den=(z2-z3)*(x1-x3)+(x3-x2)*(z1-z3)
                l1=((z2-z3)*(x-x3)+(x3-x2)*(z-z3))/den; l2=((z3-z1)*(x-x3)+(x1-x3)*(z-z3))/den; l3=1-l1-l2
                if min(l1,l2,l3)>=-1e-9: best=l1*y1+l2*y2+l3*y3
        if best is None: miss+=1
        else: err=max(err,abs(best-ground(x,z)))
    print('points',len(pts),'on a seam or corner',seam,'with no tile under them',miss,'worst height disagreement',round(err,6))
    print('bg rooms',b['nr'],'portals',len(b['ports']),'textures',b['ntex'],'block inflated/len16',b['blocks'][1][0],b['glen'][0],'file',b['size'])
    print('pads',pads,'ground at spawn',round(ground(*cfg['spawn']),2))
