// Native transparent overlay: small indexed PNG, no full-screen allocation.
// 0=transparent, 1=white, 2=black. Fixed Huffman DEFLATE reuses scanlines.
struct PngBits<'a>{buf:&'a mut [u8],pos:usize,bits:u32,used:u8,ok:bool}
impl PngBits<'_>{
 fn put(&mut self,v:u32,n:u8){
  if !self.ok{return;}
  self.bits|=v<<self.used;self.used+=n;
  while self.used>=8{
   if self.pos>=self.buf.len(){self.ok=false;return;}
   self.buf[self.pos]=self.bits as u8;self.pos+=1;self.bits>>=8;self.used-=8;
  }
 }
 fn code(&mut self,v:u32,n:u8){self.put(v.reverse_bits()>>(32-n),n);}
 fn lit(&mut self,v:u32){match v{0..=143=>self.code(48+v,8),144..=255=>self.code(400+v-144,9),256..=279=>self.code(v-256,7),_=>self.code(v-280+192,8)}}
 fn repeat(&mut self,n:usize,d:usize){
  const L:[u16;29]=[3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258];
  let mut i=28;while L[i] as usize>n{i-=1;}
  self.lit(257+i as u32);
  let e=if i<8||i==28{0}else{(i-4)/4};if e>0{self.put(n as u32-L[i] as u32,e as u8);}
  let mut code=0;let mut base=1;let mut extra=0;
  while d>=base+(1usize<<extra){base+=1usize<<extra;code+=1;extra=if code<4{0}else{code/2-1};}
  self.code(code as u32,5);if extra>0{self.put((d-base) as u32,extra as u8);}
 }
 fn rows_repeat(&mut self,row:&[u8],count:usize){
  let mut n=count*row.len();let mut at=0;
  let distance=if row.iter().all(|&b|b==row[0]){1}else{row.len()};
  while n>=3&&self.ok{let size=n.min(258);self.repeat(size,distance);n-=size;at+=size;}
  for i in 0..n{self.lit(row[(at+i)%row.len()] as u32);}
 }
 fn row(&mut self,row:&[u8],previous:&[u8],first:bool){
  let mut i=0;while i<row.len()&&self.ok{
   let mut n=0;let mut distance=row.len();
   if !first{while i+n<row.len()&&row[i+n]==previous[i+n]{n+=1;}}
   let mut run=0;if i>0{while i+run<row.len()&&row[i+run]==row[i-1]{run+=1;}}
   if run>n{n=run;distance=1;}
   if n>=3{self.repeat(n,distance);i+=n;}else{self.lit(row[i] as u32);i+=1;}
  }
 }
}
fn png_crc(data:&[u8])->u32{
 let mut crc=0xffffffffu32;
 for &b in data{crc^=b as u32;for _ in 0..8{crc=(crc>>1)^((0u32.wrapping_sub(crc&1))&0xedb88320);}}
 !crc
}
fn png_chunk(buf:&mut [u8],pos:usize,kind:&[u8;4],data:&[u8])->Option<usize>{
 let end=pos.checked_add(data.len()+12)?;if end>buf.len(){return None;}
 buf[pos..pos+4].copy_from_slice(&(data.len() as u32).to_be_bytes());buf[pos+4..pos+8].copy_from_slice(kind);
 buf[pos+8..end-4].copy_from_slice(data);let crc=png_crc(&buf[pos+4..end-4]);
 buf[end-4..end].copy_from_slice(&crc.to_be_bytes());Some(end)
}
// Original 5x7 bitmap glyphs: ASCII A-Z, 0-9, slash and dash. No font dependency.
const OVERLAY_FONT:[[u8;7];38]=[
 [14,17,17,31,17,17,17],[30,17,17,30,17,17,30],[14,17,16,16,16,17,14],
 [30,17,17,17,17,17,30],[31,16,16,30,16,16,31],[31,16,16,30,16,16,16],
 [14,17,16,23,17,17,15],[17,17,17,31,17,17,17],[14,4,4,4,4,4,14],
 [7,2,2,2,18,18,12],[17,18,20,24,20,18,17],[16,16,16,16,16,16,31],
 [17,27,21,21,17,17,17],[17,25,21,19,17,17,17],[14,17,17,17,17,17,14],
 [30,17,17,30,16,16,16],[14,17,17,17,21,18,13],[30,17,17,30,20,18,17],
 [15,16,16,14,1,1,30],[31,4,4,4,4,4,4],[17,17,17,17,17,17,14],
 [17,17,17,17,17,10,4],[17,17,17,21,21,27,17],[17,17,10,4,10,17,17],
 [17,17,10,4,4,4,4],[31,1,2,4,8,16,31],
 [14,17,19,21,25,17,14],[4,12,4,4,4,4,14],[14,17,1,2,4,8,31],
 [30,1,1,14,1,1,30],[2,6,10,18,31,2,2],[31,16,16,30,1,1,30],
 [14,16,16,30,17,17,14],[31,1,2,4,8,8,8],[14,17,17,14,17,17,14],
 [14,17,17,15,1,1,14],[1,2,2,4,8,8,16],[0,0,0,31,0,0,0]
];
// Six small 16x16 monochrome corner motifs.
const OVERLAY_MOTIFS:[[u16;16];6]=[
 [0,0,0x0e00,0x0a70,0x0a50,0x0a5e,0x0e52,0x0a52,0x0a5e,0x0a52,0x0a52,0x0a52,0x0ffe,0,0,0],
 [0,0x0380,0x0440,0x1c70,0x2288,0x1144,0x0ba0,0x1440,0x2288,0x1c70,0x0440,0x0380,0x0100,0x0120,0x0140,0],
 [0,0x2004,0x300c,0x2814,0x27e4,0x2004,0x2424,0x2004,0x4182,0x2414,0x43c2,0x2004,0x1ff8,0,0,0],
 [0,0x300c,0x4812,0x4812,0x47e2,0x4002,0x2424,0x2004,0x2184,0x2184,0x2004,0x1428,0x0ff0,0,0,0],
 [0,0x0070,0x0088,0x00a8,0x008e,0x0ff8,0x3008,0x4008,0x2008,0x1010,0x0fe0,0x0440,0x0440,0x0cc0,0,0],
 [0x0180,0x0180,0x0180,0x03c0,0x03c0,0x07e0,0x1ff8,0x7ffe,0x7ffe,0x0180,0x0180,0x03c0,0x07e0,0x0660,0x0180,0]
];
fn overlay_pixel(row:&mut [u8],x:usize,v:u8){
 let i=1+x/4;if i>=row.len(){return;}let shift=6-(x%4)*2;row[i]=(row[i]&!(3<<shift))|(v<<shift);
}
fn overlay_span(row:&mut [u8],a:usize,b:usize,v:u8){for x in a..b{overlay_pixel(row,x,v);}}
fn overlay_text_row(row:&mut [u8],text:&[u8],x:usize,y:usize,sx:usize,sy:usize){
 if y>=7*sy{return;}
 for (i,&c) in text.iter().enumerate(){
  let c=c.to_ascii_uppercase();
  let j=match c{b'A'..=b'Z'=>(c-b'A') as usize,b'0'..=b'9'=>26+(c-b'0') as usize,b'/'=>36,b'-'=>37,_=>continue};
  let bits=OVERLAY_FONT[j][y/sy];
  for k in 0..5{if bits&(16>>k)!=0{overlay_span(row,x+i*6*sx+k*sx,x+i*6*sx+(k+1)*sx,2);}}
 }
}
fn overlay_motif_row(row:&mut [u8],decor:u8,x:usize,y:usize){
 if decor==0||decor>6||y>=16{return;}
 let bits=OVERLAY_MOTIFS[decor as usize-1][y];
 for i in 0..16{if bits&(0x8000>>i)!=0{overlay_pixel(row,x+i,2);}}
}
// Metalio Plus exposes scaled UI coordinates on some firmware versions.
// The sleep renderer consumes physical pixels, so always emit a native canvas.
fn overlay_canvas_dimensions(w:usize,h:usize)->(usize,usize){
 if w==456&&(h==810||h==811){(684,1216)}else{(w,h)}
}
// dsn_screen() is the safe area, whereas dsn_device() includes panel geometry.
// EEGO A4 also has bezel insets: preserve its full logical panel canvas.
fn overlay_device_dimensions(w:usize,h:usize,device:&[u8],n:u32)->(usize,usize){
 if n>=8&&device.len()>=8{
  let pw=u16::from_le_bytes([device[4],device[5]]) as usize;
  let ph=u16::from_le_bytes([device[6],device[7]]) as usize;
  if overlay_canvas_dimensions(pw,ph)==(684,1216){return (684,1216);}
  if (pw,ph)==(552,768)||(pw,ph)==(768,552){return (pw,ph);}
 }
 overlay_canvas_dimensions(w,h)
}
#[inline(never)]
fn overlay_png(out:&mut [u8],w:usize,h:usize,p:&OverlayPrefs,rows:&[(u8,S)])->Option<usize>{
 let (w,h)=overlay_canvas_dimensions(w,h);
 let metalio=w==684&&h==1216;
 if !(240..=800).contains(&w)||(!(240..=1000).contains(&h)&&!metalio)||rows.is_empty(){return None;}
 let stride=1+(w+3)/4;let mut row=[0u8;201];let mut prev=[0u8;201];
 let (layout_w,layout_h)=if metalio{(456,811)}else{(w,h)};
 let mut logical=[0u8;115]; // 456 pixels at two bits per pixel plus filter byte

 let sx=2;let sy=3;let margin=12;let header=36;let rh=30;let card_h=header+rows.len()*rh+8;
 // Keep clear of bezel and the firmware's bottom USB charging strip.
 if card_h+40+64>layout_h{return None;}
 let top=match p.position{1=>40,2=>(layout_h-card_h)/2,_=>layout_h-64-card_h};
 out[..8].copy_from_slice(b"\x89PNG\r\n\x1a\n");
 let mut hdr=[0u8;13];hdr[..4].copy_from_slice(&(w as u32).to_be_bytes());hdr[4..8].copy_from_slice(&(h as u32).to_be_bytes());hdr[8]=2;hdr[9]=3;
 let pos=png_chunk(out,8,b"IHDR",&hdr)?;
 let pos=png_chunk(out,pos,b"PLTE",&[0,0,0,255,255,255,0,0,0])?;
 let pos=png_chunk(out,pos,b"tRNS",&[0,255,255])?;
 let start=pos+8;out[pos+4..start].copy_from_slice(b"IDAT");
 let mut z=PngBits{buf:out,pos:start,bits:0,used:0,ok:true};z.put(0x78,8);z.put(1,8);z.put(3,3);
 let(mut a,mut b)=(1u32,0u32);let mut repeats=0usize;
 for y in 0..h{
  row[..stride].fill(0);
  let ly=if metalio{y*2/3}else{y};
  if ly>=top&&ly<top+card_h{
   let yy=ly-top;
   logical.fill(0);
   let target:&mut [u8]=if metalio{&mut logical}else{&mut row};
   let w=layout_w;
   for x in margin..w-margin{
    let edge=match p.border{1=>[1,4,0,3,2][((x-margin)/9)%5],2=>((x-margin)%16).abs_diff(8)/2,_=>0};
    if yy>=edge&&yy<card_h-edge{overlay_pixel(target,x,if x==margin||x==w-margin-1||yy==edge||yy==card_h-edge-1{2}else{1});}
   }
   if (8..24).contains(&yy){overlay_motif_row(target,p.decor,margin+6,yy-8);overlay_motif_row(target,p.decor,w-margin-22,yy-8);}
   let title=b"READING STATISTICS";if (7..28).contains(&yy){overlay_text_row(target,title,(w-title.len()*12)/2,yy-7,sx,sy);}
   if yy==31{for x in margin+6..w-margin-6{if p.border!=2||x%8<4{overlay_pixel(target,x,2);}}}
   if yy>=header&&yy<header+rows.len()*rh{
    let idx=(yy-header)/rh;let ry=(yy-header)%rh;let (id,value)=&rows[idx];let label=OVERLAY_LABELS[*id as usize];
    overlay_text_row(target,label,margin+6,ry,sx,sy);
    overlay_text_row(target,value.get(),(w-margin-6).saturating_sub(value.get().len()*12),ry,sx,sy);
   }
   if metalio{
    for x in 0..684{let lx=x*2/3;let v=(logical[1+lx/4]>>(6-(lx%4)*2))&3;overlay_pixel(&mut row,x,v);}
   }
  }
  for &v in &row[..stride]{a=(a+v as u32)%65521;b=(b+a)%65521;}
  if y>0&&row[..stride]==prev[..stride]{repeats+=1;}
  else{z.rows_repeat(&prev[..stride],repeats);repeats=0;z.row(&row[..stride],&prev[..stride],y==0);prev[..stride].copy_from_slice(&row[..stride]);}
  if !z.ok{return None;}
 }
 z.rows_repeat(&prev[..stride],repeats);z.lit(256);if z.used!=0{let n=8-z.used;z.put(0,n);}
 for v in ((b<<16)|a).to_be_bytes(){z.put(v as u32,8);}
 if !z.ok{return None;}let end=z.pos;drop(z);
 if end+16>out.len(){return None;}
 out[pos..pos+4].copy_from_slice(&((end-start) as u32).to_be_bytes());
 let crc=png_crc(&out[pos+4..end]);out[end..end+4].copy_from_slice(&crc.to_be_bytes());
 png_chunk(out,end+4,b"IEND",&[])
}
