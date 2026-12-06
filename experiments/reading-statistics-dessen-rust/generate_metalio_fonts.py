"""Generate the plugin's compact, native-size, one-bit Noto Sans font pack."""
import struct
from pathlib import Path
import sys
from PIL import Image, ImageDraw, ImageFont

# Direct-index Latin characters and a small punctuation extension. Other scripts
# use the host's normal text renderer rather than replacement characters.
CODEPOINTS = list(range(32, 127)) + list(range(160, 256)) + [
    0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026,
    0x2190, 0x2192, 0x00D7, 0x2212,
]
SIZES = (18, 21, 27, 17, 16)
RECORD = struct.Struct("<IBBbBBx")
HEADER = 8 + len(SIZES) * 2 * (2 + len(CODEPOINTS) * RECORD.size)
ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "lib/EpdFont/builtinFonts/source/NotoSans"

def generate():
    blob = bytearray(HEADER)
    blob[:4] = b"RSF2"
    cursor = 8
    for points in SIZES:
        for style in ("SemiBold", "ExtraBold"):
            font = ImageFont.truetype(str(SOURCE / f"NotoSans-{style}.ttf"), round(points * 150 / 72))
            ascent, descent = font.getmetrics()
            ascent = max(ascent, max(-font.getbbox(chr(cp), anchor="ls")[1] for cp in CODEPOINTS))
            descent = max(descent, max(font.getbbox(chr(cp), anchor="ls")[3] for cp in CODEPOINTS))
            height = ascent + descent
            blob[cursor:cursor+2] = bytes((height, ascent))
            cursor += 2
            for cp in CODEPOINTS:
                c = chr(cp)
                left, top, right, bottom = font.getbbox(c, anchor="ls")
                w, h = right-left, bottom-top
                advance = round(font.getlength(c))
                assert 0 <= w <= 255 and 0 <= h <= 255 and -128 <= left <= 127
                assert 0 <= ascent+top <= 255 and 0 <= advance <= 255
                offset = len(blob)
                if w and h:
                    img = Image.new("L", (w, h))
                    ImageDraw.Draw(img).text((-left, -top), c, font=font, fill=255, anchor="ls")
                    pixels = img.load()
                    for y in range(h):
                        for x in range(0, w, 8):
                            blob.append(sum((1 << (7-i)) for i in range(min(8,w-x)) if pixels[x+i,y] >= 128))
                cell_left = max(0, left)
                cell_advance = max(advance, right) - min(0, left)
                RECORD.pack_into(blob, cursor, offset, w, h, cell_left, ascent+top, cell_advance)
                cursor += RECORD.size
    assert cursor == HEADER
    struct.pack_into("<I", blob, 4, len(blob))
    return blob

if __name__ == "__main__":
    data = generate()
    out = Path(sys.argv[1])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(f"{out}: {len(data)} bytes")
