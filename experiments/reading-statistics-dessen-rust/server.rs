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
        let mut path = [0u8; 192];
        let n = dsn_fs_app_dir(&mut path);
        let file=if self.standard{STANDARD_CACHE_FILE}else{STATS_CACHE_FILE};
        if n <= 0 || n as usize + file.len() > path.len() { return; }
        let end = n as usize;
        path[end..end + file.len()].copy_from_slice(file);
        let size = dsn_fs_read(&path[..end + file.len()], response);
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
        if let (Some(total_seconds), Some(month_seconds), Some(month_active_days), Some(current_streak),
            Some(books), Some(sessions), Some(page_turns),
            Some(best_day_seconds), Some(daily_average_seconds)) = (
            json_u32(payload, b"total_seconds"), json_u32(payload, b"month_seconds"), json_u32(payload, b"month_active_days"),
            json_u32(payload, b"current_streak"), json_u32(payload, b"books"),
            json_u32(payload, b"sessions"), json_u32(payload, b"page_turns"),
            json_u32(payload, b"best_day_seconds"), json_u32(payload, b"daily_average_seconds")
        ) {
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
        let fields: [(&[u8], u32); 12] = [
            (b"total_seconds",self.total_seconds),(b"month_seconds",self.month_seconds),
            (b"month_active_days",self.month_active_days),(b"current_streak",self.current_streak),
            (b"books",self.books),(b"sessions",self.sessions),(b"page_turns",self.page_turns),
            (b"best_day_seconds",self.best_day_seconds),(b"daily_average_seconds",self.daily_average_seconds),
            (b"synced_at",self.last_synced),(b"fetched_at",self.last_synced),(b"calendar_version",u32::from(self.calendar_supported))];
        for (name,value) in fields {
            writer.field(name,value as u64);
        }
        writer.raw(b"}");
        let Some(used)=writer.finish() else{return;};
        let mut path=[0u8;192];
        let n=StatsSettings::path(&mut path,STATS_CACHE_FILE);
        if n!=0 {let _=dsn_fs_write(&path[..n],&output[..used]);}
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
        if pairing.authorized(CALENDAR_HEAD,scratch,false)!=Ok(CALENDAR_BYTES) ||
            !valid_calendar(&scratch[..CALENDAR_BYTES]) {return;}
        scratch[CALENDAR_BYTES..CALENDAR_BYTES+8].copy_from_slice(&hist_hash(&pairing.access_token).to_le_bytes());
        let hash=hist_hash(&scratch[..CALENDAR_BYTES+8]);
        scratch[CALENDAR_BYTES+8..CALENDAR_BYTES+16].copy_from_slice(&hash.to_le_bytes());
        let mut path=[0u8;192];
        let n=StatsSettings::path(&mut path,CALENDAR_CACHE_FILE);
        if n!=0 {let _=dsn_fs_write(&path[..n],&scratch[..CALENDAR_BYTES+16]);}
    }
    #[inline(never)]
    fn fetch(&mut self, pairing: &Pairing, response: &mut [u8]) -> bool {
        self.attempted = true;
        self.attempts = self.attempts.saturating_add(1);
        if pairing.phase != PairPhase::Paired { return false; }
        if let Ok(n) = pairing.authorized(OVERVIEW_HEAD, response, false) {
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
    let mut path=[0u8;192];
    let n=StatsSettings::path(&mut path,CALENDAR_CACHE_FILE);
    if n==0 || dsn_fs_read(&path[..n],&mut scratch[..CALENDAR_BYTES+16])!=(CALENDAR_BYTES+16) as i32 {return 0;}
    if valid_calendar(&scratch[..CALENDAR_BYTES]) &&
        hist_u64(scratch,CALENDAR_BYTES)==hist_hash(&pairing.access_token) &&
        hist_u64(scratch,CALENDAR_BYTES+8)==hist_hash(&scratch[..CALENDAR_BYTES+8]) {CALENDAR_BYTES} else {0}
}