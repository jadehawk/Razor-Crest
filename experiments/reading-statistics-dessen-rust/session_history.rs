// CrossPoint session log provider. Read-only, bounded streaming; no native
// binary records are combined with these sessions.
const SESSION_LOG: &[u8] = b"/.crosspoint/reading_sessions.jsonl";
#[derive(Clone, Copy)]
struct LogBook { id: [u8; 32], title: [u8; 80], len: u8, progress: i32, seconds:u32 }
const EMPTY_LOG_BOOK: LogBook = LogBook { id: [0;32], title: [0;80], len: 0, progress: -1, seconds:0 };


// Read complete lines only; skip corrupt, oversized and truncated records.
#[inline(never)]
fn session_lines(chunk: &mut [u8], visit: &mut dyn FnMut(&[u8])) {
    let _=session_scan(chunk,false,visit);
}
// Fingerprint the exact bytes (including incomplete lines) during the existing
// startup scan, not a separate read. An I/O error never validates a cache.
#[inline(never)]
fn session_scan(chunk: &mut [u8], fingerprint:bool, visit: &mut dyn FnMut(&[u8])) -> Option<(u64,u32)> {
    let mut hash=HASH_INIT;
    // Larger reads amortize the native open/seek/close syscall. Only records
    // crossing a chunk boundary need copying into the carry buffer.
    let (line, chunk) = chunk.split_at_mut(512);
    let (mut offset, mut len, mut overflow) = (0u32, 0usize, false);
    loop {
        let n = dsn_fs_read_at(SESSION_LOG, offset, chunk);
        if n==0{return Some((hash,offset));}
        if n<0||n as usize>chunk.len(){return None;}
        let bytes = &chunk[..n as usize];
        if fingerprint{for &b in bytes{hash=(hash^b as u64).wrapping_mul(1099511628211);}}
        let mut begin = 0;
        for (i, &b) in bytes.iter().enumerate() {
            if b != b'\n' { continue; }
            let part = &bytes[begin..i];
            if !overflow && len + part.len() <= line.len() {
                if len == 0 {
                    if !part.is_empty() { visit(part); }
                } else {
                    line[len..len + part.len()].copy_from_slice(part);
                    visit(&line[..len + part.len()]);
                }
            }
            begin = i + 1;
            len = 0; overflow = false;
        }
        let tail = &bytes[begin..];
        if !overflow && len + tail.len() <= line.len() {
            line[len..len + tail.len()].copy_from_slice(tail);
            len += tail.len();
        } else { overflow = true; }
        let next = offset.checked_add(n as u32)?;
        offset = next;
    }
}

// Field lookup skips quoted strings (including escaped quotes), so a title
// containing a field name cannot masquerade as a numeric field.
#[inline(never)]
fn session_field<'a>(line: &'a [u8], key: &[u8]) -> Option<&'a [u8]> {
    let mut i = 0;
    while i < line.len() {
        if line[i] != b'"' { i += 1; continue; }
        let start = i + 1; i = start;
        while i < line.len() && line[i] != b'"' {
            i += if line[i] == b'\\' { 2 } else { 1 };
        }
        if i >= line.len() { return None; }
        let end = i; i += 1;
        if &line[start..end] != key { continue; }
        while i < line.len() && line[i].is_ascii_whitespace() { i += 1; }
        if line.get(i) != Some(&b':') { continue; }
        i += 1;
        while i < line.len() && line[i].is_ascii_whitespace() { i += 1; }
        return Some(&line[i..]);
    }
    None
}
#[inline(never)]
fn session_num(line: &[u8], key: &[u8]) -> Option<i64> {
    let raw = session_field(line, key)?;
    let neg = raw.first() == Some(&b'-');
    let mut n = 0i64; let mut i = neg as usize;
    while i < raw.len() && raw[i].is_ascii_digit() {
        n = n.checked_mul(10)?.checked_add((raw[i]-b'0') as i64)?; i += 1;
    }
    if i == neg as usize || !matches!(raw.get(i), Some(b',' | b'}' | b' ' | b'\r' | b'\t' | b'\n')) { return None; }
    Some(if neg { -n } else { n })
}
#[inline(never)]
fn session_string<'a>(line: &'a [u8], key: &[u8]) -> Option<&'a [u8]> {
    let raw = session_field(line, key)?;
    if raw.first() != Some(&b'"') { return None; }
    let mut i = 1;
    while i < raw.len() {
        if raw[i] == b'"' { return Some(&raw[1..i]); }
        i += if raw[i] == b'\\' { 2 } else { 1 };
    }
    None
}
#[inline(never)]
fn session_meta(line: &[u8]) -> Option<(&[u8], u32, i64, i64)> {
    if line.first() != Some(&b'{') || !line.ends_with(b"}") { return None; }
    if let Some(kind)=session_string(line,b"type") { if kind!=b"session" { return None; } }
    let id = session_string(line, b"doc")?;
    if id.len()!=32 || !id.iter().all(|b| b.is_ascii_hexdigit()) { return None; }
    let secs = session_num(line,b"secs")?;
    if !(10..=604800).contains(&secs) { return None; }
    let start = session_num(line,b"start").unwrap_or(0);
    let tz = session_num(line,b"tz").filter(|v| (-720..=840).contains(v));
    Some((id, secs as u32, if tz.is_some() {start} else {0}, tz.unwrap_or(0)))
}
fn valid_epoch(t: i64) -> bool { (946684800..=4102444799).contains(&t) }
// Count exact document IDs using bounded sorted batches. Most libraries
// finish in the first scan; very large libraries retain exact counts.
const ID_BATCH: usize = 8;
struct SessionIds {
    ids: [[u8; 32]; ID_BATCH],
    len: usize,
    overflow: bool,
}
impl SessionIds {
    fn new() -> Self { Self { ids: [[0;32];ID_BATCH], len: 0, overflow: false } }
    fn insert(&mut self, id: &[u8], after: Option<&[u8;32]>) {
        if after.map_or(false, |a| id <= a.as_slice()) { return; }
        let pos = self.ids[..self.len].iter().position(|a| a.as_slice() >= id).unwrap_or(self.len);
        if pos < self.len && self.ids[pos].as_slice() == id { return; }
        if self.len == ID_BATCH { self.overflow = true; }
        if pos == ID_BATCH { return; }
        if self.len < ID_BATCH { self.len += 1; }
        for i in (pos+1..self.len).rev(){self.ids[i]=self.ids[i-1];}
        self.ids[pos].copy_from_slice(id);
    }
}
// Aggregate ordinary rows and validated checkpoint book totals.
fn inventory_row(line:&[u8],kind:u8,path:&[u8],latest:&mut (i64,i64),current_id:&mut [u8;32],wire:&mut [u8],count:&mut usize,overflow:&mut bool){
 if matches!(kind,2|7){
  if aggregate_global(line){if let Some(day)=field_count(line,b"latest").filter(|d|(10957..=47482).contains(d)){let t=day as i64*86400;if t>latest.0{*latest=(t,0);}}}
  else if let Some(id)=aggregate_doc(line){cache_add(wire,count,overflow,id,field_count(line,b"seconds").unwrap_or(0),line);}
 }else if kind==0{
  if let Some((id,secs,start,tz))=session_meta(line){
   let Some(tracked)=session_tracked(line,secs)else{return;};
   if valid_epoch(start)&&start>latest.0{*latest=(start,tz);}
   if path.first()==Some(&b'/')&&session_string(line,b"path")==Some(path){current_id.copy_from_slice(id);}
   cache_add(wire,count,overflow,id,tracked,line);
  }
 }
}
#[inline(never)]
fn session_inventory(path:&[u8],chunk:&mut [u8],wire:&mut [u8])->((i64,i64),[u8;32],u32,u64,u8,HistoryPlan){
 let mut latest=(0,0);let mut current_id=[0u8;32];let mut count=0;let mut overflow=false;
 let mut validation=HistoryValidation::new();
 let fp=session_scan(chunk,true,&mut |line|{
  if validation.visit(line){inventory_row(line,0,path,&mut latest,&mut current_id,wire,&mut count,&mut overflow);}
 });
 let plan=if history_unique(validation.plan,chunk){validation.plan}else{HistoryPlan::empty()};
 let Some((hash,bytes))=fp else{return (latest,current_id,0,0,0,plan);};
 let cached=cache_valid(hash,bytes,chunk);
 if plan.kind!=0{
  latest=(0,0);count=0;overflow=false;
  // Keep a known path identity from the superseded raw prefix for Current Book.
  let fp2=history_scan(plan,chunk,true,&mut |line,k|inventory_row(line,k,path,&mut latest,&mut current_id,wire,&mut count,&mut overflow));
  if fp2!=Some((hash,bytes)){return (latest,current_id,0,0,0,plan);}
 }
 if let Some(total)=cached{return (latest,current_id,total,hash,1,plan);}
 let(total,ok)=cache_rebuild(hash,bytes,count,overflow,wire,chunk,plan);
 (latest,current_id,total,hash,if ok{2}else{0},plan)
}
fn civil_from_days(day: u32) -> (u32,u32,u32) {
    let z=day+719468; let era=z/146097; let doe=z%146097;
    let yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    let y=yoe+era*400; let doy=doe-(365*yoe+yoe/4-yoe/100);
    let mp=(5*doy+2)/153; let d=doy-(153*mp+2)/5+1;
    let m=if mp<10 {mp+3} else {mp-9};
    (y+u32::from(m<=2),m,d)
}
fn log_period(local: u32) -> usize {
    match (local%86400)/3600 {6..=11=>0,12..=16=>1,17..=20=>2,_=>3}
}
#[inline(never)]
fn load_sessions(st: &mut Stats, path: &[u8], current_id: &[u8;32], chunk: &mut [u8], days:&mut [u8], plan:HistoryPlan) -> Current {
    let mut current=Current {found:false,secs:0,sessions:0,turns:0,active:0,periods:[0;4]};
    let mut current_days=[0u8; (DAYS+7)/8];
    days.fill(0);

    let _=history_scan(plan,chunk,false,&mut |line,kind|{
        if kind!=0{
            let global=aggregate_global(line);
            let selected=!global&&aggregate_doc(line)==Some(current_id.as_slice());
            if matches!(kind,2|7){
                let secs=field_count(line,b"seconds").unwrap_or(0);let sessions=field_count(line,b"sessions").unwrap_or(0);let periods=aggregate_periods(line).unwrap_or([0;4]);
                if global{st.total=st.total.saturating_add(secs);st.sessions=st.sessions.saturating_add(sessions);for i in 0..4{st.hour[i]=st.hour[i].saturating_add(periods[i]);}}
                if selected{current.found=true;current.secs=current.secs.saturating_add(secs);current.sessions=current.sessions.saturating_add(sessions);for i in 0..4{current.periods[i]=current.periods[i].saturating_add(periods[i]);}}
            }else if let Some(day)=aggregate_day(line){
                if day<=st.end&&st.end-day<DAYS as u32{
                    let pos=DAYS-1-(st.end-day)as usize;
                    if matches!(kind,3|8){let secs=field_count(line,b"seconds").unwrap_or(0);if global{add_day(days,pos,secs);}if selected&&secs>0{current_days[pos/8]|=1<<(pos%8);}}
                    else if global&&st.end-day<7{let periods=aggregate_periods(line).unwrap_or([0;4]);for i in 0..4{st.week_hour[i]=st.week_hour[i].saturating_add(periods[i]);}}
                }
            }
            return;
        }
        let Some((id,secs,start,tz))=session_meta(line) else {return;};
        let Some(tracked)=session_tracked(line,secs)else{return;};
        st.total=st.total.saturating_add(tracked);
        st.sessions=st.sessions.saturating_add(1);
        let is_current=path.first()==Some(&b'/') && (id==current_id || session_string(line,b"path")==Some(path));
        if is_current {current.found=true;current.secs=current.secs.saturating_add(tracked);current.sessions=current.sessions.saturating_add(1);}
        if !valid_epoch(start) {return;}
        // Validated epoch and timezone guarantee local time fits u32.
        let local=(start+tz*60) as u32;
        let day=(local/86400) as u32; let period=log_period(local);
        st.hour[period]=st.hour[period].saturating_add(secs);
        if is_current {current.periods[period]=current.periods[period].saturating_add(secs);}
        if day<=st.end && st.end-day<DAYS as u32 {
            let pos=DAYS-1-(st.end-day) as usize;
            add_day(days,pos,secs);
            if st.end-day<7 {st.week_hour[period]=st.week_hour[period].saturating_add(secs);}
            if is_current {current_days[pos/8]|=1<<(pos%8);}
        }
    });
    st.finish_days(days);
    current.active=current_days.iter().map(|v|v.count_ones()).sum();
    current
}
#[inline(never)]
fn add_day(days:&mut [u8],pos:usize,seconds:u32) {
    let n=pos*4;
    let value=le32(days,n).saturating_add(seconds);
    days[n..n+4].copy_from_slice(&value.to_le_bytes());
}
