// Shared path construction for single app-local file operations.
#[inline(never)]
fn app_read(suffix: &[u8], out: &mut [u8]) -> i32 {
    let mut path = [0u8; 192];
    let n = StatsSettings::path(&mut path, suffix);
    if n == 0 { return -1; }
    dsn_fs_read(&path[..n], out)
}
#[inline(never)]
fn app_write(suffix: &[u8], data: &[u8]) -> bool {
    let mut path = [0u8; 192];
    let n = StatsSettings::path(&mut path, suffix);
    n != 0 && dsn_fs_write(&path[..n], data) == 0
}
// App-owned preference; never modifies pairing credentials.
struct StatsSettings { auto_fetch: bool, sleep_page: u8, save_failed: bool }
impl StatsSettings {
    #[inline(never)]
    fn path(path: &mut [u8; 192], suffix: &[u8]) -> usize {
        let n = dsn_fs_app_dir(path);
        if n <= 0 || n as usize + suffix.len() > path.len() { return 0; }
        let n = n as usize;
        path[n..n+suffix.len()].copy_from_slice(suffix);
        n + suffix.len()
    }
    #[inline(never)]
    fn load() -> Self {
        let mut value = [0u8; 1];
        let auto_fetch = app_read(b"/stats-settings", &mut value) == 1 && value[0] == 1;
        let sleep_page=if app_read(b"/sleep-page",&mut value)==1 {value[0].min(6)}else{0};
        Self {auto_fetch,sleep_page,save_failed:false}
    }
    #[inline(never)]
    fn save_sleep(&mut self,page:u8){
        self.save_failed=!app_write(b"/sleep-page",&[page]);
        if !self.save_failed{self.sleep_page=page;}
    }
    #[inline(never)]
    fn toggle_flag(&mut self,_sleep:bool) {
        self.save_failed=!app_write(b"/stats-settings",&[u8::from(!self.auto_fetch)]);
        if !self.save_failed{self.auto_fetch=!self.auto_fetch;}    }
}
// The same compact row order drives drawing, focus and touch hit testing.
const SETTINGS_ORDER:[u8;8]=[3,2,4,5,0,1,6,7];
#[inline(never)]
fn settings_visible(row:u8,sleep:bool,upload:bool,mode:u8,manage:bool,import:bool)->bool {
    match row{4=>mode==1||mode==3,1=>sleep,3=>upload&&mode==1,5=>mode==1||mode==2,6=>manage,7=>import,_=>true}
}
#[inline(never)]
fn settings_step(focus:u8,forward:bool,sleep:bool,upload:bool,mode:u8,manage:bool,import:bool)->u8{
    let order=SETTINGS_ORDER;
    let mut i=order.iter().position(|&v|v==focus).unwrap_or(0);
    loop{
        i=(i+if forward{1}else{7})%8;
        let row=order[i];
        if settings_visible(row,sleep,upload,mode,manage,import){return row;}
    }
}
#[inline(never)]
fn settings_default(paired:bool,upload:bool)->u8 {
    if !paired{2}else if upload{3}else{0}
}
impl Ui {
    // Shared geometry for the three cards and every physical/touch action.
    // Keep the short landscape layout usable without enlarging the guest heap.
    #[inline(never)]
    fn settings_layout(&self,sleep:bool,upload:bool,mode:u8,manage:bool)->(i32,i32,i32,i32,i32){
        let top=13+self.ls+self.lt;
        let actions=1+i32::from(mode==1||mode==3)+i32::from(mode==1||mode==2)+i32::from(upload&&mode==1);
        let prefs=1+i32::from(sleep)+i32::from(manage)+i32::from(self.import_available);
        let gap=6;
        let head=self.ls+6;
        // The status card has a hard boundary, independent of visible rows.
        let status_top=self.content_bottom()-3*self.ls-24;
        let roomy=status_top-top-2*head-3*gap-(actions+prefs)*(self.ls+3)>=5*self.ls+14;
        let info=if roomy{5*self.ls+14}else{4*self.ls+10};
        let action_top=top+info+gap;
        let row=((status_top-action_top-2*head-2*gap)/(actions+prefs)).min(self.lb+20).max(1);
        let pref_top=action_top+head+actions*row+gap;
        (action_top,pref_top,head,row,prefs)
    }
    #[inline(never)]
    fn settings_bounds(&self,row:u8,sleep:bool,upload:bool,mode:u8,manage:bool)->(i32,i32,i32,i32){
        let (action_top,pref_top,head,h,_)=self.settings_layout(sleep,upload,mode,manage);
        let action=matches!(row,2..=5);
        let i=match row{
            2=>i32::from(upload&&mode==1),4=>1+i32::from(upload&&mode==1),
            5=>1+i32::from(upload&&mode==1)+i32::from(mode==1||mode==3),
            1=>1,6=>1+i32::from(sleep),7=>1+i32::from(sleep)+i32::from(manage),_=>0
        };
        let y=if action{action_top}else{pref_top};
        (G+8,y+head+i*h,self.w-2*G-16,h-3)
    }
    #[inline(never)]
    fn settings_page(&self,settings:&StatsSettings,server:&ServerOverall,mode:u8,focus:u8,sleep:bool,upload:bool,message:&[u8],refresh:Option<bool>,manage:bool,sync_url:&[u8]){
        let paired=mode==1||mode==2;
        dsn_clear();self.header(7);
        let top=13+self.ls+self.lt;let w=self.w-2*G;
        let (action_top,pref_top,head,rh,prefs)=self.settings_layout(sleep,upload,mode,manage);
        self.panel(G,top,w,action_top-top-6);
        text(G+10,top+4,w-20,self.ls,b"Connection",SMALL,LEFT,BOLD);
        dsn_line(G+8,top+self.ls+6,G+w-8,top+self.ls+6,1,DARK);
        text(G+10,top+self.ls+9,w-20,self.ls,if mode==2{b"Connected via KOSync"}else if mode==1{b"Connected via pairing code"}else{b"Not connected"},SMALL,LEFT,0);
        text(G+10,top+2*self.ls+9,w-20,self.ls,if mode==2{configured_name(sync_url)}else if paired{b"Techy-Notes Sync"}else if mode==3{b"Configured KOSync server"}else{b"No KOSync account configured"},SMALL,LEFT,BOLD);
        let roomy=action_top-top-6>=5*self.ls+14;
        if roomy{
            let address:&[u8]=if mode==1{b"sync.techy-notes.com"}else if sync_url.is_empty(){b"--"}else{sync_url};
            dsn_text_box(G+10,top+3*self.ls+9,w-20,self.ls,address,SMALL,LEFT,1,0);
        }
        let now=dsn_time();let age=now.saturating_sub(server.last_synced);
        // Keep the entire status within the shared 24-byte label buffer.
        let last=if server.last_synced==0{label!(s(b"Last refresh: Never"))}
            else if now<946_684_800{label!(s(b"Last refresh: No clock"))}
            else if age<60{label!(s(b"Last refresh: Just now"))}
            else{
                let (value,unit)=if age<3600{(age/60,b"m ago")}
                    else if age<86400{(age/3600,b"h ago")}
                    else{(age/86400,b"d ago")};
                label!(s(b"Last refresh: "),n(value),s(unit))
            };
        text(G+10,top+(3+i32::from(roomy))*self.ls+9,w-20,self.ls,last.get(),SMALL,LEFT,0);
        self.panel(G,action_top,w,pref_top-action_top-6);
        text(G+10,action_top+4,w-20,self.ls,b"Sync Actions",SMALL,LEFT,BOLD);
        self.panel(G,pref_top,w,head+prefs*rh);
        text(G+10,pref_top+4,w-20,self.ls,b"Preferences",SMALL,LEFT,BOLD);
        // All buttons share one size, including their On/Off values.
        let button_font = if metalio_fonts_active() {
            let caption_w = self.w - 2*G - 16 - 16;
            let needed = (dsn_measure_text(b"Auto-fetch server statistics",COMPACT,BOLD)>>16) as i32
                + (dsn_measure_text(b"Off",COMPACT,BOLD)>>16) as i32 + 8;
            if needed <= caption_w { COMPACT } else { COMPACT_SMALL }
        } else { SMALL };
        let button_lh = dsn_line_height(button_font);
        for row in SETTINGS_ORDER{
            if !settings_visible(row,sleep,upload,mode,manage,self.import_available){continue;}
            let (x,y,bw,bh)=self.settings_bounds(row,sleep,upload,mode,manage);
            if !self.touch&&focus==row{dsn_fill_round(x,y,bw,bh,LIGHT,7,15);}
            dsn_stroke(x,y,bw,bh,BLACK,1,7,15);
            let caption:&[u8]=match row{
                0=>b"Auto-fetch server statistics",
                1=>sleep_setting_label(if settings.sleep_page==1&&!paired{2}else{settings.sleep_page}),
                2=>if paired&&upload{b"Refresh only"}else if paired{b"Refresh now"}else{b"Use - Techy-Notes Server"},
                3=>b"Upload & refresh",
                4=>if paired{b"Open Web Stats"}else{b"Use - KOSYNC Account"},
                5=>b"Disconnect Reader",
                7=>b"Import Reading History",
                _=>b"Manage Hidden Books"
            };
            if row<2{
                let on=if row==0{settings.auto_fetch}else{settings.sleep_page!=0};
                                let status=if on{b"On".as_slice()}else{b"Off"};
                let sw=((dsn_measure_text(status,button_font,BOLD)>>16) as i32)+8;
                let caption=if row==0{if (dsn_measure_text(caption,button_font,BOLD)>>16) as i32 > bw-sw-16 {b"Auto-fetch stats"}else{caption}}else{caption};
                dsn_text_box(x+6,y+(bh-button_lh)/2,bw-sw-16,button_lh,caption,button_font,LEFT,1,BOLD);
                text(x+bw-sw-6,y+(bh-button_lh)/2,sw,button_lh,status,button_font,RIGHT,BOLD);
            }else{text(x+6,y+(bh-button_lh)/2,bw-12,button_lh,caption,button_font,CENTER,BOLD);}
        }
        if settings.save_failed || !message.is_empty(){
            let status_top=self.content_bottom()-3*self.ls-24;
            self.panel(G,status_top,w,3*self.ls+12);
            let y=status_top+6;
            if settings.save_failed{
                dsn_text_box(G+12,y,w-24,3*self.ls,b"Could not save setting / sleep image",SMALL,LEFT,3,BOLD);
            }else{
                let lines=if refresh.is_some(){2}else{3};
                dsn_text_box(G+12,y,w-24,lines*self.ls,message,SMALL,LEFT,lines,0);
                if refresh.is_some(){text(G+12,y+2*self.ls,w-24,self.ls,
                    if refresh==Some(true){b"Server statistics refreshed"}else{b"Server refresh failed"},SMALL,LEFT,BOLD);}
            }
        }
    }
}