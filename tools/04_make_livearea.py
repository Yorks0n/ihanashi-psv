#!/usr/bin/env python3
"""
Generate PSV LiveArea assets (sce_sys/icon0.png, pic0.png, livearea/contents/bg.png, startup.png, template.xml)
with strict 8-bit indexed PNG format required by PS Vita / Vita3K.
"""

from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
RAW = ROOT / "work/raw"
SCE_SYS = ROOT / "engine/sce_sys"
LIVEAREA = SCE_SYS / "livearea/contents"


def save_png8(img: Image.Image, path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    # PSV LiveArea requires 8-bit palette PNG (mode 'P')
    q = img.convert("RGBA").quantize(colors=256, method=Image.Quantize.FASTOCTREE)
    q.save(path, format="PNG", optimize=True)


def main():
    title_bg = Image.open(RAW / "data/bgimage/system/title_bg.png").convert("RGBA")
    title_logo = Image.open(RAW / "data/image/title/title_logo.png").convert("RGBA")
    riru_fg = Image.open(RAW / "data/fgimage/riru_hohoemi.png").convert("RGBA")

    # 1. icon0.png: 128x128 square bubble icon (crop Liluu portrait over sky background)
    bg_crop = title_bg.crop((320, 0, 1040, 720)).resize((128, 128), Image.Resampling.LANCZOS)
    # Overlay Liluu's upper body
    riru_crop = riru_fg.crop((40, 20, 460, 440)).resize((124, 124), Image.Resampling.LANCZOS)
    icon = bg_crop.copy()
    icon.alpha_composite(riru_crop, (4, 8))
    save_png8(icon, SCE_SYS / "icon0.png")

    # 2. pic0.png: 960x544 splash screen
    pic0 = title_bg.resize((960, 544), Image.Resampling.LANCZOS)
    logo_s = title_logo.resize(
        (int(title_logo.width * 0.75), int(title_logo.height * 0.75)),
        Image.Resampling.LANCZOS,
    )
    pic0.alpha_composite(logo_s, (42, 20))
    save_png8(pic0, SCE_SYS / "pic0.png")

    # 3. livearea/contents/bg.png: 840x500
    la_bg = title_bg.resize((840, 500), Image.Resampling.LANCZOS)
    logo_la = title_logo.resize(
        (int(title_logo.width * 0.55), int(title_logo.height * 0.55)),
        Image.Resampling.LANCZOS,
    )
    la_bg.alpha_composite(logo_la, (30, 20))
    save_png8(la_bg, LIVEAREA / "bg.png")

    # 4. livearea/contents/startup.png: 280x158
    startup = Image.new("RGBA", (280, 158), (24, 42, 74, 210))
    draw = ImageDraw.Draw(startup)
    draw.rounded_rectangle((4, 4, 275, 153), radius=14, outline=(255, 255, 255, 230), width=3)
    logo_btn = title_logo.resize((240, int(240 * title_logo.height / title_logo.width)), Image.Resampling.LANCZOS)
    if logo_btn.height > 130:
        scale = 130.0 / logo_btn.height
        logo_btn = logo_btn.resize((int(logo_btn.width * scale), 130), Image.Resampling.LANCZOS)
    startup.alpha_composite(logo_btn, ((280 - logo_btn.width) // 2, (158 - logo_btn.height) // 2))
    save_png8(startup, LIVEAREA / "startup.png")

    # 5. template.xml
    (LIVEAREA / "template.xml").write_text(
        """<?xml version="1.0" encoding="utf-8"?>
<livearea style="a1" format-ver="01.00" content-rev="1">
  <livearea-background>
    <image>bg.png</image>
  </livearea-background>
  <gate>
    <startup-image>startup.png</startup-image>
  </gate>
</livearea>
""",
        encoding="utf-8",
    )
    print(f"Generated PSV LiveArea assets in {SCE_SYS}")


if __name__ == "__main__":
    main()
