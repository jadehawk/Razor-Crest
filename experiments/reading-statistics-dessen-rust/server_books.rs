// Account-scoped, checksummed, bounded book pages on SD. No raw sessions are imported.
// Two banks keep the previous complete cache when refresh fails partway through.
const BOOKS_META:&[u8]=b"/server-books-meta";
const BOOKS_HEAD:&[u8]=b"GET https://sync.techy-notes.com/api/device/books?after=";
const BOOKS_AUTH:&[u8]=b"\nAuthorization: Bearer ";
const BOOKS_RECORD:usize=256;
const BOOKS_LIMIT:usize=8;
const BOOKS_MAX_PAGES:u32=320;
fn books_file(bank:u32,page:u32)->S{label!(s(b"/server-books-"),n(bank),s(b"-"),n(page))}
fn book_cache_meta(scope:u64)->Option<(u32,u32)>{
    let mut meta=[0u8;28];
    if scope==0 || app_read(BOOKS_META,&mut meta)!=28 || &meta[..4]!=b"RBM2" ||
        hist_u64(&meta,4)!=scope || hist_u64(&meta,20)!=hist_hash(&meta[..20]){return None;}
    let (bank,count)=(le32(&meta,12),le32(&meta,16));
    (bank<=1 && count<=BOOKS_MAX_PAGES).then_some((bank,count))
}
fn valid_book_page(data:&[u8],after:&[u8;16])->bool{
    if data.len()<8 || data.len()>8+BOOKS_LIMIT*BOOKS_RECORD || (data.len()-8)%BOOKS_RECORD!=0 ||
        &data[..4]!=b"RBS2" || le32(data,4)>1 || (le32(data,4)==1 && data.len()!=8+BOOKS_LIMIT*BOOKS_RECORD){return false;}
    let mut previous:Option<&[u8]>=if after.iter().any(|&b|b!=0){Some(after)}else{None};
    for record in data[8..].chunks_exact(BOOKS_RECORD){
        if core::str::from_utf8(&record[68..148]).is_err() || core::str::from_utf8(&record[148..196]).is_err() || core::str::from_utf8(&record[196..]).is_err(){return false;}
        if previous.is_some_and(|p|p>=&record[..16]) || (le32(record,44)>10000 && le32(record,44)!=u32::MAX){return false;}
        previous=Some(&record[..16]);
    }
    true
}
fn encode_book_id(id:&[u8;16],out:&mut [u8]){
    const HEX:&[u8]=b"0123456789abcdef";
    for (i,&b) in id.iter().enumerate(){out[i*2]=HEX[(b>>4) as usize];out[i*2+1]=HEX[(b&15) as usize];}
}
fn decode_book_id(hex:&[u8])->Option<[u8;16]>{
    if hex.len()!=32{return None;}
    let mut id=[0u8;16];
    for (i,pair) in hex.chunks_exact(2).enumerate(){
        let digit=|b:u8|match b{b'0'..=b'9'=>Some(b-b'0'),b'a'..=b'f'=>Some(b-b'a'+10),_=>None};
        id[i]=digit(pair[0])?*16+digit(pair[1])?;
    }
    Some(id)
}
// The path is used only to find the actual logged document id, never as a
// server key. Memoize per carousel selection; no network on book navigation.
fn logged_book_id(path:&[u8],scratch:&mut [u8])->Option<[u8;16]>{
    if path.is_empty(){return None;}
    let mut id=None;let mut ambiguous=false;
    session_lines(scratch,&mut |line|{
        if session_string(line,b"path")==Some(path){
            if let Some(doc)=session_meta(line).and_then(|(hex,_,_,_)|decode_book_id(hex)){
                if id.is_some_and(|old|old!=doc){ambiguous=true;}
                id=Some(doc);
            }
        }
    });
    if ambiguous{None}else{id}
}
#[inline(never)]
fn refresh_book_pages(pairing:&Pairing,scratch:&mut [u8])->bool{
    let scope=pairing.scope();
    if pairing.standard() || scope==0{return false;}
    let previous=book_cache_meta(scope);
    let bank=previous.map_or(0,|(b,_)|1-b);
    let mut after=[0u8;16];
    let mut prefix=[0u8;128];
    prefix[..BOOKS_HEAD.len()].copy_from_slice(BOOKS_HEAD);
    for page in 0..BOOKS_MAX_PAGES{
        let mut k=BOOKS_HEAD.len();
        if page!=0{encode_book_id(&after,&mut prefix[k..k+32]);k+=32;}
        prefix[k..k+BOOKS_AUTH.len()].copy_from_slice(BOOKS_AUTH);k+=BOOKS_AUTH.len();
        let Ok(n)=pairing.authorized(&prefix[..k],scratch,None) else{return false;};
        if n+16>scratch.len() || !valid_book_page(&scratch[..n],&after){return false;}
        let more=le32(scratch,4)!=0;
        if n>=8+BOOKS_RECORD{after.copy_from_slice(&scratch[n-BOOKS_RECORD..n-BOOKS_RECORD+16]);}
        scratch[n..n+8].copy_from_slice(&scope.to_le_bytes());
        let hash=hist_hash(&scratch[..n+8]);scratch[n+8..n+16].copy_from_slice(&hash.to_le_bytes());
        if !app_write(books_file(bank,page).get(),&scratch[..n+16]){return false;}
        if !more{
            let mut meta=[0u8;28];meta[..4].copy_from_slice(b"RBM2");
            meta[4..12].copy_from_slice(&scope.to_le_bytes());
            meta[12..16].copy_from_slice(&bank.to_le_bytes());
            meta[16..20].copy_from_slice(&(page+1).to_le_bytes());
            let hash=hist_hash(&meta[..20]);meta[20..].copy_from_slice(&hash.to_le_bytes());
            if !app_write(BOOKS_META,&meta){return false;}
            if let Some((old,count))=previous{prune_server_covers(scope,old,count,scratch,false);}
            refresh_server_covers(pairing,scratch);
            return true;
        }
    }
    false
}
#[inline(never)]
fn cached_slot(scope:u64,id:&[u8;16],scratch:&mut [u8])->Option<u32>{
    let (bank,count)=book_cache_meta(scope)?;
    let (mut lo,mut hi)=(0,count);
    while lo<hi{
        let mid=(lo+hi)/2;
        let n=app_read(books_file(bank,mid).get(),scratch);
        if n<24 || n as usize>scratch.len(){return None;}
        let n=n as usize-16;
        if hist_u64(scratch,n)!=scope || hist_u64(scratch,n+8)!=hist_hash(&scratch[..n+8]) ||
            !valid_book_page(&scratch[..n],&[0;16]){return None;}
        let rows=&scratch[8..n];
        if rows.is_empty(){return None;}
        if &rows[..16]>id{hi=mid;continue;}
        if &rows[rows.len()-BOOKS_RECORD..rows.len()-BOOKS_RECORD+16]<id{lo=mid+1;continue;}
        for (i,r) in rows.chunks_exact(BOOKS_RECORD).enumerate(){
            if &r[..16]!=id{continue;}
            return Some(mid*8+i as u32);
        }
        return None;
    }
    None
}
#[inline(never)]
fn cached_book(scope:u64,id:&[u8;16],scratch:&mut [u8])->Option<(Current,i32)>{
    let (bank,count)=book_cache_meta(scope)?;
    let (mut lo,mut hi)=(0,count);
    while lo<hi{
        let mid=(lo+hi)/2;
        let n=app_read(books_file(bank,mid).get(),scratch);
        if n<24 || n as usize>scratch.len(){return None;}
        let n=n as usize-16;
        if hist_u64(scratch,n)!=scope || hist_u64(scratch,n+8)!=hist_hash(&scratch[..n+8]) ||
            !valid_book_page(&scratch[..n],&[0;16]){return None;}
        let rows=&scratch[8..n];
        if rows.is_empty(){return None;}
        if &rows[..16]>id{hi=mid;continue;}
        if &rows[rows.len()-BOOKS_RECORD..rows.len()-BOOKS_RECORD+16]<id{lo=mid+1;continue;}
        for r in rows.chunks_exact(BOOKS_RECORD){
            if &r[..16]!=id{continue;}
            let (secs,sessions)=(le32(r,16),le32(r,20));
            let p=le32(r,44);
            return Some((Current{found:secs!=0||sessions!=0,secs,sessions,turns:0,active:le32(r,24),
                periods:[le32(r,28),le32(r,32),le32(r,36),le32(r,40)]},if p<=10000{((p+50)/100) as i32}else{-1}));
        }
        return None;
    }
    None
}
fn clear_book_pages(){
    let mut meta=[0u8;28];
    if app_read(BOOKS_META,&mut meta)==28 && &meta[..4]==b"RBM2" {
        let scope=hist_u64(&meta,4);
        if let Some((bank,count))=book_cache_meta(scope){
            let mut scratch=[0u8;2304];prune_server_covers(scope,bank,count,&mut scratch,true);
        }
    }
    let mut path=[0u8;192];
    let n=StatsSettings::path(&mut path,BOOKS_META);
    if n>0{let _=dsn_fs_delete(&path[..n]);}
    for bank in 0..2{for page in 0..BOOKS_MAX_PAGES{
        let name=books_file(bank,page);
        let n=StatsSettings::path(&mut path,name.get());
        if n>0{let _=dsn_fs_delete(&path[..n]);}
    }}
}

// A compact index into the two existing stores. Never copy the library into RAM.
const REMOTE:u32=65536;
#[derive(Clone,Copy)]
struct LibraryEntry { at:u32, source:u32 }
static mut LIBRARY:[LibraryEntry;2560]=[LibraryEntry{at:0,source:0};2560];
fn library_page(scope:u64,bank:u32,page:u32,s:&mut [u8])->Option<usize>{
    let n=app_read(books_file(bank,page).get(),s);
    if n<24 || n as usize>s.len(){return None;}
    let n=n as usize-16;
    if hist_u64(s,n)!=scope || hist_u64(s,n+8)!=hist_hash(&s[..n+8]) || !valid_book_page(&s[..n],&[0;16]){return None;}
    Some(n)
}
fn remote_record(scope:u64,index:u32,s:&mut [u8])->Option<&[u8]>{
    let (bank,count)=book_cache_meta(scope)?;
    let slot=index.checked_sub(REMOTE)?;
    if slot/8>=count{return None;}
    let n=library_page(scope,bank,slot/8,s)?;
    let i=8+(slot%8) as usize*256;
    s[..n].get(i..i+256)
}
fn field_text(b:&[u8])->&[u8]{&b[..b.iter().position(|&v|v==0).unwrap_or(b.len())]}
fn remote_row(scope:u64,index:u32,s:&mut [u8])->i32{
    let Some(r)=remote_record(scope,index,s) else{return -1};
    let mut row=[0u8;364];
    row[..4].copy_from_slice(&r[16..20]);
    row[8..10].copy_from_slice(&r[44..46]);
    row[10]=field_text(&r[68..148]).len() as u8;
    row[12..92].copy_from_slice(&r[68..148]);
    row[268..328].copy_from_slice(&r[196..256]);
    s[..364].copy_from_slice(&row);364
}
// Preserve the local path for covers and opening, but use the canonical
// server metadata for the visible logical book.
#[inline(never)]
fn library_local_row(scope:u64,index:u32,s:&mut [u8])->i32{
    let mut row=[0u8;364];
    let n=dsn_reading_stats_read(9,index,&mut row);
    if n!=364{return n;}
    if scope!=0{
        let mut key=[0u8;20];
        if dsn_reading_stats_read(8,index,&mut key)==20{
            if let Some(slot)=cached_slot(scope,&key[..16].try_into().unwrap(),s){
                if let Some(r)=remote_record(scope,REMOTE+slot,s){
                    let title=field_text(&r[68..148]);
                    if !title.is_empty() && title!=b"Untitled"{
                        row[10]=title.len() as u8;
                        row[12..92].copy_from_slice(&r[68..148]);
                    }
                    row[268..364].fill(0);
                    row[268..328].copy_from_slice(&r[196..256]);
                }
            }
        }
    }
    s[..364].copy_from_slice(&row);364
}
#[inline(never)]
fn build_library(scope:u64,total:u32,bits:&[u8],scratch:&mut [u8])->Option<u32>{
    let (bank,pages)=book_cache_meta(scope)?;
    if total>1024{return None;}
    // The single-threaded guest rebuilds the index before exposing it to the UI.
    let entries=unsafe{&mut *core::ptr::addr_of_mut!(LIBRARY)};
    let mut len=0usize;
    let mut local=0u32;
    let mut key=[0u8;20];
    let mut prev=[0u8;16];
    let mut temp=[0u8;2304];
    for page in 0..pages{
        let n=library_page(scope,bank,page,scratch)?;
        if !valid_book_page(&scratch[..n],&prev) || (le32(scratch,4)!=0)!=(page+1<pages){return None;}
        for (j,r) in scratch[8..n].chunks_exact(256).enumerate(){
            prev.copy_from_slice(&r[..16]);
            let slot=(page*8+j as u32) as usize;
            let mut canonical=slot;
            let alias=r[..16]!=r[48..64];
            if !alias{entries[slot]=LibraryEntry{at:le32(r,64),source:REMOTE+slot as u32};}
            else{entries[slot]=LibraryEntry{at:0,source:u32::MAX};}
            while local<total{
                if dsn_reading_stats_read(8,local,&mut key)!=20{return None;}
                if key[..16]>=r[..16]{break;}
                local+=1;
            }
            if local<total && key[..16]==r[..16]{
                if alias{canonical=cached_slot(scope,&r[48..64].try_into().ok()?,&mut temp)? as usize;}
                // Store the target until all canonical rows have been initialized.
                entries[slot].source=(canonical as u32)<<16 | local | 0x80000000;
                entries[slot].at=le32(r,64);
                local+=1;
            }
            len+=1;
        }
    }
    // Resolve canonical local covers first; aliases can supply a cover only
    // when the canonical row has no local match.
    for canonical_pass in [true,false] {
        for i in 0..len{
            let src=entries[i].source;
            if src==u32::MAX || src==u32::MAX-1 || src>>31==0{continue;}
            let target=((src>>16)&0x7fff) as usize;
            if target>=len{return None;}
            if (target==i)!=canonical_pass{continue;}
            let id=src&65535;
            if target!=i{entries[i].source=u32::MAX;}
            let old=entries[target].source;
            if old==u32::MAX || old==u32::MAX-1{continue;}
            if bits[id as usize/8]&(1<<(id%8))!=0{entries[target].source=u32::MAX-1;}
            else if target==i || old>=REMOTE{entries[target].source=id;}
        }
    }
    let mut out=0;
    for i in 0..len{
        if entries[i].source<u32::MAX-1{entries[out]=entries[i];out+=1;}
    }
    // A valid paired snapshot is authoritative. Unmatched local history is
    // not added back; that would resurrect server-deleted books.
    entries[..out].sort_unstable_by_key(|e|(u32::MAX-e.at,e.source));
    Some(out as u32)
}

// Flat files in the app directory: the ABI has no mkdir. A scope and
// revision plus checksum protect each cached bitmap against stale accounts
// and partial writes. Canonical IDs (never paths/titles) name the files.
fn cover_name(id:&[u8;16])->[u8;50]{
    let mut name=*b"/server-cover-00000000000000000000000000000000.bin";
    encode_book_id(id,&mut name[14..46]);name
}
fn valid_server_bitmap(b:&[u8])->bool{
    if b.len()<5{return false;}
    let w=u16::from_le_bytes([b[0],b[1]]) as usize;
    let h=u16::from_le_bytes([b[2],b[3]]) as usize;
    w>0 && w<=96 && h>0 && h<=144 && b.len()==4+(w+7)/8*h
}
fn cover_cached(scope:u64,id:&[u8;16],out:&mut [u8])->Option<(u64,usize)>{
    if scope==0{return None;}
    let n=app_read(&cover_name(id),out);
    if n<29 || n as usize>out.len(){return None;}
    let n=n as usize;
    if hist_u64(out,0)!=scope || hist_u64(out,n-8)!=hist_hash(&out[..n-8]) || !valid_server_bitmap(&out[16..n-8]){return None;}
    Some((hist_u64(out,8),n-24))
}
fn server_cover(scope:u64,id:&[u8;16],out:&mut [u8])->i32{
    let Some((_,n))=cover_cached(scope,id,out) else{return 0};
    out.copy_within(16..16+n,0);n as i32
}
fn canonical_cover_id(scope:u64,index:u32,s:&mut[u8])->Option<[u8;16]>{
    if scope==0{return None;}
    let slot=if index>=REMOTE{index}else{
        let mut key=[0u8;20];
        if dsn_reading_stats_read(8,index,&mut key)!=20{return None;}
        REMOTE+cached_slot(scope,&key[..16].try_into().ok()?,s)?
    };
    Some(remote_record(scope,slot,s)?[48..64].try_into().ok()?)
}
fn cover_id_for_hash(scope:u64,id:&[u8;16],s:&mut[u8])->Option<[u8;16]>{
    let slot=cached_slot(scope,id,s)?;
    Some(remote_record(scope,REMOTE+slot,s)?[48..64].try_into().ok()?)
}
fn delete_server_cover(id:&[u8;16]){
    let mut path=[0u8;192];let n=StatsSettings::path(&mut path,&cover_name(id));
    if n>0{let _=dsn_fs_delete(&path[..n]);}
}
#[inline(never)]
fn refresh_server_covers(pairing:&Pairing,scratch:&mut[u8]){
    let scope=pairing.scope();
    let mut after=[0u8;16];
    let mut index=[0u8;216];
    for page in 0..BOOKS_MAX_PAGES{
        let mut prefix=[0u8;128];
        let head=b"GET https://sync.techy-notes.com/api/device/cover-index?after=";
        prefix[..head.len()].copy_from_slice(head);
        let mut k=head.len();
        if page>0{encode_book_id(&after,&mut prefix[k..k+32]);k+=32;}
        prefix[k..k+BOOKS_AUTH.len()].copy_from_slice(BOOKS_AUTH);k+=BOOKS_AUTH.len();
        let Ok(n)=pairing.authorized(&prefix[..k],scratch,None) else{return};
        if n<24 || n>index.len() || (n-24)%24!=0 || &scratch[..4]!=b"RCI1" || le32(scratch,4)>1{return;}
        index[..n].copy_from_slice(&scratch[..n]);
        let more=le32(&index,4)==1;
        let next:[u8;16]=index[8..24].try_into().unwrap();
        if more && next<=after{return;}
        let mut prev=None;
        for row in index[24..n].chunks_exact(24){
            let id:[u8;16]=row[..16].try_into().unwrap();
            if prev.is_some_and(|p|p>=id){return;}prev=Some(id);
            if cover_id_for_hash(scope,&id,scratch)!=Some(id){continue;}
            let rev=hist_u64(row,16);
            if rev==0{delete_server_cover(&id);continue;}
            if cover_cached(scope,&id,scratch).is_some_and(|(old,_)|old==rev){continue;}
            let head=b"GET https://sync.techy-notes.com/api/device/cover?doc=";
            prefix[..head.len()].copy_from_slice(head);let mut k=head.len();
            encode_book_id(&id,&mut prefix[k..k+32]);k+=32;
            prefix[k..k+BOOKS_AUTH.len()].copy_from_slice(BOOKS_AUTH);k+=BOOKS_AUTH.len();
            let Ok(size)=pairing.authorized(&prefix[..k],scratch,None) else{continue};
            if size<13 || size+16>scratch.len() || hist_u64(scratch,0)!=rev || !valid_server_bitmap(&scratch[8..size]){continue;}
            scratch.copy_within(..size,8);scratch[..8].copy_from_slice(&scope.to_le_bytes());
            let hash=hist_hash(&scratch[..size+8]);scratch[size+8..size+16].copy_from_slice(&hash.to_le_bytes());
            let _=app_write(&cover_name(&id),&scratch[..size+16]);
        }
        if !more{return;}after=next;
    }
}

#[inline(never)]
fn prune_server_covers(scope:u64,bank:u32,count:u32,scratch:&mut[u8],all:bool){
    for page in 0..count{
        let Some(n)=library_page(scope,bank,page,scratch) else{continue};
        let mut ids=[[0u8;16];8];let mut len=0;
        for r in scratch[8..n].chunks_exact(256){
            if r[..16]==r[48..64]{ids[len].copy_from_slice(&r[..16]);len+=1;}
        }
        for id in &ids[..len]{
            if all || cover_id_for_hash(scope,id,scratch)!=Some(*id){delete_server_cover(id);}
        }
    }
}
