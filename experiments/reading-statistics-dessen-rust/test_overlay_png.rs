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
 assert_eq!(overlay_canvas_dimensions(456,810),(684,1216));
 assert_eq!(overlay_canvas_dimensions(456,811),(684,1216));
 assert_eq!(overlay_canvas_dimensions(684,1216),(684,1216));
 // Model the actual safe area separately from the panel fields of dsn_device_info.
 let mut device=[0u8;24];
 for (pw,ph) in [(456u16,810u16),(456,811),(684,1216)]{
  device[4..6].copy_from_slice(&pw.to_le_bytes());
  device[6..8].copy_from_slice(&ph.to_le_bytes());
  assert_eq!(overlay_device_dimensions(454,802,&device,24),(684,1216));
 }
 for (pw,ph) in [(552u16,768u16),(768,552)] {
  device[4..6].copy_from_slice(&pw.to_le_bytes());
  device[6..8].copy_from_slice(&ph.to_le_bytes());
  assert_eq!(overlay_device_dimensions(pw as usize-16,ph as usize-40,&device,24),(pw as usize,ph as usize));
 }
 device[4..6].copy_from_slice(&480u16.to_le_bytes());
 device[6..8].copy_from_slice(&800u16.to_le_bytes());
 assert_eq!(overlay_device_dimensions(478,790,&device,24),(478,790));
 assert_eq!(overlay_device_dimensions(454,802,&device,4),(454,802));
 assert_eq!(overlay_device_dimensions(454,802,&[],24),(454,802));
 for (w,h) in [(480,800),(528,792),(552,768),(684,1216)] {
  for border in 0..3{for decor in 0..7{for position in 0..3{
   let mut buf=[0u8;8192];let p=OverlayPrefs{position,border,decor};
   let n=overlay_png(&mut buf,w,h,&p,&rows).unwrap_or_else(||panic!("overflow {w}x{h} {border} {decor} {position}"));
   max=max.max(n);
   std::fs::write(format!("{root}/{w}-{h}-{border}-{decor}-{position}.png"),&buf[..n]).unwrap();
  }}}
 }
 println!("All 252 native combinations rendered, largest PNG {max} bytes");
}
