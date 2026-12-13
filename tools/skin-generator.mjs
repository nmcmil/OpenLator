// OpenLator skin generator: builds the built-in skins (format openlator-skin v1) and the house theme.
// Edit the layout helpers / device recipes here, run `node tools/skin-generator.mjs Resources/Skins`, commit the output.
import {mkdirSync,writeFileSync} from "node:fs";

/* =====================================================================
   DEVICES. Geometry in points. Materials = [colour, finish].
   bezels: screen frames (one per screen; dual-screen devices have two).
   Parts: panel (base layer; rect [optionally rotated] or circle; z height, edge bevel, stripes),
   dpad, disc (Genesis-style round pad), btn (dome > 0 convex, < 0 concave dish),
   key (rounded rect / pill / round in a slot), hinge (clamshell cylinder), speaker;
   prints (HTML on top): word, key labels, letters.
   ===================================================================== */
export const FIN={ // ks spec, sh tightness, kb softbox, kbx softbox tightness, kf edge sheen, sp metallic sparkle
  matte:{ks:.10,sh:40,kb:.012,kbx:14,kf:.10},
  metal:{ks:.30,sh:28,kb:.06,kbx:14,kf:.10,sp:1},
  satin:{ks:.30,sh:70,kb:.05,kbx:34,kf:.16},
  gloss:{ks:.45,sh:95,kb:.07,kbx:42,kf:.20},
  piano:{ks:.55,sh:140,kb:.10,kbx:60,kf:.26},
  rubber:{ks:.05,sh:12,kb:.02,kbx:8,kf:.05},
  bezel:{ks:.12,sh:55,kb:.04,kbx:20,kf:.10},
  print:{ks:.07,sh:30,kb:.012,kbx:10,kf:.05}
};
const PHONE={portrait:{w:390,h:844,island:{x:134,y:11,w:122,h:36}},landscape:{w:844,h:390,island:{x:11,y:134,w:36,h:122}}};
const scaleOf=(dev,orient)=>orient==="landscape"&&dev.screen.lscale?dev.screen.lscale:dev.screen.scale;

/* ---------- Layout grid ----------
   Portrait 390×844: every screen is 320 pt wide, bezel centred, top at y≈62. Clusters keep a 28 pt side margin and
   mirror each other: left cluster centre = M + width/2, right = 390 − M − width/2. Brand row sits under the screen
   (OPENLATOR left, MENU right). Landscape 844×390: screen centred, clusters centred in the two side zones
   (59 pt safe inset each side), shoulders on top, start/select at the bottom of the zones. */
const M=28,PW=390,LW=844,SAFE=59;
function bezelP(sc,s,{side=12,top=12,bottom=12,r=[10,10,10,10],y=62,led,screen=0}={}){const lw=sc.w*s,lh=sc.h*s,w=lw+2*side,h=lh+top+bottom;return{x:(PW-w)/2,y,w,h,r,lcd:{x:side,y:top},led,screen}}
function bezelL(sc,s,{side=12,top=12,bottom=12,r=[10,10,10,10],cy=192,y,led,screen=0}={}){const lw=sc.w*s,lh=sc.h*s,w=lw+2*side,h=lh+top+bottom;return{x:(LW-w)/2,y:y??cy-h/2,w,h,r,lcd:{x:side,y:top},led,screen}}
const bottomOf=b=>b.y+b.h, zonesL=b=>({Lx:(SAFE+b.x)/2,Rx:(b.x+b.w+LW-SAFE)/2});
const leftX=w=>M+w/2, rightX=w=>PW-M-w/2;
const word=(x,y,align="left",ink)=>({t:"word",x,y,align,small:1,ink});
const menu=(x,y,at="left",ink)=>({t:"key",id:"menu",x,y,w:26,h:11,mat:"rubber",label:"MENU",labelAt:at,ink});
const dpad=(x,y,s,mat,arrows)=>({t:"dpad",id:"dpad",x,y,s,mat,arrows});
/* two buttons on a diagonal (Game Boy family): A up-right, B down-left */
const gb2=(cx,cy,s,dx,dy,mat,dome=3)=>[
  {t:"btn",id:"b",x:cx-dx/2,y:cy+dy/2,s,mat,dome,letter:"B",letterAt:"below"},
  {t:"btn",id:"a",x:cx+dx/2,y:cy-dy/2,s,mat,dome,letter:"A",letterAt:"below"}];
const gb2W=(s,dx)=>dx+s;
/* four-button diamond (SNES / DS) */
const diamond=(cx,cy,s,d,o)=>[
  {t:"btn",id:"x",x:cx,y:cy-d,s,mat:o.xy,dome:o.xyDome,onkey:"X",keyInk:o.xyInk,onkeySm:o.sm},
  {t:"btn",id:"y",x:cx-d,y:cy,s,mat:o.xy,dome:o.xyDome,onkey:"Y",keyInk:o.xyInk,onkeySm:o.sm},
  {t:"btn",id:"a",x:cx+d,y:cy,s,mat:o.ab,dome:o.abDome,onkey:"A",keyInk:o.abInk,onkeySm:o.sm},
  {t:"btn",id:"b",x:cx,y:cy+d,s,mat:o.ab,dome:o.abDome,onkey:"B",keyInk:o.abInk,onkeySm:o.sm}];
const diamondW=(s,d)=>2*d+s;
/* Genesis A B C rising row on a subtle plate */
const row3=(cx,cy,s,dx,dy,mat,arc=5)=>[
  {t:"btn",id:"a",x:cx-dx,y:cy+dy,s,mat,dome:2.6,letter:"A",letterAt:"under"},
  {t:"btn",id:"b",x:cx,y:cy-arc,s,mat,dome:2.6,letter:"B",letterAt:"under"},
  {t:"btn",id:"c",x:cx+dx,y:cy-dy,s,mat,dome:2.6,letter:"C",letterAt:"under"}];
const row3W=(s,dx)=>2*dx+s;
/* NES: red dished buttons on light squares */
const nes2=(cx,cy,s,sq,gap)=>{const bx=cx-gap/2,ax=cx+gap/2;return[
  {t:"panel",shape:"rect",x:bx-sq/2,y:cy-sq/2,w:sq,h:sq,rad:8,z:-0.6,edge:.6,mat:"square"},
  {t:"panel",shape:"rect",x:ax-sq/2,y:cy-sq/2,w:sq,h:sq,rad:8,z:-0.6,edge:.6,mat:"square"},
  {t:"btn",id:"b",x:bx,y:cy,s,mat:"red",dome:-1.6,letter:"B",letterAt:"sqright",sq,ink:"#c8202e"},
  {t:"btn",id:"a",x:ax,y:cy,s,mat:"red",dome:-1.6,letter:"A",letterAt:"sqright",sq,ink:"#c8202e"}]};
const nes2W=(sq,gap)=>gap+sq;
const pills=(cx,y,gap,r,mat="rubber",w=36,h=11)=>[
  {t:"key",id:"select",x:cx-gap/2,y,w,h,r,mat,label:"SELECT"},
  {t:"key",id:"start",x:cx+gap/2,y,w,h,r,mat,label:"START"}];
const rounds=(x1,y1,x2,y2,at="below",s=14)=>[
  {t:"key",id:"select",x:x1,y:y1,w:s,h:s,rad:s/2,mat:"rubber",label:"SELECT",labelAt:at},
  {t:"key",id:"start",x:x2,y:y2,w:s,h:s,rad:s/2,mat:"rubber",label:"START",labelAt:at}];
const shoulders=(lx,rx,y,w,h,mat="shoulder",ink,sm)=>[
  {t:"key",id:"l",x:lx,y,w,h,rad:h/2-1,mat,onkey:"L",keyInk:ink,onkeySm:sm,ht:1.6},
  {t:"key",id:"r",x:rx,y,w,h,rad:h/2-1,mat,onkey:"R",keyInk:ink,onkeySm:sm,ht:1.6}];

/* ---------- Devices ---------- */
function gbFamily(dev,{r,ledP,ledL,bottomP=28,brandOnBezel,inner}){
  const sc=dev.screen,s=2;
  const bp=bezelP(sc,s,{side:18,top:20,bottom:bottomP,r,led:ledP});
  const brandY=bottomOf(bp)+24,Zt=brandY+18,Cy=Zt+(806-Zt)*.40;
  const dS=120,bS=56,bDx=74,bDy=40,Lx=leftX(dS),Rx=rightX(gb2W(bS,bDx));
  const P=[
    ...(inner?inner.p(Lx,Rx,Cy):[]),
    brandOnBezel?word(PW/2,bottomOf(bp)-bottomP/2,"center",brandOnBezel):word(M,brandY),
    menu(PW-M-13,brandOnBezel?bottomOf(bp)+24:brandY),
    dpad(Lx,Cy,dS,"btn",.6),...gb2(Rx,Cy,bS,bDx,bDy,"btn",3.0),
    ...pills(PW/2,Cy+128,64,-25),
    {t:"speaker",x:Rx+34,y:Cy+150,r:-25,n:5}];
  const bl=bezelL(sc,s,{side:18,top:16,bottom:bottomP-4,r,led:ledL,cy:190});
  const {Lx:lx,Rx:rx}=zonesL(bl),cy=200;
  const L=[
    ...(inner?inner.l(lx,rx,cy):[]),
    brandOnBezel?word(LW/2,bottomOf(bl)-(bottomP-4)/2,"center",brandOnBezel):word(rx,44,"center"),
    menu(lx+14,44),
    dpad(lx,cy,116,"btn",.6),...gb2(rx,cy,54,70,38,"btn",3.0),
    {t:"key",id:"select",x:lx+8,y:338,w:36,h:11,r:-25,mat:"rubber",label:"SELECT"},
    {t:"key",id:"start",x:rx-26,y:338,w:36,h:11,r:-25,mat:"rubber",label:"START"},
    {t:"speaker",x:rx+50,y:330,r:-25,n:5}];
  dev.portrait={bezels:[bp],parts:P};dev.landscape={bezels:[bl],parts:L};return dev;
}

const stickP=(id,x,y,s,R,mat,o={})=>({t:"stick",id,x,y,s,R,mat,...o});
const glyphs=(cx,cy,s,d,mat,inks)=>[
  {t:"btn",id:"x",x:cx,y:cy-d,s,mat,dome:2.4,onkey:"△",glyph:1,keyInk:inks[0]},
  {t:"btn",id:"y",x:cx-d,y:cy,s,mat,dome:2.4,onkey:"□",glyph:1,keyInk:inks[1]},
  {t:"btn",id:"a",x:cx+d,y:cy,s,mat,dome:2.4,onkey:"○",glyph:1,keyInk:inks[2]},
  {t:"btn",id:"b",x:cx,y:cy+d,s,mat,dome:2.4,onkey:"✕",glyph:1,keyInk:inks[3]}];
const roundKey=(id,x,y,s,mat,label,at="below",ink)=>({t:"key",id,x,y,w:s,h:s,rad:s/2,mat,label,labelAt:at,ink});
const DEVICES={
nes:(()=>{const dev={name:"NES",word:"8·BIT",screen:{w:256,h:240,scale:1.25,scene:"nes"},
  mats:{shell:["#c9c8c5","matte"],face:["#1c1c1e","print"],band:["#a09f9f","print"],stripe:["#5f5e60","print"],square:["#c3c2c0","print"],
        bezel:["#2b2b2e","bezel"],dpad:["#1b1b1d","satin"],red:["#c8202e","satin"],rubber:["#262628","rubber"]},
  print:"#c8202e"};
  const sc=dev.screen,bp=bezelP(sc,1.25,{side:10,top:10,bottom:10,r:[8,8,8,8]});
  const fy=bottomOf(bp)+22,fh=372,fx=M-12,fw=PW-2*fx,Cy=fy+140;
  const dS=116,sq=58,gap=74,Lx=leftX(dS)+12,Rx=rightX(nes2W(sq,gap))-12,by=fy+fh-104;
  dev.portrait={bezels:[bp],parts:[
    {t:"panel",shape:"rect",x:fx,y:fy,w:fw,h:fh,rad:6,z:-0.6,edge:1.4,mat:"face"},
    {t:"panel",shape:"rect",x:fx+16,y:by,w:fw-32,h:84,rad:7,z:-0.6,edge:.8,mat:"band",stripes:{y:by+9,n:4,hh:3,gap:4,mat:"stripe",depth:.25}},
    word(fx+fw-18,fy+30,"right","#c8202e"),menu(fx+28,fy+30,"right","#6e6e73"),
    dpad(Lx,Cy,dS,"dpad",.55),...nes2(Rx,Cy,44,sq,gap),
    {t:"key",id:"select",x:PW/2-38,y:by+62,w:38,h:11,mat:"rubber",label:"SELECT",labelAt:"above",ink:"#c8202e"},
    {t:"key",id:"start",x:PW/2+38,y:by+62,w:38,h:11,mat:"rubber",label:"START",labelAt:"above",ink:"#c8202e"}]};
  const bl=bezelL(sc,1.25,{side:10,top:10,bottom:10,r:[8,8,8,8]}),{Lx:lx,Rx:rx}=zonesL(bl);
  const pw=bl.x-SAFE-22,py=34,ph=322,lpx=SAFE+11,rpx=bl.x+bl.w+11;
  dev.landscape={bezels:[bl],parts:[
    {t:"panel",shape:"rect",x:lpx,y:py,w:pw,h:ph,rad:6,z:-0.6,edge:1.4,mat:"face"},
    {t:"panel",shape:"rect",x:rpx,y:py,w:pw,h:ph,rad:6,z:-0.6,edge:1.4,mat:"face"},
    {t:"panel",shape:"rect",x:lpx+12,y:248,w:pw-24,h:92,rad:7,z:-0.6,edge:.8,mat:"band",stripes:{y:257,n:4,hh:3,gap:4,mat:"stripe",depth:.25}},
    {t:"panel",shape:"rect",x:rpx+12,y:248,w:pw-24,h:92,rad:7,z:-0.6,edge:.8,mat:"band",stripes:{y:257,n:4,hh:3,gap:4,mat:"stripe",depth:.25}},
    word(rx,62,"center","#c8202e"),menu(lx+14,62,"left","#8a8a8e"),
    dpad(lx,152,108,"dpad",.55),...nes2(rx,152,40,52,64),
    {t:"key",id:"select",x:lx,y:318,w:38,h:11,mat:"rubber",label:"SELECT",labelAt:"above",ink:"#c8202e"},
    {t:"key",id:"start",x:rx,y:318,w:38,h:11,mat:"rubber",label:"START",labelAt:"above",ink:"#c8202e"}]};
  return dev})(),
pocket:gbFamily({name:"Game Boy Pocket",word:"POCKET",screen:{w:160,h:144,scale:2,dots:true,scene:"gb"},
  mats:{shell:["#b9bcc1","metal"],bezel:["#393b42","bezel"],btn:["#2c2e33","satin"],rubber:["#8d8f95","rubber"]},print:"#2f3542"},
  {r:[9,9,40,9],ledP:{x:9,y:90},ledL:{x:9,y:84}}),
gbc:gbFamily({name:"Game Boy Color",word:"COLOR",screen:{w:160,h:144,scale:2,dots:true,scene:"gbc"},
  mats:{shell:["#6b59a8","satin"],inner:["#64539f","satin"],bezel:["#1c1c22","bezel"],btn:["#2b2a31","satin"],rubber:["#8b8896","rubber"]},print:"#e4defa"},
  {r:[14,14,30,14],ledP:{x:9,y:88},ledL:{x:9,y:82},bottomP:34,brandOnBezel:"#c9c3e0"}),
snes:(()=>{const dev={name:"Super Nintendo",word:"16·BIT",screen:{w:256,h:224,scale:1.25,scene:"snes"},
  mats:{shell:["#cac8cf","matte"],cradle:["#908d9a","matte"],bezel:["#2e2d33","bezel"],dpad:["#36363b","satin"],
        light:["#b5addf","satin"],dark:["#4a3b9c","gloss"],rubber:["#56555d","rubber"],shoulder:["#acaab3","satin"]},
  print:"#4a4560"};
  const sc=dev.screen,bp=bezelP(sc,1.25,{side:12,top:12,bottom:12,r:[12,12,12,12]});
  const sy=bottomOf(bp)+24,Zt=sy+24,Cy=Zt+(806-Zt)*.40,dS=118,bs=46,d=50,Lx=leftX(dS),Rx=rightX(diamondW(bs,d)+24);
  const o={xy:"light",xyDome:-1.5,xyInk:"#6c63a6",ab:"dark",abDome:3.0,abInk:"#a99fe2"};
  dev.portrait={bezels:[bp],parts:[
    {t:"panel",shape:"circle",x:Rx,y:Cy,R:d+bs/2+13,z:-1.4,edge:5,mat:"cradle"},
    ...shoulders(bp.x+52,bp.x+bp.w-52,sy,96,22,"shoulder","#6a6873"),
    word(PW/2,sy,"center"),
    dpad(Lx,Cy,dS,"dpad",.35),...diamond(Rx,Cy,bs,d,o),
    ...pills(PW/2,Cy+126,62,-28),menu(PW/2+13,Cy+196,"left")]};
  const bl=bezelL(sc,1.25,{side:12,top:12,bottom:12,r:[12,12,12,12],cy:196}),{Lx:lx,Rx:rx}=zonesL(bl),cy=204;
  dev.landscape={bezels:[bl],parts:[
    {t:"panel",shape:"circle",x:rx,y:cy,R:46+21+12,z:-1.4,edge:5,mat:"cradle"},
    ...shoulders(lx,rx,30,110,22,"shoulder","#6a6873"),
    word(rx,66,"center"),menu(lx+14,66),
    dpad(lx,cy,112,"dpad",.35),...diamond(rx,cy,42,46,o),
    {t:"key",id:"select",x:lx+12,y:342,w:36,h:11,r:-28,mat:"rubber",label:"SELECT"},
    {t:"key",id:"start",x:rx-12,y:342,w:36,h:11,r:-28,mat:"rubber",label:"START"}]};
  return dev})(),
genesis:(()=>{const dev={name:"Sega Genesis",word:"3·BUTTON",screen:{w:320,h:224,scale:1,lscale:1.25,scene:"gen"},
  mats:{shell:["#1f1f21","matte"],plate:["#28282b","matte"],disc:["#29292c","satin"],btn:["#18181a","gloss"],rubber:["#141416","satin"],bezel:["#0c0c0e","bezel"]},
  print:"#b4b4ba",homeLight:true};
  const sc=dev.screen,bp=bezelP(sc,1,{side:12,top:12,bottom:12});
  const by=bottomOf(bp)+24,Zt=by+30,Cy=Zt+(806-Zt)*.40,dS=122,bs=48,dx=60,dy=20,Lx=leftX(dS),Rx=rightX(row3W(bs,dx));
  dev.portrait={bezels:[bp],parts:[
    word(M,by),menu(PW-M-13,by),
    {t:"disc",id:"dpad",x:Lx,y:Cy,s:dS,mat:"disc"},...row3(Rx,Cy,bs,dx,dy,"btn"),
    {t:"key",id:"start",x:PW/2,y:Cy+124,w:32,h:12,mat:"rubber",label:"START"}]};
  const bl=bezelL(sc,1.25,{side:10,top:10,bottom:10,cy:194}),{Lx:lx,Rx:rx}=zonesL(bl),cy=200;
  dev.landscape={bezels:[bl],parts:[
    word(rx,40,"center"),menu(lx+14,40),
    {t:"disc",id:"dpad",x:lx,y:cy,s:112,mat:"disc"},...row3(rx,cy,38,50,15,"btn",4),
    {t:"key",id:"start",x:lx,y:338,w:32,h:12,mat:"rubber",label:"START"}]};
  return dev})(),
gbasp:(()=>{const dev={name:"Game Boy Advance SP",word:"SP",screen:{w:240,h:160,scale:4/3,lscale:1.75,scene:"gba"},
  mats:{shell:["#2c4f9f","metal"],lid:["#3157a8","metal"],hinge:["#2b4b98","gloss"],bezel:["#1a1b20","bezel"],btn:["#383a42","satin"],rubber:["#474953","rubber"],shoulder:["#2b4d9c","satin"]},
  print:"#c9d6f2",homeLight:true};
  const sc=dev.screen,bp=bezelP(sc,4/3,{side:12,top:16,bottom:16,y:72});
  const lidEnd=bottomOf(bp)+14,hy=lidEnd-3,hh=26,brandY=hy+hh+24,Zt=brandY+16,Cy=Zt+(806-Zt)*.40;
  const dS=116,bS=54,bDx=72,bDy=40,Lx=leftX(dS),Rx=rightX(gb2W(bS,bDx));
  dev.portrait={bezels:[bp],parts:[
    {t:"panel",shape:"rect",x:-20,y:-40,w:PW+40,h:lidEnd+40,rad:24,z:1.2,edge:2.2,mat:"lid"},
    {t:"hinge",x:64,y:hy,w:PW-128,h:hh,mat:"hinge",segs:[.5],top:9.5},
    {t:"key",id:"l",x:37,y:hy+hh/2,w:50,h:hh,rad:3,slot:1,cyl:9.5,mat:"hinge",onkey:"L",keyInk:"#a9b8e6",onkeySm:1},
    {t:"key",id:"r",x:PW-37,y:hy+hh/2,w:50,h:hh,rad:3,slot:1,cyl:9.5,mat:"hinge",onkey:"R",keyInk:"#a9b8e6",onkeySm:1},
    word(M,brandY),menu(PW-M-13,brandY),
    dpad(Lx,Cy,dS,"btn",.5),...gb2(Rx,Cy,bS,bDx,bDy,"btn",3.0),
    ...rounds(Lx-28,Cy+112,Lx+28,Cy+112),
    {t:"speaker",x:Rx+26,y:Cy+124,r:0,n:5}]};
  const bl=bezelL(sc,1.75,{side:10,top:10,bottom:10,cy:196}),{Lx:lx,Rx:rx}=zonesL(bl),cy=204;
  dev.landscape={bezels:[bl],parts:[
    ...shoulders(lx,rx,30,96,22,"shoulder","#a9b8e6"),
    word(rx,66,"center"),menu(lx+14,66),
    dpad(lx,cy,104,"btn",.5),...gb2(rx,cy,48,60,34,"btn",3.0),
    ...rounds(lx-18,338,lx+18,338),
    {t:"speaker",x:rx+28,y:330,r:0,n:4}]};
  return dev})(),
n64:(()=>{const dev={name:"Nintendo 64",word:"64·BIT",screen:{w:320,h:240,scale:1,lscale:1.2,scene:"n64"},
  mats:{shell:["#b4b4b9","matte"],bezel:["#2a2a2e","bezel"],grey:["#8e8e95","satin"],blue:["#2b4fb6","gloss"],green:["#2a9446","gloss"],yellow:["#e6be1c","gloss"],red:["#d1242c","gloss"],stick:["#a7a7ad","satin"],shoulder:["#9c9ca2","satin"],rubber:["#7c7c83","rubber"]},
  print:"#3c3c44"};
  const sc=dev.screen,bp=bezelP(sc,1,{side:12,top:12,bottom:12});
  const sy=bottomOf(bp)+22,brandY=sy+32,Zt=brandY+18,Cy=Zt+(806-Zt)*.34,Lx=leftX(124),Rx=rightX(148);
  dev.portrait={bezels:[bp],parts:[
    {t:"key",id:"l",x:70,y:sy,w:100,h:20,rad:9,mat:"shoulder",onkey:"L",onkeySm:1,ht:1.6},
    {t:"key",id:"z",x:PW/2,y:sy,w:64,h:20,rad:9,mat:"shoulder",onkey:"Z",onkeySm:1,ht:1.6},
    {t:"key",id:"r",x:PW-70,y:sy,w:100,h:20,rad:9,mat:"shoulder",onkey:"R",onkeySm:1,ht:1.6},
    word(M,brandY),menu(PW-M-13,brandY),
    stickP("stick",Lx,Cy,46,48,"stick",{gate:"oct",rings:3}),
    dpad(Lx,Cy+150,84,"grey",.4),
    {t:"btn",id:"cu",x:Rx+22,y:Cy-58,s:30,mat:"yellow",dome:2.2,onkey:"▲",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cl",x:Rx-10,y:Cy-26,s:30,mat:"yellow",dome:2.2,onkey:"◀",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cr",x:Rx+54,y:Cy-26,s:30,mat:"yellow",dome:2.2,onkey:"▶",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cd",x:Rx+22,y:Cy+6,s:30,mat:"yellow",dome:2.2,onkey:"▼",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"b",x:Rx-30,y:Cy+70,s:52,mat:"green",dome:3,onkey:"B",keyInk:"#9fe0b0"},
    {t:"btn",id:"a",x:Rx+30,y:Cy+104,s:56,mat:"blue",dome:3,onkey:"A",keyInk:"#a9c0f4"},
    roundKey("start",PW/2,Cy+40,26,"red","START")]};
  const bl=bezelL(sc,1.2,{side:12,top:12,bottom:12,cy:196}),{Lx:lx,Rx:rx}=zonesL(bl);
  dev.landscape={bezels:[bl],parts:[
    {t:"key",id:"l",x:lx,y:30,w:104,h:22,rad:10,mat:"shoulder",onkey:"L",ht:1.6},
    {t:"key",id:"r",x:rx,y:30,w:104,h:22,rad:10,mat:"shoulder",onkey:"R",ht:1.6},
    {t:"key",id:"z",x:lx,y:68,w:60,h:20,rad:9,mat:"shoulder",onkey:"Z",onkeySm:1,ht:1.6},
    stickP("stick",lx,176,42,44,"stick",{gate:"oct",rings:3}),
    dpad(lx,304,76,"grey",.4),
    {t:"btn",id:"cu",x:rx+30,y:96,s:28,mat:"yellow",dome:2.2,onkey:"▲",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cl",x:rx,y:126,s:28,mat:"yellow",dome:2.2,onkey:"◀",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cr",x:rx+60,y:126,s:28,mat:"yellow",dome:2.2,onkey:"▶",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"cd",x:rx+30,y:156,s:28,mat:"yellow",dome:2.2,onkey:"▼",onkeySm:1,keyInk:"#8a6d06"},
    {t:"btn",id:"b",x:rx-30,y:226,s:48,mat:"green",dome:3,onkey:"B",keyInk:"#9fe0b0"},
    {t:"btn",id:"a",x:rx+26,y:258,s:52,mat:"blue",dome:3,onkey:"A",keyInk:"#a9c0f4"},
    roundKey("start",rx-30,330,24,"red","START","left"),
    word(rx+18,346,"center"),menu(lx+54,346)]};
  return dev})(),
ps:(()=>{const dev={name:"PlayStation",word:"DUAL·ANALOG",screen:{w:320,h:240,scale:1,lscale:1.2,scene:"ps"},
  mats:{shell:["#c7c7cb","matte"],well:["#a9a9af","matte"],bezel:["#2a2a2e","bezel"],dpad:["#55555b","satin"],face:["#9a9aa1","satin"],rubber:["#2b2b2f","rubber"],stick:["#2e2e32","rubber"],shoulder:["#a9a9af","satin"]},
  print:"#4a4a52"};
  const inks=["#2e9a6a","#d0628e","#d2423e","#3a6fc8"];
  const sc=dev.screen,bp=bezelP(sc,1,{side:12,top:12,bottom:12});
  const sy=bottomOf(bp)+22,brandY=sy+32,Zt=brandY+18,Cy=Zt+(806-Zt)*.30,Lx=leftX(124),Rx=rightX(136);
  dev.portrait={bezels:[bp],parts:[
    {t:"panel",shape:"circle",x:Lx,y:Cy,R:64,z:-1.4,edge:6,mat:"well"},
    {t:"key",id:"l2",x:56,y:sy,w:62,h:18,rad:8,mat:"shoulder",onkey:"L2",onkeySm:1,ht:1.4},
    {t:"key",id:"l",x:126,y:sy,w:62,h:18,rad:8,mat:"shoulder",onkey:"L1",onkeySm:1,ht:1.4},
    {t:"key",id:"r",x:PW-126,y:sy,w:62,h:18,rad:8,mat:"shoulder",onkey:"R1",onkeySm:1,ht:1.4},
    {t:"key",id:"r2",x:PW-56,y:sy,w:62,h:18,rad:8,mat:"shoulder",onkey:"R2",onkeySm:1,ht:1.4},
    word(M,brandY),menu(PW-M-13,brandY),
    {t:"dpad",id:"dpad",x:Lx,y:Cy,s:110,mat:"dpad",arrows:.45,split:1},
    ...glyphs(Rx,Cy,44,46,"face",inks),
    {t:"key",id:"select",x:PW/2-26,y:Cy+12,w:28,h:10,mat:"rubber",label:"SELECT"},
    {t:"key",id:"start",x:PW/2+26,y:Cy+12,w:28,h:10,mat:"rubber",label:"START"},
    stickP("stick",Lx+44,Cy+158,50,38,"stick",{rings:0}),
    stickP("stick2",Rx-44,Cy+158,50,38,"stick",{rings:0})]};
  const bl=bezelL(sc,1.2,{side:12,top:12,bottom:12,cy:196}),{Lx:lx,Rx:rx}=zonesL(bl);
  dev.landscape={bezels:[bl],parts:[
    {t:"panel",shape:"circle",x:lx,y:146,R:58,z:-1.4,edge:6,mat:"well"},
    {t:"key",id:"l2",x:lx-36,y:28,w:64,h:18,rad:8,mat:"shoulder",onkey:"L2",onkeySm:1,ht:1.4},
    {t:"key",id:"l",x:lx+36,y:28,w:64,h:18,rad:8,mat:"shoulder",onkey:"L1",onkeySm:1,ht:1.4},
    {t:"key",id:"r",x:rx-36,y:28,w:64,h:18,rad:8,mat:"shoulder",onkey:"R1",onkeySm:1,ht:1.4},
    {t:"key",id:"r2",x:rx+36,y:28,w:64,h:18,rad:8,mat:"shoulder",onkey:"R2",onkeySm:1,ht:1.4},
    {t:"dpad",id:"dpad",x:lx,y:146,s:100,mat:"dpad",arrows:.45,split:1},
    ...glyphs(rx,146,40,42,"face",inks),
    stickP("stick",lx+30,286,46,34,"stick"),stickP("stick2",rx-30,286,46,34,"stick"),
    {t:"key",id:"select",x:lx-46,y:352,w:28,h:10,mat:"rubber",label:"SELECT",labelAt:"above"},
    {t:"key",id:"start",x:rx+46,y:352,w:28,h:10,mat:"rubber",label:"START",labelAt:"above"},
    menu(lx-30,72,"left"),word(rx+30,72,"center")]};
  return dev})(),
dc:(()=>{const dev={name:"Dreamcast",word:"128·BIT",screen:{w:320,h:240,scale:1,lscale:1.2,scene:"dc"},
  mats:{shell:["#e7e5df","satin"],bezel:["#2a2a2e","bezel"],dpad:["#2b2b2f","satin"],red:["#d8343a","gloss"],blue:["#2f66c8","gloss"],yellow:["#f0c21e","gloss"],green:["#2ea456","gloss"],stick:["#cfcdc6","satin"],shoulder:["#d8d6cf","satin"],vmu:["#d7d5ce","satin"],start:["#cfcdc6","satin"],rubber:["#c4c2bb","rubber"]},
  print:"#77756e"};
  const sc=dev.screen,bp=bezelP(sc,1,{side:12,top:12,bottom:12});
  const sy=bottomOf(bp)+24,vmu={x:PW/2-52,y:sy-14,w:104,h:76,r:[8,8,8,8],lcd:{x:16,y:8},res:[48,32,1.5],screen:2};
  const brandY=sy+80,Zt=brandY+16,Cy=Zt+(806-Zt)*.30,Lx=leftX(124),Rx=rightX(146);
  const abxy=(cx,cy,s,d)=>[
    {t:"btn",id:"y",x:cx,y:cy-d,s,mat:"green",dome:3,onkey:"Y",keyInk:"#c9f0d6"},
    {t:"btn",id:"x",x:cx-d,y:cy,s,mat:"yellow",dome:3,onkey:"X",keyInk:"#8a6d06"},
    {t:"btn",id:"b",x:cx+d,y:cy,s,mat:"blue",dome:3,onkey:"B",keyInk:"#c6d6f6"},
    {t:"btn",id:"a",x:cx,y:cy+d,s,mat:"red",dome:3,onkey:"A",keyInk:"#f8c6c6"}];
  dev.portrait={bezels:[bp,vmu],parts:[
    {t:"key",id:"l",x:72,y:sy+4,w:104,h:22,rad:10,mat:"shoulder",onkey:"L",ht:1.6},
    {t:"key",id:"r",x:PW-72,y:sy+4,w:104,h:22,rad:10,mat:"shoulder",onkey:"R",ht:1.6},
    word(M,brandY),menu(PW-M-13,brandY),
    stickP("stick",Lx,Cy,50,42,"stick",{convex:1,rings:2}),
    dpad(Lx+20,Cy+150,92,"dpad",.35),
    ...abxy(Rx,Cy+30,46,48),
    roundKey("start",PW/2,Cy+128,22,"start","START")]};
  const bl=bezelL(sc,1.2,{side:12,top:12,bottom:12,cy:196}),{Lx:lx,Rx:rx}=zonesL(bl);
  dev.landscape={bezels:[bl,{x:rx-52,y:262,w:104,h:76,r:[8,8,8,8],lcd:{x:16,y:8},res:[48,32,1.5],screen:2}],parts:[
    {t:"key",id:"l",x:lx,y:30,w:104,h:22,rad:10,mat:"shoulder",onkey:"L",ht:1.6},
    {t:"key",id:"r",x:rx,y:30,w:104,h:22,rad:10,mat:"shoulder",onkey:"R",ht:1.6},
    stickP("stick",lx,138,44,38,"stick",{convex:1,rings:2}),
    dpad(lx,272,88,"dpad",.35),
    ...abxy(rx,156,40,44),
    roundKey("start",rx+72,352,20,"start","START","left"),
    menu(lx+14,72),word(lx,360,"center")]};
  return dev})(),
gg:(()=>{const dev={name:"Game Gear",word:"COLOR",screen:{w:160,h:144,scale:2,lscale:2,scene:"gg"},
  mats:{shell:["#202022","matte"],bezel:["#111113","gloss"],disc:["#262629","satin"],btn:["#2c2c31","satin"],blue:["#3550b4","satin"],rubber:["#2a2a2e","rubber"]},
  print:"#a9a9b0",homeLight:true};
  const sc=dev.screen,bp=bezelP(sc,2,{side:18,top:20,bottom:28,r:[16,16,16,16]});
  const brandY=bottomOf(bp)+24,Zt=brandY+18,Cy=Zt+(806-Zt)*.40,Lx=leftX(118),Rx=rightX(128);
  dev.portrait={bezels:[bp],parts:[
    word(M,brandY),menu(PW-M-13,brandY),
    {t:"disc",id:"dpad",x:Lx,y:Cy,s:118,mat:"disc"},
    {t:"btn",id:"b",x:Rx-36,y:Cy+14,s:56,mat:"btn",dome:2.8,letter:"1",letterAt:"under"},
    {t:"btn",id:"a",x:Rx+36,y:Cy-14,s:56,mat:"btn",dome:2.8,letter:"2",letterAt:"under"},
    roundKey("start",Rx+36,Cy-96,18,"blue","START","left"),
    {t:"speaker",x:Lx,y:Cy+150,r:0,n:5}]};
  const bl=bezelL(sc,2,{side:18,top:16,bottom:22,r:[16,16,16,16],cy:192}),{Lx:lx,Rx:rx}=zonesL(bl);
  dev.landscape={bezels:[bl],parts:[
    menu(lx+14,44),word(rx,44,"center"),
    {t:"disc",id:"dpad",x:lx,y:200,s:112,mat:"disc"},
    {t:"btn",id:"b",x:rx-32,y:212,s:52,mat:"btn",dome:2.8,letter:"1",letterAt:"under"},
    {t:"btn",id:"a",x:rx+32,y:188,s:52,mat:"btn",dome:2.8,letter:"2",letterAt:"under"},
    roundKey("start",rx+34,102,18,"blue","START","left"),
    {t:"speaker",x:lx,y:332,r:0,n:4}]};
  return dev})(),
atari:(()=>{const dev={name:"Atari 2600",word:"1977",screen:{w:160,h:192,scale:2,lscale:1.75,scene:"atari"},
  mats:{shell:["#1b1b1c","matte"],ribs:["#242426","matte"],groove:["#0e0e0f","matte"],bezel:["#0c0c0d","bezel"],stick:["#151516","rubber"],red:["#c8262a","satin"],switch:["#2a2a2c","satin"],rubber:["#2a2a2c","rubber"]},
  print:"#c9a46a",homeLight:true};
  const sc=dev.screen,bp=bezelP(sc,2,{side:12,top:12,bottom:12});
  const fy=bottomOf(bp)+18,Cy=fy+(806-fy)*.42,Lx=leftX(130),Rx=rightX(96);
  dev.portrait={bezels:[bp],parts:[
    {t:"panel",shape:"rect",x:-10,y:fy,w:PW+20,h:860-fy,rad:0,z:0,edge:.1,mat:"ribs",stripes:{y:fy+10,n:Math.floor((830-fy)/12),hh:4,gap:8,mat:"groove",depth:.6}},
    word(M,fy+22),menu(PW-M-13,fy+22,"left"),
    stickP("stick",Lx,Cy,58,58,"stick",{convex:1}),
    {t:"btn",id:"a",x:Rx,y:Cy,s:72,mat:"red",dome:2.6},
    {t:"key",id:"select",x:PW/2-40,y:Cy+150,w:34,h:14,rad:3,mat:"switch",label:"SELECT"},
    {t:"key",id:"start",x:PW/2+40,y:Cy+150,w:34,h:14,rad:3,mat:"switch",label:"RESET"}]};
  const bl=bezelL(sc,1.75,{side:10,top:10,bottom:10,cy:194}),{Lx:lx,Rx:rx}=zonesL(bl);
  dev.landscape={bezels:[bl],parts:[
    {t:"panel",shape:"rect",x:-10,y:-10,w:LW+20,h:420,rad:0,z:0,edge:.1,mat:"ribs",stripes:{y:4,n:32,hh:4,gap:8,mat:"groove",depth:.6}},
    menu(lx+14,44),word(rx,44,"center"),
    stickP("stick",lx,200,56,56,"stick",{convex:1}),
    {t:"btn",id:"a",x:rx,y:200,s:70,mat:"red",dome:2.6},
    {t:"key",id:"select",x:lx,y:340,w:34,h:14,rad:3,mat:"switch",label:"SELECT",labelAt:"above"},
    {t:"key",id:"start",x:rx,y:340,w:34,h:14,rad:3,mat:"switch",label:"RESET",labelAt:"above"}]};
  return dev})(),
ds:(()=>{const dev={name:"Nintendo DS Lite",word:"DUAL",screen:{w:256,h:192,scale:1.25,lscale:.85,dual:true,scene:"ds"},
  mats:{shell:["#efefed","gloss"],lid:["#f4f4f2","piano"],hinge:["#e6e6e3","gloss"],bezel:["#16171a","gloss"],btn:["#f0f0ee","gloss"],dpad:["#e8e8e5","satin"],rubber:["#e9e9e6","satin"],shoulder:["#dedeDB","satin"]},
  print:"#8f9095"};
  const sc=dev.screen,b0=bezelP(sc,1.25,{side:9,top:7,bottom:7,r:[6,6,6,6],y:58,screen:0});
  const lidEnd=bottomOf(b0)+14,hy=lidEnd-2,hh=20,b1=bezelP(sc,1.25,{side:9,top:7,bottom:7,r:[6,6,6,6],y:hy+hh+10,screen:1});
  const brandY=bottomOf(b1)+20,Zt=brandY+12,Cy=Zt+(812-Zt)*.48,dS=96,bs=36,d=38,Lx=leftX(dS),Rx=rightX(diamondW(bs,d));
  const o={xy:"btn",xyDome:2.4,xyInk:"#a2a3a8",ab:"btn",abDome:2.4,abInk:"#a2a3a8",sm:1};
  dev.portrait={bezels:[b0,b1],parts:[
    {t:"panel",shape:"rect",x:-20,y:-40,w:PW+40,h:lidEnd+40,rad:22,z:1.2,edge:2.2,mat:"lid"},
    {t:"hinge",x:62,y:hy,w:PW-124,h:hh,mat:"hinge",endMat:"lid",segs:[.2,.8],top:7,mic:1},
    {t:"key",id:"l",x:34,y:hy+hh/2,w:46,h:hh,rad:3,slot:1,cyl:7,mat:"lid",onkey:"L",keyInk:"#a6a7ac",onkeySm:1},
    {t:"key",id:"r",x:PW-34,y:hy+hh/2,w:46,h:hh,rad:3,slot:1,cyl:7,mat:"lid",onkey:"R",keyInk:"#a6a7ac",onkeySm:1},
    word(M,brandY,"left","#a6a7ac"),menu(PW-M-13,brandY,"left","#a6a7ac"),
    dpad(Lx,Cy,dS,"dpad",.4),...diamond(Rx,Cy,bs,d,o),
    {t:"key",id:"start",x:PW/2+14,y:Cy-14,w:13,h:13,rad:6.5,mat:"rubber",label:"START",labelAt:"left",ink:"#a6a7ac"},
    {t:"key",id:"select",x:PW/2+14,y:Cy+14,w:13,h:13,rad:6.5,mat:"rubber",label:"SELECT",labelAt:"left",ink:"#a6a7ac"}]};
  const s=.85,l0=bezelL(sc,s,{side:5,top:4,bottom:4,r:[5,5,5,5],y:14,screen:0}),l1=bezelL(sc,s,{side:5,top:4,bottom:4,r:[5,5,5,5],y:bottomOf(l0)+12,screen:1});
  const {Lx:lx,Rx:rx}=zonesL(l0),cy=192;
  dev.landscape={bezels:[l0,l1],parts:[
    ...shoulders(lx,rx,30,110,20,"shoulder","#a6a7ac"),
    dpad(lx,cy,112,"dpad",.4),...diamond(rx,cy,42,46,{...o,sm:0}),
    word(rx,352,"center","#a6a7ac"),menu(lx+14,352,"left","#a6a7ac"),
    ...rounds(rx-30,300,rx+30,300)]};
  return dev})()
};

const SYSTEMS={nes:["nes","famicom"],pocket:["gb"],gbc:["gbc"],snes:["snes","sfc"],genesis:["genesis","megadrive"],gbasp:["gba"],ds:["nds"],n64:["n64"],ps:["psx"],dc:["dreamcast"],gg:["gamegear"],atari:["atari2600"]};
function toV1(key,dev){
  const lay=o=>{const L=dev[o],parts={},order=[];let pi=0;
    for(const p of L.parts){const id=p.id||(p.t==="panel"?`panel-${++pi}`:p.t==="word"?"brand":p.t);
      const {id:_,t,...rest}=p;parts[id]={type:t==="word"?"brand":t,...rest};order.push(id)}
    return{frame:[PHONE[o].w,PHONE[o].h],screens:L.bezels.map((b,i)=>({id:`screen-${i}`,...b})),order,parts}};
  return{format:"openlator-skin",version:1,id:key,name:dev.name,systems:SYSTEMS[key]||[],wordmark:dev.word,
    print:dev.print,homeIndicator:dev.homeLight?"light":"dark",
    screen:{width:dev.screen.w,height:dev.screen.h,portraitScale:dev.screen.scale,landscapeScale:dev.screen.lscale||dev.screen.scale,dual:!!dev.screen.dual,lcdDots:!!dev.screen.dots},
    materials:Object.fromEntries(Object.entries(dev.mats).map(([n,[c,f]])=>[n,{color:c,finish:f}])),
    layouts:{portrait:lay("portrait"),landscape:lay("landscape")}}}
export const THEME={format:"openlator-skin-theme",version:1,
  finishes:FIN,
  // Every renderer constant lives here; the app reads nothing else. Lengths are in points.
  light:{key:[-0.42,-0.78,1.0],shadowCaster:[-0.42,-0.78,0.62],softbox:[0,-0.55,1.85],keyStrength:0.78,
    ambient:{base:0.34,sky:0.20,front:0.06},
    ao:{radiusPt:5,passes:2,strength:0.42,floor:0.18},
    shadow:{stepPt:0.5,steps:24,hardness:1.6,near:0.15,ramp:0.09},
    sparkle:{base:0.55,range:1.1},metalTint:0.55,fresnel:{power:2.2,base:0.55,sky:0.45},
    bodyFalloff:0.07,cavity:0.24,cavityFloor:0.05,grainPt:0.03,normalBlurPx:1,marginPt:16,renderScale:2},
  profiles:{
    button:{socketGap:2.4,socketDepth:4.0,socketLip:1.0,shoulderBevel:2.6,shoulderBevelRatio:0.12,rest:2.8,pressed:0.7,dishBevel:2.2,dishPower:0.8},
    dpad:{armRatio:0.34,cornerRadius:5,socketGap:2.4,socketDepth:4.0,socketLip:1.0,shoulderBevel:2.6,rest:2.8,pressed:2.1,centerDimple:0.85,dimpleWidth:0.27,crown:0.45,tilt:0.03,arrowSize:0.62,arrowScale:0.24,splitRadius:0.6},
    disc:{socketGap:2.4,socketDepth:4.0,socketLip:1.0,bevel:3.2,rest:2.6,pressed:2.0,dish:1.5,crossWidth:0.44,crossLength:0.8,crossEdge:0.7,crossRidge:0.9,arrowOffset:0.58,arrowSize:0.2,arrowDepth:0.45,centerDimple:0.5,dimpleWidth:0.3,tilt:0.028},
    key:{slot:2.8,slotDepth:2.4,slotLip:1.2,rest:1.5,pressed:0.1,bevelRatio:0.95,cylinderPress:1.6,cylinderBevel:1.2},
    hinge:{base:1.0,top:2,cornerRadius:1.5,endBevel:1.2,seamWidth:0.9,seamDepth:1.4,micRadius:1.4,micDepth:2.2,micEdgeOut:0.5,micEdgeIn:-0.4},
    bezel:{raise:1.2,bevel:2.6,windowInset:1.5,windowRadius:1.5,windowDepth:1.0,windowEdgeOut:1.2,windowEdgeIn:-0.4},
    speaker:{pitch:8.2,holeRadius:2.4,depth:3.0,edge:0.9,count:6},
    panel:{stripeInset:6,stripeEdge:0.45},
    // Analog stick: gate well (octagonal or round), cap that travels with the stick, grip rings.
    stick:{gateDepth:3.4,gateEdge:2.2,gateDish:1.4,travel:0.32,capBase:1.2,capRise:4.4,capBevel:3.2,convex:1.0,concave:1.5,ringWidth:0.7,ringDepth:0.4,shaft:0.55,shaftHeight:-0.5},
    // Debossed glyphs (D-pad and disc arrows): the cut's soft edge and the darker twin material.
    glyph:{edgeIn:-0.35,edgeOut:0.45,reach:0.6,inside:-0.2,albedo:0.42,ks:0.08,sh:40,kb:0.01,kbx:20,kf:0.04}},
  // Touch areas derive from part fields: the visual size plus these pads (prototype `hit` sizing).
  touch:{stickPad:30,dpadPad:26,buttonPad:18,keyPadX:24,keyPadY:28,keyMin:40,keyRadius:16,deadZone:0.22,diagonal:2.2},
  // Prints are drawn crisp over the render. Sizes in points, tracking in em.
  print:{font:"Figtree",
    brand:{size:13,weight:900,italic:true,tracking:0.05,model:{size:9,weight:800,tracking:0.22,gap:7,rise:2,alpha:0.75}},
    label:{size:9.5,weight:800,tracking:0.14,offset:8,above:18,below:13},
    letter:{size:15,weight:900,italic:true},
    onkey:{size:14,smallSize:12,weight:900,ink:"#6a6873"},
    // PlayStation-style shape glyphs on keys (△ □ ○ ✕).
    glyph:{size:19,weight:700},
    led:{label:"POWER",size:6.5,weight:800,tracking:0.12,ink:"#9a9ca4",diameter:7}}};
const out=process.argv[2]||"Skins";mkdirSync(out,{recursive:true});
writeFileSync(`${out}/theme.json`,JSON.stringify(THEME,null,1)+"\n");
for(const [k,d] of Object.entries(DEVICES))writeFileSync(`${out}/${k}.olskin.json`,JSON.stringify(toV1(k,d),null,1)+"\n");
console.log("wrote",Object.keys(DEVICES).length,"skins + theme to",out);
