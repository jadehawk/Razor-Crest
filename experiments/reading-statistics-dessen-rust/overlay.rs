// Shared WebUI preferences; the native editor never reads browser login keys.
const OVERLAY_SETTINGS:&[u8]=b"/web-settings.json";
const OVERLAY_OWNER:&[u8]=b"/rs-overlay-owner.png";
const OVERLAY_PENDING:&[u8]=b"/rs-overlay-pending.png";
const OVERLAY_LEGACY:&[u8]=b"/web-overlay.png";
const OVERLAY_PATH:&[u8]=b"/sleep-overlay.png";
const OVERLAY_BMP:&[u8]=b"/sleep-overlay.bmp";
const OVERLAY_LABELS:[&[u8];7]=[b"Today",b"Daily goal",b"Streak",b"Books finished",b"Month",b"All time",b"Yearly book goal"];
const OVERLAY_POSITIONS:[&[u8];3]=[b"Bottom",b"Top",b"Middle"];
const OVERLAY_BORDERS:[&[u8];3]=[b"Plain",b"Ripped paper",b"Receipt"];
const OVERLAY_DECORS:[&[u8];7]=[b"None",b"Tiny books",b"Flowers",b"Cats",b"Dogs",b"Birds",b"Airplanes"];
const OVERLAY_DEVICES:[&[u8];12]=[b"xteink_x3",b"xteink_x4",b"xteink_x4_classic",b"xteink_x4_pro",b"picco",b"eego_a4",b"sticky",b"m5stack_paper_mono",b"metalio_eink4",b"onepage",b"other",b"metalio_eink4_plus"];
struct OverlayPrefs{enabled:bool,server:bool,position:u8,border:u8,decor:u8,mask:u8,goal:u32,year_goal:u32,device:u8}
fn overlay_option(value:Option<&[u8]>,choices:&[&[u8]])->u8{choices.iter().position(|&v|Some(v)==value).unwrap_or(0) as u8}
// Select the other ownership slot before replacing the live overlay.
// No rename extension is needed, so the stock Dessen runtime also works.
// Never overwrite the only copy that matches the current live image.
#[inline(never)]
fn overlay_stage(live:u64,scratch:&mut [u8])->Option<&'static [u8]>{
 if live==0{return Some(OVERLAY_OWNER);}
 if sleep_digest(OVERLAY_OWNER,scratch)==live{return Some(OVERLAY_PENDING);}
 if sleep_digest(OVERLAY_PENDING,scratch)==live{return Some(OVERLAY_OWNER);}
 let mut path=[0u8;192];let n=StatsSettings::path(&mut path,OVERLAY_LEGACY);
 if n!=0&&sleep_digest(&path[..n],scratch)==live{Some(OVERLAY_OWNER)}else{None}
}
#[inline(never)]
fn overlay_clear_owners(){
 let _=dsn_fs_delete(OVERLAY_OWNER);
 let _=dsn_fs_delete(OVERLAY_PENDING);
 let mut path=[0u8;192];let n=StatsSettings::path(&mut path,OVERLAY_LEGACY);
 if n!=0{let _=dsn_fs_delete(&path[..n]);}
}
impl OverlayPrefs{
 #[inline(never)]
 fn save_year_goal(goal:u32,scratch:&mut [u8])->bool{
  let mut saved=Self::load(scratch);
  saved.year_goal=goal;
  saved.save(scratch)
 }
 #[inline(never)]
 fn load(scratch:&mut [u8])->Self{
  let live=sleep_digest(OVERLAY_PATH,scratch);
  let enabled=live!=0&&overlay_stage(live,scratch).is_some();
  let n=app_read(OVERLAY_SETTINGS,scratch);
  let data=if n>0&&n as usize<=scratch.len(){&scratch[..n as usize]}else{b""};
  let mut mask=63;
  if let Some(m)=json_u32(data,b"mask").filter(|&v|v<=127){mask=m as u8;}
  else if let Some(rest)=session_field(data,b"metrics"){
   if let Some(end)=rest.iter().position(|&b|b==b']'){
    mask=0;for(i,name)in OVERLAY_LABELS.iter().enumerate(){
     if rest[..end].windows(name.len()+2).any(|w|w[0]==b'"'&&w[name.len()+1]==b'"'&&&w[1..name.len()+1]==*name){mask|=1<<i;}
    }
   }
  }
  let dev=session_string(data,b"device");
  Self{enabled,server:session_string(data,b"source")==Some(b"All devices"),position:overlay_option(session_string(data,b"position"),&OVERLAY_POSITIONS),
   border:overlay_option(session_string(data,b"border"),&OVERLAY_BORDERS),decor:overlay_option(session_string(data,b"decorator"),&OVERLAY_DECORS),
   mask,goal:json_u32(data,b"goal").filter(|&v|(1..=1440).contains(&v)).unwrap_or(30),
   year_goal:json_u32(data,b"yearGoal").filter(|&v|(1..=1000).contains(&v)).unwrap_or(25),
   device:OVERLAY_DEVICES.iter().position(|&v|Some(v)==dev).map_or(255,|i|i as u8)}
 }
 #[inline(never)]
 fn save(&self,scratch:&mut [u8])->bool{
  let mut writer=HistoryJson::new(scratch);
  writer.raw(b"{\"border\":\"");
  writer.raw(OVERLAY_BORDERS[self.border as usize]);writer.raw(b"\"");
  writer.quoted(b"decorator",OVERLAY_DECORS[self.decor as usize]);
  writer.quoted(b"source",if self.server{b"All devices"}else{b"Device"});
  writer.quoted(b"position",OVERLAY_POSITIONS[self.position as usize]);
  writer.field(b"goal",self.goal as u64);
  writer.field(b"yearGoal",self.year_goal as u64);
  writer.field(b"mask",self.mask as u64);
  if let Some(device)=OVERLAY_DEVICES.get(self.device as usize){writer.quoted(b"device",device);}
  writer.raw(b"}");
  let Some(n)=writer.finish()else{return false;};
  app_write(OVERLAY_SETTINGS,&scratch[..n])
 }
}
// Count distinct recorded completions, not merely opened books. Imported totals
// without completion records do not invent a finish date or a completed book.
#[inline(never)]
fn overlay_finished(scratch:&mut [u8])->u32{
 let mut batch=SessionIds::new();let mut after=None;let mut total=0;
 loop{
  batch.len=0;batch.overflow=false;
  session_lines(scratch,&mut |line|{
   if let Some((id,_,_,_))=session_meta(line){
    if session_num(line,b"to")==Some(10000){batch.insert(id,after.as_ref());}
   }
  });
  total+=batch.len as u32;
  if !batch.overflow{return total;}after=Some(batch.ids[batch.len-1]);
 }
}
// This is not the dashboard account cache. It contains only dated metrics,
// supplied by the WebUI after a successful server refresh.
struct OverlayMetrics{available:bool,day:u32,total:u32,today:u32,month:u32,streak:u32,books:u32,annual:u32}
impl OverlayMetrics{
 fn load(st:&Stats,server:&ServerOverall,paired:bool,web:bool,scratch:&mut [u8])->Self{
  if web{
   let n=app_read(b"/web-overlay-stats.json",&mut scratch[..512]);
   let data=if n>0&&n<=512{&scratch[..n as usize]}else{b""};
   let day=json_u32(data,b"day").filter(|&v|(10957..=47482).contains(&v)).unwrap_or(0);
   let total=json_u32(data,b"total").filter(|&v|v!=MISSING_STAT);
   let available=day!=0&&total.is_some()&&json_u32(data,b"version")==Some(1);
   let same_day=!st.date_current||day==st.end;
   let (y,m,_)=civil_from_days(day);
   let (cy,cm,_)=civil_from_days(st.end);
   let metric=|k:&[u8],ok:bool|if ok{json_u32(data,k).unwrap_or(MISSING_STAT)}else{MISSING_STAT};
   Self{available,day,total:total.unwrap_or(MISSING_STAT),today:metric(b"today",same_day),month:metric(b"month",!st.date_current||(y,m)==(cy,cm)),streak:metric(b"streak",same_day),books:metric(b"books",true),annual:metric(b"annual",!st.date_current||y==cy)}
  }else{
   Self{available:paired&&server.available,day:0,total:server.total_seconds,today:server.today_seconds,month:if server.standard{MISSING_STAT}else{server.month_seconds},streak:server.current_streak,books:if server.standard{server.books}else{server.books_finished},annual:if server.finished_year!=0&&st.date_current&&civil_from_days(st.end).0==server.finished_year{server.finished_this_year}else{MISSING_STAT}}
  }
 }
}
#[inline(never)]
fn overlay_publish(p:&OverlayPrefs,st:&Stats,server:&OverlayMetrics,month_day:u32,w:usize,h:usize,scratch:&mut [u8],save_prefs:bool)->&'static [u8]{
 let live=sleep_digest(OVERLAY_PATH,scratch);
 let Some(stage)=overlay_stage(live,scratch)else{return b"Another PNG overlay exists"};
 if !p.enabled{
  if live!=0&&dsn_fs_delete(OVERLAY_PATH)!=0{return b"Could not remove overlay";}
  overlay_clear_owners();
  return if p.save(scratch){b"Overlay off"}else{b"Could not save preferences"};
 }
 if sleep_digest(OVERLAY_BMP,scratch)!=0{return b"Another BMP overlay takes priority";}
 if p.server&&!server.available{return b"Server stats unavailable";}
 if !p.server&&st.err==ERR_UNAVAILABLE{return b"Local stats unavailable";}
 let finished=if p.server{server.books}else if p.mask&8!=0{if st.native_stats{overlay_finished(scratch)}else{cache_finished(st,scratch)}}else{0};
 let dated=st.date_current&&month_day>0;
 let today=if p.server{server.today}else if dated{st.day[30]}else{MISSING_STAT};
 let streak=if p.server{server.streak}else if dated{st.streak}else{MISSING_STAT};
 let month=if p.server{server.month}else if dated{st.day[31-month_day.min(31) as usize..].iter().fold(0u32,|a,&v|a.saturating_add(v))}else{MISSING_STAT};
 let total=if p.server{server.total}else{st.total};
 let annual=p.server&&server.available&&server.annual!=MISSING_STAT;
 let mut rows:[(u8,S);7]=core::array::from_fn(|_|(0,S::new()));let mut n=0;
 for i in 0..7u8{
  if i==6&&!annual{continue;}
  if p.mask&(1<<i)==0{continue;}
  let value=match i{
   0=>if today==MISSING_STAT{label!(s(b"--"))}else{dur(today)},
   1=>if today==MISSING_STAT{label!(s(b"--"))}else{label!(n(today/60),s(b" / "),n(p.goal),s(b" min"))},
   2=>if streak==MISSING_STAT{label!(s(b"--"))}else{label!(n(streak),s(b" days"))},
   3=>if finished==MISSING_STAT{label!(s(b"--"))}else{label!(n(finished))},
   4=>if month==MISSING_STAT{label!(s(b"--"))}else{dur(month)},
   5=>dur(total),
   _=>label!(n(server.annual),s(b" / "),n(p.year_goal))
  };rows[n]=(i,value);n+=1;
 }
 if n==0{return b"Select at least one statistic";}
 if save_prefs&&!p.save(scratch){return b"Could not save preferences";}
 let Some(n)=overlay_png(scratch,w,h,p,&rows[..n])else{return b"Overlay exceeds app memory"};
 if dsn_fs_write(stage,&scratch[..n])!=0{return b"Could not stage overlay owner";}
 if dsn_fs_write(OVERLAY_PATH,&scratch[..n])!=0{return b"Could not write overlay";}
 if stage==OVERLAY_PENDING&&dsn_fs_write(OVERLAY_OWNER,&scratch[..n])!=0{return b"Overlay saved; ownership pending";}
 let _=dsn_fs_delete(OVERLAY_PENDING);
 let mut path=[0u8;192];let len=StatsSettings::path(&mut path,OVERLAY_LEGACY);
 if len!=0{let _=dsn_fs_delete(&path[..len]);}
 b"Overlay refreshed"
}
impl Ui{
 // Use only a newly accepted account snapshot. An owned, enabled PNG is
 // the opt-in; never create a new overlay or overwrite a foreign image.
 #[inline(never)]
 fn refresh_overlay(&self,st:&Stats,server:&ServerOverall,month_day:u32,scratch:&mut [u8]){
  let p=OverlayPrefs::load(scratch);
  if !p.enabled{return;}
  let metrics=OverlayMetrics::load(st,server,true,false,scratch);
  let _=overlay_publish(&p,st,&metrics,month_day,self.overlay_size.0,self.overlay_size.1,scratch,false);
 }
 // Single compact page; metrics are a 2-column group, every control uses the
 // same geometry for drawing, touch hit-testing and physical focus.
 fn overlay_bounds(&self,i:u8,annual:bool,help:bool)->(i32,i32,i32,i32){
  let top=13+self.ls+self.lt;let w=self.w-2*G;
  let reserve=if self.touch&&!help{2*self.ls+24}else{5*self.ls+32};
  let rh=((self.content_bottom()-top-reserve)/if annual{12}else{11}).min(self.lb+38).max(1);
  let a=u8::from(annual);
  let row=match i{0=>0,1=>1,2..=7=>2+(i-2)/2,13=>5,8=>5+a,14=>6+a,9=>7+a,10=>8+a,11=>9+a,_=>10+a};
  let grid=(2..=7).contains(&i);
  let x=if grid&&i%2==1{G+w/2+3}else{G};
  (x,top+row as i32*rh+if row>=2{self.ls+6}else{0},if grid{w/2-3}else{w},rh-if self.touch{8}else{4})
 }
 #[inline(never)]
 fn overlay_page(&self,p:&OverlayPrefs,focus:u8,server:&OverlayMetrics,annual:bool,status:&[u8],dedicated:bool,editing:bool){
  dsn_clear();self.header(9);
  let help=dedicated&&(!server.available||server.day!=0);
  let(_,my,_,_)=self.overlay_bounds(2,annual,help);
  text(G,my-self.ls-4,self.w-2*G,self.ls,b"Sleep Overlay Stats",SMALL,LEFT,BOLD);
  // Match all controls to the longest two-column checkbox caption.
  // The annual checkbox has a full-width row and shares the same face.
  let (_,_,grid_w,_)=self.overlay_bounds(2,annual,help);
  let button_font=compact_group_font(&OVERLAY_LABELS[..6],grid_w-34,BOLD);
  let button_lh=dsn_line_height(button_font);
  for i in 0..15u8{
   if i==13&&!annual{continue;}
   let(x,y,w,h)=self.overlay_bounds(i,annual,dedicated&&(!server.available||server.day!=0));
   if !self.touch&&editing&&focus==i{dsn_fill_round(x,y,w,h,LIGHT,5,15);}
   dsn_stroke(x,y,w,h,BLACK,1,5,15);
   if (2..=7).contains(&i)||i==13{
    let id=if i==13{6}else{i-2};let b=(p.mask&(1<<id))!=0;let cy=y+(h-16)/2;
    dsn_stroke(x+7,cy,16,16,BLACK,1,2,15);
    if b{dsn_line(x+10,cy+8,x+14,cy+12,2,BLACK);dsn_line(x+14,cy+12,x+20,cy+3,2,BLACK);}
    text(x+29,y+(h-button_lh)/2,w-34,button_lh,OVERLAY_LABELS[id as usize],button_font,LEFT,BOLD);continue;
   }
   let (label,value)=match i{
    0=>(b"Enable overlay".as_slice(),S::literal(if p.enabled{b"On"}else{b"Off"})),
    1=>(b"Stats source".as_slice(),S::literal(if p.server{if server.available{b"Server"}else{b"Unavailable"}}else{b"Device"})),
    8=>(b"Daily goal".as_slice(),label!(n(p.goal),s(b" min >"))),
    14=>(b"Books goal (year)".as_slice(),label!(n(p.year_goal),s(b" >"))),
    9=>(b"Position".as_slice(),S::literal(OVERLAY_POSITIONS[p.position as usize])),
    10=>(b"Border".as_slice(),S::literal(OVERLAY_BORDERS[p.border as usize])),
    11=>(b"Decorator".as_slice(),S::literal(OVERLAY_DECORS[p.decor as usize])),
    _=>(b"Save & Refresh Overlay".as_slice(),S::new())
   };
   if i==12{text(x+4,y+(h-button_lh)/2,w-8,button_lh,label,button_font,CENTER,BOLD);}
   else{
    let vw=((dsn_measure_text(value.get(),button_font,BOLD)>>16) as i32+12).min(w/2);
    text(x+8,y+(h-button_lh)/2,w-vw-16,button_lh,label,button_font,LEFT,BOLD);
    text(x+w-vw-7,y+(h-button_lh)/2,vw,button_lh,value.get(),button_font,RIGHT,BOLD);
   }
  }
  let(_,y,_,h)=self.overlay_bounds(12,annual,help);
  let fy=y+h+6;
  if dedicated&&!server.available{
   text(G,fy,self.w-2*G,self.ls,b"Server: open File Transfer / WebUI",SMALL,CENTER,0);
   text(G,fy+self.ls,self.w-2*G,self.ls,b"Reading Statistics > Server",SMALL,CENTER,0);
  }else if dedicated&&server.day!=0{
   let(yr,mo,dy)=civil_from_days(server.day);
   let msg=label!(s(b"WebUI snapshot: "),n(yr),s(b"-"),n(mo),s(b"-"),n(dy));
   text(G,fy,self.w-2*G,self.ls,msg.get(),SMALL,CENTER,0);
   text(G,fy+self.ls,self.w-2*G,self.ls,b"Refresh in WebUI for latest stats",SMALL,CENTER,0);
  }else if !self.touch{
   let info=label!(n(self.w as u32),s(b" x "),n(self.h as u32),s(b" - Back"));
   text(G,fy,self.w-2*G,self.ls,info.get(),SMALL,CENTER,0);
  }
  if !status.is_empty(){let sy=if self.touch{self.content_bottom()-self.ls-12}else{fy+2*self.ls+2};text(G,sy,self.w-2*G,self.ls,status,SMALL,CENTER,BOLD);}
  if self.buttons&&!self.touch{let _=dsn_button_hints(if editing{b"Back\nSelect\nUp\nDown"}else{b"Exit\nEdit\nPrev Page\nNext Page"});}
  dsn_refresh();
 }
 // Modal adjustment: explicit touch targets and physical +/- navigation.
 #[inline(never)]
 fn goal_dialog(&self,original:u32,yearly:bool)->u32{
  let mut value=original;let step=if yearly{1}else{5};let max=if yearly{1000}else{1440};
  let w=self.w-2*G;let h=(self.lb*6+80).min(self.content_bottom()-32);
  let x=G;let y=(self.content_bottom()-h)/2;let bh=(self.lb+22).max(42);
  let by=y+h-bh-10;let half=(w-30)/2;let cy=y+self.lt+28;let side=(w/5).max(40);
  let minus=(x+10,cy,side,bh);let plus=(x+w-side-10,cy,side,bh);
  let cancel=(x+10,by,half,bh);let apply=(x+20+half,by,half,bh);
  loop{
   dsn_clear();self.header(9);self.panel(x,y,w,h);
   text(x+8,y+10,w-16,self.lt,if yearly{b"Set Yearly Book Goal"}else{b"Set Daily Goal"},TITLE,CENTER,BOLD);
   text(x+side+14,cy,w-2*side-28,bh,label!(n(value)).get(),TITLE,CENTER,BOLD);
   text(x+8,cy+bh+8,w-16,self.ls,if yearly{b"Books per year"}else{b"Minutes per day"},SMALL,CENTER,0);
   text(x+8,cy+bh+self.ls+13,w-16,self.ls,b"Side buttons or +/-",SMALL,CENTER,0);
   for (rect,l) in [(minus,b"-".as_slice()),(plus,b"+"),(cancel,b"Cancel"),(apply,b"Apply")]{
    let(a,b,c,d)=rect;dsn_stroke(a,b,c,d,BLACK,1,5,15);text(a+3,b+(d-self.ls)/2,c-6,self.ls,l,SMALL,CENTER,BOLD);
   }
   if self.buttons&&!self.touch{let _=dsn_button_hints(b"Cancel\nApply\nMinus\nPlus");}
   dsn_refresh();
   let e=dsn_wait_event();
   match e&255{
    1=>return value,2=>return original,
    3|8=>value=value.saturating_sub(step).max(1),
    4|7=>value=value.saturating_add(step).min(max),
    5=>{let tx=((e>>8)&0xfff) as i32;let ty=((e>>20)&0xfff) as i32;
     if hit(tx,ty,minus){value=value.saturating_sub(step).max(1);}
     else if hit(tx,ty,plus){value=value.saturating_add(step).min(max);}
     else if hit(tx,ty,cancel){return original;}
     else if hit(tx,ty,apply){return value;}
    },_=>{}
   }
  }
 }
 #[inline(never)]
 fn overlay_editor(&self,st:&Stats,server:&ServerOverall,paired:bool,month_day:u32,scratch:&mut [u8],dedicated:bool)->i32{
  let mut p=OverlayPrefs::load(scratch);let mut focus=0u8;let mut status:&[u8]=b"";
  let metrics=OverlayMetrics::load(st,server,paired,dedicated,scratch);
  let server=&metrics;
  let mut editing=!dedicated||self.touch;
  loop{
   let annual=p.server&&server.available&&server.annual!=MISSING_STAT;
   let order:&[u8]=if annual{&[0,1,2,3,4,5,6,7,13,8,14,9,10,11,12]}else{&[0,1,2,3,4,5,6,7,8,14,9,10,11,12]};
   self.overlay_page(&p,focus,server,annual,status,dedicated,editing);
   let e=dsn_wait_event();let k=e&255;
   if k==2{
    if dedicated&&!self.touch&&editing{editing=false;continue;}return 0;
   }
   if dedicated&&(self.touch||!editing)&&matches!(k,3|4|7|8|9|10){return if matches!(k,4|7|9){1}else{-1};}
   if dedicated&&!editing&&k==1{editing=true;continue;}
   if matches!(k,3|4|7|8){let idx=order.iter().position(|&i|i==focus).unwrap_or(0);focus=order[(idx+if matches!(k,4|7){1}else{order.len()-1})%order.len()];continue;}
   let mut apply=k==1;
   if k==5{
    let x=((e>>8)&0xfff) as i32;let y=((e>>20)&0xfff) as i32;
    if y<13+self.ls+self.lt&&x<G+55{return 0;}
    for &i in order{if hit(x,y,self.overlay_bounds(i,annual,dedicated&&(!server.available||server.day!=0))){focus=i;apply=true;break;}}
   }
   if !apply{continue;}
   status=b"";
   match focus{
    0=>p.enabled=!p.enabled,
    1=>{if p.server||server.available{p.server=!p.server;}else{status=b"Server stats unavailable";}},
    2..=7=>p.mask^=1<<(focus-2),13=>p.mask^=64,
    14=>{
      let goal=self.goal_dialog(p.year_goal,true);
      if goal!=p.year_goal{
       if OverlayPrefs::save_year_goal(goal,scratch){p.year_goal=goal;}else{status=b"Could not save yearly goal";}
      }
    },
    8=>p.goal=self.goal_dialog(p.goal,false),
    9=>p.position=(p.position+1)%3,10=>p.border=(p.border+1)%3,11=>p.decor=(p.decor+1)%7,
    _=>{
     dsn_clear();self.header(9);
     let y=self.content_bottom()/2-self.lt;
     text(G,y,self.w-2*G,self.lt,if p.enabled{b"Generating Sleep Overlay"}else{b"Removing Sleep Overlay"},TITLE,CENTER,BOLD);
     text(G,y+self.lt+10,self.w-2*G,self.lb,b"Please wait...",BODY,CENTER,0);
     dsn_refresh();
     status=overlay_publish(&p,st,server,month_day,self.overlay_size.0,self.overlay_size.1,scratch,true);
    }
   }
  }
 }
}
include!("overlay_png.rs");
