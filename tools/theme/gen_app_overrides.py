#!/usr/bin/python3 -I
"""gen_app_overrides.py OUTDIR APPDIR...: the theme looks for the apps that carry their own palette (Messaging,
Dialer, Contacts, Calendar ...), as one sheet, OUTDIR/neo-look-apps.css, for every look (the stock one by day and by
night, Vetro, AMOLED nero and the four Rinascimento variants).

A Neo app in a theme look reads like Neo Settings in that look: its pages show the window's look (the glass and its
washes, the Renaissance marble), the parts libneo's look language names (neo-look.css: cards, list slices, badges,
titles) are styled there, and this sheet takes over the colours, families and weights the apps' own sheets still
write. For every CSS rule of the given apps that names a colour, a family or a weight, the same selector with:
  colours  the look's tokens (defined by neo-style.c before this sheet, so one sheet serves every look):
           a dark page is transparent (one laid over another carries neo-ground, neo-look.css, or the page under it
           shows through its text), a scrim stays a scrim (the look's @neo_scrim), a lighter surface the look's pane (@neo_t_pane), what floats over the content
           (menus, dialogs, drawers, drop-downs, toasts) the look's float (@neo_t_float), a teal container gold glass, bars
           transparent (as Settings' headers), dividers the look's stroke; text is Settings' ink and silver
           (@neo_ink, @neo_silver), teal the gold accent; other hues stay. Text is then checked at 4.5:1 on its
           surface in every look (alpha gives way first, then the dim role becomes the full one); a pair that cannot
           reach it is reported.
  families inherit: the theme's body font (libneo writes it on the window), as Settings' rows
  weights  the apps' "Bold text" weights (Android's +300: 700 for regular, 800 for medium, 900 for bold) back to
           the type's own (400, 500, 700), as Settings sets them
Colours are read in every syntax the apps use: #rrggbb, rgb(), rgba() and the CSS named colours. Alpha is kept.

The looks' values for the contrast check are read from OUTDIR/neo-looks.h (gen_looks.py, from palette.json) and
OUTDIR/neo-looks-stock.h.
libneo's neo_theme_map_rgba and neo_theme_map_ink (neo-style.c) map the colours apps draw in C the same way.

Run by debian/rules before libneo is built, so the sheet follows every change to an app's CSS.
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
SURFACE_PROPS = ("background", "background-color", "background-image")
FLOATING = re.compile(r"popup|dialog|menu|drawer|sheet|toast|snackbar|disambig|dropdown", re.I)
SCRIM = re.compile(r"scrim[\w-]*\s*(?:,|$)", re.I)      # the scrim itself, not what stands on it
BARS = re.compile(r"bar\b|bar[-.:\s]|tabs|toolbar|header|band", re.I)
WEIGHTS = {"700": "400", "800": "500", "900": "700", "bold": "normal", "bolder": "normal"}
TARGET = 4.5                                     # WCAG AA for body text
RULE = re.compile(r"([^{}@]+)\{([^{}]*)\}", re.S)
AT_LINE = re.compile(r"@(?:define-color|import|charset)\b[^;]*;")
TOKEN = re.compile(r"^(?:alpha\(@(\w+), ([\d.]+)\)|@(\w+))$")


def to_hls(rgb):
    return colorsys.rgb_to_hls(*(c / 255 for c in rgb))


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


def named(name, alpha):
    return "@%s" % name if alpha >= 0.999 else "alpha(@%s, %s)" % (name, ("%.3f" % alpha).rstrip("0").rstrip("."))


# ---- the looks, for the contrast check: each look's tokens as (rgb, alpha), and the plates its pages sit on

def read_looks(*paths):
    text = "\n".join(open(path).read() for path in paths)
    looks = {}
    for m in re.finditer(r'\{ "([\w-]+)", (TRUE|FALSE),(.*?)\n    (NULL|"[^\n]*") \},', text, re.S):
        lid, body = m.group(1), m.group(3)
        roles = {k.lower(): parse_hex(v) for k, v in re.findall(r"\[NEO_(\w+)\] = 0x([0-9a-f]{6})", body)}
        extras = {k: parse_hex(v) for v, k in re.findall(r"0x([0-9a-f]{6}), /\* (\w+) \*/", body)}
        card_a = parse_token(re.search(r'\n    "([^"]*)", "', body).group(1))
        glass = {k: parse_token(v) for k, v in re.findall(r"neo_glass_(\w+) (#[0-9a-f]{6}|rgba\([^)]*\))", body)}
        t = {"neo_ink": (extras["ink"], 1), "neo_silver": (extras["silver"], 1), "neo_gold": (extras["gold"], 1),
             "neo_white": ((255, 255, 255), 1)}
        if glass:
            t.update({"neo_t_pane": ((255, 255, 255), 0.08), "neo_t_float": glass["float"],
                      "neo_t_stroke": glass["stroke"]})
            plates = [glass["bg"][0]]
        elif lid.startswith("stock"):
            t.update({"neo_t_pane": card_a, "neo_t_float": (roles["surface_container_highest"], 1),
                      "neo_t_stroke": (extras["line"], 0.10)})
            plates = [roles["surface"]]
        else:
            t.update({"neo_t_pane": card_a, "neo_t_float": (roles["surface_container_highest"], 1),
                      "neo_t_stroke": (extras["silver"], 0.30)})
            plates = [extras["wall_a"], extras["wall_b"]]
        looks[lid] = (t, plates)
    if not looks:
        sys.exit("gen_app_overrides: no looks in %s" % ", ".join(paths))
    return looks


# ---- the mapping

def look_colour(rgb, alpha, role, sel, prop):
    """one colour in the theme looks, as CSS: the looks' tokens, alpha kept"""
    hue, l, s = to_hls(rgb)
    neutral = s < 0.14 or (max(rgb) - min(rgb)) / 255 < 0.08    # a light tint (#f6f7fb) has next to no colour
    teal = not neutral and 140 <= hue * 360 <= 230
    if role == "text":
        if teal:
            return named("neo_gold", alpha)                      # the accent
        if neutral:
            return named("neo_silver" if 0.45 < l <= 0.75 else "neo_ink", alpha)
        return fmt(rgb, alpha)                                   # other hues (red, calendar colours) stay
    if role == "surface":
        if neutral and SCRIM.search(sel):
            return named("neo_scrim", alpha)                     # dims what is under it: transparent, both read at once
        if re.search(r"divider|separator", sel, re.I):
            return named("neo_t_stroke", 1)
        if re.search(r"underline|indicator|-dot\b|progress", sel, re.I):
            return named("neo_gold", alpha)
        if neutral and l < 0.02 and alpha >= 0.999:
            return "#000000"                                     # black stays black (a screensaver, a viewfinder)
        if FLOATING.search(sel) and alpha >= 0.999:
            return named("neo_t_float", 1)
        if neutral:
            return "transparent" if l < 0.2 else named("neo_t_pane", alpha)
        if teal:
            if l < 0.42:
                return "transparent" if BARS.search(sel) else named("neo_gold", 0.28 * alpha)
            return named("neo_gold", 0.45 * alpha)
        return fmt(rgb, alpha)
    # borders, outlines, shadows: a teal edge is gold, a neutral border the look's stroke; shadows stay
    if teal:
        return named("neo_gold", alpha)
    if neutral and prop.startswith("border"):
        return named("neo_t_stroke", 1)
    return fmt(rgb, alpha)


def role_of(prop):
    if prop in ("color", "caret-color"):
        return "text"
    if prop in SURFACE_PROPS:
        return "surface"
    return "other"


def convert(value, role, sel, prop):
    def sub(m):
        tok = parse_token(m.group(0))
        return look_colour(tok[0], tok[1], role, sel, prop) if tok else m.group(0)

    def sub_role(m):
        """libneo's Material roles an app names (Calendar): its surfaces and their text, as its literal colours"""
        name = m.group(1)
        if name.startswith("on_surface"):
            return "@neo_silver" if name.endswith("variant") else "@neo_ink"
        if role != "surface":
            return m.group(0)
        if FLOATING.search(sel):
            return "@neo_t_float"
        return "transparent" if name in ("surface", "surface_container_lowest", "surface_container_low") \
            else "@neo_t_pane"

    if role == "surface" and "gradient" in value:
        role = "other"                                           # a gradient's stops are shades, not a surface
    value = re.sub(r"@neo_((?:on_)?surface(?:_container(?:_lowest|_low|_high|_highest)?|_variant)?)\b", sub_role, value)
    return NAMED_RE.sub(sub, COLOR.sub(sub, value))


def token_value(css, t):
    """(rgb, alpha) of a colour this sheet writes, in one look's tokens; None for transparent or not a colour"""
    m = TOKEN.match(css)
    if m:
        name = m.group(1) or m.group(3)
        if name not in t:
            return None
        rgb, a = t[name]
        return rgb, a * float(m.group(2) or 1)
    return parse_token(css)


def solve_text(css, bg, looks, warn):
    """a text colour that reads at 4.5:1 on its surface (`bg`, a colour this sheet writes, or None: the page) in every
    look: its alpha gives way first, then silver becomes ink"""
    m = TOKEN.match(css)
    if not m:
        return css
    name, alpha = m.group(1) or m.group(3), float(m.group(2) or 1)

    def reads(cand, a):
        for t, plates in looks.values():
            surface = token_value(bg, t) if bg else None
            for p in plates:
                plate = over(surface[0], surface[1], p) if surface else p
                if contrast(over(t[cand][0], a, plate), plate) < TARGET:
                    return False
        return True

    for cand in ([name, "neo_ink"] if name == "neo_silver" else [name]):
        a = alpha
        while a < 0.999 and not reads(cand, a):
            a = min(1.0, a + 0.05)
        if reads(cand, a):
            return named(cand, round(a, 3))
    warn(css)
    return css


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


def window_parts_dropped(sel):
    """the selector without its parts that are the window itself: a transparent window would show the desktop,
    and the look's window (neo-look.css) has to win there"""
    return ", ".join(p.strip() for p in sel.split(",") if not tokens(p)[-1].startswith("window"))


def sheet(dirs, looks):
    lines = ["/* GENERATED by tools/theme/gen_app_overrides.py: the theme looks for the apps' own palettes. */"]
    for d in dirs:
        for path in sorted(glob.glob(os.path.join(d, "src", "*.css"))):
            if path.endswith(SKIP):
                continue
            text = re.sub(r"/\*.*?\*/", "", open(path).read(), flags=re.S)
            text = AT_LINE.sub("", text)                         # else it would become part of the next selector
            if re.search(r"\.[\w-]+-glass\b", text):
                continue                                         # an app that draws the theme looks itself
            lines.append(f"/* {os.path.relpath(path, os.path.dirname(d))} */")
            rules = [(" ".join(sel.split()), decls_of(body)) for sel, body in RULE.findall(text)]
            # the surface each rule draws on: its own, else the nearest ancestor's in this file
            bgs = []
            for sel, decls in rules:
                c = None
                for prop, value in decls:
                    if role_of(prop) == "surface" and "gradient" not in value:
                        new = convert(value, "surface", sel, prop)
                        if new != value and new != "transparent":
                            c = new
                            break
                bgs.append(c)
            for i, (sel, decls) in enumerate(rules):
                keep, window_keep = [], []
                for prop, value in decls:
                    if prop == "font-family":
                        new = "inherit"
                    elif prop == "font-weight":
                        new = WEIGHTS.get(value, value)
                    else:
                        new = convert(value, role_of(prop), sel, prop)
                        if new != value and role_of(prop) == "text":
                            bg = bgs[i]
                            for j in list(range(i - 1, -1, -1)) + list(range(i + 1, len(rules))):
                                if not bg and bgs[j] and is_ancestor(rules[j][0], sel):
                                    bg = bgs[j]
                            warn = lambda c, sel=sel: print("%s: %s below 4.5:1" % (sel, c), file=sys.stderr)
                            new = solve_text(new, bg, looks, warn)
                    if new == value:
                        continue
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


def main():
    out, dirs = sys.argv[1], sys.argv[2:]
    looks = read_looks(*(os.path.join(out, f) for f in ("neo-looks.h", "neo-looks-stock.h")))
    path = os.path.join(out, "neo-look-apps.css")
    lines = sheet(dirs, looks)
    open(path, "w").write("\n".join(lines) + "\n")
    print(path, len(lines), "lines")


if __name__ == "__main__":
    main()
