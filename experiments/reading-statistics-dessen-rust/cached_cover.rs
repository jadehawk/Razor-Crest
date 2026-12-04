// Clean CrossPoint stores already-dithered Home thumbnails in path-hashed
// cache directories. Only read those existing files; never decode an EPUB.
fn stock_cache_hash(path: &[u8]) -> u32 {
    // ESP32 32-bit libstdc++ std::hash<string> (MurmurHash2).
    let m=0x5bd1e995u32;
    let mut h=0xc70f6907u32 ^ path.len() as u32;
    let mut chunks=path.chunks_exact(4);
    for b in &mut chunks {
        let mut k=u32::from_le_bytes([b[0],b[1],b[2],b[3]]).wrapping_mul(m);
        k=(k^(k>>24)).wrapping_mul(m);
        h=h.wrapping_mul(m)^k;
    }
    let tail=chunks.remainder();
    if !tail.is_empty(){
        for (i,&b) in tail.iter().enumerate(){h^=(b as u32)<<(8*i);}
        h=h.wrapping_mul(m);
    }
    h=(h^(h>>13)).wrapping_mul(m);
    h^(h>>15)
}

#[inline(never)]
fn cached_cover(path:&[u8], height:i32, out:&mut [u8])->i32 {
    let prefix:&[u8]=if path.ends_with(b".xtc") || path.ends_with(b".xtch") {b"/.crosspoint/xtc_"}
        else if path.ends_with(b".epub") || path.ends_with(b".txt") || path.ends_with(b".md") {b"/.crosspoint/epub_"}
        else{return 0};
    let mut name=[0u8;64];
    name[..prefix.len()].copy_from_slice(prefix);
    let hash=label!(n(stock_cache_hash(path)));
    let digits=hash.get();
    let len=prefix.len()+digits.len();
    name[prefix.len()..len].copy_from_slice(digits);
    let n=dsn_fs_list(&name[..len],out);
    if n<=0 || n as usize>out.len(){return 0;}
    let mut best=u32::MAX;
    let mut end=0;
    for entry in out[..n as usize].split(|&b|b==b'\n') {
        let Some(v)=entry.strip_prefix(b"thumb_").and_then(|v|v.strip_suffix(b".bmp")) else{continue};
        if v.is_empty() || v.len()>4 || !v.iter().all(u8::is_ascii_digit){continue;}
        let size=v.iter().fold(0u32,|n,&c|n*10+(c-b'0') as u32);
        if size==0 || size>1024{continue;}
        let delta=size.abs_diff(height as u32);
        if delta<best {
            best=delta;name[len]=b'/';end=len+1+entry.len();
            name[len+1..end].copy_from_slice(entry);
        }
    }
    if end==0{return 0;}
    decode_cached_thumb(&name[..end],height,out)
}

// Stock thumbnail BMPs use uncompressed 1-bit (or XTC 2-bit) indexed rows.
// Reuse the existing cover buffer for both output and a bounded source row.
#[inline(never)]
fn decode_cached_thumb(path:&[u8],height:i32,out:&mut [u8])->i32 {
    let mut header=[0u8;70];
    let n=dsn_fs_read_at(path,0,&mut header);
    if n<62 || &header[..2]!=b"BM" || le32(&header,14)!=40 || le32(&header,30)!=0 || header[26..28]!=[1,0]{return 0;}
    let sw=le32(&header,18);
    let signed_h=le32(&header,22) as i32;
    let sh=signed_h.unsigned_abs();
    let bpp=u16::from_le_bytes([header[28],header[29]]) as u32;
    if sw==0 || sw>1024 || sh==0 || sh>1024 || !matches!(bpp,1|2){return 0;}
    let colors=1usize<<bpp;
    let offset=le32(&header,10);
    if (n as usize)<54+colors*4 || offset<54+colors as u32*4 || offset>4096{return 0;}
    let row_bytes=((sw*bpp+31)/32*4) as usize;
    let mut gray=[0u8;4];
    for i in 0..colors {let p=54+i*4;gray[i]=((u16::from(header[p])+u16::from(header[p+1])+u16::from(header[p+2]))/3) as u8;}
    let (pixels,row)=out.split_at_mut(out.len()-row_bytes);
    let mut h=(height as u32).min(sh).min((height as u32*2/3*sh/sw).max(1));
    let mut w=(h*sw/sh).max(1);
    while h>0 && 4+((w+7)/8*h) as usize>pixels.len(){h-=1;w=(h*sw/sh).max(1);}
    if h==0{return 0;}
    let stride=((w+7)/8) as usize;
    let need=4+stride*h as usize;
    pixels[..need].fill(0);
    pixels[..2].copy_from_slice(&(w as u16).to_le_bytes());
    pixels[2..4].copy_from_slice(&(h as u16).to_le_bytes());
    const BAYER:[u8;16]=[0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5];
    for y in 0..h {
        let sy=y*sh/h;
        let source=if signed_h<0{sy}else{sh-1-sy};
        if dsn_fs_read_at(path,offset+source*row_bytes as u32,row)!=row_bytes as i32{return 0;}
        for x in 0..w {
            let bit=x*sw/w*bpp;
            let index=(row[(bit/8) as usize]>>(8-bpp-bit%8))&((1<<bpp)-1) as u8;
            if gray[index as usize]<BAYER[((y%4)*4+x%4) as usize]*16+8 {
                pixels[4+y as usize*stride+(x/8) as usize]|=0x80>>(x%8);
            }
        }
    }
    need as i32
}
