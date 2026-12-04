# Erzeugt res/LogViewer.ico im Stil des ClipWatch-Icons (Linien #116FFF, Flaechen #A3D4F7).
#
#   python make_icon.py LogViewer.ico                         # Icon (16/20/24/32/48/64/256 px)
#   python make_icon.py LogViewer.ico referenz.png vorschau.png  # zusaetzlich Vorschau
#
# Benoetigt Pillow (pip install pillow). 16-32 px sind pixelgenau eigens gezeichnet
# (1-2 px Striche, Strahlen ab 20 px); 48/64/256 px per big_spec aus dem
# 256er-Layout gerastert (2/2/8 px Striche).
from PIL import Image, ImageDraw
import math, sys
BLUE=(17,111,255,255); LIGHT=(163,212,247,255); WHITE=(255,255,255,255)

# Alle Groessen werden eigens im Pixelraster gezeichnet: alle Kanten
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
    if 'glint' in sp:   # Glanzlicht in der Lupe
        gr,gw=sp['glint']
        d.arc([(cx-gr)*SS,(cy-gr)*SS,(cx+gr)*SS,(cy+gr)*SS],start=195,end=250,fill=WHITE,width=max(1,round(gw*SS)))
    return im.resize((size,size),Image.BOX)


def big_spec(size,t):
    """Spec fuer grosse Groessen aus dem 256er-Layout, auf ganze Pixel gerastert.
    t=Strichstaerke in Pixeln (gerade -> Mitten auf Pixelgrenzen, ungerade -> auf Pixelmitten)."""
    k=size/256.0; R=lambda v:int(round(v*k)); o=(t%2)/2.0
    x0,y0,x1,y1=R(22),R(10),R(206),R(242)
    hy=R(46)
    def ln(y,x_end): yy=int(round(y*k-t/2)); return (yy,t,(R(52),R(66)),(R(88),R(x_end)))
    cx,cy,r=R(114)+o,R(170)+o,R(40)
    hs=r-t/2; he=0.72*40*k+24*k+t*0.5
    return dict(win=(x0,y0,x1,y1),t=t,r=22*k,hdr=hy-y0-t,sep=t,lines=[ln(68,176),ln(88,150)],
        lens=(cx,cy,r+t/2,t),handle=((cx+hs*0.707,cy+hs*0.707),(cx+he,cy+he),t*1.7),
        rays=(t,[(a,54*k,70*k) for a in (180,225,270,315,0,135)]),
        glint=(r-t/2-4*k-t*0.9/2,t*0.9))
for _s,_t in ((48,2),(64,2),(256,8)): SPECS[_s]=big_spec(_s,_t)

def render(size):
    return render_px(size,SPECS[size])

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
