// Techy-Notes device-code grant. Fixed-size buffers, no credentials in UI or logs.
// The native reader's session uploader remains the authoritative event producer.
const TOKEN_PATH: &[u8] = b"/.crosspoint/reading-statistics-token.json";
const MOVED_READER: &[u8]=b"Different Reader Detected";
const REPAIR_FILE:&[u8]=b"/reader-repair";
const REPAIR_REQUIRED:&[u8]=b"Re-pairing Required";
#[inline(never)]
fn pairing_device_id(out:&mut [u8;65])->bool {
    dsn_device_id(out)==64 && out[..64].iter().all(|c|c.is_ascii_hexdigit())
}
#[inline(never)]
fn save_reader_token(token:&[u8])->bool{
    let mut id=[0u8;65];
    if !pairing_device_id(&mut id){return false;}
    let mut file=[0u8;176];
    let mut w=HistoryJson::new(&mut file);
    w.raw(b"{");
    // HistoryJson::quoted inserts a leading comma, so write the first key
    // directly and use the helper for the second field.
    w.raw(b"\"token\":\"");w.raw(token);w.raw(b"\"");
    w.quoted(b"reader",&id[..64]);w.raw(b"}\n");
    match w.finish(){Some(n)=>dsn_fs_write(TOKEN_PATH,&file[..n])==0,None=>false}
}
// A successful legacy-account refresh may bind an old token to this reader.
// Never rewrite an already bound token: the host invalidates account caches
// on every credential write, even if the bytes are unchanged.
#[inline(never)]
fn bind_legacy_reader_token(token:&[u8]){
    let mut file=[0u8;192];
    let n=dsn_fs_read(TOKEN_PATH,&mut file);
    if n>0 && n as usize<=file.len(){
        let raw=&file[..n as usize];
        if json_string(raw,b"token").or_else(||json_string(raw,b"access_token"))==Some(token)
            && json_string(raw,b"reader").is_none(){
            let _=save_reader_token(token);
        }
    }
}
const CODE_HEAD: &[u8] = b"POST https://sync.techy-notes.com/api/device/code\nContent-Type: application/json\n";
const TOKEN_HEAD: &[u8] = b"POST https://sync.techy-notes.com/api/device/token\nContent-Type: application/json\n";
const LOGIN_HEAD: &[u8] = b"POST https://sync.techy-notes.com/api/device/login-code\nAuthorization: Bearer ";
const OVERVIEW_HEAD: &[u8] = b"GET https://sync.techy-notes.com/api/device/overview\nAuthorization: Bearer ";

#[inline(never)]
fn json_string<'a>(json: &'a [u8], name: &[u8]) -> Option<&'a [u8]> {
    let value = session_string(json, name)?;
    (!value.contains(&92)).then_some(value)
}

fn valid_token(t: &[u8]) -> bool {
    t.len() == 72 && t.starts_with(b"tnstats_")
        && t[8..].iter().all(|c| c.is_ascii_hexdigit())
}
fn valid_device_code(t: &[u8]) -> bool {
    t.len() == 64 && t.iter().all(|c| c.is_ascii_hexdigit())
}
fn valid_user_code(t: &[u8]) -> bool {
    t.len() == 9 && t[4] == b'-'
        && t.iter().enumerate().all(|(i, c)| i == 4 || c.is_ascii_uppercase() || c.is_ascii_digit())
}

#[derive(Clone, Copy, PartialEq)]
enum PairPhase { Ready, Code, Paired, Expired, NetworkError, ServerError, Rejected }

#[inline(never)]
fn move_response(buffer:&mut [u8],offset:usize,n:usize){
    for i in 0..n {buffer[i]=buffer[offset+i];}
}
struct Pairing {
    phase: PairPhase,
    standard_scope: u64,
    secret: [u8; 64],
    code: [u8; 9],
    access_token: [u8; 72],
    web_code: [u8; 9],
    web_expires: u32,
    web_valid: bool,
    started: u32,
    message: &'static [u8],
    pending: bool,
    rejected: core::cell::Cell<bool>,
}
impl Pairing {
    fn empty() -> Self {
        Self {
            phase: PairPhase::Ready, standard_scope:0, secret: [0; 64], code: [0; 9],
            access_token: [0; 72], web_code: [0; 9], web_expires: 0, web_valid: false,
            started: 0, message: b"Generate a pairing code to begin", pending: false, rejected:core::cell::Cell::new(false),
        }
    }
    #[inline(never)]
    fn new(native_scope:u64) -> Self {
        let mut result = Self::empty();
        let mut file = [0u8; 192];
        if app_read(REPAIR_FILE,&mut file[..1])==1 && file[0]==b'2'{
            result.message=REPAIR_REQUIRED;
            return result;
        }
        let n = dsn_fs_read(TOKEN_PATH, &mut file);
        if n > 0 && (n as usize) <= file.len() {
            let raw = &file[..n as usize];
            if let Some(token) = json_string(raw, b"token").or_else(|| json_string(raw, b"access_token")) {
                if valid_token(token) {
                    let mut id=[0u8;65];
                    let have_id=pairing_device_id(&mut id);
                    let moved=match json_string(raw,b"reader"){
                        Some(saved)=>!have_id || saved!=&id[..64],
                        None=>dsn_reading_stats_read(7,3,&mut [])==1
                    };
                    if moved{
                        // Never revoke the old reader remotely. Its credential
                        // is unusable here; keep the original upload checkpoint.
                        let _=app_write(REPAIR_FILE,b"1");
                        let _=dsn_fs_delete(TOKEN_PATH);
                        clear_account_cache_preserving_history();
                        result.message=MOVED_READER;
                        return result;
                    }
                    result.phase = PairPhase::Paired;
                    result.access_token.copy_from_slice(token);
                    result.message = b"Open Web Statistics to sign in";
                }
            }
        }
        if result.phase != PairPhase::Paired {
            if app_read(REPAIR_FILE,&mut file[..1])==1 && file[0]==b'1'{
                result.message=MOVED_READER;
                return result;
            }
            let n=StatsSettings::path(&mut file,STANDARD_CACHE_FILE);
            let mut cached=[0u8;STANDARD_CACHE_BYTES];
            if n>0 {
                let size=dsn_fs_read(&file[..n],&mut cached);
                if size>0 && size as usize<=cached.len() {
                    let data=&cached[..size as usize];
                    if let Some(scope)=standard_cache_scope(data).filter(|&id|id==native_scope) {
                        result.standard_scope=scope;
                        result.phase=PairPhase::Paired;
                    }else{let _=dsn_fs_delete(&file[..n]);}
                }
            }
        }
        result
    }

    fn needs_repair(&self)->bool {self.message==MOVED_READER || self.message==REPAIR_REQUIRED}
    #[inline(never)]
    fn reject_status(&self,status:u16){
        if status==401 && !self.standard(){self.rejected.set(true);}
    }
    #[inline(never)]
    fn recover_rejected(&mut self)->bool{
        if !self.rejected.get(){return false;}
        let _=app_write(REPAIR_FILE,b"2");
        let _=dsn_fs_delete(TOKEN_PATH);
        clear_account_cache_preserving_history();
        *self=Self::empty();
        self.message=REPAIR_REQUIRED;
        true
    }
    fn standard(&self)->bool {self.standard_scope!=0}
    fn scope(&self)->u64 {if self.standard(){self.standard_scope}else if self.phase==PairPhase::Paired{hist_hash(&self.access_token)}else{0}}

    #[inline(never)]
    fn send(head: &[u8], body: &[u8], buffer: &mut [u8], progress: Option<&mut NetworkProgress>) -> Result<usize, PairPhase> {
        // The firmware connects saved networks and releases guest memory as needed.
        let connected=if head==CODE_HEAD {
            // Only the explicitly confirmed generation of a pairing code
            // can open Wi-Fi setup. Polls and automatic refresh stay silent.
            let rc=dsn_wifi_connect_interactive();
            if rc==-1 || rc==ERR_UNAVAILABLE{dsn_wifi_connect()>=0}else{rc>=0}
        }else{match progress {Some(p)=>p.connect(),None=>dsn_wifi_connect()>=0}};
        if !connected {return Err(PairPhase::NetworkError);}
        let n = dsn_net_request(head, body, buffer);
        if n < 0 { return Err(PairPhase::NetworkError); }
        let n = n as usize;
        if n + 4 > buffer.len() { return Err(PairPhase::ServerError); }
        let status = u16::from_be_bytes([buffer[0], buffer[1]]);
        let header_len = u16::from_be_bytes([buffer[2], buffer[3]]) as usize;
        if 4 + header_len + n > buffer.len() { return Err(PairPhase::ServerError); }
        if status == 401 {return Err(PairPhase::Rejected);}
        if status != 200 {
            let payload = &buffer[4 + header_len..4 + header_len + n];
            if status == 400 && payload.windows(b"authorization_pending".len())
                .any(|part| part == b"authorization_pending") {
                return Err(PairPhase::Ready);
            }
            if status == 400 && payload.windows(b"expired_token".len())
                .any(|part| part == b"expired_token") {
                return Err(PairPhase::Expired);
            }
            return Err(PairPhase::ServerError);
        }
        move_response(buffer,4+header_len,n);
        Ok(n)
    }

    fn post(head: &[u8], body: &[u8], buffer: &mut [u8]) -> Result<usize, PairPhase> {
        Self::send(head, body, buffer, None)
    }

    // The scoped reader token is only sent in a request header to the exact
    // production server. No URL, debug output, UI string or QR contains it.
    #[inline(never)]
    fn authorized(&self, prefix: &[u8], buffer: &mut [u8], progress: Option<&mut NetworkProgress>) -> Result<usize, PairPhase> {
        if self.standard() || self.phase != PairPhase::Paired || !valid_token(&self.access_token) {
            return Err(PairPhase::ServerError);
        }
        let mut head = [0u8; 192];
        if prefix.len() + self.access_token.len() + 1 > head.len() { return Err(PairPhase::ServerError); }
        head[..prefix.len()].copy_from_slice(prefix);
        head[prefix.len()..prefix.len() + 72].copy_from_slice(&self.access_token);
        head[prefix.len() + 72] = b'\n';
        let result=Self::send(&head[..prefix.len() + 73], b"", buffer, progress);
        if result==Err(PairPhase::Rejected){self.reject_status(401);}
        result
    }

    #[inline(never)]
    fn load_web_login(&mut self, payload: &mut [u8]) {
        if self.standard() || self.phase != PairPhase::Paired { return; }
        let len = app_read(b"/web-login.json",payload);
        if len > 0 && len as usize <= payload.len() {
            self.parse_web_login(&payload[..len as usize]);
        }
    }

    fn parse_web_login(&mut self, payload: &[u8]) -> bool {
        let Some(code) = json_string(payload, b"user_code").filter(|code| valid_user_code(code)) else { return false; };
        let now = dsn_time();
        let Some(expiry) = json_u32(payload, b"expires_at").or_else(||
            json_u32(payload, b"expires_in").filter(|seconds| *seconds > 0 && *seconds <= 86_400)
                .and_then(|seconds| now.checked_add(seconds))) else { return false; };
        if now < 946_684_800 || expiry <= now || expiry - now > 86_400 { return false; }
        self.web_code.copy_from_slice(code);
        self.web_expires = expiry;
        self.web_valid = true;
        true
    }

    fn web_login_available(&self) -> bool {
        let now = dsn_time();
        self.web_valid && now >= 946_684_800 && self.web_expires > now && self.web_expires - now <= 86_400
    }

    #[inline(never)]
    fn request_web_login(&mut self, response: &mut [u8]) {
        match self.authorized(LOGIN_HEAD, response, None) {
            Ok(n) => {
                if self.parse_web_login(&response[..n]) {
                    let mut path = [0u8; 192];
                    let n=StatsSettings::path(&mut path,b"/web-login.json");
                    if n!=0 {
                        let mut saved=[0u8;64];
                        let mut writer=HistoryJson::new(&mut saved);
                        writer.raw(b"{\"user_code\":\"");
                        writer.raw(&self.web_code);writer.raw(b"\"");
                        writer.field(b"expires_at",self.web_expires as u64);
                        writer.raw(b"}");
                        if let Some(used)=writer.finish(){let _=dsn_fs_write(&path[..n],&saved[..used]);}
                    }
                    self.message = b"Scan to open private statistics";
                    return;
                }
                self.message = b"Invalid web sign-in response";
            }
            Err(PairPhase::NetworkError) => { self.message = b"Offline. Retry Web PIN"; }
            Err(_) => { self.message = b"Web sign-in unavailable. Retry"; }
        }
    }

    #[inline(never)]
    fn begin(&mut self, response: &mut [u8]) {
        match Self::post(CODE_HEAD, b"", response) {
            Ok(n) => {
                let data = &response[..n];
                if let (Some(device), Some(user)) =
                    (json_string(data, b"device_code"), json_string(data, b"user_code")) {
                    if valid_device_code(device) && valid_user_code(user) {
                        self.secret.copy_from_slice(device);
                        self.code.copy_from_slice(user);
                        self.started = dsn_time();
                        self.phase = PairPhase::Code;
                        self.message = b"Approve code in the web portal";
                        return;
                    }
                }
                self.phase = PairPhase::ServerError;
                self.message = b"Unexpected server response";
            }
            Err(e) => {
                self.phase = e;
                self.message = if e==PairPhase::NetworkError{b"Wi-Fi connection unavailable. Retry."}else{b"Cannot reach Techy-Notes"};
            }
        }
    }

    #[inline(never)]
    fn poll(&mut self, resp: &mut [u8]) {
        if self.phase != PairPhase::Code { return; }
        if dsn_time().wrapping_sub(self.started) >= 600 {
            self.phase = PairPhase::Expired;
            self.message = b"Code expired. Start again";
            self.secret.fill(0);
            return;
        }
        let mut body = [0u8; 82];
        let prefix = b"{\"device_code\":\"";
        body[..prefix.len()].copy_from_slice(prefix);
        body[prefix.len()..prefix.len()+64].copy_from_slice(&self.secret);
        let suffix = b"\"}";
        let end = prefix.len()+64;
        body[end..end+suffix.len()].copy_from_slice(suffix);
        match Self::post(TOKEN_HEAD, &body[..end+suffix.len()], resp) {
            Ok(n) => {
                if let Some(token) = json_string(&resp[..n], b"access_token") {
                    if valid_token(token) {
                        if save_reader_token(token) {
                            let _=app_write(REPAIR_FILE,b"0");
                            self.phase = PairPhase::Paired;
                            self.access_token.copy_from_slice(token);
                            self.message = b"Reader paired successfully";
                            self.secret.fill(0);
                            self.code.fill(0);
                            return;
                        }
                        self.phase = PairPhase::ServerError;
                        self.message = b"Cannot save pairing credential";
                        return;
                    }
                }
                self.phase = PairPhase::ServerError;
                self.message = b"Invalid pairing token";
            }
            Err(PairPhase::Ready) => { self.message = b"Awaiting approval. Check pairing again"; }
            Err(PairPhase::Expired) => {
                self.phase = PairPhase::Expired;
                self.secret.fill(0);
                self.message = b"Code expired. Start again";
            }
            Err(e) => {
                if e == PairPhase::NetworkError {
                    self.message = b"Offline. Retry pairing";
                } else {
                    self.message = b"Server error. Retry pairing";
                }
            }
        }
    }

    #[inline(never)]
    fn disconnect(&mut self) -> bool {
        // Remove only this application's saved files. Never report success
        // if the persisted pairing credential could not be removed.
        let mut path=[0u8;192];
        let n=StatsSettings::path(&mut path,STANDARD_CACHE_FILE);
        let failed=if self.standard(){n==0 || dsn_fs_delete(&path[..n])!=0}else{dsn_fs_delete(TOKEN_PATH)!=0};
        if failed {
            self.message = b"Could not forget pairing. Retry.";
            return false;
        }
        clear_account_cache();
        *self = Self::empty();
        true
    }

    // Schedule network work after the host has displayed a progress frame.
    fn schedule(&mut self) {
        if self.pending { return; }
        self.pending = true;
        self.message = match self.phase {
            PairPhase::Code => b"Checking pairing...",
            PairPhase::Paired => b"Generating web sign-in PIN...",
            _ => b"Requesting pairing code...",
        };
    }

    fn activate(&mut self, scratch: &mut [u8]) {
        self.pending = false;
        match self.phase {
            PairPhase::Code => self.poll(scratch),
            PairPhase::Paired => self.request_web_login(scratch), // login only; never overwrite pairing
            _ => self.begin(scratch),
        }
    }
}

// One progress context per user operation, not per HTTP batch.
struct NetworkProgress<'a> {
    ui: &'a Ui,
    page: i32,
    upload: bool,
    connected: bool,
}
impl NetworkProgress<'_> {
    #[inline(never)]
    fn connect(&mut self) -> bool {
        if dsn_wifi_connect()<0 { return false; }
        // C3 hosts defer actual Wi-Fi until the network request suspends the
        // guest. On current supported touch boards the call waits for Wi-Fi.
        // Non-touch readers keep the initial extended wait message.
        if self.ui.touch && !self.connected {
            self.connected=true;
            self.ui.network_progress(self.page,self.upload,true);
            dsn_refresh();
        }
        true
    }
}
impl Ui {
    #[inline(never)]
    fn network_progress(&self,page:i32,upload:bool,connected:bool) {
        dsn_clear();
        self.header(page);
        let top=13+self.ls+self.lt;
        let w=self.w-2*G;
        let h=self.content_bottom()-top-13;
        self.panel(G,top,w,h);
        // Size the icon and text from the drawable space, even in landscape.
        let icon=(h-2*self.lt-self.lb-3*self.ls-30).clamp(16,60);
        let block=2*self.lt+icon+self.lb+3*self.ls+24;
        let y=top+((h-block)/2).max(4);
        dsn_text_box(G+8,y,w-16,2*self.lt,
            if upload{b"Uploading reading history..."}else{b"Refreshing server statistics..."},TITLE,CENTER,2,BOLD);
        let cx=self.w/2;
        let cy=y+2*self.lt+8+icon/2;
        let r=icon/2;
        if connected {
            dsn_stroke(cx-r,cy-r,icon,icon,BLACK,3,r,15);
            dsn_line(cx-r/2,cy,cx-r/8,cy+r/3,4,BLACK);
            dsn_line(cx-r/8,cy+r/3,cx+r/2,cy-r/3,4,BLACK);
        }else{
            // Three segmented Wi-Fi arcs, drawn without image assets/buffers.
            for i in 1..=3 {
                let q=r*i/3;
                dsn_line(cx-q,cy+r/2-q/2,cx-q/2,cy+r/2-q,3,BLACK);
                dsn_line(cx-q/2,cy+r/2-q,cx+q/2,cy+r/2-q,3,BLACK);
                dsn_line(cx+q/2,cy+r/2-q,cx+q,cy+r/2-q/2,3,BLACK);
            }
            dsn_fill_round(cx-3,cy+r/2,6,6,BLACK,3,15);
        }
        let status=if connected{b"Connection established".as_slice()}else{b"Connecting to Wi-Fi..."};
        let sy=cy+r+8;
        text(G+8,sy,w-16,self.lb,status,BODY,CENTER,BOLD);
        let message: &[u8]=if connected{b"Syncing with server. Please wait. This may take a few minutes.".as_slice()}
            else if self.touch{b"Please wait."}
            else{b"Please wait. This may take a few minutes."};
        dsn_text_box(G+8,sy+self.lb+8,w-16,(top+h-sy-self.lb-12).max(0).min(3*self.ls),
            message,SMALL,CENTER,3,0);
    }
    // Keep rendering and hit testing in agreement on both Picco and X3 layouts.
    fn sync_button_bounds(&self) -> (i32, i32, i32, i32) {
        let width = (self.w - 2 * G - 48).min(280).max(120);
        let height = 42;
        ((self.w - width) / 2, self.content_bottom() - height - 28, width, height)
    }

    #[inline(never)]
    fn history_confirmation(&self, kind:u8, totals:&[u32;2]){
        if kind>=2 {self.new_history_dialog(totals,kind==3);return;}
        let (title,message):(&[u8],&[u8])=if kind==1{
            (b"Reader connected. Upload history?",b"Upload local reading history now? Cancel to refresh only.")
        }else{
            (b"Upload this reader's history?",b"Upload only this reader's own history, never copied history. Server statistics will also refresh.")
        };
        self.network_dialog(7,title,message,false,b"Continue");
    }
    // The confirmation uses the same measured action bounds for draw and tap.
    #[inline(never)]
    fn new_history_buttons(&self,label:&[u8])->(i32,i32,i32,i32,i32,i32){
        let (yes,no,_,yw,nw,h)=self.overall_sync_confirmation_buttons(label);
        (yes,no,self.content_bottom()-h-24,yw,nw,h)
    }
    // Measure and draw individual lines. Native GfxRenderer and the desktop
    // target have different multiline wrapping implementations.
    #[inline(never)]
    fn history_paragraph(&self,mut y:i32,message:&[u8],font:i32,flags:i32,draw:bool)->i32{
        let width=self.w-2*G-20;
        let lh=dsn_line_height(font);
        let mut start=0;
        let mut previous=0;
        for i in 0..=message.len(){
            let end=i==message.len();
            if end || message[i]==b' ' || message[i]==b'\n'{
                if previous>start && (dsn_measure_text(&message[start..i],font,flags)>>16) as i32>width{
                    if draw{text(G+10,y,width,lh,&message[start..previous],font,LEFT,flags);}
                    y+=lh;start=previous+1;
                }
                if end || message[i]==b'\n'{
                    if draw{text(G+10,y,width,lh,&message[start..i],font,LEFT,flags);}
                    y+=lh;start=i+1;
                }
                previous=i;
            }
        }
        y+3
    }
    #[inline(never)]
    fn history_content(&self,totals:&[u32;2],font:i32,draw:bool,transfer:bool)->i32{
        let lh=dsn_line_height(font);
        let w=self.w-2*G;
        let mut y=13+self.ls+self.lt+7;
        if transfer{
            y=self.history_paragraph(y,b"Transfer Reading History?",font,BOLD,draw);
            y=self.history_paragraph(y,b"This SD card was used in another reader. Transfer its history if you replaced or upgraded your reader.",font,0,draw);
        }else{
            y=self.history_paragraph(y,b"New Reading History",font,BOLD,draw);
            y=self.history_paragraph(y,b"This reader already has server stats.",font,0,draw);
            y=self.history_paragraph(y,b"Possible reasons:\n- SD card replaced or formatted\n- Reading stats reset\n- History imported from other firmware",font,0,draw);
        }
        let time=if totals[0]<60{label!(n(totals[0]),s(b"s"))}else{dur(totals[0])};
        let sessions=label!(n(totals[1]),s(if totals[1]==1{b" session".as_slice()}else{b" sessions"}));
        if draw{
            self.panel(G+10,y,w-20,2*lh+6);
            text(G+16,y+3,w-32,lh,if transfer{b"History to transfer"}else{b"History to add"},font,CENTER,0);
            text(G+16,y+lh+3,(w-32)/2,lh,time.get(),font,CENTER,BOLD);
            text(G+16+(w-32)/2,y+lh+3,(w-32)/2,lh,sessions.get(),font,CENTER,BOLD);
        }
        y+=2*lh+10;
        if transfer{
            y=self.history_paragraph(y,b"Existing server stats are kept. Previously uploaded history is not added twice.",font,0,draw);
            return self.history_paragraph(y,b"Transfer before reading on this device. After transfer, new sessions sync normally. The old reader cannot upload this same history.",font,0,draw);
        }
        y=self.history_paragraph(y,b"Server stats are kept. Only add history not already uploaded.",font,0,draw);
        y=self.history_paragraph(y,b"One-time confirmation",font,BOLD,draw);
        self.history_paragraph(y,b"After upload, new sessions sync normally. This prompt returns only after the changes above.",font,0,draw)
    }
    #[inline(never)]
    fn new_history_dialog(&self,totals:&[u32;2],transfer:bool){
        let accept:&[u8]=if transfer{b"Transfer"}else{b"Add History"};
        dsn_clear();self.header(7);
        let top=13+self.ls+self.lt;
        let w=self.w-2*G;
        let bottom=if self.touch{self.new_history_buttons(accept).2-8}else{self.content_bottom()-18};
        self.panel(G,top,w,self.content_bottom()-top-13);
        let font=if self.history_content(totals,SMALL,false,transfer)<=bottom{SMALL}else{0};
        // Never draw the explanation over the controls even with unusual
        // theme font metrics. A smaller system font is used only if needed.
        let _=dsn_set_clip(G,top,w,bottom-top);
        self.history_content(totals,font,true,transfer);
        let _=dsn_set_clip(0,0,-1,-1);
        if self.touch{
            let (yes,no,y,yw,nw,h)=self.new_history_buttons(accept);
            for (x,bw,label) in [(yes,yw,accept),(no,nw,b"Cancel".as_slice())]{
                dsn_stroke(x,y,bw,h,BLACK,2,7,15);
                text(x+4,y+(h-self.lb)/2,bw-8,self.lb,label,BODY,CENTER,BOLD);
            }
        }
    }
    #[inline(never)]
    fn network_dialog(&self, page: i32, title: &[u8], message: &[u8], generating: bool, accept: &[u8]) {
        dsn_clear();
        self.header(page);
        let top = 13 + self.ls + self.lt;
        let width = self.w - 2 * G;
        let height = self.content_bottom() - top - 13;
        self.panel(G, top, width, height);
        let (yes, no, y, yes_w, no_w, h) = self.overall_sync_confirmation_buttons(accept);
        // Reserve the action row before laying out text. On physical-key
        // devices the native footer supplies Confirm/Cancel instead.
        let bottom = if generating || !self.touch { top + height - 12 } else { y - 16 };
        let title_h = 2 * self.lt;
        let body_h = 3 * self.ls;
        let block_h = title_h + 12 + body_h;
        let text_top = (top + (bottom - top - block_h) / 2).max(top + 8);
        let body_top = text_top + title_h + 12;
        dsn_text_box(G + 10, text_top, width - 20, title_h, title, TITLE, CENTER, 2, BOLD);
        dsn_text_box(G + 10, body_top, width - 20, body_h.min((bottom - body_top).max(0)), message, SMALL, CENTER, 3, 0);
        if generating || !self.touch { return; }
        for (x, w, label) in [(yes, yes_w, accept), (no, no_w, b"Cancel".as_slice())] {
            dsn_stroke(x, y, w, h, BLACK, 2, 7, 15);
            text(x + 4, y + (h - self.lb) / 2, w - 8, self.lb, label, BODY, CENTER, BOLD);
        }
    }

    #[inline(never)]
    fn configured_confirmation(&self,url:&[u8]){
        dsn_clear();self.header(7);
        let top=13+self.ls+self.lt;let w=self.w-2*G;
        self.panel(G,top,w,self.content_bottom()-top-13);
        let y=top+10;
        dsn_text_box(G+8,y,w-16,2*self.lt,b"Use configured sync account?",TITLE,CENTER,2,BOLD);
        let y=y+2*self.lt+8;
        text(G+8,y,w-16,self.ls,configured_name(url),SMALL,CENTER,BOLD);
        dsn_text_box(G+8,y+self.ls+5,w-16,2*self.ls,url,SMALL,CENTER,2,0);
        dsn_text_box(G+8,y+3*self.ls+10,w-16,2*self.ls,b"Requires CrossPoint-compatible statistics API.",SMALL,CENTER,2,0);
        text(G+8,y+5*self.ls+15,w-16,self.ls,b"Official CrossPoint server:",SMALL,CENTER,0);
        dsn_text_box(G+8,y+6*self.ls+18,w-16,2*self.ls,SYNC_CROSSPOINT,SMALL,CENTER,2,0);
        if self.touch{
            let (yes,no,y,yw,nw,h)=self.configured_sync_buttons();
            for (x,bw,label) in [(yes,yw,b"Sync now".as_slice()),(no,nw,b"Cancel".as_slice())]{
                dsn_stroke(x,y,bw,h,BLACK,2,7,15);
                text(x+4,y+(h-self.lb)/2,bw-8,self.lb,label,BODY,CENTER,BOLD);
            }
        }
    }
    #[inline(never)]
    fn sync_unpair_confirmation(&self, disconnecting: bool) {
        self.network_dialog(7,if disconnecting{b"Disconnecting reader..."}else{b"Disconnect this reader?"},
            if disconnecting{b"Please wait."}else{b"Saved pairing and server totals will be cleared. Device stats stay."},
            disconnecting,b"Disconnect");
    }

    #[inline(never)]
    fn sync_page(&self, pairing: &Pairing) {
        dsn_clear();
        self.header(6);
        let x = G;
        let w = self.w - 2 * G;
        let y = 13 + self.ls + self.lt;
        let h = (self.content_bottom() - y - 13).max(1);
        self.panel(x, y, w, h);
        if pairing.needs_repair() {
            let tx=x+12;let tw=w-24;
            let moved=pairing.message==MOVED_READER;
            dsn_text_box(tx,y+12,tw,2*self.lt,pairing.message,TITLE,CENTER,2,BOLD);
            dsn_text_box(tx,y+2*self.lt+16,tw,3*self.ls,if moved{b"This SD card was used in another reader. Pair with your existing account."}else{b"Your server pairing is no longer valid. Pair again to continue syncing."},SMALL,CENTER,3,0);
            dsn_text_box(tx,y+2*self.lt+20+3*self.ls,tw,2*self.ls,b"Your reading history is preserved.",SMALL,CENTER,2,BOLD);
            let (bx,by,bw,bh)=self.sync_button_bounds();
            if self.touch{dsn_stroke(bx,by,bw,bh,BLACK,2,7,15);}
            text(bx+4,by+(bh-self.lb)/2,bw-8,self.lb,if moved{b"Pair This Reader"}else{b"Re-pair Reader"},BODY,CENTER,BOLD);
            return;
        }
        if pairing.phase == PairPhase::Paired {
            let tx=x+12;let tw=w-24;
            text(tx,y+18,tw,self.lt,b"READER PAIRED",TITLE,CENTER,BOLD);
            let qy=y+self.lt+65;
            let size=(self.sync_button_bounds().1-qy-2*self.ls-12).min(w-32).min(260);
            text(tx,y+self.lt+32,tw,self.ls,b"sync.techy-notes.com/signin",SMALL,CENTER,0);
            if pairing.web_login_available(){
                let drawn=size>=90&&draw_pairing_qr(&pairing.web_code,true,(self.w-size)/2,qy,size);
                let next=qy+if drawn{size}else{0};
                text(tx,next,tw,self.lt,&pairing.web_code,TITLE,CENTER,BOLD);
                text(tx,next+self.lt,tw,self.ls,b"Single use, up to 24 hours",SMALL,CENTER,0);
            }else{text(tx,qy,tw,self.ls,pairing.message,SMALL,CENTER,0);}
            let (bx,by,bw,bh)=self.sync_button_bounds();
            dsn_stroke(bx,by,bw,bh,BLACK,2,7,15);
            text(bx+4,by+(bh-self.lb)/2,bw-8,self.lb,if pairing.web_login_available(){b"New Web PIN"}else{b"Open Web Stats"},BODY,CENTER,BOLD);
            return;
        }
        let tx = x + 12;
        let tw = w - 24;
        let mut yy = y + 14;
        text(tx, yy, tw, self.lt, b"Techy-Notes Sync", TITLE, CENTER, BOLD);
        yy += self.lt + 13;
        text(tx, yy, tw, self.lb, if pairing.phase == PairPhase::Paired {
            b"READER PAIRED" } else { b"NOT PAIRED" }, BODY, CENTER, BOLD);
        yy += self.lb + 14;
        dsn_text_box(tx, yy, tw, 2*self.lb, pairing.message, BODY, CENTER, 2, 0);
        yy += 2*self.lb + 8;
        if pairing.phase == PairPhase::Code {
            if self.w >= 640 {
                // Landscape: QR and pairing instructions share the card.
                let qx = x + 18;
                let qy = y + 105;
                if !draw_pairing_qr(&pairing.code, false, qx, qy, 205) {
                    text(tx, qy, tw, self.lb, b"QR unavailable", SMALL, CENTER, 0);
                }
                let rx = x + 243;
                let rw = (w - 260).max(100);
                text(rx, y + 138, rw, self.lt, &pairing.code, TITLE, CENTER, BOLD);
                text(rx, y + 174, rw, self.lb, b"sync.techy-notes.com/link", SMALL, CENTER, 0);
                text(rx, y + 202, rw, self.lb, b"Sign in or continue as guest", SMALL, CENTER, 0);
                if !self.touch {
                    text(rx, y + 244, rw, self.lb, b"Open: Check pairing", BODY, CENTER, BOLD);
                }
            } else {
                // Portrait: keep the link above the QR and touch action below.
                text(tx, yy, tw, self.lt, &pairing.code, TITLE, CENTER, BOLD);
                yy += self.lt + 9;
                text(tx, yy, tw, self.lb, b"sync.techy-notes.com/link", SMALL, CENTER, 0);
                yy += self.lb + 8;
                text(tx, yy, tw, self.lb, b"Sign in or continue as guest", SMALL, CENTER, 0);
                yy += self.lb + 20;
                let _ = draw_pairing_qr(&pairing.code, false, (self.w - 246) / 2, yy, 260);
                if !self.touch {
                    text(tx, yy + 252, tw, self.lb, b"Open: Check pairing", BODY, CENTER, BOLD);
                }
            }
        } else {
            let hint:&[u8]=if pairing.phase==PairPhase::NetworkError{b"Connect to Wi-Fi and try again."}else{b"Pair without an existing account"};
            text(tx, yy, tw, self.lb, hint, SMALL, CENTER, 0);
            if !self.touch {
                yy += self.lb + 20;
                text(tx, yy, tw, self.lb, b"Open: Generate pairing code", BODY, CENTER, BOLD);
            }
        }
        if self.touch && !pairing.pending {
            let (bx, by, bw, bh) = self.sync_button_bounds();
            dsn_stroke(bx, by, bw, bh, BLACK, 2, 8, 15);
            let label: &[u8] = match pairing.phase {
                PairPhase::Code => b"Check Pairing",
                PairPhase::Paired => if pairing.web_login_available() {
                    b"New Web PIN"
                } else { b"Open Web Stats" },
                _ => b"Generate Code",
            };
            text(bx + 8, by + (bh - self.lb) / 2, bw - 16, self.lb,
                 label, BODY, CENTER, BOLD);
        }
    }
}

#[inline(never)]
fn clear_account_cache(){clear_account_cache_impl(false);}
#[inline(never)]
fn clear_account_cache_preserving_history(){clear_account_cache_impl(true);}
#[inline(never)]
fn clear_account_cache_impl(preserve_history:bool){
        let mut path = [0u8; 192];
        let n = dsn_fs_app_dir(&mut path);
        if n > 0 {
            let end = n as usize;
            static SUFFIXES: [&[u8]; 14] = [b"/server-overview.json", b"/web-login.json", STANDARD_CACHE_FILE,
                           b"/server-overview.json.bak", b"/web-login.json.bak",
                           b"/server-overview.json.part", b"/web-login.json.part",
                           b"/history-upload-v1", b"/history-upload-v1.bak", b"/history-upload-v1.part", CALENDAR_CACHE_FILE, b"/server-calendar.bin.bak", b"/server-calendar.bin.part", b"/refresh-diagnostic"];
            for suffix in SUFFIXES.iter().copied() {
                if preserve_history && suffix.starts_with(HISTORY_STATE){continue;}
                if end + suffix.len() <= path.len() {
                    path[end..end + suffix.len()].copy_from_slice(suffix);
                    let _ = dsn_fs_delete(&path[..end + suffix.len()]);
                }
            }
        }
}
