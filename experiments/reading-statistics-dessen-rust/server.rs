// Compact account-wide server digest, read through a scoped device token.
// The cache belongs to the Dessen app, independent of legacy SD plugins.
const CALENDAR_CACHE_FILE: &[u8] = b"/server-calendar.bin";
const CALENDAR_HEAD: &[u8] = b"GET https://sync.techy-notes.com/api/device/calendar\nAuthorization: Bearer ";
const CALENDAR_BYTES: usize = 28 + DAYS*6;
const STATS_CACHE_FILE: &[u8] = b"/server-overview.json";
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
}
impl ServerOverall {
    #[inline(never)]
    fn new() -> Self {
        Self { calendar_supported: false, standard:false, attempted: false, attempts: 0, available: false, last_synced: 0, icon_revealed: false, total_seconds: 0, month_seconds: 0,
            month_active_days: 0, current_streak: 0, books: 0, sessions: 0,
            page_turns: 0, best_day_seconds: 0, daily_average_seconds: 0, longest_streak:MISSING_STAT, today_seconds:MISSING_STAT }
    }
    #[inline(never)]
    fn stale(&self, now: u32) -> bool {
        !self.available || (now >= 946_684_800 &&
            (self.last_synced < 946_684_800 || now.saturating_sub(self.last_synced) >= 86_400))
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
                    if data.len()==STANDARD_CACHE_BYTES{
                        self.longest_streak=le32(data,40);
                        self.today_seconds=le32(data,44);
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
            self.available = true;
        }
    }

    #[inline(never)]
    fn save_cache(&self, output: &mut [u8]) {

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
        writer.raw(b"}");
        let Some(used)=writer.finish() else{return;};
        let _=app_write(STATS_CACHE_FILE,&output[..used]);
    }

    #[inline(never)]
    fn accept_overview(&mut self, payload: &mut [u8], size: usize) -> bool {
        self.attempted = true;
        // Both the standalone overview and the batch receipt contain the
        // same fixed overview fields. Retain a good cache on invalid input.
        let previous = self.available;
        self.available = false;
        self.parse_overview(&payload[..size]);
        if !self.available { self.available = previous; return false; }
        let now = dsn_time();
        if now >= 946_684_800 { self.last_synced = now; }
        self.save_cache(payload);
        true
    }

    #[inline(never)]
    fn fetch_calendar(&self, pairing:&Pairing, scratch:&mut [u8]) {
        if pairing.standard() || !self.calendar_supported {return;}
        if pairing.authorized(CALENDAR_HEAD,scratch,None)!=Ok(CALENDAR_BYTES) ||
            !valid_calendar(&scratch[..CALENDAR_BYTES]) {return;}
        scratch[CALENDAR_BYTES..CALENDAR_BYTES+8].copy_from_slice(&hist_hash(&pairing.access_token).to_le_bytes());
        let hash=hist_hash(&scratch[..CALENDAR_BYTES+8]);
        scratch[CALENDAR_BYTES+8..CALENDAR_BYTES+16].copy_from_slice(&hash.to_le_bytes());
        let _=app_write(CALENDAR_CACHE_FILE,&scratch[..CALENDAR_BYTES+16]);
    }
    #[inline(never)]
    fn fetch(&mut self, pairing: &Pairing, response: &mut [u8], progress:&mut NetworkProgress) -> bool {
        self.attempted = true;
        self.attempts = self.attempts.saturating_add(1);
        if pairing.phase != PairPhase::Paired { return false; }
        if let Ok(n) = pairing.authorized(OVERVIEW_HEAD, response, Some(progress)) {
            let ok=self.accept_overview(response,n);
            // Calendar is refreshed once by the caller.
            return ok;
        }
        false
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