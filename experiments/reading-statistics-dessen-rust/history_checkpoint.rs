// Validate the entire transaction before replaying any historical aggregates.
// A replacement baseline supersedes the preceding raw sessions. An import
// is additive. No transaction data is applied on checksum/count failure.
#[derive(Clone,Copy)]
struct HistoryPlan{begin:u32,end:u32,kind:u8,book_rows:u32}
impl HistoryPlan{
 const fn empty()->Self{Self{begin:0,end:0,kind:0,book_rows:0}}
}
fn aggregate_kind(line:&[u8])->u8{
 match session_string(line,b"type"){
  Some(b"rc-baseline-begin")=>1,Some(b"rc-baseline-total")=>2,Some(b"rc-baseline-day")=>3,Some(b"rc-baseline-week")=>4,Some(b"rc-baseline-end")=>5,
  Some(b"rc-import-begin")=>6,Some(b"rc-import-total")=>7,Some(b"rc-import-day")=>8,Some(b"rc-import-week")=>9,Some(b"rc-import-end")=>10,_=>0
 }
}
fn field_count(line:&[u8],key:&[u8])->Option<u32>{
 session_num(line,key).filter(|v|*v>=0).map(|v|v.min(u32::MAX as i64) as u32)
}
fn aggregate_doc(line:&[u8])->Option<&[u8]>{
 session_string(line,b"doc").filter(|v|v.len()==32&&v.iter().all(|b|b.is_ascii_hexdigit()))
}
fn aggregate_global(line:&[u8])->bool{
 session_field(line,b"doc").map_or(true,|v|v.starts_with(b"null"))
}
fn aggregate_day(line:&[u8])->Option<u32>{field_count(line,b"day").filter(|v|(10957..=47482).contains(v))}
fn aggregate_periods(line:&[u8])->Option<[u32;4]>{
 let mut raw=session_field(line,b"periods")?;
 if raw.first()!=Some(&b'['){return None;}raw=&raw[1..];
 let mut out=[0;4];
 for (i,v) in out.iter_mut().enumerate(){
  while raw.first().map_or(false,|b|b.is_ascii_whitespace()){raw=&raw[1..];}
  let mut n=0u32;let mut len=0;
  while raw.get(len).map_or(false,|b|b.is_ascii_digit()){n=n.checked_mul(10)?.checked_add((raw[len]-b'0')as u32)?;len+=1;}
  if len==0{return None;}*v=n;raw=&raw[len..];
  while raw.first().map_or(false,|b|b.is_ascii_whitespace()){raw=&raw[1..];}
  if raw.first()!=Some(&(if i==3{b']'}else{b','})){return None;}raw=&raw[1..];
 }
 Some(out)
}
fn aggregate_valid(line:&[u8],kind:u8)->bool{
 if !aggregate_global(line)&&aggregate_doc(line).is_none(){return false;}
 match kind{2|7=>field_count(line,b"seconds").is_some()&&field_count(line,b"sessions").is_some()&&aggregate_periods(line).is_some(),
  3|8=>aggregate_day(line).is_some()&&field_count(line,b"seconds").is_some(),
  4|9=>aggregate_day(line).is_some()&&aggregate_periods(line).is_some(),_=>false}
}
struct HistoryValidation{plan:HistoryPlan,pending:u8,begin:u32,remaining:u32,hash:u32,global:bool,bad:bool,line:u32,book_rows:u32,ids:SessionIds}
impl HistoryValidation{
 fn new()->Self{Self{plan:HistoryPlan::empty(),pending:0,begin:0,remaining:0,hash:0,global:false,bad:false,line:0,book_rows:0,ids:SessionIds::new()}}
 // Returns whether this row is an ordinary session outside a transaction.
 fn visit(&mut self,line:&[u8])->bool{
  self.line+=1;let kind=aggregate_kind(line);
  if kind==1||kind==6{
   if self.pending!=0{self.bad=true;return false;}
   self.pending=kind;self.begin=self.line;self.remaining=field_count(line,b"records").unwrap_or(0);
   let source=field_count(line,b"source").unwrap_or(0);
   self.bad=self.plan.kind!=0||session_num(line,b"v")!=Some(1)||!(1..=800000).contains(&self.remaining)||(kind==6&&!(1..=2).contains(&source));
   self.hash=if kind==6{(2166136261u32^source).wrapping_mul(16777619)}else{2166136261};self.global=false;self.book_rows=0;self.ids.len=0;self.ids.overflow=false;return false;
  }
  if self.pending!=0{
   if kind==self.pending+4{
    if !self.bad&&self.remaining==0&&self.global&&session_num(line,b"hash")==Some(self.hash as i64){
     self.plan=HistoryPlan{begin:self.begin,end:self.line,kind:self.pending,book_rows:if self.ids.overflow{self.book_rows}else{0}};
    }
    self.pending=0;return false;
   }
   if self.remaining==0{self.bad=true;}else{self.remaining-=1;}
   for b in line.iter().chain(core::iter::once(&b'\n')){self.hash=(self.hash^*b as u32).wrapping_mul(16777619);}
   if kind<=self.pending||kind>=self.pending+4||!aggregate_valid(line,kind){self.bad=true;}
   if matches!(kind,2|7){
    if aggregate_global(line){if self.global{self.bad=true;}self.global=true;}
    else if let Some(id)=aggregate_doc(line){
     self.book_rows+=1;
     if self.ids.ids[..self.ids.len].iter().any(|v|v.as_slice()==id){self.bad=true;}
     self.ids.insert(id,None);
    }
   }
   return false;
  }
  kind==0
 }
}
// Replay only the validated range and ordinary sessions outside transactions.
#[inline(never)]
fn history_scan(plan:HistoryPlan,chunk:&mut [u8],fingerprint:bool,visit:&mut dyn FnMut(&[u8],u8))->Option<(u64,u32)>{
 let mut pos=0u32;let mut pending=0u8;
 session_scan(chunk,fingerprint,&mut |line|{
  pos+=1;let k=aggregate_kind(line);
  if plan.kind==1&&pos<plan.begin{return;}
  if plan.kind!=0&&pos>plan.begin&&pos<plan.end{visit(line,k);return;}
  if k==1||k==6{if pending==0{pending=k;}return;}
  if pending!=0{if k==pending+4{pending=0;}return;}
  if k==0{visit(line,0);}
 })
}
fn session_tracked(line:&[u8],secs:u32)->Option<u32>{
 match session_num(line,b"v"){
  Some(2)=>field_count(line,b"tracked_secs").filter(|v|*v>=secs&&*v<=604800).filter(|_|field_count(line,b"turns").is_some()),
  None|Some(1)=>Some(secs),_=>None
 }
}


// Large transactions need more than the first bounded ID batch to rule out
// duplicates. This work happens only during startup, never during navigation.
fn history_unique(plan:HistoryPlan,chunk:&mut [u8])->bool{
 if plan.book_rows==0{return true;}
 let mut batch=SessionIds::new();let mut after=None;let mut total=0;
 loop{
  batch.len=0;batch.overflow=false;
  if history_scan(plan,chunk,false,&mut |line,k|{if matches!(k,2|7){if let Some(id)=aggregate_doc(line){batch.insert(id,after.as_ref());}}}).is_none(){return false;}
  total+=batch.len as u32;
  if !batch.overflow{return total==plan.book_rows;}
  after=Some(batch.ids[batch.len-1]);
 }
}
