#!/usr/bin/python3 -I
"""gen_app_overrides.py OUTDIR APPDIR...: the Renaissance look for the apps that carry their own palette
(Messaging, Dialer, Contacts, Calendar ...), as two sheets in OUTDIR: neo-renaissance-apps-night.css (for Bosco and
Prugna) and neo-renaissance-apps-day.css (for Marmo and Marino). For every CSS rule of the given apps that names a
colour, emit the same selector with the colour moved into the theme.
  night: teal becomes lapis (dark) or gold (light), dark neutrals take the night's violet cast, white becomes parchment.
         The polarity of the app's own palette is kept, so a pair that read in the app reads here too.
  day:   the lightness is turned over for neutrals (dark surfaces light, light text dark ink), dark teal becomes pale
         gold, pastel teal deep gold; other hues stay in both. A day look is light: an opaque surface is never allowed
         to stay dark and a text colour is never allowed to stay light, or a pair the app drew light-on-dark would come
         out dark-on-dark (and the other way round) after the two ends were moved one at a time.
Colours are read in every syntax the apps use: #rrggbb, rgb(), rgba() and the CSS named colours. Alpha is kept.

A third sheet, neo-glass-apps.css, is the glass looks («Vetro», «AMOLED nero») for the same rules: the look's named
colours (@neo_*), so the apps' pages show the window's glass (see glass_colour).

Run by debian/rules before libneo is built, so the sheets follow every change to an app's CSS.
Loaded by libneo above the apps' own sheets (priority USER), the one of the look's scheme. libneo's neo_theme_map_rgba
(neo-style.c) is the same mapping for the colours drawn in C: keep them in step.

Generated: change the mapping here, not in the output."""
import colorsys
import glob
import os
import re
import sys

HEX = re.compile(r"#([0-9a-fA-F]{6})\b")
COLOR = re.compile(r"#[0-9a-fA-F]{6}\b|rgba?\([^()]*\)")
NAMED = {
    "white": (255, 255, 255), "black": (0, 0, 0), "silver": (192, 192, 192), "gray": (128, 128, 128),
    "grey": (128, 128, 128), "red": (255, 0, 0), "maroon": (128, 0, 0), "orange": (255, 165, 0),
    "yellow": (255, 255, 0), "olive": (128, 128, 0), "lime": (0, 255, 0), "green": (0, 128, 0),
    "teal": (0, 128, 128), "aqua": (0, 255, 255), "cyan": (0, 255, 255), "blue": (0, 0, 255),
    "navy": (0, 0, 128), "purple": (128, 0, 128), "fuchsia": (255, 0, 255), "magenta": (255, 0, 255),
    "pink": (255, 192, 203), "brown": (165, 42, 42), "gold": (255, 215, 0),
}
NAMED_RE = re.compile(r"(?<![\w-])(%s)(?![\w-])" % "|".join(NAMED), re.I)
SKIP = ("-light.css", "-black.css")
# a day look is light: these bounds keep a pair readable after both of its ends were moved
SURFACE_PROPS = ("background", "background-color", "background-image")


def to_hls(rgb):
    return colorsys.rgb_to_hls(*(c / 255 for c in rgb))


def from_hls(h, l, s):
    r, g, b = colorsys.hls_to_rgb(h % 1, max(0, min(1, l)), max(0, min(1, s)))
    return "#%02x%02x%02x" % (round(r * 255), round(g * 255), round(b * 255))


def remap_night(h):                                # a "#rrggbb" string, like remap_day
    hue, l, s = to_hls(parse_hex(h))
    deg = hue * 360
    if s < 0.14:                                  # neutrals
        if l > 0.93:
            return "#f0e6d0"                      # white text -> parchment
        if l > 0.75:
            return from_hls(41 / 360, l * 0.97, 0.22)    # light greys -> warm parchment greys
        if l < 0.45:
            return from_hls(250 / 360, l * 0.55, 0.28)   # dark greys -> the night
        return from_hls(41 / 360, l * 0.9, 0.10)
    if 140 <= deg <= 230:                         # teal and cyan family
        if l < 0.42:
            return from_hls(224 / 360, l * 0.85, 0.52)   # dark teal -> lapis
        return from_hls(41 / 360, min(l, 0.78), 0.55)    # light teal -> gold
    return "#" + h                               # other hues (red, orange, calendar colours) stay


def remap_day(h):
    hue, l, s = to_hls(parse_hex(h))
    deg = hue * 360
    if s < 0.14:                                  # neutrals: the lightness turned over
        if l > 0.93:
            return "#2b2c31"                      # white text -> ink
        if l > 0.75:
            return from_hls(225 / 360, 0.2 + (1 - l) * 0.9, 0.08)   # light greys -> dark greys
        if l < 0.45:
            return from_hls(40 / 360, 0.97 - l * 0.45, 0.10)        # dark surfaces -> pale warm marble
        return from_hls(225 / 360, l * 0.85, 0.06)                  # mid greys stay mid, a little darker
    if 140 <= deg <= 230:                         # teal and cyan family
        if l < 0.42:
            return from_hls(41 / 360, 0.97 - l * 0.45, 0.45)        # dark teal (bars, containers) -> pale gold
        return from_hls(38 / 360, 0.62 - (min(l, 0.78) - 0.42) * 0.55, 0.52)   # pastel teal -> deep gold
    return "#" + h


# The glass looks («Vetro», «AMOLED nero»): the apps' own colours become the look's named colours (defined by
# neo-style.c before this sheet, so one sheet serves both looks). The window's glass base (neo-glass.css, window.neo)
# shows through the apps' pages: their dark surfaces turn transparent, a lighter one is a pane of white glass, a teal
# one gold glass; what floats over the content (menus, dialogs, drawers, toasts) is the look's deep float.
FLOATING = re.compile(r"popup|dialog|menu|drawer|sheet|toast|snackbar|disambig", re.I)
BARS = re.compile(r"bar\b|bar[-.:\s]|tabs|toolbar|header|band", re.I)


def named(name, alpha):
    return "@%s" % name if alpha >= 0.999 else "alpha(@%s, %s)" % (name, ("%.3f" % alpha).rstrip("0").rstrip("."))


def glass_colour(rgb, alpha, role, sel, prop):
    """one colour of a glass look, as CSS: the look's named colours, alpha kept"""
    hue, l, s = to_hls(rgb)
    teal = s >= 0.14 and 140 <= hue * 360 <= 230
    neutral = s < 0.14
    if role == "text":
        if teal:
            return named("neo_gold", alpha)                          # the accent
        if neutral:
            return named("neo_on_surface_variant" if 0.45 < l <= 0.75 else "neo_on_surface", alpha)
        return fmt(rgb, alpha)                                   # other hues (red, calendar colours) stay
    if role == "surface":
        if re.search(r"divider|separator", sel, re.I):
            return named("neo_glass_stroke", 1)
        if re.search(r"underline|indicator|-dot\b|progress", sel, re.I):
            return named("neo_gold", alpha)
        if neutral and l < 0.02 and alpha >= 0.999:
            return "#000000"                                     # black stays black (a screensaver, a viewfinder)
        if FLOATING.search(sel) and alpha >= 0.999:
            return named("neo_glass_float", 1)
        if neutral:
            if l < 0.2:
                return "transparent"                             # the page: the window's glass shows
            return named("neo_white", (0.08 if l < 0.75 else 0.12) * alpha)
        if teal:
            if l < 0.42:
                return named("neo_white", 0.04 * alpha) if BARS.search(sel) else named("neo_gold", 0.28 * alpha)
            return named("neo_gold", 0.45 * alpha)
        return fmt(rgb, alpha)
    # borders, outlines, shadows: a teal edge is gold, a neutral border the glass stroke; shadows stay
    if teal:
        return named("neo_gold", alpha)
    if neutral and prop.startswith("border"):
        return named("neo_glass_stroke", 1)
    return fmt(rgb, alpha)


def convert_glass(value, role, sel, prop):
    def sub(m):
        tok = parse_token(m.group(0))
        return glass_colour(tok[0], tok[1], role, sel, prop) if tok else m.group(0)

    if role == "surface" and "gradient" in value:
        role = "other"                                           # a gradient's stops are shades, not a surface
    return NAMED_RE.sub(sub, COLOR.sub(sub, value))


def window_parts_dropped(sel):
    """the selector without its parts that are the window itself: a transparent window would show the desktop,
    and the glass base (window.neo, same priority) has to win there"""
    parts = [p for p in sel.split(",") if not tokens(p)[-1].startswith("window")]
    return ", ".join(p.strip() for p in parts)


# the glass looks' colours text is measured on (palette.json: glass and amoled share their roles, not their base)
GLASS_BASES = [(0x0c, 0x0d, 0x14), (0, 0, 0)]
GLASS_RGB = {"neo_white": (255, 255, 255), "neo_gold": (0xd9, 0xb2, 0x6a), "neo_glass_float": (0x16, 0x18, 0x24),
             "neo_on_surface": (0xee, 0xee, 0xff), "neo_on_surface_variant": (0x99, 0x99, 0xaa),
             "neo_glass_stroke": (255, 255, 255)}
NAMED_ALPHA = re.compile(r"^(?:alpha\(@(\w+), ([\d.]+)\)|@(\w+))$")


def glass_parse(css):
    """(rgb, alpha) of one glass colour as glass_colour writes it, or None (transparent, or not a colour)"""
    m = NAMED_ALPHA.match(css)
    if m:
        name = m.group(1) or m.group(3)
        return (GLASS_RGB[name], float(m.group(2) or 1)) if name in GLASS_RGB else None
    return parse_token(css)


def glass_text(css, bg, warn):
    """a glass text colour that reads at 4.5:1 on its surface (`bg`: (rgb, alpha) or None, the window) in both glass
    looks: its alpha gives way first, then the dim role becomes the full one"""
    tok = glass_parse(css)
    m = NAMED_ALPHA.match(css)
    if not tok or not m:
        return css
    rgb, alpha = tok
    name = m.group(1) or m.group(3)
    plates = [over(bg[0], bg[1], b) if bg else b for b in GLASS_BASES]
    for cand in ([name, "neo_on_surface"] if name == "neo_on_surface_variant" else [name]):
        c, a = GLASS_RGB[cand], alpha
        ok = lambda a: all(contrast(over(c, a, p), p) >= TARGET for p in plates)
        while a < 0.999 and not ok(a):
            a = min(1.0, a + 0.05)
        if ok(a):
            return named(cand, round(a, 3))
    warn(css)
    return css


def glass_sheet(dirs):
    lines = ["/* GENERATED by tools/theme/gen_app_overrides.py: the glass looks for the apps' own palettes. */"]
    for d in dirs:
        for path in sorted(glob.glob(os.path.join(d, "src", "*.css"))):
            if path.endswith(SKIP):
                continue
            text = re.sub(r"/\*.*?\*/", "", open(path).read(), flags=re.S)
            if re.search(r"\.[\w-]+-glass\b", text):
                continue                                         # an app that draws the glass looks itself
            lines.append(f"/* {os.path.relpath(path, os.path.dirname(d))} */")
            rules = [(" ".join(sel.split()), decls_of(body)) for sel, body in RULE.findall(text)]
            # the glass surface each rule draws on: its own, else the nearest ancestor's in this file
            bgs = []
            for sel, decls in rules:
                c = None
                for prop, value in decls:
                    if role_of(prop) == "surface" and "gradient" not in value:
                        c = glass_parse(convert_glass(value, "surface", sel, prop))
                        if c:
                            break
                bgs.append(c)
            for i, (sel, decls) in enumerate(rules):
                keep, window_keep = [], []
                for prop, value in decls:
                    new = convert_glass(value, role_of(prop), sel, prop)
                    if new == value:
                        continue
                    if role_of(prop) == "text":
                        bg = bgs[i]
                        for order in (range(i - 1, -1, -1), range(i + 1, len(rules))):
                            for j in order:
                                if not bg and bgs[j] and is_ancestor(rules[j][0], sel):
                                    bg = bgs[j]
                        warn = lambda c, sel=sel: print("glass: %s: %s below 4.5:1" % (sel, c), file=sys.stderr)
                        new = glass_text(new, bg, warn)
                    if role_of(prop) == "surface" and new == "transparent":
                        window_keep.append("%s: %s;" % (prop, new))
                    else:
                        keep.append("%s: %s;" % (prop, new))
                rest = window_parts_dropped(sel)
                if rest == sel:
                    keep, window_keep = keep + window_keep, []
                if keep:
                    lines.append(sel + " { " + " ".join(keep) + " }")
                if window_keep and rest:
                    lines.append(rest + " { " + " ".join(window_keep) + " }")
    return lines


def parse_hex(h):
    h = h.lstrip("#")
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


def lum(rgb):
    f = lambda v: v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = (f(c / 255) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(a, b):
    la, lb = lum(a), lum(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def over(fg, alpha, bg):
    return tuple(round(f * alpha + b * (1 - alpha)) for f, b in zip(fg, bg))


WINDOW = {"day": (246, 246, 244), "night": (8, 7, 13)}   # the window the apps draw on, per scheme
TARGET = 4.5                                     # WCAG AA for body text


DAY_PLATE = (235, 229, 221)                     # the lightest plate a day fill can be (neo_theme_map_rgba lifts to 0.9)


def _walk(rgb, alpha, bgs, dark):
    """the nearest lightness toward `dark` that reads on every surface in bgs, or None"""
    hue, l, s = to_hls(rgb)
    ok = lambda c: all(contrast(over(c, alpha, b), b) >= TARGET for b in bgs)
    if ok(rgb):
        return rgb
    step = -0.02 if dark else 0.02
    while 0 <= l + step <= 1:
        l += step
        c = parse_hex(from_hls(hue, l, s))
        if ok(c):
            return c
    return None


def solve(rgb, alpha, bgs, prefer_dark):
    """the same hue and saturation at a lightness that reads on every surface in `bgs` (the rule's own or its
    ancestor's, plus — by day — the lightest plate a fill can be). Alpha gives way first: a dim label is a label."""
    hue, l, s = to_hls(rgb)
    while alpha < 0.999 and any(contrast(over(rgb, alpha, b), b) < TARGET for b in bgs):
        alpha = min(1.0, alpha + 0.05)
    for pool in (bgs, bgs[:1]):
        for dark in (prefer_dark, not prefer_dark):
            c = _walk(rgb, alpha, pool, dark)
            if c:
                return c, round(alpha, 3)
    print("%s at %.2f below 4.5:1 on %s" % (fmt(rgb, 1), alpha, bgs), file=sys.stderr)
    return rgb, round(alpha, 3)


def map_rgb(rgb, alpha, role, scheme, bg=None):
    """one colour, by scheme and by what it is for: text, a surface, or anything else (shadows, borders).
    Text is resolved against the surface it sits on (`bg`, the rule's own or its ancestor's, else the window)."""
    h = "%02x%02x%02x" % rgb
    new = remap_day(h) if scheme == "day" else remap_night(h)
    if role == "text":
        ref = bg or WINDOW[scheme]
        pool = [ref, DAY_PLATE] if scheme == "day" else [ref]
        return solve(parse_hex(new.lstrip("#")), alpha, pool, scheme == "day")
    return parse_hex(new.lstrip("#")), alpha


def parse_token(tok):
    """(rgb, alpha) of one colour token, or None (a named colour is looked up, rgb() is parsed)"""
    m = HEX.match(tok)
    if m:
        return parse_hex(m.group(1)), 1.0
    m = re.fullmatch(r"rgba?\(\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)\s*(?:,\s*([\d.]+)\s*)?\)", tok)
    if m:
        a = float(m.group(4)) if m.group(4) else 1.0
        return (round(float(m.group(1))), round(float(m.group(2))), round(float(m.group(3)))), a
    rgb = NAMED.get(tok.lower())
    return (rgb, 1.0) if rgb else None


def fmt(rgb, alpha):
    if alpha >= 0.999:
        return "#%02x%02x%02x" % rgb
    return "rgba(%d, %d, %d, %s)" % (rgb[0], rgb[1], rgb[2], ("%.3f" % alpha).rstrip("0").rstrip("."))


def convert(value, role, scheme, bg=None):
    def sub_hex(m):
        rgb, a = parse_token(m.group(0))
        return fmt(*map_rgb(rgb, a, role, scheme, bg))

    def sub_named(m):
        rgb, a = parse_token(m.group(0))
        return fmt(*map_rgb(rgb, a, role, scheme, bg))

    # a shadow, a border or a gradient's stop is left as it was, unless it is a hex colour (as it always was):
    # turning a scrim light would paint a glow, not a day look
    if role == "other" or (role == "surface" and value.lstrip().startswith("linear-gradient")):
        return HEX.sub(lambda m: remap_day(m.group(1)) if scheme == "day" else remap_night(m.group(1)), value)
    return NAMED_RE.sub(sub_named, COLOR.sub(sub_hex, value))


RULE = re.compile(r"([^{}@]+)\{([^{}]*)\}", re.S)


def role_of(prop):
    if prop in ("color", "caret-color"):
        return "text"
    if prop in SURFACE_PROPS:
        return "surface"
    return "other"


def decls_of(body):
    out = []
    for x in body.split(";"):
        if ":" in x:
            prop, value = (s.strip() for s in x.split(":", 1))
            out.append((prop, value))
    return out


def tokens(sel):
    return [t for t in re.split(r"\s+", sel.replace(">", " ")) if t]


def is_ancestor(anc, sel):
    """`anc` names an element this rule draws inside (a compound-prefix of one of its comma parts)"""
    ta = tokens(anc)
    return any(len(ta) < len(tb) and tb[:len(ta)] == ta for tb in (tokens(s) for s in sel.split(",")))


def first_colour(value):
    m = COLOR.search(value) or NAMED_RE.search(value)
    return parse_token(m.group(0)) if m else None


def sheet(dirs, scheme):
    lines = ["/* GENERATED by tools/theme/gen_app_overrides.py: the Renaissance look for the apps' own palettes, "
             "%s looks. */" % scheme]
    for d in dirs:
        for path in sorted(glob.glob(os.path.join(d, "src", "*.css"))):
            if path.endswith(SKIP):
                continue
            text = re.sub(r"/\*.*?\*/", "", open(path).read(), flags=re.S)
            lines.append(f"/* {os.path.relpath(path, os.path.dirname(d))} */")
            rules = [(" ".join(sel.split()), decls_of(body)) for sel, body in RULE.findall(text)]
            # the surface each rule draws on: its own background, else the nearest ancestor's in this file
            bgs = []
            for sel, decls in rules:
                c = None
                for prop, value in decls:
                    if prop in SURFACE_PROPS:
                        c = first_colour(convert(value, "surface", scheme))
                        if c:
                            break
                bgs.append(c)
            for i, (sel, decls) in enumerate(rules):
                keep = []
                for prop, value in decls:
                    bg = None
                    if role_of(prop) == "text":
                        bg = bgs[i]
                        for order in (range(i - 1, -1, -1), range(i + 1, len(rules))):
                            for j in order:
                                if bgs[j] and is_ancestor(rules[j][0], sel):
                                    bg = bgs[j]
                                    break
                            if bg:
                                break
                        bg = bg or (WINDOW[scheme], 1.0)
                        if bg[1] < 0.999:                       # an overlay: what shows through is the window
                            bg = (over(bg[0], bg[1], WINDOW[scheme]), 1.0)
                    new = convert(value, role_of(prop), scheme, bg[0] if bg else None)
                    if new != value:
                        keep.append("%s: %s;" % (prop, new))
                if keep:
                    lines.append(sel + " { " + " ".join(keep) + " }")
    return lines


def main():
    out, dirs = sys.argv[1], sys.argv[2:]
    os.makedirs(out, exist_ok=True)
    for scheme in ("night", "day"):
        path = os.path.join(out, f"neo-renaissance-apps-{scheme}.css")
        lines = sheet(dirs, scheme)
        open(path, "w").write("\n".join(lines) + "\n")
        print(path, len(lines), "lines")
    path = os.path.join(out, "neo-glass-apps.css")
    lines = glass_sheet(dirs)
    open(path, "w").write("\n".join(lines) + "\n")
    print(path, len(lines), "lines")


if __name__ == "__main__":
    main()
