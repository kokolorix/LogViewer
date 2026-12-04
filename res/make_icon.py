# Erzeugt res/LogViewer.ico im Stil des ClipWatch-Icons (Linien #116FFF, Flaechen #A3D4F7).
#
#   python make_icon.py LogViewer.ico                         # Icon (16/20/24/32/48/64/256 px)
#   python make_icon.py LogViewer.ico referenz.png vorschau.png  # zusaetzlich Vorschau
#
# Benoetigt Pillow (pip install pillow). 16-32 px sind pixelgenau eigens gezeichnet
# (1-2 px Striche, Strahlen ab 20 px); ab 48 px wird das 256er-Motiv verkleinert.
from PIL import Image, ImageDraw
import math, sys
BLUE=(17,111,255,255); LIGHT=(163,212,247,255); WHITE=(255,255,255,255)

# Kleine Groessen (16/20/24/32) werden eigens im Pixelraster gezeichnet: alle Kanten
# liegen auf ganzen Pixelgrenzen, Strichstaerken sind ganze Pixel, nur Rundungen
# (Ecken, Lupe, Griff) werden per Supersampling + Box-Filter geglaettet. Dadurch
# bleiben die Linien scharf statt durch Lanczos-Verkleinerung zu verschwimmen.
# Koordinaten in Pixeln, (x0,y0,x1,y1) sind Pixelgrenzen (x1/y1 exklusiv).
#   win=(Fenster) t=Rahmenstaerke r=Eckenradius hdr=Hoehe Kopfleiste sep=Trennlinie
#   lines=[(y,hoehe,(marker x0,x1),(text x0,x1))] lens=(cx,cy,R,Ringstaerke)
#   handle=((x0,y0),(x1,y1),breite) rays=(breite,[(winkel,r0,r1)])
SPECS={
 16:dict(win=(1,0,15,16),t=1,r=2.0,hdr=2,sep=1,lines=[(5,1,(3,5),(6,13))],lens=(6,10,3,1),handle=((8.0,12.0),(13.0,14.6),2.0),rays=(1,[])),
 20:dict(win=(2,0,18,20),t=1,r=2.0,hdr=1,sep=1,lines=[(4,1,(4,6),(7,16))],lens=(10.5,12.5,3.5,1),handle=((12.6,14.6),(16.4,18.4),2.0),
         rays=(1,[(270,4.5,6.5),(225,4.6,6.2),(315,4.6,6.2),(180,4.5,5.5),(0,4.5,5.5)])),
 24:dict(win=(2,0,22,24),t=1,r=2.5,hdr=2,sep=1,lines=[(5,1,(5,7),(9,19)),(7,1,(5,7),(9,15))],lens=(12.5,16.5,4.5,1.5),handle=((15.3,19.3),(19.8,22.8),2.6),
         rays=(1,[(270,5.5,7.5),(225,5.7,7.7),(315,5.7,7.7),(180,5.5,7.5),(0,5.5,7.5),(135,5.7,7.7)])),
 32:dict(win=(3,0,29,32),t=2,r=3.5,hdr=2,sep=2,lines=[(7,2,(7,10),(12,25)),(10,2,(7,10),(12,21))],lens=(16,23,5,2),handle=((19.2,26.2),(25.4,30.4),3.4),
         rays=(2,[(270,7,10),(225,7.2,10),(315,7.2,10),(180,7,10),(0,7,10),(135,7.2,9.4)])),
}
def render_px(size,sp,SS=16):
    W=size*SS; im=Image.new('RGBA',(W,W),(0,0,0,0)); d=ImageDraw.Draw(im)
    def rect(x0,y0,x1,y1,col,rad=0):
        b=[round(x0*SS),round(y0*SS),round(x1*SS)-1,round(y1*SS)-1]
        if rad>0: d.rounded_rectangle(b,radius=rad*SS,fill=col)
        else: d.rectangle(b,fill=col)
    def circ(cx,cy,R,col):
        d.ellipse([round((cx-R)*SS),round((cy-R)*SS),round((cx+R)*SS)-1,round((cy+R)*SS)-1],fill=col)
    def bar(ax,ay,bx,by,w):   # Balken der Breite w von a nach b (ohne Kappen)
        dx,dy=bx-ax,by-ay; L=math.hypot(dx,dy); nx,ny=-dy/L*w/2,dx/L*w/2
        d.polygon([((ax+nx)*SS,(ay+ny)*SS),((bx+nx)*SS,(by+ny)*SS),((bx-nx)*SS,(by-ny)*SS),((ax-nx)*SS,(ay-ny)*SS)],fill=BLUE)
    x0,y0,x1,y1=sp['win']; t=sp['t']; r=sp['r']
    rect(x0,y0,x1,y1,BLUE,r)
    rect(x0+t,y0+t,x1-t,y1-t,WHITE,max(0,r-t))
    # Kopfleiste: hell, oben abgerundet
    hy=y0+t+sp['hdr']
    rect(x0+t,y0+t,x1-t,hy+r,LIGHT,max(0,r-t)); rect(x0+t,hy,x1-t,hy+r+1,WHITE)
    rect(x0,hy,x1,hy+sp['sep'],BLUE)
    for y,h,(m0,m1),(t0,t1) in sp['lines']:
        rect(m0,y,m1,y+h,BLUE); rect(t0,y,t1,y+h,BLUE)
    cx,cy,R,rt=sp['lens']
    (hx0,hy0),(hx1,hy1),hw=sp['handle']
    bar(hx0,hy0,hx1,hy1,hw)
    rw,rays=sp['rays']   # Strahlen (wie das Auge bei ClipWatch): (Winkel, r0, r1)
    for a,r0,r1 in rays:
        ca,sa=math.cos(math.radians(a)),math.sin(math.radians(a))
        bar(cx+ca*r0,cy+sa*r0,cx+ca*r1,cy+sa*r1,rw)
    circ(cx,cy,R,BLUE); circ(cx,cy,R-rt,LIGHT)
    return im.resize((size,size),Image.BOX)


def render(size):
    if size in SPECS: return render_px(size,SPECS[size])
    SS=8; W=size*SS; k=W/256.0
    sw={16:30,24:24,32:20,48:16,64:14}.get(size,12)   # Strichstaerke (256er-Einheiten)
    im=Image.new('RGBA',(W,W),(0,0,0,0)); d=ImageDraw.Draw(im)
    S=lambda v:int(round(v*k)); w=max(1,S(sw))
    def line(x0,y0,x1,y1,width,col):
        d.line([S(x0),S(y0),S(x1),S(y1)],fill=col,width=width)
        r=width/2
        for x,y in ((x0,y0),(x1,y1)):
            d.ellipse([S(x)-r,S(y)-r,S(x)+r,S(y)+r],fill=col)
    # Log-Fenster mit hellblauer Kopfleiste
    x0,y0,x1,y1=22,10,206,242
    hb=46 if size>=32 else 66
    d.rounded_rectangle([S(x0),S(y0),S(x1),S(y1)],radius=S(22),fill=WHITE)
    d.rounded_rectangle([S(x0),S(y0),S(x1),S(hb)+S(20)],radius=S(22),fill=LIGHT)
    d.rectangle([S(x0),S(hb),S(x1),S(hb)+S(22)],fill=WHITE)
    d.rounded_rectangle([S(x0),S(y0),S(x1),S(y1)],radius=S(22),outline=BLUE,width=w)
    d.line([S(x0),S(hb),S(x1),S(hb)],fill=BLUE,width=w)
    # Zwei Logzeilen: Level-Marker + Text
    ys=[68,88] if size>=32 else [92]
    for i,y in enumerate(ys):
        line(52,y,66,y,w,BLUE)
        line(88,y,176 if i==0 else 150,y,w,BLUE)
    # Lupe mit Strahlen (wie das Auge bei ClipWatch)
    cx,cy,r=114,170,40
    if size<32: cx,cy,r=104,164,46
    angles=[180,225,270,315,0,135] if size>=48 else ([225,270,315] if size>=32 else [])
    r0,r1=r+16,r+28
    for a in angles:
        ca,sa=math.cos(math.radians(a)),math.sin(math.radians(a))
        line(cx+ca*r0,cy+sa*r0,cx+ca*r1,cy+sa*r1,w,BLUE)
    hw=int(w*1.7)
    d.ellipse([S(cx-r),S(cy-r),S(cx+r),S(cy+r)],fill=LIGHT,outline=BLUE,width=w)
    if size>=48:
        d.arc([S(cx-r+16),S(cy-r+16),S(cx+r-16),S(cy+r-16)],start=195,end=250,fill=WHITE,width=max(1,S(sw*0.8)))
    line(cx+r*0.72,cy+r*0.72,cx+r*0.72+24,cy+r*0.72+24,hw,BLUE)
    return im.resize((size,size),Image.LANCZOS)

if __name__=='__main__':
    sizes=[16,20,24,32,48,64,256]
    imgs={s:render(s) for s in sizes}
    imgs[256].save(sys.argv[1],format='ICO',sizes=[(s,s) for s in sizes],append_images=[imgs[s] for s in sizes if s!=256])
    if len(sys.argv)>2:   # Vorschau: Referenz-Icon (PNG) links, kleine Groessen 4x
        prev=Image.new('RGBA',(1400,300),(255,255,255,255))
        prev.alpha_composite(Image.open(sys.argv[2]).convert('RGBA').resize((256,256)),(10,20))
        prev.alpha_composite(imgs[256],(280,20))
        x=550
        for s in (48,32,24,20,16):
            prev.alpha_composite(imgs[s].resize((s*4,s*4),Image.NEAREST),(x,20)); x+=s*4+15
        prev.save(sys.argv[3] if len(sys.argv)>3 else 'preview.png')
