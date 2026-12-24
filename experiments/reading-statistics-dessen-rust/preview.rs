struct BookCarousel {
    // Five shelf indices; the selected record shares Home's shelf buffer.
    fields: [(usize, usize); 5],
    indices: [u32; 5],
    count: usize,
    selected: usize,
    percent: i32,
    #[cfg(not(universal))]
    ids:[Option<[u8;16]>;5],
    #[cfg(not(universal))]
    id_checked:[bool;5],
}

impl BookCarousel {
    const fn new() -> Self {
        Self { fields: [(0,0);5], indices: [0;5],
               count: 0, selected: 0, percent: 0,#[cfg(not(universal))] ids:[None;5],#[cfg(not(universal))] id_checked:[false;5] }
    }
    fn field<'a>(&self, rec:&'a [u8], n: usize) -> &'a [u8] {
        let (a,b)=self.fields[n];
        &rec[a..b]
    }

    #[inline(never)]
    fn row(&mut self, index: u32, rec:&mut [u8]) -> bool {
        self.fields=[(0,0);5];
        self.percent=-1;
        let n=dsn_recent_shelf(index,1,rec);
        if n<=0 || n>1100{return false;}
        if let Some(fields)=shelf_fields(&rec[..n as usize]){
            self.fields=fields;
            self.percent=shelf_progress(self.field(rec,3),self.field(rec,0));
        }
        true
    }

    #[inline(never)]
    fn load(&mut self, rec:&mut [u8]) {
        self.count=0;
        self.selected=0;
        for index in 0..40 {
            if !self.row(index,rec){break;}
            if self.field(rec,0).starts_with(b"/") && (1..100).contains(&self.percent){
                self.indices[self.count]=index;
                self.count+=1;
                if self.count==self.indices.len(){break;}
            }
        }
        self.select(0,rec);
    }
    #[inline(never)]
    fn select(&mut self, index: usize, rec:&mut [u8]) {
        self.selected=index.min(self.count.saturating_sub(1));
        if self.count!=0 {
            self.row(self.indices[self.selected],rec);
        } else {
            self.fields=[(0,0);5];
            self.percent=-1;
        }
    }
    fn step(&mut self, delta: i32, rec:&mut [u8]) {
        if self.count > 1 {
            self.select(((self.selected as i32 + delta).rem_euclid(self.count as i32)) as usize,rec);
        }
    }
    #[cfg(not(universal))]
    fn document(&mut self,rec:&[u8],scratch:&mut [u8])->Option<[u8;16]>{
        let i=self.selected;
        if !self.id_checked[i]{self.ids[i]=logged_book_id(self.field(rec,0),scratch);self.id_checked[i]=true;}
        self.ids[i]
    }
    fn current(&self,rec:&[u8]) -> Option<&Self> {
        (self.count!=0 && self.field(rec,0).starts_with(b"/") && (1..100).contains(&self.percent)).then_some(self)
    }
}

impl Ui {
    fn overall_carousel_bounds(&self) -> (i32, i32) {
        let top = 13 + self.ls + self.lt;
        let available = (self.content_bottom() - top - 13).max(1);
        let gap = 8;
        let hero_h = available * 31 / 100;
        let metrics_h = available * 24 / 100;
        let y = top + hero_h + metrics_h + 2 * gap;
        (y, (top + available - y).max(1))
    }

    fn overall_carousel_contains(&self, x: i32, y: i32) -> bool {
        let (top, height) = self.overall_carousel_bounds();
        x >= G && x < self.w - G && y >= top && y < top + height
    }

    fn overall_month_bounds(&self) -> (i32, i32, i32, i32) {
        let y = 13 + self.ls + self.lt;
        let available = (self.content_bottom() - y - 13).max(1);
        (G, y, self.w - 2 * G, available * 31 / 100)
    }

    // Sync icon stays hidden after a fresh successful sync until the user
    // touches This Month, or the last success ages beyond 12 hours.
    fn overall_refresh_bounds(&self) -> (i32, i32, i32, i32) {
        let top = 13 + self.ls + self.lt;
        (self.w - G - 42, top + 1, 38, 34)
    }

    // Confirmation replaces the Overall viewport but keeps its page index.
    // Touch zones and hardware Confirm/Back are both supported.
    fn overall_sync_confirmation(&self) {
        self.network_dialog(0,b"Sync with server?",b"Download updated reading totals",false,b"Sync now");
    }

    fn overall_sync_confirmation_buttons(&self, yes: &[u8]) -> (i32, i32, i32, i32, i32, i32) {
        let x = G;
        let w = self.w - 2 * G;
        let y = 13 + self.ls + self.lt;
        let h = (self.content_bottom() - y - 13).max(1);
        let gap = if self.touch { 28 } else { 12 };
        let room = w - 20 - gap;
        let yes_need = ((dsn_measure_text(yes, BODY, BOLD) >> 16) as i32 + 24).max(64);
        let no_need = ((dsn_measure_text(b"Cancel", BODY, BOLD) >> 16) as i32 + 24).max(64);
        let yes_w = yes_need.min(room - no_need.min(room / 2));
        let no_w = no_need.min(room - yes_w);
        // Keep independently measured buttons centered in their own half.
        // When either needs more than half, use the shared available space.
        let half = (room / 2).max(1);
        let (left, right) = if yes_w <= half && no_w <= half {
            (x + w / 4 - yes_w / 2, x + 3 * w / 4 - no_w / 2)
        } else {
            let left = x + (w - yes_w - no_w - gap) / 2;
            (left, left + yes_w + gap)
        };
        let bh = if self.touch { 62 } else { (self.lb + 19).max(36) };
        let button_y = (y + h / 2 + 12).min(y + h - bh - 10);
        (left, right, button_y, yes_w, no_w, bh)
    }

    // Reserve the complete two-line official URL and a clear gap before
    // the action row. Drawing and touch hit testing share this geometry.
    fn configured_sync_buttons(&self)->(i32,i32,i32,i32,i32,i32){
        let (yes,no,y,yw,nw,h)=self.overall_sync_confirmation_buttons(b"Sync now");
        let url_end=13+self.ls+self.lt+36+2*self.lt+8*self.ls;
        let by=(y+48).max(url_end+16).min(self.content_bottom()-13-h-10);
        (yes,no,by,yw,nw,h)
    }

    #[inline(never)]
    fn overall_preview(&self, carousel: &BookCarousel, rec:&[u8],
                       server: &ServerOverall, paired: bool, cover_scratch: &mut [u8; 2304],sync_url:&[u8],combined:Option<(Current,i32)>,cover_key:Option<(u64,[u8;16])>) {
        dsn_clear();
        self.header(0);
        let source=if server.standard{configured_name(sync_url)}else{b"Techy-Notes Sync"};
        if !self.sleep_render{dsn_text_box(self.w/4,5,self.w/2,self.ls,source,SMALL,CENTER,1,BOLD);}
        let x = G;
        let w = self.w - G * 2;
        let y = 13 + self.ls + self.lt;
        let available = (self.content_bottom() - y - 13).max(1);
        let gap = 8;
        let hero_h = available * 31 / 100;
        let metrics_h = available * 24 / 100;
        let recent_y = y + hero_h + metrics_h + 2 * gap;
        let recent_h = (y + available - recent_y).max(1);

        self.panel(x, y, w, hero_h);
        let stale = server.stale(dsn_time());
        let show_icon = !self.sleep_render && paired && (server.icon_revealed || stale);
        let half = w / 2;
        text(x + 8, y + 6, half - 16, self.ls, if server.standard{b"LAST 7 DAYS"}else{b"THIS MONTH"}, SMALL, CENTER, BOLD);
        text(x + half + 8, y + 6, half - if show_icon { 54 } else { 16 }, self.ls, b"ALL TIME", SMALL, CENTER, BOLD);
        if show_icon {
            let (bx, by, bw, bh) = self.overall_refresh_bounds();
            let cx = bx + bw / 2;
            let cy = by + bh / 2;
            // Circular sync arrows, pure line geometry: no font glyph or
            // extra Dessen ABI dependency, clearly visible on grayscale e-ink.
            static SEGMENTS: [(i8,i8,i8,i8);12] = [
                (-8,0,-6,-6),(-6,-6,0,-9),(0,-9,7,-7),(7,-7,9,-3),
                (8,0,6,6),(6,6,0,9),(0,9,-7,7),(-7,7,-9,3),
                (9,-3,3,-4),(9,-3,11,-9),(-9,3,-3,4),(-9,3,-11,9),
            ];
            for &(ax,ay,ex,ey) in &SEGMENTS {
                dsn_line(cx+ax as i32,cy+ay as i32,cx+ex as i32,cy+ey as i32,2,BLACK);
            }
        }
        let metric = |value: S| {
            if server.available { value } else { label!(s(b"N/A")) }
        };
        let month = metric(dur(server.month_seconds));
        let big_h = dsn_line_height(LARGE);
        let total = server.total_seconds;
        let all_time = metric(label!(n(total / 3600), s(b"h "), n(total / 60 % 60), s(b"m")));
        let value_y = y + self.ls + 12;
        let value_w = half - 16;
        let month_font = metric_font(month.get(), LARGE, TITLE, value_w);
        let all_font = metric_font(all_time.get(), LARGE, TITLE, value_w);
        text(x + 8, value_y, value_w, big_h, month.get(), month_font, CENTER, BOLD);
        text(x + half + 8, value_y, value_w, big_h, all_time.get(), all_font, CENTER, BOLD);
        dsn_line(x + half, y + 6, x + half, y + hero_h * 56 / 100 - 4, 1, DARK);
        let line_y = y + hero_h * 56 / 100;
        dsn_line(x + 8, line_y, x + w - 8, line_y, 1, DARK);
        let values = [server.current_streak,server.month_active_days,server.books];
        let labels: [&[u8]; 3] = [b"Day Streak", b"Active Days", if server.standard{b"Finished"}else{b"Books"}];
        // Keep all three captions at one size, based on the longest caption.
        let cw = w / 3 - if metalio_fonts_active() { 2 } else { 6 };
        let caption_font = compact_group_font(&labels, cw, 0);
        let caption_h = dsn_line_height(caption_font);
        let labels = if (dsn_measure_text(labels[1],caption_font,0)>>16) as i32 > cw {[b"Streak".as_slice(),b"Days read",labels[2]]}else{labels};
        for i in 0..3 {
            let cx = x + (w * (2 * i + 1)) / 6;
            if i > 0 { dsn_line(x + w * i / 3, line_y + 5, x + w * i / 3, y + hero_h - 7, 1, DARK); }
            let value=metric(label!(n(values[i as usize])));
            let font = metric_font(value.get(), TITLE, BODY, cw);
            text(cx - cw / 2, line_y + 7, cw, dsn_line_height(font),
                value.get(), font, CENTER, BOLD);
            text(cx - cw / 2, line_y + 9 + self.lt, cw, caption_h,
                labels[i as usize], caption_font, CENTER, 0);
        }
        let mw = (w - gap) / 2;
        let mh = (metrics_h - gap) / 2;
        self.metric(x, y + hero_h + gap, mw, mh, b"Sessions",
            metric(label!(n(server.sessions))).get(), 0);
        self.metric(x + mw + gap, y + hero_h + gap, w - mw - gap, mh,
            b"Avg. Session", metric(average_session(server.total_seconds, server.sessions)).get(), 3);
        let now=dsn_time();
        let today_stale=now>=946_684_800 && server.last_synced>=946_684_800 && now/86400!=server.last_synced/86400;
        let best_label = if server.standard{
            if server.longest_streak==MISSING_STAT{label!(s(b"N/A"))}else{metric(label!(n(server.longest_streak),s(b"d")))}
        }else{metric(dur(server.best_day_seconds))};
        let avg_label = if server.standard{
            if server.today_seconds==MISSING_STAT || today_stale{label!(s(b"N/A"))}else{metric(dur(server.today_seconds))}
        }else{metric(dur(server.daily_average_seconds))};
        self.metric(x, y + hero_h + gap + mh + gap, mw, mh,
            if server.standard{b"Best Streak"}else{b"Best Day"}, best_label.get(), if server.standard{2}else{3});
        self.metric(x + mw + gap, y + hero_h + gap + mh + gap, w - mw - gap, mh,
            if server.standard{b"Read Today"}else{b"Daily Avg."}, avg_label.get(), if server.standard{4}else{2});
        self.panel(x, recent_y, w, recent_h);
        let counter_w = if carousel.count > 1 && !self.sleep_render { 56 } else { 0 };
        text(x + 9, recent_y + 7, w - 18, self.lb, b"Continue Reading", BODY, CENTER, BOLD);
        if carousel.count > 1 && !self.sleep_render {
            let indicator = label!(n((carousel.selected + 1) as u32), s(b"/"), n(carousel.count as u32));
            text(x + w - counter_w - 11, recent_y + 7, counter_w, self.lb,
                indicator.get(), SMALL, RIGHT, 0);
        }
        dsn_line(x + 9, recent_y + self.lb + 11, x + w - 9, recent_y + self.lb + 11, 1, DARK);
        let cards_y = recent_y + self.lb + 16;
        let cards_h = (recent_h - self.lb - 23).max(1);
        if let Some(book) = carousel.current(rec) {
            // The counter is in the header, leaving the full card height for
            // the portrait cover and two-line book metadata.
            let content_h = cards_h;
            let cover_limit = (content_h - 20).min(200).min((w / 3 - 15) * 4 / 3).max(16);
            // The VM has a fixed 80 KiB budget; use the existing current-book
            // scratch buffer instead of another 4 KiB stack allocation.
            let cover = cover_scratch;
            #[cfg(not(universal))]
            let cached=cover_key.map_or(0,|(scope,id)|server_cover(scope,&id,cover));
            #[cfg(universal)]
            let cached=0;
            let mut bytes = if cached>4{cached}else{dsn_book_cover(book.field(rec,0), cover_limit, cover)};
            // PSRAM hosts may reject oversize images rather than rescale.
            if bytes == -3 { bytes = dsn_book_cover(book.field(rec,0), cover_limit.min(155), cover); }
            let cover_len = if bytes > 4 { (bytes as usize).min(cover.len()) } else { 0 };
            self.book_hero(x, cards_y, w, content_h, &cover[..cover_len],
                book.field(rec,1), book.field(rec,2), book.field(rec,4), combined.map_or(book.percent,|(_,p)|if p>=0{p}else{book.percent}));
        } else {
            text(x + 12, cards_y + cards_h / 2, w - 24, self.ls,
                b"No unfinished recent books", SMALL, CENTER, 0);
        }
    }
}