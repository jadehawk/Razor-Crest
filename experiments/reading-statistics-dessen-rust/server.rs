// Compact account-wide server digest, read through a scoped device token.
// The cache belongs to the Dessen app, independent of legacy SD plugins.
const CALENDAR_CACHE_FILE: &[u8] = b"/server-calendar.bin";
const CALENDAR_HEAD: &[u8] = b"GET https://sync.techy-notes.com/api/device/calendar\nAuthorization: Bearer ";
const CALENDAR_BYTES: usize = 28 + DAYS*6;
const STATS_CACHE_FILE: &[u8] = b"/server-overview.json";
const BATCH_NO_SPACE: i32 = -7;
#[inline(never)]
fn refresh_stage(stage:&[u8])->bool {
    let _=app_write(b"/refresh-diagnostic",stage);
    false
}
const CALENDAR_RESPONSE_CAP: usize = CALENDAR_BYTES + 4;

fn batch_supported() -> bool { dsn_net_batch(b"", b"", &mut []) == 1 }

// Write a request descriptor and its authenticated HTTP head into existing
// scratch. The body is a separate syscall range, shared by all descriptors.
fn batch_head(plan:&mut [u8], pos:usize, prefix:&[u8], token:&[u8;72], body_len:usize, cap:usize)->usize {
    let head_len=prefix.len()+73;
    for (i,v) in [head_len,0,body_len,cap].iter().enumerate(){
        plan[pos+i*4..pos+i*4+4].copy_from_slice(&(*v as u32).to_le_bytes());
    }
    let start=pos+16;
    plan[start..start+prefix.len()].copy_from_slice(prefix);
    plan[start+prefix.len()..start+head_len-1].copy_from_slice(token);
    plan[start+head_len-1]=b'\n';
    start+head_len
}

#[inline(never)]
fn calendar_batch(pairing:&Pairing, first:&[u8], body_offset:usize, body_len:usize,
                  first_cap:usize, scratch:&mut [u8], response_cap:usize)->i32 {
    if pairing.standard() || pairing.phase!=PairPhase::Paired || !valid_token(&pairing.access_token){return -1;}
    let plan_len=4+32+first.len()+CALENDAR_HEAD.len()+146;
    if plan_len>scratch.len() || response_cap>scratch.len() ||
        body_offset>scratch.len() || body_len>scratch.len()-body_offset ||
        (body_len!=0 && body_offset<plan_len){return -1;}
    scratch[..4].copy_from_slice(&2u32.to_le_bytes());
    let pos=batch_head(scratch,4,first,&pairing.access_token,body_len,first_cap);
    let end=batch_head(scratch,pos,CALENDAR_HEAD,&pairing.access_token,0,CALENDAR_RESPONSE_CAP);
    // Firmware stages both inputs before publishing any response. Raw addresses
    // permit overlap without manufacturing aliased Rust slice references.
    let ptr=scratch.as_mut_ptr() as usize;
    unsafe{dsn_call6(DSN_SYS_NET_BATCH,ptr,end,ptr+body_offset,body_len,ptr,response_cap)}
}

#[derive(Clone,Copy)]
struct BatchRecord {code:i32,status:u16,start:usize,end:usize}
fn batch_record(data:&[u8],pos:usize)->Option<BatchRecord>{
    if pos>data.len() || data.len()-pos<4{return None;}
    let code=le32(data,pos) as i32;
    let pos=pos+4;
    if code<0{return Some(BatchRecord{code,status:0,start:pos,end:pos});}
    if data.len()-pos<4{return None;}
    let status=u16::from_be_bytes([data[pos],data[pos+1]]);
    let headers=u16::from_be_bytes([data[pos+2],data[pos+3]]) as usize;
    if headers>data.len()-pos-4 || code as usize>data.len()-pos-4-headers{return None;}
    let start=pos+4+headers;
    Some(BatchRecord{code,status,start,end:start+code as usize})
}
fn batch_pair(data:&[u8],used:i32)->Option<(BatchRecord,BatchRecord)>{
    if used<0 || used as usize>data.len(){return None;}
    let data=&data[..used as usize];
    let first=batch_record(data,0)?;
    let second=batch_record(data,first.end)?;
    (second.end==data.len()).then_some((first,second))
}
fn calendar_record_ok(record:BatchRecord,data:&[u8])->bool{
    record.status==200 && record.code==CALENDAR_BYTES as i32 && valid_calendar(&data[record.start..record.end])
}
// A failed request leaves the last account snapshot available.
#[inline(never)]
fn json_u32(json: &[u8], name: &[u8]) -> Option<u32> {
    let n = session_num(json, name)?;
    if n < 0 || n > u32::MAX as i64 { None } else { Some(n as u32) }
}

// Required metrics must all parse before the caller changes a cached snapshot.
#[inline(never)]
fn json_fields(payload: &[u8], keys: &[&[u8]], values: &mut [u32]) -> bool {
    for (key, value) in keys.iter().zip(values.iter_mut()) {
        let Some(n) = json_u32(payload, key) else { return false; };
        *value = n;
    }
    true
}
static OVERVIEW_KEYS: [&[u8]; 9] = [
    b"total_seconds", b"month_seconds", b"month_active_days", b"current_streak",
    b"books", b"sessions", b"page_turns", b"best_day_seconds", b"daily_average_seconds"
];
struct ServerOverall {
    calendar_supported: bool,
    book_stats_supported: bool,
    standard: bool,
    attempted: bool,
    attempts: u8,
    available: bool,
    last_synced: u32,
    icon_revealed: bool,
    total_seconds: u32,
    month_seconds: u32,
    month_active_days: u32,
    current_streak: u32,
    books: u32,
    sessions: u32,
    page_turns: u32,
    best_day_seconds: u32,
    daily_average_seconds: u32,
    longest_streak: u32,
    today_seconds: u32,
    #[cfg(not(universal))]
    books_finished:u32,
    finished_this_year:u32,
    finished_year:u32,
}
impl ServerOverall {
    #[inline(never)]
    fn new() -> Self {
        Self { calendar_supported: false, book_stats_supported:false, standard:false, attempted: false, attempts: 0, available: false, last_synced: 0, icon_revealed: false, total_seconds: 0, month_seconds: 0,
            month_active_days: 0, current_streak: 0, books: 0, sessions: 0,
            page_turns: 0, best_day_seconds: 0, daily_average_seconds: 0, longest_streak:MISSING_STAT, today_seconds:MISSING_STAT,#[cfg(not(universal))] books_finished:MISSING_STAT,finished_this_year:MISSING_STAT,finished_year:0 }
    }
    #[inline(never)]
    fn stale(&self, now: u32) -> bool {
        !self.available || (now >= 946_684_800 &&
            (self.last_synced < 946_684_800 || now.saturating_sub(self.last_synced) >= 43_200))
    }
    #[inline(never)]
    fn load_cached(&mut self, pairing:&Pairing, response: &mut [u8]) {
        self.standard=pairing.standard();
        self.attempted = true;
        self.available = false;
        let response = &mut response[..640];
        let file=if self.standard{STANDARD_CACHE_FILE}else{STATS_CACHE_FILE};
        let size = app_read(file,response);
        if size > 0 && size as usize <= response.len() {
            let data=&response[..size as usize];
            if self.standard {
                if standard_cache_scope(data)==Some(pairing.standard_scope){
                    self.total_seconds=le32(data,12);
                    self.month_seconds=le32(data,16);
                    self.month_active_days=le32(data,20);
                    self.current_streak=le32(data,24);
                    self.books=le32(data,28);
                    self.sessions=le32(data,32);
                    self.last_synced=le32(data,36);
                    if data.len()>=56{
                        self.longest_streak=le32(data,40);
                        self.today_seconds=le32(data,44);
                        if data.len()==64{self.finished_this_year=le32(data,48);self.finished_year=le32(data,52);}
                    }
                    self.available=true;
                }
            }else{self.parse_overview(data);}
        }
    }

    #[inline(never)]
    fn parse_overview(&mut self, payload: &[u8]) {
        if json_string(payload, b"source") != Some(b"server".as_slice()) { return; }
        let mut values = [0u32; 9];
        if json_fields(payload, &OVERVIEW_KEYS, &mut values) {
            let [total_seconds, month_seconds, month_active_days, current_streak,
                books, sessions, page_turns, best_day_seconds, daily_average_seconds] = values;
            self.calendar_supported = json_u32(payload,b"calendar_version")==Some(1);
            self.book_stats_supported=json_u32(payload,b"book_stats_version")==Some(2);
            self.last_synced = json_u32(payload, b"fetched_at").or_else(|| json_u32(payload, b"synced_at")).unwrap_or(0);
            self.total_seconds = total_seconds;
            self.month_seconds = month_seconds;
            self.month_active_days = month_active_days;
            self.current_streak = current_streak;
            self.books = books;
            self.sessions = sessions;
            self.page_turns = page_turns;
            self.best_day_seconds = best_day_seconds;
            self.daily_average_seconds = daily_average_seconds;
            self.today_seconds=json_u32(payload,b"today_seconds").filter(|&v|v<=month_seconds).unwrap_or(MISSING_STAT);
            #[cfg(not(universal))]
            {
                self.books_finished=json_u32(payload,b"books_finished").filter(|&v|v<=books).unwrap_or(MISSING_STAT);
                self.finished_year=json_u32(payload,b"finished_year").filter(|&v|(2000..=2099).contains(&v)).unwrap_or(0);
                self.finished_this_year=json_u32(payload,b"finished_this_year").filter(|&v|self.books_finished!=MISSING_STAT&&v<=self.books_finished&&self.finished_year!=0).unwrap_or(MISSING_STAT);
            }
            self.available = true;
        }
    }

    #[inline(never)]
    fn save_cache(&self, output: &mut [u8]) -> bool {

        let mut writer=HistoryJson::new(output);
        writer.raw(b"{\"source\":\"server\"");
        let values = [self.total_seconds,self.month_seconds,self.month_active_days,
            self.current_streak,self.books,self.sessions,self.page_turns,
            self.best_day_seconds,self.daily_average_seconds];
        for (name,value) in OVERVIEW_KEYS.iter().zip(values.iter()) {
            writer.field(name,*value as u64);
        }
        writer.field(b"synced_at",self.last_synced as u64);
        writer.field(b"fetched_at",self.last_synced as u64);
        writer.field(b"calendar_version",u64::from(self.calendar_supported));
        writer.field(b"book_stats_version",2*u64::from(self.book_stats_supported));
        if self.today_seconds!=MISSING_STAT{writer.field(b"today_seconds",self.today_seconds as u64);}
        #[cfg(not(universal))]
        {
            if self.books_finished!=MISSING_STAT{writer.field(b"books_finished",self.books_finished as u64);}
            if self.finished_this_year!=MISSING_STAT{
                writer.field(b"finished_this_year",self.finished_this_year as u64);
                writer.field(b"finished_year",self.finished_year as u64);
            }
        }
        writer.raw(b"}");
        let Some(used)=writer.finish() else{return false;};
        app_write(STATS_CACHE_FILE,&output[..used])
    }

    #[inline(never)]
    fn accept_overview(&mut self, pairing:&Pairing, payload: &mut [u8], size: usize) -> bool {
        self.attempted = true;
        // Both the standalone overview and the batch receipt contain the
        // same fixed overview fields. Retain a good cache on invalid input.
        let previous = self.available;
        self.available = false;
        self.parse_overview(&payload[..size]);
        if !self.available { self.available = previous; return refresh_stage(b"overview invalid"); }
        let now = dsn_time();
        if now >= 946_684_800 { self.last_synced = now; }
        // Credential migration must precede the cache write (host invalidation).
        bind_legacy_reader_token(&pairing.access_token);
        let saved=self.save_cache(payload);
        let _=refresh_stage(if saved{b"overview cached"}else{b"overview cache write failed"});
        saved
    }

    #[inline(never)]
    fn fetch_calendar(&self, pairing:&Pairing, scratch:&mut [u8]) {
        if pairing.standard() || !self.calendar_supported {return;}
        if pairing.authorized(CALENDAR_HEAD,scratch,None)!=Ok(CALENDAR_BYTES) {return;}
        self.store_calendar(pairing,scratch);
    }
    fn store_calendar(&self,pairing:&Pairing,scratch:&mut [u8]){
        if !self.calendar_supported || scratch.len()<CALENDAR_BYTES+16 || !valid_calendar(&scratch[..CALENDAR_BYTES]){return;}
        scratch[CALENDAR_BYTES..CALENDAR_BYTES+8].copy_from_slice(&hist_hash(&pairing.access_token).to_le_bytes());
        let hash=hist_hash(&scratch[..CALENDAR_BYTES+8]);
        scratch[CALENDAR_BYTES+8..CALENDAR_BYTES+16].copy_from_slice(&hash.to_le_bytes());
        let _=app_write(CALENDAR_CACHE_FILE,&scratch[..CALENDAR_BYTES+16]);
    }
    #[inline(never)]
    fn fetch_combined(&mut self,pairing:&Pairing,home:&mut Home,progress:&mut NetworkProgress)->bool{
        if !batch_supported(){return self.fetch_separately(pairing,&mut home.cover,progress);}
        self.attempted=true;
        self.attempts=self.attempts.saturating_add(1);
        if !progress.connect(){return refresh_stage(b"Wi-Fi failed");}
        let scratch=home.network_scratch();
        let cap=scratch.len();
        let used=calendar_batch(pairing,OVERVIEW_HEAD,0,0,HOME_REC_BYTES-8,scratch,cap);
        let Some((first,second))=batch_pair(scratch,used) else{
            let _=refresh_stage(b"batch framing invalid");
            return self.fetch_separately(pairing,&mut home.cover,progress);
        };
        pairing.reject_status(first.status);pairing.reject_status(second.status);
        if first.status!=200 || first.code<0 || first.code as usize>HOME_REC_BYTES{return refresh_stage(b"batch overview failed");}
        let calendar_ok=calendar_record_ok(second,scratch);
        scratch.copy_within(first.start..first.end,0);
        if calendar_ok{scratch.copy_within(second.start..second.end,HOME_REC_BYTES);}
        let ok=self.accept_overview(pairing,&mut home.rec,first.code as usize);
        if !ok && !pairing.rejected.get(){return self.fetch_separately(pairing,&mut home.cover,progress);}
        if ok && calendar_ok{self.store_calendar(pairing,&mut home.cover);}
        if ok && second.code==BATCH_NO_SPACE{self.fetch_calendar(pairing,&mut home.cover);}
        ok
    }
    #[inline(never)]
    fn fetch_separately(&mut self, pairing: &Pairing, response: &mut [u8], progress:&mut NetworkProgress) -> bool {
        let ok=self.fetch(pairing,response,progress);
        if ok {self.fetch_calendar(pairing,response);}
        ok
    }
    #[inline(never)]
    fn fetch(&mut self, pairing: &Pairing, response: &mut [u8], progress:&mut NetworkProgress) -> bool {
        self.attempted = true;
        self.attempts = self.attempts.saturating_add(1);
        if pairing.phase != PairPhase::Paired { return false; }
        if let Ok(n) = pairing.authorized(OVERVIEW_HEAD, response, Some(progress)) {
            let ok=self.accept_overview(pairing,response,n);
            // Calendar is refreshed once by the caller.
            return ok;
        }
        refresh_stage(b"overview request failed")
    }
}

#[inline(never)]
fn valid_calendar(data:&[u8])->bool {
    data.len()==CALENDAR_BYTES && &data[..4]==b"RCA1" &&
        (10957..=47482).contains(&le32(data,4)) && le32(data,8)<=1
}

#[inline(never)]
fn cached_calendar(pairing:&Pairing,scratch:&mut [u8])->usize {
    if pairing.standard(){return 0;}
    if app_read(CALENDAR_CACHE_FILE,&mut scratch[..CALENDAR_BYTES+16])!=(CALENDAR_BYTES+16) as i32 {return 0;}
    if valid_calendar(&scratch[..CALENDAR_BYTES]) &&
        hist_u64(scratch,CALENDAR_BYTES)==hist_hash(&pairing.access_token) &&
        hist_u64(scratch,CALENDAR_BYTES+8)==hist_hash(&scratch[..CALENDAR_BYTES+8]) {CALENDAR_BYTES} else {0}
}