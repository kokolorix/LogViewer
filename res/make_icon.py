# Erzeugt res/LogViewer.ico im Stil des ClipWatch-Icons (Linien #116FFF, Flaechen #A3D4F7).
#
#   python make_icon.py LogViewer.ico                         # Icon (16/24/32/48/64/256 px)
#   python make_icon.py LogViewer.ico referenz.png vorschau.png  # zusaetzlich Vorschau
#
# Benoetigt Pillow (pip install pillow). Kleine Groessen sind vereinfacht (dickere
# Striche, weniger bzw. keine Strahlen um die Lupe).
from PIL import Image, ImageDraw
import math, sys
BLUE=(17,111,255,255); LIGHT=(163,212,247,255); WHITE=(255,255,255,255)

def render(size):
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
    sizes=[16,24,32,48,64,256]
    imgs={s:render(s) for s in sizes}
    imgs[256].save(sys.argv[1],format='ICO',sizes=[(s,s) for s in sizes],append_images=[imgs[s] for s in sizes if s!=256])
    if len(sys.argv)>2:   # Vorschau: Referenz-Icon (PNG) links, kleine Groessen 4x
        prev=Image.new('RGBA',(1300,300),(255,255,255,255))
        prev.alpha_composite(Image.open(sys.argv[2]).convert('RGBA').resize((256,256)),(10,20))
        prev.alpha_composite(imgs[256],(280,20))
        x=550
        for s in (48,32,24,16):
            prev.alpha_composite(imgs[s].resize((s*4,s*4),Image.NEAREST),(x,20)); x+=s*4+15
        prev.save(sys.argv[3] if len(sys.argv)>3 else 'preview.png')
