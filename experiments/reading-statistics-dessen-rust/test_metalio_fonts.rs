//! Host test for the actual font pack, selection, layout and drawing code.
use std::sync::atomic::{AtomicUsize,Ordering::Relaxed};
static READS: AtomicUsize=AtomicUsize::new(0);
static FALLBACKS: AtomicUsize=AtomicUsize::new(0);
static DRAWS: AtomicUsize=AtomicUsize::new(0);
static PACK: &[u8]=include_bytes!("build/metalio-fonts.bin");
struct StatsSettings;
impl StatsSettings {
    fn path(path:&mut [u8;192],suffix:&[u8])->usize{
        path[..suffix.len()].copy_from_slice(suffix); suffix.len()
    }
}
fn dsn_fs_read(_: &[u8],out:&mut [u8])->i32{
    READS.fetch_add(1,Relaxed);
    out[..PACK.len()].copy_from_slice(PACK); PACK.len() as i32
}
fn native_dsn_line_height(_:i32)->i32{20}
fn native_dsn_measure_text(_: &[u8],_:i32,_:i32)->u32{(20<<16)|20}
fn native_dsn_text_box(_:i32,_:i32,_:i32,_:i32,_:&[u8],_:i32,_:i32,_:i32,_:i32)->i32{
    FALLBACKS.fetch_add(1,Relaxed); 0
}
fn dsn_screen()->u32{(684<<16)|1216}
fn dsn_bitmap(x:i32,y:i32,w:i32,h:i32,data:&[u8],bw:i32,bh:i32,_:i32,_:i32,_:i32,_:i32)->i32{
    assert!(x>=0 && y>=0 && x+w<=684 && y+h<=1216);
    assert_eq!((w,h),(mf_units(bw),mf_units(bh)));
    assert_eq!(data.len(),((bw as usize+7)/8)*bh as usize);
    DRAWS.fetch_add(1,Relaxed); 0
}
include!("metalio_fonts.rs");
fn device(w:u16,h:u16)->[u8;24]{
    let mut d=[0;24]; d[4..6].copy_from_slice(&w.to_le_bytes());
    d[6..8].copy_from_slice(&h.to_le_bytes()); d
}
#[test]
fn selection_validation_and_rendering(){
    assert!(mf_validate(PACK));
    assert!(!mf_validate(&PACK[..PACK.len()-1]));
    let mut bad=PACK.to_vec(); bad[0]=0; assert!(!mf_validate(&bad));
    bad.copy_from_slice(PACK); bad[10..14].copy_from_slice(&u32::MAX.to_le_bytes());
    assert!(!mf_validate(&bad));
    for (w,h) in [(480,800),(528,792),(800,480),(684,1215)] {
        init_metalio_fonts(&device(w,h),24); assert!(!metalio_fonts_active());
    }
    assert_eq!(READS.load(Relaxed),0);
    assert_eq!(dsn_line_height(3),20);
    init_metalio_fonts(&device(684,1216),24);
    assert!(metalio_fonts_active()); assert_eq!(READS.load(Relaxed),1);
    assert!(dsn_line_height(3)>20 && dsn_line_height(4)>dsn_line_height(3));
    assert!(dsn_line_height(6)>dsn_line_height(4));
    let data=mf_data(); let face=mf_face(3,0).unwrap();
    let text="Café — reading";
    let width=mf_width(data,face,text);
    assert_eq!(dsn_measure_text(text.as_bytes(),3,0)>>16,width as u32);
    let (end,next,w,ell)=mf_fit(data,face,text,100,false);
    assert!(text.is_char_boundary(end) && text.is_char_boundary(next) && w<=100 && !ell);
    let (_,_,w,ell)=mf_fit(data,face,text,100,true); assert!(w<=100 && ell);
    dsn_text_box(20,20,300,150,text.as_bytes(),3,1,2,0);
    assert!(DRAWS.load(Relaxed)>0); assert_eq!(FALLBACKS.load(Relaxed),0);
    dsn_text_box(20,20,300,100,"日本語".as_bytes(),3,0,1,0);
    dsn_text_box(20,20,300,10,b"short box",3,0,1,0);
    dsn_text_box(20,20,300,100,b"rotated",3,0,1,4);
    assert_eq!(FALLBACKS.load(Relaxed),3);
    unsafe{MF_LEN=0;}
    init_metalio_fonts(&device(1216,684),24);
    assert!(metalio_fonts_active());
    let physical_height=dsn_line_height(3);
    unsafe{MF_LEN=0;}
    init_metalio_fonts(&device(456,811),24);
    assert!(metalio_fonts_active());
    assert_eq!(dsn_line_height(3),(physical_height*2+2)/3);
    assert_eq!(dsn_line_height(6),(77*2+2)/3);
    dsn_text_box(20,20,200,100,b"Scaled Metalio",3,1,2,0);
    // 456 logical pixels minus rounded case insets, then app gutters.
    let w=452-36;
    let cw=w/3-2;
    let captions: [&[u8];3]=[b"Day Streak",b"Active Days",b"Books"];
    let caption_font=if captions.iter().all(|s| (dsn_measure_text(s,7,0)>>16) as i32<=cw){7}else{8};
    for s in captions {
        assert!((dsn_measure_text(s,caption_font,0)>>16) as i32<=cw);
        let (end,_,_,ell)=mf_fit(mf_data(),mf_face(caption_font,0).unwrap(),core::str::from_utf8(s).unwrap(),cw,true);
        assert_eq!(end,s.len()); assert!(!ell);
    }
    let card_text_w=(w-8)/2-38-8;
    for s in [b"Sessions".as_slice(),b"Avg. Session",b"Best Day",b"Daily Avg.",b"Best Streak",b"Read Today"]{
        assert!((dsn_measure_text(s,7,1)>>16) as i32<=card_text_w);
    }
    let button_w=w-16;
    let settings_font=if ((dsn_measure_text(b"Auto-fetch server statistics",7,1)>>16) + (dsn_measure_text(b"Off",7,1)>>16) + 8) as i32 <=button_w-16{7}else{8};
    for s in [b"On".as_slice(),b"Off"]{
        let caption_w=button_w-(dsn_measure_text(s,settings_font,1)>>16) as i32-8-16;
        assert!((dsn_measure_text(b"Auto-fetch server statistics",settings_font,1)>>16) as i32<=caption_w);
    }
    // Both month cards and the entire overlay checkbox grid must fit at
    // the narrowest supported Metalio drawable width, with case insets.
    for screen_w in 450..=456 {
        let inner=screen_w-36;
        let cw=inner/3-2;
        for s in captions {
            assert!((dsn_measure_text(s,8,0)>>16) as i32<=cw);
        }
        let grid_w=inner/2-3;
        let labels: [&[u8];6]=[b"Today",b"Daily goal",b"Streak",b"Books finished",b"Month",b"All time"];
        let face=if labels.iter().all(|s| (dsn_measure_text(s,7,1)>>16) as i32<=grid_w-34){7}else{8};
        for s in labels {
            let (end,_,_,ell)=mf_fit(mf_data(),mf_face(face,1).unwrap(),core::str::from_utf8(s).unwrap(),grid_w-34,true);
            assert_eq!(end,s.len()); assert!(!ell);
        }
        assert!((dsn_measure_text(b"Yearly book goal",face,1)>>16) as i32<=inner-34);
        assert!((dsn_measure_text(b"Save & Refresh Overlay",face,1)>>16) as i32<=inner-8);
        for (label,value) in [(b"Stats source".as_slice(),b"Unavailable".as_slice()),(b"Border",b"Ripped paper"),(b"Decorator",b"Airplanes"),(b"Books goal (year)",b"1000 >"),(b"Daily goal",b"1440 min >")] {
            let vw=((dsn_measure_text(value,face,1)>>16) as i32+12).min(inner/2);
            assert!((dsn_measure_text(label,face,1)>>16) as i32<=inner-vw-16);
            assert!((dsn_measure_text(value,face,1)>>16) as i32<=vw);
        }
    }
    assert!(dsn_line_height(8)<dsn_line_height(7) && dsn_line_height(7)<dsn_line_height(3));
    unsafe{MF_LEN=0;}
    init_metalio_fonts(&device(810,456),24);
    assert!(metalio_fonts_active());
}
