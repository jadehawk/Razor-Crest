// Persistent stock-only book index. Fixed-size, checksummed blocks; never
// parse the reading log from a dashboard draw. All files are app-owned.
const CACHE_N:usize=8;
const CACHE_REC:usize=124;
const CACHE_START:usize=24;
const CACHE_META:&[u8]=b"/books-cache-v1";
fn cache_block_name(i:u32)->S{label!(s(b"/books-cache-"),n(i))}
fn cache_row(i:usize)->usize{CACHE_START+i*CACHE_REC}
#[inline(never)]
fn cache_add(w:&mut [u8],count:&mut usize,overflow:&mut bool,id:&[u8],secs:u32,line:&[u8]){
 let mut pos=0;
 while pos<*count&&&w[cache_row(pos)..cache_row(pos)+32]<id{pos+=1;}
 let a=cache_row(pos);
 if pos==*count||&w[a..a+32]!=id{
  if *count==CACHE_N{*overflow=true;if pos==CACHE_N{return;}}
  else{*count+=1;}
  w.copy_within(a..cache_row(*count-1),a+CACHE_REC);
  w[a..a+CACHE_REC].fill(0);w[a..a+32].copy_from_slice(id);
  w[a+116..a+120].copy_from_slice(&u32::MAX.to_le_bytes());
 }
 let n=le32(w,a+120).saturating_add(secs);w[a+120..a+124].copy_from_slice(&n.to_le_bytes());
 if let Some(p)=session_num(line,b"to").filter(|v|(0..=10000).contains(v)){
  w[a+116..a+120].copy_from_slice(&(p as u32/100).to_le_bytes());
  if p==10000{w[a+113]=1;}
 }
 if let Some(t)=session_string(line,b"title").filter(|t|!t.is_empty()){
   let mut n=t.len().min(80);
   while n>0&&core::str::from_utf8(&t[..n]).is_err(){n-=1;}
   w[a+32..a+32+n].copy_from_slice(&t[..n]);w[a+112]=n as u8;
 }
}
#[inline(never)]
fn cache_read(hash:u64,index:u32,buf:&mut [u8])->Option<usize>{
 let n=app_read(cache_block_name(index).get(),buf);
 if n<32||n as usize>buf.len(){return None;}
 let n=n as usize;
 if &buf[..8]!=b"RBCBLK02"||hist_u64(buf,8)!=hash||le32(buf,16)!=index{return None;}
 let count=le32(buf,20) as usize;
 if count==0||count>CACHE_N||n!=cache_row(count)+8||hist_hash(&buf[..n-8])!=hist_u64(buf,n-8){return None;}
 for i in 0..count{
  let a=cache_row(i);if buf[a+112]>80||buf[a+113]>1{return None;}
 }
 Some(count)
}
#[inline(never)]
fn cache_valid(hash:u64,bytes:u32,buf:&mut [u8])->Option<u32>{
 if app_read(CACHE_META,buf)!=32||&buf[..8]!=b"RBCMETA2"||hist_u64(buf,8)!=hash||le32(buf,16)!=bytes||hist_hash(&buf[..24])!=hist_u64(buf,24){return None;}
 let total=le32(buf,20);if total>bytes/40{return None;}
 let mut start=0;
 while start<total{
  let n=cache_read(hash,start/CACHE_N as u32,buf)? as u32;
  if n!=(total-start).min(CACHE_N as u32){return None;}start+=n;
 }
 Some(total)
}
#[inline(never)]
fn cache_rebuild(hash:u64,bytes:u32,mut count:usize,mut overflow:bool,wire:&mut [u8],chunk:&mut [u8],plan:HistoryPlan)->(u32,bool){
 let mut total=0u32;let mut ok=true;
 loop{
  if count==0{break;}
  wire[..8].copy_from_slice(b"RBCBLK02");wire[8..16].copy_from_slice(&hash.to_le_bytes());
  wire[16..20].copy_from_slice(&(total/CACHE_N as u32).to_le_bytes());wire[20..24].copy_from_slice(&(count as u32).to_le_bytes());
  let end=cache_row(count);let check=hist_hash(&wire[..end]);wire[end..end+8].copy_from_slice(&check.to_le_bytes());
  if ok{ok=app_write(cache_block_name(total/CACHE_N as u32).get(),&wire[..end+8]);}
  total=total.saturating_add(count as u32);
  if !overflow{break;}
  let after:[u8;32]=wire[cache_row(count-1)..cache_row(count-1)+32].try_into().unwrap();
  count=0;overflow=false;
  let fp=history_scan(plan,chunk,true,&mut |line,k|{
   if matches!(k,2|7){if let Some(id)=aggregate_doc(line){if id>after.as_slice(){cache_add(wire,&mut count,&mut overflow,id,field_count(line,b"seconds").unwrap_or(0),line);}}}
   else if k==0{if let Some((id,secs,_,_))=session_meta(line){if id>after.as_slice(){if let Some(tracked)=session_tracked(line,secs){cache_add(wire,&mut count,&mut overflow,id,tracked,line);}}}}
  });
  if fp!=Some((hash,bytes)){return (total,false);}
 }
 if ok{
  let mut meta=[0u8;32];meta[..8].copy_from_slice(b"RBCMETA2");meta[8..16].copy_from_slice(&hash.to_le_bytes());
  meta[16..20].copy_from_slice(&bytes.to_le_bytes());meta[20..24].copy_from_slice(&total.to_le_bytes());
  let h=hist_hash(&meta[..24]);meta[24..].copy_from_slice(&h.to_le_bytes());
  ok=app_write(CACHE_META,&meta);
 }
 (total,ok)
}
#[inline(never)]
fn cached_books_page(st:&Stats,offset:u32,out:&mut [LogBook;2],scratch:&mut [u8])->Option<usize>{
 if offset>=st.book_count{return Some(0);}
 if st.stock_cache==0{return None;}
 let n=cache_read(st.stock_hash,offset/CACHE_N as u32,scratch)?;
 let first=offset as usize%CACHE_N;
 if first>=n{return None;}
 let count=(n-first).min(2).min((st.book_count-offset) as usize);
 for i in 0..count{
  let a=cache_row(first+i);let b=&mut out[i];b.id.copy_from_slice(&scratch[a..a+32]);
  b.title.copy_from_slice(&scratch[a+32..a+112]);b.len=scratch[a+112];b.progress=le32(scratch,a+116) as i32;b.seconds=le32(scratch,a+120);
 }
 Some(count)
}

#[inline(never)]
fn cache_finished(st:&Stats,scratch:&mut [u8])->u32{
 if st.stock_cache==0{return MISSING_STAT;}
 let mut total=0;let mut i=0;
 while i*(CACHE_N as u32)<st.book_count{
  let Some(n)=cache_read(st.stock_hash,i,scratch)else{return MISSING_STAT;};
  for j in 0..n{total+=u32::from(scratch[cache_row(j)+113]!=0);}
  i+=1;
 }
 total
}
