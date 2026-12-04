// Native configured KOSync provider; no account credentials enter guest memory.
const STANDARD_CACHE_FILE:&[u8]=b"/crosspoint-overview.bin";
const STANDARD_HEAD:&[u8]=b"GET kosync:/api/v1/stats/overview?tz=0&days=365";

const STANDARD_CACHE_BYTES:usize=64;
const MISSING_STAT:u32=u32::MAX;
fn standard_cache_scope(data:&[u8])->Option<u64>{
    let end=match data.len(){48 if &data[..4]==b"CPO1"=>40,56 if &data[..4]==b"CPO2"=>48,64 if &data[..4]==b"CPO3"=>56,_=>return None};
    if hist_u64(data,end)!=hist_hash(&data[..end]) || le32(data,16)>le32(data,12){return None;}
    let scope=hist_u64(data,4);
    (scope!=0).then_some(scope)
}

#[inline(never)]
fn standard_account_scope()->u64{
    let mut id=[0u8;8];
    if dsn_kosync_account(&mut id)==8{hist_u64(&id,0)}else{0}
}

const SYNC_CROSSPOINT:&[u8]=b"https://sync.crosspointreader.com";
const SYNC_TECHY:&[u8]=b"https://sync.techy-notes.com";
fn configured_name(url:&[u8])->&'static [u8]{
    if url==SYNC_CROSSPOINT{b"CrossPoint Sync"}else if url==SYNC_TECHY{b"Techy-Notes Sync"}else{b"Custom Sync Server"}
}
fn configured_server(out:&mut [u8])->usize{
    let n=dsn_net_request(b"GET kosync:server",b"",out);
    if n>0 && n as usize<=out.len(){n as usize}else{0}
}
// Both preflight and post-request checks must discard an old account.
#[inline(never)]
fn invalidate_standard(server:&mut ServerOverall,pairing:&mut Pairing){
    if pairing.standard(){*server=ServerOverall::new();pairing.standard_scope=0;pairing.phase=PairPhase::Ready;clear_account_cache();}
}
impl ServerOverall{
    #[inline(never)]
    fn parse_standard(&mut self,data:&[u8]){
        static KEYS: [&[u8]; 6] = [b"seconds",b"week_seconds",b"reading_days",
            b"current_streak",b"books_finished",b"sessions"];
        let mut values = [0u32; 6];
        if json_fields(data,&KEYS,&mut values){
            let [total,week,days,streak,books,sessions]=values;
            if week>total || streak>days{return;}
            self.standard=true;
            self.calendar_supported=false;
            self.total_seconds=total;
            self.month_seconds=week;
            self.month_active_days=days;
            self.current_streak=streak;
            self.books=books;
            self.sessions=sessions;
            self.longest_streak=json_u32(data,b"longest_streak").filter(|&v|v>=streak && v<=days).unwrap_or(MISSING_STAT);
            self.today_seconds=json_u32(data,b"today_seconds").filter(|&v|v<=week).unwrap_or(MISSING_STAT);

            self.finished_this_year=json_u32(data,b"finished_this_year").filter(|&v|v<=books).unwrap_or(MISSING_STAT);
            let now=dsn_time();
            self.finished_year=if valid_epoch(now as i64){civil_from_days(now/86400).0}else{0};
            self.available=true;
        }
    }

    #[inline(never)]
    fn fetch_standard(&mut self,pairing:&mut Pairing,response:&mut [u8],progress:&mut NetworkProgress)->Result<(),&'static [u8]>{
        self.attempted=true;
        self.attempts=self.attempts.saturating_add(1);
        let scope=standard_account_scope();
        if scope==0 || (pairing.standard() && pairing.standard_scope!=scope){
            invalidate_standard(self,pairing);
            return Err(b"Configured account changed. Reconnect.");
        }
        let result=if !progress.connect(){-2}else{dsn_net_request(STANDARD_HEAD,b"",response)};
        if standard_account_scope()!=scope{
            invalidate_standard(self,pairing);
            return Err(b"Configured account changed. Reconnect.");
        }
        if result<0{return Err(b"Network request failed. Retry.");}
        let size=result as usize;
        if size+4>response.len(){return Err(b"Invalid server response.");}
        let status=u16::from_be_bytes([response[0],response[1]]);
        let headers=u16::from_be_bytes([response[2],response[3]]) as usize;
        if status!=200{return Err(match status{401|403=>b"Sync authentication rejected.",404|405|501=>b"Statistics API not supported.",_=>b"Server request failed."});}
        if size+4+headers>response.len(){return Err(b"Invalid server response.");}
        move_response(response,4+headers,size);
        let mut next=Self::new();
        next.parse_standard(&response[..size]);
        if !next.available{return Err(b"Statistics API response invalid.");}
        let now=dsn_time();
        next.last_synced=if now>=946_684_800{now}else{0};
        next.attempted=true;
        next.attempts=self.attempts;
        response[..4].copy_from_slice(b"CPO3");
        response[4..12].copy_from_slice(&scope.to_le_bytes());
        for (i,value) in [next.total_seconds,next.month_seconds,next.month_active_days,next.current_streak,
            next.books,next.sessions,next.last_synced,next.longest_streak,next.today_seconds,next.finished_this_year,next.finished_year].iter().enumerate(){
            response[12+i*4..16+i*4].copy_from_slice(&value.to_le_bytes());
        }
        let hash=hist_hash(&response[..56]);
        response[56..64].copy_from_slice(&hash.to_le_bytes());
        if !app_write(STANDARD_CACHE_FILE,&response[..STANDARD_CACHE_BYTES]){return Err(b"Could not save server stats.");}
        pairing.secret.fill(0);pairing.code.fill(0);
        pairing.standard_scope=scope;
        pairing.phase=PairPhase::Paired;
        *self=next;
        Ok(())
    }
}
