const SLEEP_ROOT:&[u8]=b"/sleep.bmp";
const SLEEP_BACKUP:&[u8]=b"/rs-sleep-backup.bmp";
const SLEEP_OWNER:&[u8]=b"/rs-sleep-owner";
const LEGACY_SLEEP_BACKUP:&[u8]=b"/sleep-backup.bmp";


// Streaming identity prevents replacing a wallpaper manually changed by the user.
#[inline(never)]
fn sleep_digest(path:&[u8],scratch:&mut [u8])->u64 {
    let mut h=HASH_INIT;
    let mut pos=0u32;
    loop {
        let n=dsn_fs_read_at(path,pos,scratch);
        if n<0 || pos>4*1024*1024{return 0;}
        if n==0{return if pos==0{0}else{h};}
        for &b in &scratch[..n as usize]{h=(h^b as u64).wrapping_mul(1099511628211);}
        pos+=n as u32;
    }
}

// The persistent journal is outside the removable plugin directory. Never
// adopt an unidentified legacy wallpaper, even when its filename looks familiar.
#[cfg(not(universal))]
#[inline(never)]
fn sleep_owner(owner:&mut [u8;32],scratch:&mut [u8])->bool{
    let loaded=dsn_fs_read(SLEEP_OWNER,owner);
    if loaded==32{return true;}
    if loaded!=-2{return false;}
    owner.fill(0);
    let legacy=app_read(b"/sleep-owner",owner);
    if legacy!=32{owner.fill(0);return legacy==-2;}
    let backup=hist_u64(owner,16);
    if backup!=0 {
        let current=sleep_digest(SLEEP_BACKUP,scratch);
        if current!=backup{
            if current!=0 || sleep_digest(LEGACY_SLEEP_BACKUP,scratch)!=backup{
                owner.fill(0);
                return true;
            }
            if dsn_fs_rename(LEGACY_SLEEP_BACKUP,SLEEP_BACKUP)!=0{return false;}
        }
    }
    if dsn_fs_write(SLEEP_OWNER,owner)!=0{return false;}
    let mut path=[0u8;192];
    let n=StatsSettings::path(&mut path,b"/sleep-owner");
    if n!=0{let _=dsn_fs_delete(&path[..n]);}
    true
}

#[cfg(universal)]
#[inline(never)]
fn sleep_owner(owner:&mut [u8;32],scratch:&mut [u8])->bool{
    let loaded=dsn_fs_read(SLEEP_OWNER,owner);
    if loaded==32{return true;}
    if loaded!=-2{return false;}
    let mut path=[0u8;192];
    let n=StatsSettings::path(&mut path,b"/sleep-owner");
    if n==0{return false;}
    let legacy=dsn_fs_read(&path[..n],owner);
    if legacy!=32{return legacy==-2;}
    let backup=hist_u64(owner,16);
    if backup!=0{
        let current=sleep_digest(SLEEP_BACKUP,scratch);
        if current!=backup{
            if current!=0 || sleep_digest(LEGACY_SLEEP_BACKUP,scratch)!=backup{
                owner.fill(0);
                return true;
            }
            if dsn_fs_rename(LEGACY_SLEEP_BACKUP,SLEEP_BACKUP)!=0{return false;}
        }
    }
    if dsn_fs_write(SLEEP_OWNER,owner)!=0{return false;}
    let _=dsn_fs_delete(&path[..n]);
    true
}

#[inline(never)]
fn sleep_publish(enable:bool,account:u64,scratch:&mut [u8])->bool {
    let mut owner=[0u8;32];
    let loaded=sleep_owner(&mut owner,scratch);
    // Off always disables future captures. Unknown files stay untouched.
    if !loaded{return !enable;}
    let old=hist_u64(&owner,0);
    let pending=hist_u64(&owner,8);
    let backup=hist_u64(&owner,16);
    let actual_backup=sleep_digest(SLEEP_BACKUP,scratch);
    let live=sleep_digest(SLEEP_ROOT,scratch);
    let ours=live!=0 && (live==old || live==pending);
    let conflict=(actual_backup!=0 && (backup!=actual_backup || (live!=0&&!ours))) ||
        (backup!=0 && actual_backup==0 && (ours || live==0));
    if !enable {
        if conflict{return true;} // preserve unidentified/manual wallpaper and journal
        if ours && dsn_fs_delete(SLEEP_ROOT)!=0{return false;}
        if (ours || live==0) && (old!=0 || pending!=0) &&
            backup!=0 && backup==actual_backup &&
            dsn_fs_rename(SLEEP_BACKUP,SLEEP_ROOT)!=0{return false;}
        let _=dsn_fs_delete(SLEEP_OWNER);
        return true;
    }
    if conflict{return false;}
    let mut stage=[0u8;192];
    let stage_n=StatsSettings::path(&mut stage,b"/sleep-stage.bmp");
    if stage_n==0{return false;}
    let temp=&stage[..stage_n];
    let _=dsn_fs_delete(temp);
    if dsn_screenshot(temp)!=0{return false;}
    let next=sleep_digest(temp,scratch);
    if next==0{return false;}
    owner[..8].copy_from_slice(&if ours{live}else{0}.to_le_bytes());
    owner[8..16].copy_from_slice(&next.to_le_bytes());
    owner[16..24].copy_from_slice(&if live!=0&&!ours{live}else{backup}.to_le_bytes());
    owner[24..].copy_from_slice(&account.to_le_bytes());
    if dsn_fs_write(SLEEP_OWNER,&owner)!=0{return false;}
    if ours {
        if dsn_fs_delete(SLEEP_ROOT)!=0{return false;}
    }else if live!=0 && dsn_fs_rename(SLEEP_ROOT,SLEEP_BACKUP)!=0{return false;}
    if dsn_fs_rename(temp,SLEEP_ROOT)!=0 {
        if actual_backup!=0 && backup==actual_backup || live!=0&&!ours {
            let _=dsn_fs_rename(SLEEP_BACKUP,SLEEP_ROOT);
        }
        return false;
    }
    true
}

#[inline(never)]
fn sleep_account_changed(account:u64)->bool{
    let mut owner=[0u8;32];
    (dsn_fs_read(SLEEP_OWNER,&mut owner)==32 ||
     app_read(b"/sleep-owner",&mut owner)==32) && hist_u64(&owner,24)!=account
}

const SLEEP_OPTIONS:u8=if cfg!(universal){6}else{7};
fn sleep_label(p:u8)->&'static [u8]{
    match p {1=>b"Server Statistics",2=>b"Device Statistics",3=>b"Current Book",
        4=>b"Your Week",5=>b"Reading Calendar",6=>b"Configure Sleep Overlay",_=>b"Off"}
}
fn sleep_setting_label(p:u8)->&'static [u8]{
    match p{1=>b"Sleep Screen (Server)",2=>b"Sleep Screen (Device)",3=>b"Sleep Screen (Book)",
        4=>b"Sleep Screen (Week)",5=>b"Sleep Screen (Calendar)",_=>b"Sleep Screen"}
}
impl Ui {
    #[inline(never)]
    fn sleep_picker(&self,selected:u8,paired:bool) {
        dsn_clear();self.header(7);
        let y=13+self.ls+self.lt;let w=self.w-2*G;
        self.panel(G,y,w,self.content_bottom()-y-13);
        text(G+8,y+8,w-16,self.lt,b"Choose Sleep Screen",TITLE,CENTER,BOLD);
        for i in 0..SLEEP_OPTIONS{
            if i==1 && !paired{continue;}
            let (x,y,w,h)=self.sleep_picker_option(i);
            if i==6{
                let section=y-self.ls-12;
                dsn_line(x,section-4,x+w,section-4,1,BLACK);
                text(x,section,w,self.ls,b"Sleep Overlay",SMALL,CENTER,BOLD);
            }
            if !self.touch&&selected==i{dsn_fill_round(x,y,w,h,LIGHT,7,15);}
            dsn_stroke(x,y,w,h,BLACK,if self.touch&&selected==i&&i!=6{2}else{1},7,15);
            if i==6{
                text(x+18,y+(h-self.ls)/2,w-36,self.ls,sleep_label(i),SMALL,CENTER,BOLD);
                text(x+w-22,y+(h-self.ls)/2,18,self.ls,b">",SMALL,CENTER,BOLD);
            }else{
                text(x+4,y+(h-self.ls)/2,w-8,self.ls,sleep_label(i),SMALL,CENTER,BOLD);
            }
        }
        #[cfg(universal)]
        {
            let (_,last,_,height)=self.sleep_option(SLEEP_OPTIONS-1);
            text(G+12,last+height+5,w-24,self.ls,b"Sleep overlay: configure in",SMALL,CENTER,0);
            text(G+12,last+height+5+self.ls,w-24,self.ls,b"Reading Statistics WebUI.",SMALL,CENTER,0);
        }
    }
    // Keep the shared book-action geometry unchanged. Only the Full sleep
    // picker needs room for the independent overlay configuration section.
    fn sleep_picker_option(&self,i:u8)->(i32,i32,i32,i32){
        if cfg!(universal){return self.sleep_option(i);}
        let y=25+self.ls+2*self.lt;
        let gap=self.ls+24;
        let h=((self.content_bottom()-y-18-gap)/SLEEP_OPTIONS as i32).min(self.lb+22).max(4);
        (G+12,y+i as i32*h+if i==6{gap}else{0},self.w-2*G-24,h-3)
    }
    fn sleep_option(&self,i:u8)->(i32,i32,i32,i32){
        let y=25+self.ls+2*self.lt;
        let notice=if cfg!(universal){3*self.ls+8}else{0};
        let h=((self.content_bottom()-y-18-notice)/SLEEP_OPTIONS as i32).min(self.lb+22).max(4);
        (G+12,y+i as i32*h,self.w-2*G-24,h-3)
    }
}