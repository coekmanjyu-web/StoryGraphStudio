import math
import os
from PIL import Image, ImageDraw, ImageFont


def draw_icon(size: int = 1024) -> Image.Image:
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    margin = int(size * 0.05)
    radius = int(size * 0.22)
    box = (margin, margin, size - margin, size - margin)

    # 渐变深蓝靛青圆角底色
    grad = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    gdraw = ImageDraw.Draw(grad)
    c1 = (17, 24, 48)
    c2 = (79, 70, 229)
    c3 = (14, 165, 233)
    for y in range(margin, size - margin):
        t = (y - margin) / max(1, (size - 2 * margin))
        if t < 0.65:
            u = t / 0.65
            r = int(c1[0] * (1 - u) + c2[0] * u)
            g = int(c1[1] * (1 - u) + c2[1] * u)
            b = int(c1[2] * (1 - u) + c2[2] * u)
        else:
            u = (t - 0.65) / 0.35
            r = int(c2[0] * (1 - u) + c3[0] * u)
            g = int(c2[1] * (1 - u) + c3[1] * u)
            b = int(c2[2] * (1 - u) + c3[2] * u)
        gdraw.line([(margin, y), (size - margin, y)], fill=(r, g, b, 255))

    mask = Image.new("L", (size, size), 0)
    mdraw = ImageDraw.Draw(mask)
    mdraw.rounded_rectangle(box, radius=radius, fill=255)
    img.paste(grad, (0, 0), mask)

    # 细腻边框高光
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle(
        box,
        radius=radius,
        outline=(165, 180, 252, 110),
        width=max(2, int(size * 0.018)),
    )

    # 故事图谱装饰连线与节点
    nodes = [
        (0.24, 0.27, (56, 189, 248, 225)),
        (0.76, 0.24, (16, 185, 129, 225)),
        (0.26, 0.76, (245, 158, 11, 225)),
        (0.76, 0.74, (244, 114, 182, 225)),
    ]
    pts = [(int(nx * size), int(ny * size)) for nx, ny, _ in nodes]
    line_w = max(2, int(size * 0.022))
    draw.line([pts[0], pts[1]], fill=(148, 163, 184, 115), width=line_w)
    draw.line([pts[0], pts[2]], fill=(56, 189, 248, 130), width=line_w)
    draw.line([pts[1], pts[3]], fill=(16, 185, 129, 130), width=line_w)
    draw.line([pts[2], pts[3]], fill=(245, 158, 11, 130), width=line_w)
    draw.line([pts[0], (size // 2, size // 2), pts[3]], fill=(255, 255, 255, 90), width=line_w)

    nr = int(size * 0.052)
    for (px, py), (_, _, col) in zip(pts, nodes):
        draw.ellipse((px - nr, py - nr, px + nr, py + nr), fill=col, outline=(255, 255, 255, 210), width=max(2, int(size * 0.012)))

    # 居中白色 S 徽标圆底 + 粗体 S
    cr = int(size * 0.23)
    cx, cy = size // 2, size // 2
    draw.ellipse((cx - cr, cy - cr, cx + cr, cy + cr), fill=(11, 15, 26, 220), outline=(255, 255, 255, 225), width=max(3, int(size * 0.022)))

    font = None
    for cand in [
        r"C:\Windows\Fonts\segoeuib.ttf",
        r"C:\Windows\Fonts\arialbd.ttf",
        r"C:\Windows\Fonts\calibrib.ttf",
    ]:
        if os.path.exists(cand):
            font = ImageFont.truetype(cand, int(size * 0.34))
            break
    if font is None:
        font = ImageFont.load_default()

    bbox = draw.textbbox((0, 0), "S", font=font)
    tw = bbox[2] - bbox[0]
    th = bbox[3] - bbox[1]
    tx = cx - tw / 2 - bbox[0]
    ty = cy - th / 2 - bbox[1]
    draw.text((tx, ty), "S", font=font, fill=(255, 255, 255, 255))
    return img


def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    out_path = os.path.normpath(os.path.join(script_dir, "..", "assets", "StoryGraphStudio.ico"))
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    master = draw_icon(1024)
    sizes = [16, 32, 48, 64, 128, 256]
    resized = [master.resize((s, s), Image.Resampling.LANCZOS) for s in sizes]
    resized[-1].save(
        out_path,
        format="ICO",
        sizes=[(s, s) for s in sizes],
        append_images=resized[:-1],
    )
    print(f"Generated icon: {out_path} ({os.path.getsize(out_path)} bytes)")


if __name__ == "__main__":
    main()
