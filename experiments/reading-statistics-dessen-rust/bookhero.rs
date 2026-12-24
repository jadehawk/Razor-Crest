// Shared Current Book / Continue Reading hero geometry. Neither caller owns
// its own typography or progress-bar spacing.
// Shared 24x36 monochrome stack-of-books artwork. Matches the firmware's
// DessenCoverPlaceholder bitmap; no decoding or extra allocation required.
const COVER_PLACEHOLDER:[u8;108]=[
    0xff, 0xff, 0xff, 0x80, 0x00, 0x01, 0x80, 0x00, 0x01,
    0x80, 0x00, 0x01, 0x80, 0x00, 0x01, 0x80, 0x00, 0x01,
    0x80, 0x00, 0x01, 0x80, 0x00, 0x01, 0x80, 0x00, 0x01,
    0x83, 0xff, 0xe1, 0x82, 0x40, 0x21, 0x82, 0x4f, 0xa1,
    0x82, 0x40, 0x21, 0x83, 0xff, 0xe1, 0x80, 0x00, 0x01,
    0x9f, 0xff, 0xf1, 0x90, 0x00, 0x91, 0x93, 0xf8, 0x91,
    0x90, 0x00, 0x91, 0x9f, 0xff, 0xf1, 0x80, 0x00, 0x01,
    0x87, 0xff, 0xf9, 0x84, 0x80, 0x09, 0x84, 0x9f, 0xc9,
    0x84, 0x9f, 0x09, 0x84, 0x80, 0x09, 0x87, 0xff, 0xf9,
    0x80, 0x00, 0x01, 0x80, 0x00, 0x01, 0x80, 0x00, 0x01,
    0x80, 0x00, 0x01, 0x80, 0x00, 0x01, 0x80, 0x00, 0x01,
    0x80, 0x00, 0x01, 0x80, 0x00, 0x01, 0xff, 0xff, 0xff,
];
#[inline(never)]
fn draw_book_cover(x:i32,y:i32,w:i32,h:i32,cover:&[u8]){
    if cover.len()>4 {
        let bw=u16::from_le_bytes([cover[0],cover[1]]) as i32;
        let bh=u16::from_le_bytes([cover[2],cover[3]]) as i32;
        if bw>0 && bh>0 && w>0 && h>0 && ((bw+7)/8*bh) as usize<=cover.len()-4{
            let dh=bh.min(h).min((w*bh/bw).max(1));
            let dw=(dh*bw/bh).max(1);
            dsn_bitmap(x+(w-dw)/2,y+(h-dh)/2,dw,dh,&cover[4..],bw,bh,1,0,BLACK,0);
            return;
        }
    }
    let ph=h.min(w*3/2);
    let pw=ph*2/3;
    dsn_bitmap(x+(w-pw)/2,y+(h-ph)/2,pw,ph,&COVER_PLACEHOLDER,24,36,1,1,BLACK,0);
}

impl Ui {
    fn footer_height(&self) -> i32 {
        if self.sleep_render || self.touch || !self.buttons { 0 } else { self.native_hint_height }
    }

    fn content_bottom(&self) -> i32 { self.h - self.footer_height() }

    // The X3/X4 four-button legend belongs outside the content cards.
    // Physical side buttons always page; front Left/Right control books only
    // on Overall Statistics when more than one book can be selected.
    #[inline(never)]
    fn draw_footer(&self, page: i32, books: usize, paired: bool, sync_controls: bool, modal: bool, browse_mode:u8,dated:bool,multiple_books:bool) {
        if self.footer_height() == 0 { return; }
        // These are fixed ABI strings, not user text. Select the whole
        // four-line legend directly instead of assembling it on the stack.
        let encoded: &[u8] = if modal { b"Cancel\nConfirm\n\n" }
            else if sync_controls { b"Cancel\nSelect\nUp\nDown" }
            else { match page {
                0 if books > 1 => b"Exit\nOpen\nPrev Book\nNext Book",
                0 if books == 1 => b"Exit\nOpen\nPrev Page\nNext Page",
                2 => b"Exit\nOpen\nPrev Page\nNext Page",
                4 if browse_mode!=2 && !dated => b"Exit\n\nPrev Page\nNext Page",
                4 if browse_mode==1 => b"Back\nDone\nPrev Month\nNext Month",
                4 if browse_mode==0 => b"Exit\nMonths\nPrev Page\nNext Page",
                5 if multiple_books && browse_mode==1 => b"Back\nDone\nPrev Books\nNext Books",
                5 if multiple_books && browse_mode==0 => b"Exit\nBrowse\nPrev Page\nNext Page",
                4 if paired => b"Exit\nView\nPrev Month\nNext Month",
                4 => b"Exit\n\nPrev Month\nNext Month",
                5 if self.rich_books => b"Exit\nSelect\nUp\nDown",
                5 if multiple_books => b"Exit\n\nPrev Books\nNext Books",
                6 => b"Back\nOpen\nPrev Page\nNext Page",
                7 => b"Exit\nSelect\nUp\nDown",
                8 if self.rich_books => b"Back\nSelect\nUp\nDown",
                8 => b"Back\n\nPrev Page\nNext Page",
                _ => b"Exit\n\nPrev Page\nNext Page",
            }};
        let _ = dsn_button_hints(encoded);
    }

    // Minimum height for two title lines, one author line, two series
    // lines, and a distinct progress row at the smallest native UI font.
    fn book_hero_min_height(&self) -> i32 {
        7 + 5 * self.ls + 8 + self.lt / 2 + 20
    }

    fn book_hero(&self, x: i32, y: i32, w: i32, h: i32,
                 cover: &[u8], title: &[u8], author: &[u8],
                 series: &[u8], percent: i32) {
        // Reserve the left column for a full portrait cover. The progress
        // strip belongs to the metadata column, never underneath the cover.
        let cover_x = x + 10;
        let cover_y = y + 10;
        let cover_col = (w / 3).max(45);
        let cover_max_h = (h - 19).max(1);
        draw_book_cover(cover_x+5,cover_y,cover_col-10,cover_max_h,cover);
        let tx = cover_x + cover_col + 9;
        let tw = (x + w - 13 - tx).max(1);
        // Anchor progress to the BOTTOM of the hero, not above the metadata.
        // Reserve two title lines and two series lines (plus author) first.
        // If the card is compact, use a smaller metadata font rather than
        // silently dropping the second title line.
        let pct_h = dsn_line_height(TITLE);
        let progress_y = y + h - pct_h / 2 - 10;
        let title_y = y + 7;
        let text_bottom = if percent >= 0 { progress_y - 5 } else { y + h - 8 };
        let series_lines = if series.is_empty() { 0 } else { 2 };
        let needed_body = self.lb * (3 + series_lines) + 8;
        let use_small = text_bottom - title_y < needed_body;
        let metadata_font = if use_small { SMALL } else { BODY };
        let line_h = if use_small { self.ls } else { self.lb };
        let title_h = line_h * 2;
        let author_y = title_y + title_h + 3;
        let series_y = author_y + line_h + 5;
        // Both text boxes always accept two lines. A short title still
        // reserves its second line so the author and series never jump.
        if title_y + title_h <= text_bottom {
            dsn_text_box(tx, title_y, tw, title_h, title, metadata_font, LEFT, 2, BOLD);
        }
        if author_y + line_h <= text_bottom {
            text(tx, author_y, tw, line_h, author, metadata_font, LEFT, 0);
        }
        if series_lines > 0 && series_y + line_h * 2 <= text_bottom {
            dsn_text_box(tx, series_y, tw, line_h * 2, series, metadata_font, LEFT, 2, 0);
        }
        if percent >= 0 {
            let max_pct_w = if metalio_fonts_active() { (tw / 2).max(78) } else { 78 };
            let pct_w = ((dsn_measure_text(b"100%", TITLE, BOLD) >> 16) as i32 + 8)
                .clamp(48, max_pct_w);
            let pct_x = x + w - pct_w - 11;
            let divider_x = pct_x - 8;
            let bar_w = (divider_x - tx - 9).max(1);
            dsn_fill(tx, progress_y, bar_w, 7, LIGHT);
            if percent > 0 {
                dsn_fill(tx, progress_y, bar_w * percent.min(100) / 100, 7, BLACK);
            }
            dsn_line(divider_x, progress_y - 9, divider_x, (progress_y + 15).min(y + h - 8), 1, DARK);
            let pct_h = dsn_line_height(TITLE);
            text(pct_x, progress_y + 3 - pct_h / 2, pct_w, pct_h,
                label!(n(percent as u32), s(b"%")).get(), TITLE, RIGHT, BOLD);
        }
    }
}
