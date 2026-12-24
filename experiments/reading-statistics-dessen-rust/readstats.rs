// Razor-Crest native statistics for the first two Reading Statistics dashboard pages.
// Read-only JSONL history through the native provider or the stock-runtime scanner.
#![no_std]
#![allow(dead_code)]

use core::panic::PanicInfo;

#[panic_handler]
fn panic(_: &PanicInfo) -> ! {
    dsn_exit(1);
    loop {}
}

// Build labels in place instead of passing a 28-byte value through every
// formatting call. Keep the original bounded/truncating semantics.
macro_rules! label {
    (s($s:expr)) => { S::literal($s) };
    (n($n:expr)) => { S::number($n, b"") };
    (n($n:expr), s($s:expr)) => { S::number($n, $s) };
    ($($method:ident($arg:expr)),+ $(,)?) => {{
        let mut value = S::new();
        $(value.$method($arg);)+
        value
    }};
}

include!("build/dessen_compact.rs");
#[cfg(not(universal))]
include!("metalio_fonts.rs");
#[cfg(universal)]
use {native_dsn_text_box as dsn_text_box, native_dsn_measure_text as dsn_measure_text, native_dsn_line_height as dsn_line_height};
#[cfg(universal)]
fn metalio_fonts_active() -> bool { false }
include!("wide_math.rs");
include!("dashboard.rs"); // Device Statistics + Current Book.
include!("preview.rs"); // Local preview of the future server-wide Overall Statistics.
#[cfg(not(universal))]
include!("cached_cover.rs");
include!("bookhero.rs"); // Shared Current Book and Continue Reading hero card.
include!("pages.rs"); // Your Week and All Books.
include!("calendar.rs"); // Native-style Reading Calendar.
include!("sync.rs"); // Optional Techy-Notes device-code registration.
include!("qr.rs"); // Scannable QR with prefilled pairing link.
include!("settings.rs");
#[cfg(not(universal))]
include!("session_history.rs");
#[cfg(universal)]
include!("session_history_universal.rs");
#[cfg(not(universal))]
include!("book_cache.rs");
#[cfg(not(universal))]
include!("history_checkpoint.rs");
include!("native_history.rs");
include!("history_upload.rs");
include!("crosspoint_sync.rs");
#[cfg(not(universal))]
include!("server_books.rs");
include!("server.rs"); // Account-scoped server totals; local offline fallback.
fn next_page(page: i32, local_only: bool) -> i32 { match page { 5 if local_only => if cfg!(universal){1}else{9}, 9 => 1, 5 => 7, 7 => 0, 6 => 7, _ => page + 1 } }
fn prev_page(page: i32, local_only: bool) -> i32 { match page { 1 if local_only => if cfg!(universal){5}else{9}, 9 => 5, 0 => 7, 6 => 7, 7 => 5, _ => page - 1 } }

// sdk/dessen_abi.h
const BLACK: i32 = 1;
const LIGHT: i32 = 2;
const DARK: i32 = 3;
// Match the native StatsDashboardActivity's fixed-size typography instead of
// theme-scaled FreeInk Small/Body/Title font slots.
const SMALL: i32 = 3; // DSN_FONT_NOTOSANS_12 (labels, captions)
const BODY: i32 = 3;  // DSN_FONT_NOTOSANS_12 (body text)
const TITLE: i32 = 4; // DSN_FONT_NOTOSANS_14 (metric values)
const LARGE: i32 = 6; // DSN_FONT_NOTOSANS_18 (monthly total)
// App-private font roles, never passed to the Dessen host.
const COMPACT: i32 = 7; // 17 pt Metalio
const COMPACT_SMALL: i32 = 8; // 16 pt Metalio
// Older Dessen hosts clamp unsupported font IDs to Small. Use semantic fonts
// when the large fixed slot has exactly the same metrics as Small.
static mut SEMANTIC_FONTS:bool=false;
#[inline(always)]
fn app_font(font:i32)->i32 {
    if unsafe{SEMANTIC_FONTS} && font>=3 {(font-3).min(2)}else{font}
}
#[inline(never)]
fn init_fonts(){
    let small=dsn_line_height(0);
    let fixed=dsn_line_height(LARGE);
    unsafe{SEMANTIC_FONTS=small==fixed;}
}
const LEFT: i32 = 0;
const CENTER: i32 = 1;
const RIGHT: i32 = 2;
const BOLD: i32 = 1;
const ERR_UNAVAILABLE: i32 = -4;
const SIDEWAYS: u32 = 1 << 8; // Upstream Dessen Left/Right marker

const DAYS: usize = 53 * 7; // retained day history
const G: i32 = 18; // safe-area side gutter for narrow displays

// The book to continue: the first row of the recents shelf.
#[repr(C)]
struct Home {
    rec: [u8; 1100],        // "path\ttitle\tauthor\t..." (DSN_SHELF_RECORD_MAX)
    cover: [u8; 2304],      // {u16 w, u16 h} + 1-bit rows, from dsn_book_cover
    #[cfg(not(universal))]
    overlay_tail: [u8;4788], // Full-only PNG output capacity: 8192 bytes total
    f: [(usize, usize); 5], // path, title, author, progress, optional series
    percent: i32,           // 0..=100, or -1 if unknown
    cover_n: usize,
    shelf_index: u32,
}

// The two existing byte arrays are adjacent (repr(C), alignment 1).
// Reuse them for networking rather than adding guest memory. The exclusive
// borrow covers both arrays; their shelf/cover contents must be reloaded.
const HOME_REC_BYTES: usize = 1100;
const HOME_COVER_BYTES: usize = 2304;
const _: () = assert!(core::mem::offset_of!(Home, cover) == HOME_REC_BYTES);
#[cfg(not(universal))]
const _: () = assert!(core::mem::offset_of!(Home, overlay_tail) == HOME_REC_BYTES+HOME_COVER_BYTES);
impl Home {
    #[cfg(not(universal))]
    fn overlay_scratch(&mut self) -> &mut [u8] {
        unsafe { core::slice::from_raw_parts_mut(self as *mut Home as *mut u8, HOME_REC_BYTES+HOME_COVER_BYTES+4788) }
    }
    fn network_scratch(&mut self) -> &mut [u8] {
        unsafe { core::slice::from_raw_parts_mut(self as *mut Home as *mut u8,
            HOME_REC_BYTES + HOME_COVER_BYTES) }
    }
}

#[inline(never)]
fn shelf_fields(rec: &[u8]) -> Option<[(usize,usize);5]> {
    let mut fields=[(0,0);5];
    let (mut start,mut k)=(0,0);
    for (i,&c) in rec.iter().enumerate() {
        if c==b'\t' || c==b'\n' {
            if k<5 {fields[k]=(start,i);k+=1;}
            start=i+1;
            if c==b'\n' {
                return (k>=2 && rec.first()==Some(&b'/')).then_some(fields);
            }
        }
    }
    None
}

fn shelf_progress(field: &[u8], path: &[u8]) -> i32 {
    if !field.is_empty() && field.len() <= 3 && field.iter().all(u8::is_ascii_digit) {
        let mut value=0;
        for &b in field {value=value*10+(b-b'0') as i32;}
        if value<=100{return value;}
    }
    dsn_book_progress(path)
}

impl Home {
    fn field(&self, i: usize) -> &[u8] {
        &self.rec[self.f[i].0..self.f[i].1]
    }
    fn has_book(&self) -> bool {
        self.field(0).first() == Some(&b'/')
    }
    #[inline(never)]
    fn load(&mut self) {
        self.percent = -1;
        self.shelf_index=u32::MAX;
        for index in 0..10 {
            self.f = [(0,0);5];
            let n = dsn_recent_shelf(index, 1, &mut self.rec);
            if n <= 0 { break; }
            if let Some(fields)=shelf_fields(&self.rec[..(n as usize).min(self.rec.len())]) {
                self.f=fields;
                let p = shelf_progress(self.field(3), self.field(0));
                if (0..100).contains(&p) { self.percent=p; self.shelf_index=index; return; }
            }
        }
        self.f = [(0,0);5];
    }
    #[inline(never)]
    fn reload(&mut self) {
        self.f=[(0,0);5];
        if self.shelf_index==u32::MAX{return;}
        let n=dsn_recent_shelf(self.shelf_index,1,&mut self.rec);
        if n>0 && n as usize<=self.rec.len(){
            if let Some(fields)=shelf_fields(&self.rec[..n as usize]){self.f=fields;}
        }
    }
}

struct Stats {
    end: u32,         // local day number (days since 1970) of day[DAYS - 1]: today
    day: [u32; 31], // current month and last week only; older days are read on demand
    latest_secs:u32,
    latest_ago:u32,
    streak:u32,
    hour: [u32; 4],   // real native morning/afternoon/evening/night totals
    #[cfg(not(universal))]
    stock_hash:u64,
    #[cfg(not(universal))]
    stock_cache:u8,
    book_count: u32, // count of valid native per-book statistics records
    total: u32,
    sessions: u32,
    progress_bp: u32, // native qualified forward page turns
    err: i32,
    log_source: bool,
    native_stats: bool,
    books_limited: bool,
    week_hour: [u32; 4],
    date_known: bool,
    date_current: bool,
    owner: [u8;16],
}

#[inline(never)]
fn le32(data: &[u8], off: usize) -> u32 {
    u32::from_le_bytes(data[off..off+4].try_into().unwrap())
}
const DAY_BYTES:usize=DAYS*4;
impl Stats {
    #[inline(never)]
    fn finish_days(&mut self,days:&[u8]) {
        for i in 0..31 {self.day[i]=le32(days,(DAYS-31+i)*4);}
        for ago in 0..DAYS {
            let v=le32(days,(DAYS-1-ago)*4);
            if v>0 {self.latest_secs=v;self.latest_ago=ago as u32;break;}
        }
        let skip=usize::from(self.day[30]==0);
        self.streak=0;
        for ago in skip..DAYS {
            if le32(days,(DAYS-1-ago)*4)==0{break;}
            self.streak+=1;
        }
    }
}
// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm), y >= 1970.
fn days_from_civil(y: u32, m: u32, d: u32) -> u32 {
    let y = if m <= 2 { y - 1 } else { y };
    let (era, yoe) = (y / 400, y % 400);
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d - 1;
    era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468
}

// A tiny string builder for labels.
struct S {
    b: [u8; 24],
    n: usize,
}

impl S {
    #[inline(never)]
    fn literal(t: &[u8]) -> S {
        let mut s=S::new(); s.s(t); s
    }
    #[inline(never)]
    fn number(n:u32, suffix:&[u8]) -> S {
        let mut s=S::new(); s.n(n); s.s(suffix); s
    }
    fn new() -> S {
        S { b: [0; 24], n: 0 }
    }
    #[inline(never)]
    fn s(&mut self, t: &[u8]) {
        let n = t.len().min(self.b.len() - self.n);
        self.b[self.n..self.n+n].copy_from_slice(&t[..n]);
        self.n += n;
    }
    #[inline(never)]
    fn n(&mut self, mut v: u32) {
        let mut d = [0u8; 10];
        let mut i = d.len();
        loop {
            i -= 1;
            d[i] = b'0' + (v % 10) as u8;
            v /= 10;
            if v == 0 { break; }
        }
        self.s(&d[i..]);
    }
    fn get(&self) -> &[u8] {
        &self.b[..self.n]
    }
}

// "45m", "5h 45m", "123h"
#[inline(never)]
fn dur(secs: u32) -> S {
    let (h, m) = (secs / 3600, secs / 60 % 60);
    match h {
        0 => label!(n(m), s(b"m")),
        1..=99 => label!(n(h), s(b"h "), n(m), s(b"m")),
        _ => label!(n(h), s(b"h")),
    }
}

// No sessions means no meaningful average; retain seconds for short sessions.
#[inline(never)]
fn average_session(seconds: u32, sessions: u32) -> S {
    if sessions == 0 { return label!(s(b"--")); }
    let avg = seconds / sessions;
    if avg < 60 { label!(n(avg), s(b"s")) } else { dur(avg) }
}

#[inline(never)]
fn text(x: i32, y: i32, w: i32, h: i32, s: &[u8], font: i32, align: i32, flags: i32) {
    dsn_text_box(x, y, w, h, s, font, align, 1, flags);
}

// Use one measured compact face for all related Metalio captions.
fn compact_group_font(labels: &[&[u8]], width: i32, flags: i32) -> i32 {
    if !metalio_fonts_active() { return SMALL; }
    if labels.iter().all(|s| (dsn_measure_text(s, COMPACT, flags) >> 16) as i32 <= width) { COMPACT } else { COMPACT_SMALL }
}

// Same 14->12 fallback as the native dashboard when a metric is too wide.
// The ABI returns packed text width (high 16) and line height (low 16).
#[inline(never)]
fn metric_font(value: &[u8], primary: i32, fallback: i32, max_width: i32) -> i32 {
    let width = (dsn_measure_text(value, primary, BOLD) >> 16) as i32;
    if width <= max_width.max(0) { primary } else { fallback }
}

#[inline(never)]
fn hit(x:i32,y:i32,bounds:(i32,i32,i32,i32))->bool {
    let (bx,by,bw,bh)=bounds;
    x>=bx && x<bx+bw && y>=by && y<by+bh
}
impl Ui {
    #[inline(never)]
    fn modal_decision(&self,e:u32,label:&[u8],configured:bool)->u8 {
        match e&255 {
            1=>1,2=>2,
            5=>{
                let x=((e>>8)&0xfff) as i32;
                let y=((e>>20)&0xfff) as i32;
                let (yes,no,by,yw,nw,bh)=if configured{self.configured_sync_buttons()}else if label==b"Add History" || label==b"Transfer"{self.new_history_buttons(label)}else{self.overall_sync_confirmation_buttons(label)};
                if hit(x,y,(yes,by,yw,bh)){1}
                else if hit(x,y,(no,by,nw,bh)){2}
                else{0}
            },
            _=>0
        }
    }
}
struct Ui {
    w: i32,
    h: i32,
    #[cfg(not(universal))]
    overlay_size: (usize,usize),
    ls: i32, // line heights: small, body, title. Everything is sized from these,
    lb: i32, // so the layout scales with the board's fonts.
    lt: i32,
    touch: bool,
    buttons: bool,
    native_hint_height: i32,
    rich_books: bool,
    import_available: bool,
    sleep_render: bool,
}

include!("sleep.rs");
#[cfg(not(universal))]
include!("overlay.rs");
include!("book_filters.rs");

// Only one confirmation can be pending: the event loop consumes it before
// dispatching any other UI action.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Confirmation { None, Disconnect, HistoryUpload, Pairing, AutoSync, WebLogin, MonthSync }
// A confirmed operation runs to completion before another input is handled.
#[derive(Clone, Copy, PartialEq, Eq)]
enum NetworkWork { None, Disconnect, HistoryUpload, Pairing, WebLogin, MonthSync }

#[no_mangle]
pub extern "C" fn main() -> i32 {
    init_fonts();
    let mut st = Stats {
        end: 0,
        day: [0; 31], latest_secs:0, latest_ago:0, streak:0,
        hour: [0; 4],
        #[cfg(not(universal))]
        stock_hash:0,
        #[cfg(not(universal))]
        stock_cache:0,
        book_count: 0,
        total: 0,
        sessions: 0,
        progress_bp: 0,
        err: 0,
        log_source: true, native_stats: false, books_limited: false, week_hour: [0;4], date_known: false, date_current: false, owner:[0;16],
    };
    // dsn_clock_t: u16 year, month, day, ... in local time.
    // A host without the pairing poll timer cannot run our server workflow.
    // Unknown syscalls return a negative status on the original Dessen ABI.
    let local_only = dsn_timer_set(5000) != 0;
    let mut c = [0u8; 8];
    let mut year = if dsn_clock(&mut c) >= 0 { c[0] as u32 | (c[1] as u32) << 8 } else { 0 };
    let mut have_clock = year >= 2000 && (1..=12).contains(&c[2]) && (1..=31).contains(&c[3]);
    let mut session_probe = [0u8; 1];
    let have_sessions = dsn_fs_read_at(SESSION_LOG, 0, &mut session_probe) >= 0;

    // One invocation owns this buffer for its entire lifetime. Avoid moving
    // the 5 KiB Home value through the small guest stack.
    static mut HOME: Home = Home {
        rec: [0; 1100],
        f: [(0, 0); 5],
        percent: 0,
        cover: [0; 2304],
        #[cfg(not(universal))]
        overlay_tail:[0;4788],
        cover_n: 0,
        shelf_index: 0,
    };
    let home = unsafe { &mut *core::ptr::addr_of_mut!(HOME) };
    home.percent = -1;
    home.load();
    if have_sessions { loading_history(); }
    let anchor = if have_clock { days_from_civil(year,c[2] as u32,c[3] as u32) } else { 0 };
    let use_native = !local_only && native_available();
    let native_detail = if use_native {
        native_load(&mut st, &home.rec[home.f[0].0..home.f[0].1], anchor, &mut home.cover)
    } else { None };
    #[cfg(not(universal))]
    let (latest,current_id,book_count,hash,cache,plan)=if have_sessions&&!use_native{
        session_inventory(&home.rec[home.f[0].0..home.f[0].1],&mut home.cover,&mut home.overlay_tail[..2048])
    }else{((0,0),[0;32],0,0,0,HistoryPlan::empty())};
    #[cfg(not(universal))]
    if !use_native{st.book_count=book_count;st.stock_hash=hash;st.stock_cache=cache;}
    #[cfg(universal)]
    let (latest,current_id,book_count,has_baseline)=if have_sessions&&!use_native{
        session_inventory(&home.rec[home.f[0].0..home.f[0].1],&mut home.cover)
    }else{((0,0),[0;32],0,false)};
    #[cfg(universal)]
    {
        if has_baseline{st.err=ERR_UNAVAILABLE;}
        if !use_native&&!has_baseline{st.book_count=book_count;}
    }
    st.date_current = have_clock;
    if !have_clock && !st.native_stats {
        let now = dsn_time() as i64;
        if valid_epoch(now) {
            let (y,m,d) = civil_from_days((now + latest.1*60) as u32 / 86400);
            year=y; c[2]=m as u8; c[3]=d as u8;
            have_clock=true; st.date_current=true;
        } else if valid_epoch(latest.0) {
            let (y,m,d)=civil_from_days((latest.0+latest.1*60) as u32 / 86400);
            year=y;
            c[2]=m as u8; c[3]=d as u8; have_clock=true;
        }
    }
    if have_clock { st.end=days_from_civil(year,c[2] as u32,c[3] as u32); }
    if !have_clock && st.end >= 10957 {
        let (_,m,d)=civil_from_days(st.end);
        c[2]=m as u8; c[3]=d as u8; have_clock=true;
    }
    st.date_known=have_clock;

    let scr = dsn_screen();
    let mut device = [0u8; 24];
    let device_n = dsn_device(&mut device);
    #[cfg(not(universal))]
    init_metalio_fonts(&device, device_n);
    let touch = device_n >= 20 && device[18] != 0;
    let buttons = device_n >= 20 && device[19] != 0;
    let mut ui = Ui {
        w: (scr >> 16) as i32,
        h: (scr & 0xffff) as i32,
        #[cfg(not(universal))]
        overlay_size: overlay_device_dimensions((scr >> 16) as usize,(scr & 0xffff) as usize,&device,device_n),
        ls: dsn_line_height(SMALL),
        lb: dsn_line_height(BODY),
        lt: dsn_line_height(TITLE),
        touch,
        buttons,
        native_hint_height: (u16::from_le_bytes([device[22], device[23]]) as i32).min((scr & 0xffff) as i32),
        rich_books: !local_only && dsn_reading_stats_read(9, 0, &mut []) == 1,
        import_available: !local_only && dsn_reading_stats_read(10, 0, &mut []) == 1,
        sleep_render:false,
    };
    // The cover buffer is shared by the two mutually exclusive hero pages.
    let mut current_cover_loaded = false;

    // Retain the same bounded calendar totals calculated at launch.
    // No SD reads or JSON parsing are needed when paging the stock calendar.
    #[cfg(not(universal))]
    static mut STOCK_DAYS:[u8;DAY_BYTES]=[0;DAY_BYTES];
    #[cfg(not(universal))]
    let stock_days=unsafe{&mut *core::ptr::addr_of_mut!(STOCK_DAYS)};
    #[cfg(not(universal))]
    let detail = if let Some(detail) = native_detail { detail }
        else if !use_native { load_sessions(&mut st, &home.rec[home.f[0].0..home.f[0].1], &current_id, &mut home.cover, stock_days, plan) }
        else { Current {found:false,secs:0,sessions:0,turns:0,active:0,periods:[0;4]} };
    #[cfg(universal)]
    let detail = if let Some(detail)=native_detail {detail}
        else if !use_native&&!has_baseline {load_sessions(&mut st,&home.rec[home.f[0].0..home.f[0].1],&current_id,&mut home.cover)}
        else{Current{found:false,secs:0,sessions:0,turns:0,active:0,periods:[0;4]}};
    let month_day = if have_clock { c[3] as u32 } else { 0 };
    // One guest invocation owns this storage; avoid a large constructor copy on the stack.
    static mut CAROUSEL: BookCarousel = BookCarousel::new();
    let carousel = unsafe { &mut *core::ptr::addr_of_mut!(CAROUSEL) };
    if !local_only {carousel.load(&mut home.rec);}
    let mut carousel_record=!local_only;
    let native_scope=if local_only {0}else{standard_account_scope()};
    static mut SYNC_SERVER:[u8;160]=[0;160];
    let sync_url=unsafe{&mut *core::ptr::addr_of_mut!(SYNC_SERVER)};
    let sync_len=if native_scope!=0{configured_server(sync_url)}else{0};
    let sync_url=&sync_url[..sync_len];
    // Local compatibility must not read, invalidate or replace another reader's credentials.
    let mut pairing = if local_only {Pairing::empty()}else{Pairing::new(native_scope)};
    if !local_only {pairing.load_web_login(&mut home.cover);}
    let mut server = ServerOverall::new();
    if pairing.phase == PairPhase::Paired { server.load_cached(&pairing,&mut home.cover); }
    let mut page = if pairing.needs_repair() {6}else if pairing.phase == PairPhase::Paired { 0 } else { 1 };
    let mut settings = if local_only {StatsSettings{auto_fetch:false,sleep_page:0,save_failed:false}}else{StatsSettings::load()};
    let native_upload_supported = !local_only && history_supported();
    let mut confirm = Confirmation::None;
    let mut history_message: &[u8] = b"";
    let mut history_refresh = None;
    let mut approved_kind=0u8;
    let mut history_prompt=0u8; // 0 ordinary, 1 just paired, 2 new lifetime
    let mut history_preview=[0u32;2];

    let sleep_capture_supported = !local_only && dsn_screenshot(&[]) == 1;
    let mut choose_sleep=false;
    if settings.sleep_page>5 && sleep_capture_supported {
        if sleep_publish(false,0,&mut home.cover){settings.save_sleep(0);}
        else{settings.save_failed=true;}
    }
    let mut sleep_focus=settings.sleep_page.min(5);
    let mut capture_sleep = sleep_capture_supported && (1..=5).contains(&settings.sleep_page);
    if sleep_capture_supported && sleep_account_changed(pairing.scope()){
        // Root wallpaper has no app-aware firmware routing. Reconcile on launch
        // before using a potentially stale account snapshot.
        let restored=sleep_publish(false,0,&mut home.cover);
        if !pairing.standard(){server=ServerOverall::new();pairing.web_valid=false;if pairing.needs_repair(){clear_account_cache_preserving_history();}else{clear_account_cache();}}
        if !restored{settings.save_failed=true;capture_sleep=false;}
    }

    let mut was_paired = pairing.phase == PairPhase::Paired;
    let mut standard_requested=false;
    let mut work = if settings.auto_fetch &&
        pairing.phase == PairPhase::Paired && server.stale(dsn_time()) {NetworkWork::MonthSync}else{NetworkWork::None};
    let mut show_server_after_refresh = false;
    let mut settings_focus = 0u8;
    let mut previous_page = -1;
    let mut book_offset = 0u32;
    let mut book_selected=0u32;
    let mut book_confirm=false;
    let mut book_action=0u8;
    let mut book_filter=BookFilter::new();
    let manage_books=ui.rich_books && st.native_stats;
    let mut book_error=false;
    #[cfg(not(universal))]
    let mut selected_detail:Option<(Current,i32,bool)>=None;
    #[cfg(not(universal))]
    let mut home_doc:Option<[u8;16]>=None;
    #[cfg(not(universal))]
    let mut home_doc_checked=false;
    #[cfg(not(universal))]
    let mut home_combined:Option<(Current,i32)>=None;
    let mut calendar_all = true;
    let mut calendar_offset = 0u32; // months before the current month
    // Original hosts collapse front and side keys. Confirm selects a temporary
    // within-page mode on button-only boards; Back or Confirm leaves it.
    // 0: combined keys, 1: explicit browse, 2: separate axes.
    // Keep discovery session-local; a different host can reuse this SD card.
    let mut browse_mode=if local_only {0u8}else{2};
    loop {
        if pairing.recover_rejected(){
            server=ServerOverall::new();
            page=6;confirm=Confirmation::None;work=NetworkWork::None;
            show_server_after_refresh=false;history_refresh=None;history_message=b"";
            if sleep_capture_supported && !sleep_publish(false,0,&mut home.cover){settings.save_failed=true;}
            capture_sleep=false;
        }
        let paired = pairing.phase == PairPhase::Paired;
        let standard=pairing.standard();
        let mode=if standard{2}else if paired{1}else if native_scope!=0{3}else{0};
        let upload_supported=native_upload_supported && !standard;
        let server_calendar=paired && !standard;
        if !settings_visible(settings_focus,sleep_capture_supported,upload_supported,mode,manage_books,ui.import_available){settings_focus=settings_default(paired,upload_supported);}
        if paired && !was_paired {
            server = ServerOverall::new();
            // Initial account snapshot is part of successful pairing, independent of Auto Sync.
            show_server_after_refresh = true;
            if upload_supported && (st.total>0 || st.sessions>0) {
                work=NetworkWork::None;
                history_prompt=1;confirm=Confirmation::HistoryUpload;
            }else{work=NetworkWork::MonthSync;}
        }
        was_paired = paired;
        let first_page = if paired { 0 } else { 1 };
        if local_only && !(1..=5).contains(&page) && page!=9 {page=1;}
        #[cfg(not(universal))]
        if local_only && page==9 {
            let result=ui.overlay_editor(&st,&server,false,month_day,home.overlay_scratch(),true);
            home.reload();carousel_record=false;current_cover_loaded=false;book_filter.ready=false;
            if result==0{return 0;}
            page=if result<0{5}else{1};continue;
        }
        if page==6 && standard {page=7;}
        if page == 0 && first_page == 1 { page = 1; }
        if page == 7 && previous_page != 7 {
            settings_focus = if standard{2}else{settings_default(paired, upload_supported)};
        }
        if page!=5 {if previous_page==5 && manage_books {carousel.select(carousel.selected,&mut home.rec);carousel_record=true;} book_filter.ready=false;}
        if previous_page!=page && browse_mode==1 {browse_mode=0;}
        previous_page = page;
        #[cfg(not(universal))]
        let showing_detail=selected_detail.is_some();
        #[cfg(universal)]
        let showing_detail=false;
        let capture = !showing_detail && !book_error && !book_confirm && confirm == Confirmation::None && capture_sleep && work!=NetworkWork::MonthSync && work!=NetworkWork::HistoryUpload &&
            !choose_sleep;
        let restore_page=page;
        let restore_month=calendar_offset;
        if capture {
            ui.sleep_render=true;
            page=i32::from(settings.sleep_page.saturating_sub(1));
            if page==0 && (!paired || !server.available){page=1;}
            calendar_offset=0;
            current_cover_loaded=false;
        }
        if showing_detail {
            #[cfg(not(universal))]
            if let Some((selected,pct,combined))=selected_detail {
            let row=&home.rec[128..492];
            let title=&row[12..12+row[10].min(80) as usize];
            let series=&row[268..364];let series=&series[..series.iter().position(|&b|b==0).unwrap_or(series.len())];
            ui.book_stats_render(true,&home.cover[..home.cover_n],title,if book_filter.index(book_selected,st.book_count,&home.rec[..128])>=REMOTE{field_text(&row[92..140])}else{b""},series,pct,&selected,st.date_known,st.log_source&&!combined,combined);
            }
        } else if book_error {
            ui.network_dialog(5,b"Book unavailable",b"Cannot open book or save book list.",false,b"Continue");
        } else if book_confirm && book_action!=5 {
            ui.book_actions(&home.cover,book_action,book_filter.hidden);
        } else if book_confirm {
            let n=home.cover[10].min(80) as usize;
            ui.network_dialog(5,b"Open Book?",&home.cover[12..12+n],false,b"Continue");
        } else if choose_sleep {
            ui.sleep_picker(sleep_focus,paired);
        } else if work==NetworkWork::Disconnect || confirm == Confirmation::Disconnect {
            ui.sync_unpair_confirmation(work==NetworkWork::Disconnect);
        } else if work==NetworkWork::HistoryUpload {
            ui.network_progress(7,true,false);
        } else if confirm == Confirmation::HistoryUpload {
            ui.history_confirmation(history_prompt,&history_preview);
        } else if confirm == Confirmation::Pairing || work==NetworkWork::Pairing {
            ui.network_dialog(6, if work==NetworkWork::Pairing { b"Generating pairing code..." } else { b"Generate a pairing code?" },
                if work==NetworkWork::Pairing { b"Connecting to Wi-Fi. Please wait." } else { b"The reader will connect to Wi-Fi." }, work==NetworkWork::Pairing,b"Continue");
        } else if confirm == Confirmation::AutoSync {
            ui.network_dialog(7, b"Enable Auto Sync?", b"The reader will use Wi-Fi when server statistics need updating.", false,b"Continue");
        } else if confirm == Confirmation::WebLogin || work==NetworkWork::WebLogin {
            ui.network_dialog(6, if work==NetworkWork::WebLogin { b"Generating web login..." } else { b"Generate a web login?" },
                if work==NetworkWork::WebLogin { b"Connecting to Wi-Fi. Please wait." } else { b"The reader will connect to Wi-Fi." }, work==NetworkWork::WebLogin,b"Continue");
        } else if confirm == Confirmation::MonthSync {
            if standard_requested {ui.configured_confirmation(sync_url);}else if standard {ui.network_dialog(page,b"Refresh server statistics?",sync_url,false,b"Sync now");}else{ui.overall_sync_confirmation();}
        } else if work==NetworkWork::MonthSync {
            ui.network_progress(page,false,false);
        } else if page == 0 {
            current_cover_loaded = false;
            if !carousel_record {carousel.select(carousel.selected,&mut home.rec);carousel_record=true;}
            #[cfg(not(universal))]
            let doc=if paired && !standard && !ui.sleep_render && server.book_stats_supported && carousel.count>0 && book_cache_meta(pairing.scope()).is_some() {
                carousel.document(&home.rec,&mut home.cover)
            }else{None};
            #[cfg(not(universal))]
            let combined=doc.and_then(|id|cached_book(pairing.scope(),&id,&mut home.cover));
            #[cfg(not(universal))]
            let cover_key=doc.and_then(|id|cover_id_for_hash(pairing.scope(),&id,&mut home.cover)).map(|id|(pairing.scope(),id));
            #[cfg(universal)]
            let cover_key=None;
            #[cfg(universal)]
            let combined=None;
            ui.overall_preview(carousel, &home.rec, &server,
                               pairing.phase == PairPhase::Paired, &mut home.cover,sync_url,combined,cover_key);
        } else if page == 7 {
            ui.settings_page(&settings, &server, mode, settings_focus, sleep_capture_supported, upload_supported, history_message, history_refresh,manage_books,sync_url);
        } else if page == 6 {
            ui.sync_page(&pairing);
        } else if page <= 2 {
            if page == 2 && !current_cover_loaded {
                if carousel_record {home.reload();carousel_record=false;}
                home.cover_n=0;
                #[cfg(not(universal))]
                {home_combined=if paired && !standard && server.book_stats_supported && !ui.sleep_render && book_cache_meta(pairing.scope()).is_some() {
                    if !home_doc_checked{home_doc=logged_book_id(&home.rec[home.f[0].0..home.f[0].1],&mut home.cover);home_doc_checked=true;}
                    home_doc.and_then(|id|cached_book(pairing.scope(),&id,&mut home.cover))
                }else{None};}
                if home.has_book() {
                let cover_limit = ((ui.content_bottom() - (13 + ui.ls + ui.lt) - 33) * 35 / 100 - 20).clamp(40, 150);
                let (start, end) = home.f[0];
                #[cfg(not(universal))]
                let cached_n=if paired && !standard && !ui.sleep_render{home_doc.and_then(|id|cover_id_for_hash(pairing.scope(),&id,&mut home.cover)).map_or(0,|id|server_cover(pairing.scope(),&id,&mut home.cover))}else{0};
                #[cfg(universal)]
                let cached_n=0;
                let n = if cached_n>4{cached_n}else{dsn_book_cover(&home.rec[start..end], cover_limit, &mut home.cover)};
                #[cfg(not(universal))]
                let n = if local_only && n<=4 {cached_cover(&home.rec[start..end],cover_limit,&mut home.cover)}else{n};
                home.cover_n = if n > 4 { (n as usize).min(home.cover.len()) } else { 0 };
                }
                current_cover_loaded = true;
            }
            #[cfg(not(universal))]
            if page==2 && !ui.sleep_render && paired {
                if let Some((combined,pct))=home_combined {
                    let (shown,all)=if combined.found {(&combined,true)}else{(&detail,false)};
                    ui.book_stats_render(home.has_book(),&home.cover[..home.cover_n],home.field(1),home.field(2),home.field(4),if pct>=0{pct}else{home.percent},shown,all||st.date_current,!all&&!st.native_stats,all);
                }else{ui.dashboard_render(&st,&home,&detail,page-1,month_day,have_clock);}
            }else{ui.dashboard_render(&st, &home, &detail, page - 1, month_day, have_clock);}
            #[cfg(universal)]
            ui.dashboard_render(&st, &home, &detail, page - 1, month_day, have_clock);
        } else {
            if page == 5 { current_cover_loaded = false; }
            let books_ready = if matches!(page,4|5) && st.native_stats {
                current_cover_loaded = false;
                native_ensure_books(st.end, &mut home.cover)
            } else { true };
            if page==5 && manage_books && books_ready && !book_filter.ready{
                if !book_filter.load(st.book_count,&mut home.cover,&mut home.rec[..128]){book_filter.excluded=0;book_error=true;continue;}
                #[cfg(not(universal))]
                if !book_filter.hidden && paired && !standard && server.book_stats_supported && !ui.sleep_render{
                    book_filter.merged=build_library(pairing.scope(),st.book_count,&home.rec[..128],&mut home.cover);
                }
                let count=book_filter.count(st.book_count);
                book_selected=book_selected.min(count.saturating_sub(1));
                book_offset=(book_selected/ui.books_capacity())*ui.books_capacity();
            }
            dsn_clear();
            ui.header(if page==5 && book_filter.hidden{8}else if page==5 && book_filter.merged.is_some(){10}else{page});
            // With no reliable RTC, the validated offline server snapshot can
            // supply the month for All Devices even if this reader has no dates.
            let mut calendar_base=if have_clock {st.end}else{0};
            if page==4 && server_calendar && calendar_all && !st.date_current &&
                cached_calendar(&pairing,&mut home.cover)!=0 {
                calendar_base=calendar_base.max(le32(&home.cover,4));
            }
            let (cy,cm,_)=if calendar_base>0 {civil_from_days(calendar_base)}else{(0,0,0)};
            let month_number=if cy>0 {cy*12+cm-1-calendar_offset}else{0};
            let shown_year = if cy>0 { month_number / 12 } else { 0 };
            let shown_month = if cy>0 { month_number % 12 + 1 } else { 0 };
            let shown_day = if calendar_offset == 0 && st.date_current { month_day } else { 0 };
            if page==4 {
                let mut local_days=[0u8;124];
                if shown_month!=0 {
                    let first=days_from_civil(shown_year,shown_month,1);
                    let count=days_in_month(shown_year,shown_month);
                    if st.native_stats {
                        if books_ready && first<=st.end {
                            let low=first.max(st.end.saturating_sub(DAYS as u32-1));
                            let n=(first+count).min(st.end+1).saturating_sub(low) as usize;
                            if n>0 && dsn_reading_stats_read(2,low,&mut home.cover[..n*16])==(n*16) as i32 {
                                for i in 0..n {
                                    let j=(low-first) as usize+i;
                                    local_days[j*4..j*4+4].copy_from_slice(&native_u32(&home.cover,i*16).to_le_bytes());
                                }
                            }
                        }
                    }else if st.err!=ERR_UNAVAILABLE {
                        #[cfg(universal)]
                        stock_calendar(first,count,&mut local_days,&mut home.cover);
                        #[cfg(not(universal))]
                        for i in 0..count as usize{
                            let d=first+i as u32;
                            if d<=st.end&&st.end-d<DAYS as u32{
                                let j=(DAYS-1-(st.end-d) as usize)*4;
                                local_days[i*4..i*4+4].copy_from_slice(&stock_days[j..j+4]);
                            }
                        }
                    }
                }
                let size=if server_calendar && calendar_all {cached_calendar(&pairing,&mut home.cover)}else{0};
                current_cover_loaded=false;
                ui.calendar_page(&st,shown_year,shown_month,shown_day,server_calendar && calendar_all,&home.cover[..size],&local_days,browse_mode==1);
            }else{
                let scope=if paired && !standard && server.book_stats_supported && !ui.sleep_render {pairing.scope()}else{0};
                ui.extra_page(&st, page - 1, book_offset,book_selected, books_ready,&book_filter,&home.rec[..128], &mut home.cover,scope);
            }
        }
        if capture {
            let ok=sleep_publish(true,pairing.scope(),&mut home.cover);
            settings.save_failed=!ok;
            ui.sleep_render=false;
            page=restore_page;calendar_offset=restore_month;
            current_cover_loaded=false;
            capture_sleep=false;
            continue;
        }
        if work == NetworkWork::None {
            if showing_detail{let _=dsn_button_hints(b"Back\nBack\n\n");}else{ui.draw_footer(if page==5 && book_filter.hidden{8}else{page}, carousel.count, paired, choose_sleep || (book_confirm && book_action!=5),
                           book_error || (book_confirm && book_action==5) || confirm != Confirmation::None,
                           browse_mode,have_clock,book_filter.count(st.book_count)>ui.books_capacity());}
        }
        dsn_refresh();
        if work==NetworkWork::HistoryUpload {
            work=NetworkWork::None;
            current_cover_loaded = false;
            // The cover holds the upload request and then the receipt; the
            // inactive shelf record holds parser scratch. Reload the selected
            // shelf row before drawing or opening a book.
            let selection = carousel.selected;
            let mut progress=NetworkProgress{ui:&ui,page:7,upload:true,connected:false};
            let mut calendar_attempted=false;
            history_message = upload_history(&pairing, &mut server, home, &mut history_refresh,&mut calendar_attempted,&mut st.owner,core::mem::replace(&mut approved_kind,0),&mut history_preview,&mut progress);
            if history_message==HISTORY_NEW_LIFETIME || history_message==HISTORY_TRANSFER{
                page=7;history_prompt=if history_message==HISTORY_TRANSFER{3}else{2};confirm=Confirmation::HistoryUpload;
            }else if history_message!=HISTORY_OK && history_message!=HISTORY_ALREADY_UPLOADED{
                page=7;
            }
            if history_refresh.is_none() && confirm!=Confirmation::HistoryUpload && !pairing.rejected.get(){
                history_refresh=Some(server.fetch_combined(&pairing,home,&mut progress));
            }else if history_refresh==Some(true) && !calendar_attempted{server.fetch_calendar(&pairing,&mut home.cover);}
            let _ = dsn_reading_stats_read(4,0,&mut []);
            #[cfg(not(universal))]
            if history_refresh==Some(true) && server.book_stats_supported && !pairing.rejected.get(){let _=refresh_book_pages(&pairing,&mut home.cover);}
            #[cfg(not(universal))]
            if history_refresh==Some(true) && (history_message==HISTORY_OK || history_message==HISTORY_ALREADY_UPLOADED) && !pairing.rejected.get(){
                ui.refresh_overlay(&st,&server,month_day,home.overlay_scratch());
            }
            carousel.select(selection,&mut home.rec);
            carousel_record=true;
            show_server_after_refresh=false;
            if history_refresh == Some(true) &&
                (history_message == HISTORY_OK || history_message == HISTORY_ALREADY_UPLOADED) {
                page = 0;
            }
            capture_sleep = sleep_capture_supported && (1..=5).contains(&settings.sleep_page);
            continue;
        }
        if work==NetworkWork::Disconnect {
            work=NetworkWork::None;
            history_message = b"";
            history_refresh = None;
            if sleep_capture_supported && !sleep_publish(false,0,&mut home.cover){settings.save_failed=true;}
            let disconnect_failed = !pairing.disconnect();
            if !disconnect_failed {
                server = ServerOverall::new();
                page=7;
                settings_focus=2;
                capture_sleep = sleep_capture_supported && (1..=5).contains(&settings.sleep_page);
            }
            if disconnect_failed{history_message=b"Could not disconnect. Retry.";}
            continue;
        }
        if work==NetworkWork::Pairing {
            work=NetworkWork::None;
            current_cover_loaded=false; pairing.begin(&mut home.cover);
            continue;
        }
        if work==NetworkWork::WebLogin {
            work=NetworkWork::None;
            current_cover_loaded=false; pairing.request_web_login(&mut home.cover);
            continue;
        }
        // The confirmation is painted first. Only after a second, explicit
        // confirmation do we display Syncing... before the firmware reboot.
        if work==NetworkWork::MonthSync {
            work=NetworkWork::None;
            current_cover_loaded=false;
            history_message=b""; history_refresh=None;
            let mut progress=NetworkProgress{ui:&ui,page,upload:false,connected:false};
            let refreshed = if standard || standard_requested {
                standard_requested=false;
                match server.fetch_standard(&mut pairing,&mut home.cover,&mut progress){Ok(())=>{was_paired=true;true},Err(message)=>{history_message=message;false}}
            }else{server.fetch_combined(&pairing,home,&mut progress)};
            #[cfg(not(universal))]
            if refreshed && server.book_stats_supported && !pairing.rejected.get(){let _=refresh_book_pages(&pairing,&mut home.cover);}
            #[cfg(not(universal))]
            if refreshed && !pairing.rejected.get(){
                ui.refresh_overlay(&st,&server,month_day,home.overlay_scratch());
            }
            carousel.select(carousel.selected,&mut home.rec);
            carousel_record=true;
            if !refreshed && history_message.is_empty(){history_message=b"Server refresh failed. Retry.";}
            // Network handoff discards the host reading-history provider. Rebuild on demand before calendar/books.
            book_filter.ready=false;
            if show_server_after_refresh {
                show_server_after_refresh = false;
                if refreshed { page = 0; }
                else if page == 6 { pairing.message = b"Paired. Server refresh failed."; }
                else {
                    page=7;
                    if history_message.is_empty(){history_message = b"Server refresh failed. Retry.";}
                    history_refresh = None;
                }
            }
            capture_sleep = sleep_capture_supported && (1..=5).contains(&settings.sleep_page);
            continue;
        }

        loop {
            // First repaint the "Requesting/Checking" state. Run the blocking
            // network syscall only after Dessen has queued that display update.
            if pairing.pending {
                current_cover_loaded=false; pairing.activate(&mut home.cover);
                break;
            }
            let e = dsn_wait_event();
            #[cfg(not(universal))]
            if selected_detail.is_some(){
                if e&255==2 || e&255==1 || (e&255==5 && (((e>>8)&0xfff) as i32) < G+55 && (((e>>20)&0xfff) as i32) < 13+ui.ls+ui.lt){
                    selected_detail=None;home.reload();carousel_record=false;current_cover_loaded=false;book_filter.ready=false;break;
                }
                continue;
            }
            if book_error {
                if ui.modal_decision(e,b"Continue",false)==0{continue;}
                book_error=false;break;
            }
            if book_confirm && book_action!=5{
                let k=e&255;let count=if book_filter.hidden{2}else if cfg!(universal){4}else{5};
                if k==2{book_confirm=false;break;}
                if matches!(k,3|4|7|8){
                    book_action=(book_action+if matches!(k,4|7){1}else{count-1})%count;
                    break;
                }
                let mut apply=k==1;
                if k==5{
                    for i in 0..count{
                        if hit(((e>>8)&0xfff) as i32,((e>>20)&0xfff) as i32,ui.book_option(i)){
                            book_action=i;apply=true;break;
                        }
                    }
                }
                if !apply{continue;}
                if book_action==0 && !book_filter.hidden{book_action=5;break;}
                #[cfg(not(universal))]
                if !book_filter.hidden && book_action==3 {
                    let index=book_filter.index(book_selected,st.book_count,&home.rec[..128]);
                    let mut key=[0u8;20];
                    if dsn_reading_stats_read(8,index,&mut key)==20 {
                        let id:[u8;16]=key[..16].try_into().unwrap();
                        home.rec[128..492].copy_from_slice(&home.cover[..364]);
                        let row=&home.rec[128..492];let path=book_row_path(row);
                        let live=book_row_progress(row);let old=u16::from_le_bytes([row[8],row[9]]) as i32;
                        let pct=if live>=0{live}else if old<=10000{(old+50)/100}else{-1};
                        let cached=if paired && !standard && server.book_stats_supported{cached_book(pairing.scope(),&id,&mut home.cover)}else{None};
                        let synced_pct=cached.as_ref().map_or(pct,|(_,p)|if *p>=0{*p}else{pct});
                        if let Some((stats,_))=cached.filter(|(stats,_)|stats.found) {selected_detail=Some((stats,synced_pct,true));}
                        else if let Some(stats)=native_book_detail(&id,st.end){selected_detail=Some((stats,synced_pct,false));}
                        #[cfg(not(universal))]
            if selected_detail.is_some(){
                            let limit=((ui.content_bottom()-(13+ui.ls+ui.lt)-33)*35/100-20).clamp(40,150);
                            let n=match cover_id_for_hash(pairing.scope(),&id,&mut home.cover){Some(doc)=>server_cover(pairing.scope(),&doc,&mut home.cover),None=>0};
                            let n=if n>4{n}else if path.is_empty(){0}else{dsn_book_cover(path,limit,&mut home.cover)};
                            home.cover_n=if n>4 && n as usize<=home.cover.len(){n as usize}else{0};
                        }else{book_error=true;home.reload();carousel_record=false;book_filter.ready=false;}
                    }else{book_error=true;}
                    book_confirm=false;break;
                }
                if (book_filter.hidden && book_action==0) || (!book_filter.hidden && matches!(book_action,1|2)){
                    let mode=if book_filter.hidden{0}else{book_action};
                    let index=book_filter.index(book_selected,st.book_count,&home.rec[..128]);
                    if !book_filter.change(index,mode,&mut home.cover){book_error=true;}
                }
                book_confirm=false;break;
            }
            if book_confirm {
                let decision=ui.modal_decision(e,b"Continue",false);
                if decision==0{continue;}
                if decision==1{
                    let path=&home.cover[92..268];
                    let n=path.iter().position(|&v|v==0).unwrap_or(path.len());
                    if n==0 || dsn_open_book(&path[..n])<0{book_error=true;}
                }
                book_confirm=false;break;
            }
            if choose_sleep {
                let k=e&255;
                if k==2{choose_sleep=false;break;}
                if matches!(k,3|4|7|8){
                    loop{
                        sleep_focus=(sleep_focus+if matches!(k,4|7){1}else{SLEEP_OPTIONS-1})%SLEEP_OPTIONS;
                        if paired || sleep_focus!=1{break;}
                    }
                    break;
                }
                let mut apply=k==1;
                if k==5{
                    for i in 0..SLEEP_OPTIONS{
                        if (i!=1 || paired) && hit(((e>>8)&0xfff) as i32,((e>>20)&0xfff) as i32,ui.sleep_picker_option(i)){
                            sleep_focus=i;apply=true;break;
                        }
                    }
                }
                if apply {
                    #[cfg(not(universal))]
                    if sleep_focus==6{ui.overlay_editor(&st,&server,paired,month_day,home.overlay_scratch(),false);home.reload();carousel_record=false;current_cover_loaded=false;choose_sleep=true;break;}
                    if sleep_focus!=0 || sleep_publish(false,0,&mut home.cover){
                        settings.save_sleep(sleep_focus);
                        capture_sleep=settings.sleep_page!=0;
                    }else{settings.save_failed=true;}
                    choose_sleep=false;break;
                }
                continue;
            }
            if confirm != Confirmation::None {
                let label:&[u8]=if confirm == Confirmation::Disconnect {b"Disconnect".as_slice()}
                    else if confirm == Confirmation::MonthSync {b"Sync now"}
                    else if confirm==Confirmation::HistoryUpload && history_prompt==2 {b"Add History"}
                    else if confirm==Confirmation::HistoryUpload && history_prompt==3 {b"Transfer"}
                    else{b"Continue"};
                let decision=ui.modal_decision(e,label,confirm == Confirmation::MonthSync && standard_requested);
                if decision==0 {continue;}
                if decision==1 {
                    if confirm == Confirmation::Disconnect {work=NetworkWork::Disconnect;}
                    else if confirm == Confirmation::HistoryUpload {approved_kind=if history_prompt>=2{history_prompt}else{0};work=NetworkWork::HistoryUpload;}
                    else if confirm == Confirmation::Pairing {work=NetworkWork::Pairing;}
                    else if confirm == Confirmation::WebLogin {work=NetworkWork::WebLogin;}
                    else if confirm == Confirmation::MonthSync {show_server_after_refresh=true;work=NetworkWork::MonthSync;}
                    else {
                        settings.toggle_flag(false);
                        work=if settings.auto_fetch && paired && server.stale(dsn_time()){NetworkWork::MonthSync}else{NetworkWork::None};
                    }
                }
                if confirm==Confirmation::HistoryUpload{
                    if decision!=1 && history_prompt==1 {work=NetworkWork::MonthSync;}
                    if decision!=1 && history_prompt>=2 {history_message=b"Upload cancelled. Server data retained.";}
                    history_prompt=0;
                }
                confirm=Confirmation::None;
                if decision!=1 {standard_requested=false;}
                break;
            }
            if page==7 && matches!(e&255,1|5){
                let mut row=settings_focus;
                if e&255==5{
                    let x=((e>>8)&0xfff) as i32;let y=((e>>20)&0xfff) as i32;
                    if x<G+55 && y<13+ui.ls+ui.lt{return 0;}
                    row=255;
                    for r in SETTINGS_ORDER{
                        if settings_visible(r,sleep_capture_supported,upload_supported,mode,manage_books,ui.import_available)&&
                            hit(x,y,ui.settings_bounds(r,sleep_capture_supported,upload_supported,mode,manage_books)){
                            row=r;break;
                        }
                    }
                    if row==255{continue;}
                }
                match row{
                    0=>if settings.auto_fetch{settings.toggle_flag(false);}else{confirm=Confirmation::AutoSync;},
                    1=>{sleep_focus=if settings.sleep_page==1&&!paired{2}else{settings.sleep_page.min(5)};choose_sleep=true;},
                    3=>confirm=Confirmation::HistoryUpload,
                    2=>if paired{confirm=Confirmation::MonthSync;}else{page=6;confirm=Confirmation::Pairing;},
                    4=>if paired && !standard{page=6;if !pairing.web_login_available(){confirm=Confirmation::WebLogin;}}else if mode==3{standard_requested=true;confirm=Confirmation::MonthSync;},
                    5=>confirm=Confirmation::Disconnect,
                    6=>{page=5;book_filter.hidden=true;book_filter.ready=false;book_offset=0;book_selected=0;},
                    7=>{return 73;}, // Native import UI releases guest memory before confirmation.
                    _=>{}
                }
                break;
            }
            if page==5 && ui.rich_books && st.native_stats && matches!(e&255,1|5){
                let mut selected=book_selected;
                if e&255==5{
                    let x=((e>>8)&0xfff) as i32;let y=((e>>20)&0xfff) as i32;
                    if x<G+55&&y<13+ui.ls+ui.lt{if book_filter.hidden{page=7;book_filter.hidden=false;break;}return 0;}
                    let top=13+ui.ls+ui.lt+ui.lb+20;
                    if x<G || x>=ui.w-G || y<top || y>=top+ui.books_capacity() as i32*ui.book_row_height(){continue;}
                    selected=book_offset+((y-top)/ui.book_row_height()) as u32;
                }
                let index=book_filter.index(selected,st.book_count,&home.rec[..128]);
                #[cfg(not(universal))]
                if index>=REMOTE && index!=u32::MAX{
                    let scope=pairing.scope();
                    if let Some(r)=remote_record(scope,index,&mut home.cover){
                        let p=le32(r,44);
                        let detail=Current{found:true,secs:le32(r,16),sessions:le32(r,20),turns:0,active:le32(r,24),
                            periods:[le32(r,28),le32(r,32),le32(r,36),le32(r,40)]};
                        let row=&mut home.rec[128..492];row.fill(0);
                        row[10]=field_text(&r[68..148]).len() as u8;
                        row[12..92].copy_from_slice(&r[68..148]);
                        row[92..140].copy_from_slice(&r[148..196]);
                        row[268..328].copy_from_slice(&r[196..256]);
                        let id:[u8;16]=r[48..64].try_into().unwrap();
                        home.cover_n=server_cover(scope,&id,&mut home.cover).max(0) as usize;book_selected=selected;
                        selected_detail=Some((detail,if p<=10000{((p+50)/100) as i32}else{-1},true));
                    }else{book_error=true;}
                    break;
                }
                if index<st.book_count && native_ensure_books(st.end,&mut home.cover) {
                    #[cfg(not(universal))]
                    let n=library_local_row(if book_filter.merged.is_some(){pairing.scope()}else{0},index,&mut home.cover);
                    #[cfg(universal)]
                    let n=dsn_reading_stats_read(9,index,&mut home.cover[..364]);
                    if n==364 {book_selected=selected;book_action=0;book_confirm=true;}
                }
                break;
            }
            // Clean Dessen has only one physical PREV/NEXT pair. Never trap
            // page navigation inside a calendar or multi-page book list.
            if browse_mode!=2 && !ui.touch && ((page==4 && have_clock) ||
                (page==5 && book_filter.count(st.book_count)>ui.books_capacity())) {
                if e&255==1 || (browse_mode==1 && e&255==2) {browse_mode^=1;break;}
            }
            match e & 0xff {
                1 if page == 4 && server_calendar => {calendar_all=!calendar_all;calendar_offset=0;break;}
                1 if page == 0 => {
                    if let Some(book) = carousel.current(&home.rec) { dsn_open_book(book.field(&home.rec,0)); }
                }
                1 if page == 2 && home.has_book() => { dsn_open_book(home.field(0)); }
                1 if page == 6 => {
                    if paired {confirm=Confirmation::WebLogin;}
                    else if pairing.phase==PairPhase::Code{pairing.schedule();}
                    else{confirm=Confirmation::Pairing;}
                    break;
                }
                11 if page == 6 && pairing.phase == PairPhase::Paired && pairing.web_valid => {
                    if !pairing.web_login_available() {
                        pairing.web_valid = false;
                        pairing.message = b"Web PIN expired. Generate a new one";
                        break;
                    }
                }
                11 if page == 6 && pairing.phase == PairPhase::Code => {
                    // Firmware's five-second wake event. Check quietly without
                    // two full e-ink refreshes per poll; repaint only when the
                    // visible status/phase actually changes.
                    let previous_message = pairing.message;
                    current_cover_loaded=false; pairing.poll(&mut home.cover);
                    if pairing.phase != PairPhase::Code || pairing.message != previous_message {
                        break;
                    }
                }
                2 if page==5 && book_filter.hidden => {page=7;book_filter.hidden=false;book_offset=0;book_selected=0;break;}
                2 if page==6 => {page=7;break;}
                2 => return 0,
                3 | 4 | 7 | 8 | 9 | 10 => {
                    let kind = e & 0xff;
                    let forward = matches!(kind,4|7|9);
                    let front=matches!(kind,3|4) && e&SIDEWAYS!=0 && !(local_only&&ui.touch&&page==4);
                    browse_mode=if front {2}else{browse_mode};
                    let within=front || ((!local_only||!ui.touch)&&matches!(kind,3|4) && browse_mode==1);
                    if front && page == 7 {
                        settings_focus = settings_step(settings_focus,forward,sleep_capture_supported,upload_supported,mode,manage_books,ui.import_available);
                    } else if page == 4 && (have_clock || (server_calendar && calendar_all)) &&
                        (within || (matches!(kind,9|10) && ((local_only&&ui.touch&&e>>8==0) || hit(((e>>8)&0xfff) as i32,((e>>20)&0xfff) as i32,ui.calendar_bounds())))) {
                        // A physical month key never changes pages at the boundary.
                        if !within && forward && calendar_offset==0 {page=5;}
                        else {calendar_offset=if forward{calendar_offset.saturating_sub(1)}else{(calendar_offset+1).min(11)};}
                    } else if page==5 && front && ui.rich_books && st.native_stats && book_filter.count(st.book_count)>0 {
                        book_selected=if forward{(book_selected+1).min(book_filter.count(st.book_count)-1)}else{book_selected.saturating_sub(1)};
                        let cap=ui.books_capacity();
                        book_offset=(book_selected/cap)*cap;
                    } else if page==5 && (within || (ui.touch && matches!(kind,7|8))) && book_filter.count(st.book_count)>ui.books_capacity() {
                        let cap=ui.books_capacity();
                        if forward && book_offset+cap<book_filter.count(st.book_count){book_offset+=cap;}
                        else if !forward {book_offset=book_offset.saturating_sub(cap);}
                        book_selected=book_offset;
                    } else if page==6 {page=7;
                    } else if page == 0 && carousel.count > 1 &&
                        (front || (matches!(kind,9|10) && ui.overall_carousel_contains(
                            ((e >> 8) & 0xfff) as i32, ((e >> 20) & 0xfff) as i32))) {
                        carousel.step(if forward {1} else {-1},&mut home.rec);
                    } else {
                        if page==5 && book_filter.hidden {page=7;book_filter.hidden=false;book_selected=0;book_offset=0;}
                        else if forward {page=next_page(page,local_only); if page==0 {page=first_page;}}
                        else {page=prev_page(page,local_only); if page==0 && first_page==1 {page=7;}}
                    }
                    break;
                }

                5 => {
                    // Tap the current-book hero to resume reading; elsewhere change page.
                    let x = ((e >> 8) & 0xfff) as i32;
                    let y = ((e >> 20) & 0xfff) as i32;
                    if x < G + 55 && y < 13 + ui.ls + ui.lt {
                        if page==6{page=7;break;}
                        return 0;
                    } else if page == 0 {
                        let (mx, my, mw, mh) = ui.overall_month_bounds();
                        if ui.touch && x >= mx && x < mx + mw &&
                           y >= my && y < my + mh {
                            // The entire month widget opens a confirmation,
                            // never starts networking or advances the page.
                            if pairing.phase == PairPhase::Paired {
                                server.icon_revealed = true;
                                confirm=Confirmation::MonthSync;
                            }
                            break;
                        }
                        if ui.overall_carousel_contains(x, y) && carousel.count > 0 {
                            if let Some(book) = carousel.current(&home.rec) { dsn_open_book(book.field(&home.rec,0)); }
                        } else {
                            page = 1;
                            break;
                        }
                    } else if page == 4 && hit(x,y,ui.calendar_bounds()) {
                        let (cx,cy,cw,_)=ui.calendar_bounds();
                        if ui.touch && (have_clock || (server_calendar && calendar_all)) && y>=cy && y<cy+ui.lb+5 {
                            if x<cx+cw/4 {calendar_offset=(calendar_offset+1).min(11);break;}
                            if x>=cx+cw*3/4 {calendar_offset=calendar_offset.saturating_sub(1);break;}
                        }
                        let top=cy+ui.lb+5;
                        if server_calendar && y>=top && y<top+ui.ls {
                            calendar_all=!calendar_all;calendar_offset=0;
                            break;
                        }
                        continue;
                    } else if page==6 {
                        if hit(x,y,ui.sync_button_bounds()){
                            if paired{confirm=Confirmation::WebLogin;}
                            else if pairing.phase==PairPhase::Code{pairing.schedule();}
                            else{confirm=Confirmation::Pairing;}
                            break;
                        }
                        continue;
                    } else if page == 2 && home.has_book() && y < (13 + ui.ls + ui.lt) + (ui.content_bottom() - (13 + ui.ls + ui.lt) - 33) * 35 / 100 {
                        dsn_open_book(home.field(0));
                    } else {
                        page = next_page(page,local_only); if page == 0 { page = first_page; }
                        break;
                    }
                }
                _ => {}
            }
        }
    }
}
