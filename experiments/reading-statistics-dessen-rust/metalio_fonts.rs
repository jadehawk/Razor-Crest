// Optional, SD-backed bitmap typography for the 684x1216 panel.
// Keep the native Dessen font path on all other displays and for unsupported scripts.
const METALIO_FONT_CAP: usize = 280 * 1024;
const MF_COUNT: usize = 203;
const MF_RECORD: usize = 10;
const MF_FACE: usize = 2 + MF_COUNT * MF_RECORD;
const MF_HEADER: usize = 8 + 10 * MF_FACE;
static mut MF_DATA: [u8; METALIO_FONT_CAP] = [0; METALIO_FONT_CAP];
static mut MF_LEN: usize = 0;
static mut MF_LOGICAL: bool = false;
// Bitmap sources retain physical pixel dimensions; layout uses host coordinates.
fn mf_units(px:i32)->i32 { if unsafe{MF_LOGICAL} {(px*2+2)/3}else{px} }
fn mf_offset(px:i32)->i32 { if unsafe{MF_LOGICAL} {px*2/3}else{px} }

fn mf_u32(b: &[u8], p: usize) -> usize {
    u32::from_le_bytes([b[p], b[p+1], b[p+2], b[p+3]]) as usize
}
fn mf_index(c: char) -> Option<usize> {
    let cp = c as u32;
    Some(match cp {
        32..=126 => (cp-32) as usize,
        160..=255 => (cp-160+95) as usize,
        0x2013=>191, 0x2014=>192, 0x2018=>193, 0x2019=>194,
        0x201c=>195, 0x201d=>196, 0x2022=>197, 0x2026=>198,
        0x2190=>199, 0x2192=>200, 0x2212=>202,
        _=>return None,
    })
}
fn mf_validate(b: &[u8]) -> bool {
    if b.len() < MF_HEADER || &b[..4] != b"RSF2" || mf_u32(b,4) != b.len() { return false; }
    for f in 0..10 {
        let face = 8+f*MF_FACE;
        let lh = b[face] as usize;
        if !(20..=100).contains(&lh) || b[face+1] as usize > lh { return false; }
        for i in 0..MF_COUNT {
            let p = face+2+i*MF_RECORD;
            let off = mf_u32(b,p);
            let w=b[p+4] as usize; let h=b[p+5] as usize;
            if off < MF_HEADER || off > b.len() || ((w+7)/8)*h > b.len()-off ||
                b[p+7] as usize+h > lh || (b[p+6] as i8) < 0 ||
                b[p+6] as usize+w > b[p+8] as usize { return false; }
        }
    }
    true
}
fn init_metalio_fonts(device: &[u8], n: u32) {
    if n < 8 { return; }
    let w=u16::from_le_bytes([device[4],device[5]]);
    let h=u16::from_le_bytes([device[6],device[7]]);
    let (short,long)=(w.min(h),w.max(h));
    let logical=short==456 && (long==810 || long==811);
    if !(logical || (short==684 && long==1216)) { return; }
    let mut path=[0u8;192];
    let count=StatsSettings::path(&mut path,b"/metalio-fonts.bin");
    if count==0 { return; }
    // The Full guest has one bounded memory reservation; SD reads only happen
    // on the high-resolution panel, and only once per invocation.
    let data=unsafe{&mut *core::ptr::addr_of_mut!(MF_DATA)};
    let got=dsn_fs_read(&path[..count],data);
    if got>0 && (got as usize)<=data.len() && mf_validate(&data[..got as usize]){
        unsafe{MF_LEN=got as usize; MF_LOGICAL=logical;}
    }
}
fn mf_data() -> &'static [u8] {
    unsafe{&(&*core::ptr::addr_of!(MF_DATA))[..MF_LEN]}
}
fn metalio_fonts_active() -> bool { unsafe{MF_LEN != 0} }
fn mf_face(font:i32,flags:i32)->Option<usize>{
    if !metalio_fonts_active() || flags&12!=0 {return None;}
    let size=match font {3=>0,4|5=>1,6=>2,7=>3,8=>4,_=>return None};
    Some(8+(size*2+(flags&1) as usize)*MF_FACE)
}
fn mf_text(s:&[u8])->Option<&str>{
    let text=core::str::from_utf8(s).ok()?;
    if text.chars().any(|c|c!='\n' && mf_index(c).is_none()){None}else{Some(text)}
}
fn mf_record(face:usize,c:char)->usize {
    face+2+mf_index(c).unwrap_or(0)*MF_RECORD
}
fn mf_advance(b:&[u8],face:usize,c:char)->i32 {
    mf_units(b[mf_record(face,c)+8] as i32)
}
fn mf_width(b:&[u8],face:usize,text:&str)->i32{
    let mut width=0i32; let mut best=0;
    for c in text.chars(){
        if c=='\n'{best=best.max(width);width=0;}
        else{width=width.saturating_add(mf_advance(b,face,c));}
    }
    best.max(width)
}
fn mf_native_font(font:i32)->i32 { if font==7||font==8 {3}else{font} }
fn dsn_line_height(font:i32)->i32 {
    if let Some(face)=mf_face(font,0){mf_units(mf_data()[face] as i32)}else{native_dsn_line_height(mf_native_font(font))}
}
fn dsn_measure_text(s:&[u8],font:i32,flags:i32)->u32 {
    if let (Some(face),Some(text))=(mf_face(font,flags),mf_text(s)){
        let b=mf_data();
        ((mf_width(b,face,text).min(65535) as u32)<<16)|mf_units(b[face] as i32) as u32
    }else{native_dsn_measure_text(s,mf_native_font(font),flags)}
}
// Fit a UTF-8 prefix, preferring word boundaries on wrapped lines.
// Return bytes drawn, bytes consumed, width, and whether to append an ellipsis.
fn mf_fit(b:&[u8],face:usize,s:&str,limit:i32,last:bool)->(usize,usize,i32,bool){
    let mut end=0; let mut width=0;
    let mut space=None;
    let mut overflow=false;
    for (i,c) in s.char_indices(){
        if c=='\n'{
            if !last{return (end,i+1,width,false);}
            overflow=i+1<s.len();break;
        }
        let a=mf_advance(b,face,c);
        if width+a>limit{overflow=true;break;}
        if c==' ' && i>0{space=Some((i,i+1,width));}
        end=i+c.len_utf8();width+=a;
    }
    if !overflow{return (end,s.len(),width,false);}
    if !last {
        if let Some((e,n,w))=space{return(e,n,w,false);}
        if end!=0{return(end,end,width,false);}
        let n=s.chars().next().map_or(0,|c|c.len_utf8());
        return(0,n,0,false);
    }
    let ell=mf_advance(b,face,'…');
    if ell>limit{return(0,s.len(),0,false);}
    while width+ell>limit{
        if let Some((i,c))=s[..end].char_indices().next_back(){end=i;width-=mf_advance(b,face,c);}else{break;}
    }
    (end,s.len(),width+ell,true)
}
fn mf_draw(b:&[u8],face:usize,c:char,x:i32,y:i32,color:i32){
    let p=mf_record(face,c); let off=mf_u32(b,p);
    let w=b[p+4] as i32; let h=b[p+5] as i32;
    if w!=0 && h!=0{
        let n=((w as usize+7)/8)*h as usize;
        dsn_bitmap(x+mf_offset(b[p+6] as i32),y+mf_offset(b[p+7] as i32),mf_units(w),mf_units(h),&b[off..off+n],w,h,1,1,color,0);
    }
}
fn dsn_text_box(x:i32,y:i32,w:i32,h:i32,s:&[u8],font:i32,align:i32,max_lines:i32,flags:i32)->i32{
    let (Some(face),Some(mut text))=(mf_face(font,flags),mf_text(s)) else {
        return native_dsn_text_box(x,y,w,h,s,mf_native_font(font),align,max_lines,flags);
    };
    let b=mf_data(); let lh=mf_units(b[face] as i32);
    let screen=dsn_screen();
    let w=(if w<=0{(screen>>16) as i32-x}else{w}).min((screen>>16) as i32-x);
    let h=(if h<=0{lh*max_lines.max(1)}else{h}).min((screen&65535) as i32-y);
    // A few legacy controls use fixed pixel heights; keep them readable instead
    // of clipping the larger font. Non-Latin strings also keep the host path.
    if x<0||y<0||w<=0||h<lh{return native_dsn_text_box(x,y,w,h,s,mf_native_font(font),align,max_lines,flags);}
    let lines=(h/lh).min(max_lines.clamp(1,16));
    for line in 0..lines{
        if text.is_empty(){break;}
        let (end,next,width,ellipsis)=mf_fit(b,face,text,w,line+1==lines);
        let mut pen=x+match align {1=>(w-width)/2,2=>w-width,_=>0};
        let top=y+line*lh;
        let color=if flags&2!=0{0}else{1};
        for c in text[..end].chars(){
            mf_draw(b,face,c,pen,top,color);
            pen+=mf_advance(b,face,c);
        }
        if ellipsis{mf_draw(b,face,'…',pen,top,color);}
        text=text[next..].trim_start_matches(' ');
    }
    0
}
