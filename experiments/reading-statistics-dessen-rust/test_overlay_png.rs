// Host-only encoder stress test; same renderer source as the guest.
#![allow(dead_code)]
struct S(Vec<u8>);
impl S {fn get(&self)->&[u8]{&self.0}}
struct OverlayPrefs{position:u8,border:u8,decor:u8}
const OVERLAY_LABELS:[&[u8];7]=[b"Today",b"Daily goal",b"Streak",b"Books finished",b"Month",b"All time",b"Yearly book goal"];
include!("overlay_png.rs");
fn main(){
 let root=std::env::args().nth(1).unwrap();let mut max=0;
 // Test-only reference renderer for exact all-time/completed statistics.
 if let Some(total)=std::env::args().nth(2){
  let finished=std::env::args().nth(3).unwrap();
  let rows=[(3,S(finished.into_bytes())),(5,S(total.into_bytes()))];
  let mut buf=[0u8;5452];let p=OverlayPrefs{position:0,border:0,decor:0};
  let n=overlay_png(&mut buf,480,800,&p,&rows).unwrap();
  std::fs::write(root,&buf[..n]).unwrap();return;
 }
 let rows:Vec<(u8,S)>=[b"23h 59m".as_slice(),b"1439 / 1440 min",b"365 days",b"12345",b"123h 45m",b"12345h 59m",b"999 / 1000"].iter().enumerate().map(|(i,v)|(i as u8,S(v.to_vec()))).collect();
 for (w,h) in [(480,800),(528,792),(552,768)] {
  for border in 0..3{for decor in 0..7{for position in 0..3{
   let mut buf=[0u8;5452];let p=OverlayPrefs{position,border,decor};
   let n=overlay_png(&mut buf,w,h,&p,&rows).unwrap_or_else(||panic!("overflow {w}x{h} {border} {decor} {position}"));
   max=max.max(n);
   std::fs::write(format!("{root}/{w}-{h}-{border}-{decor}-{position}.png"),&buf[..n]).unwrap();
  }}}
 }
 println!("All 189 native combinations rendered, largest PNG {max} bytes");
}
