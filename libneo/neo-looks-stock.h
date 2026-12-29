/* The stock look (the Theme setting's name 'default'), day and night: Neo Settings' own colours, white cards on grey
 * and dark grey cards on black, with the blue accent. Written by hand in the shape of the generated neo-looks.h (its
 * comments are read by tools/theme/gen_app_overrides.py), and not in palette.json, which also makes the shell's and
 * Settings' sheets for the other looks. In a stock look "gold" is the accent as text, `accent` the accent as a fill.
 * Included by neo-style.c after neo-looks.h. */

static const NeoLook neo_stock_looks[] = {
  { "stock-day", TRUE,
    { /* roles */
      [NEO_PRIMARY] = 0x2a62cf,
      [NEO_ON_PRIMARY] = 0xffffff,
      [NEO_PRIMARY_CONTAINER] = 0xd9e5fd,
      [NEO_ON_PRIMARY_CONTAINER] = 0x12336f,
      [NEO_INVERSE_PRIMARY] = 0x7da6f5,
      [NEO_SECONDARY] = 0x55607a,
      [NEO_ON_SECONDARY] = 0xffffff,
      [NEO_SECONDARY_CONTAINER] = 0xd9e5fd,
      [NEO_ON_SECONDARY_CONTAINER] = 0x12336f,
      [NEO_TERTIARY] = 0xb35310,
      [NEO_ON_TERTIARY] = 0xffffff,
      [NEO_TERTIARY_CONTAINER] = 0xfde3d0,
      [NEO_ON_TERTIARY_CONTAINER] = 0x4a2206,
      [NEO_ERROR] = 0xc4343a,
      [NEO_ERROR_CONTAINER] = 0xfbdcdd,
      [NEO_SURFACE] = 0xf2f2f4,
      [NEO_SURFACE_CONTAINER_LOWEST] = 0xffffff,
      [NEO_SURFACE_CONTAINER_LOW] = 0xf7f7f9,
      [NEO_SURFACE_CONTAINER] = 0xffffff,
      [NEO_SURFACE_CONTAINER_HIGH] = 0xe9e9ed,
      [NEO_SURFACE_CONTAINER_HIGHEST] = 0xffffff,
      [NEO_SURFACE_BRIGHT] = 0xffffff,
      [NEO_ON_SURFACE] = 0x1c1c1e,
      [NEO_ON_SURFACE_VARIANT] = 0x636369,
      [NEO_OUTLINE] = 0x8a8a90,
      [NEO_OUTLINE_VARIANT] = 0xd6d6da,
      [NEO_INVERSE_SURFACE] = 0x2c2c2e,
      [NEO_WHITE] = 0xffffff,
    },
    0x1c1c1e, /* ink */
    0x2a62cf, /* gold */
    0x1c1c1e, /* gold_hi */
    0x3e7bf0, /* accent */
    0x636369, /* silver */
    0x8a8a90, /* silver_dim */
    0xf2f2f4, /* wall_a */
    0xf2f2f4, /* wall_b */
    0xd6d6da, /* wall_vein */
    0xffffff, /* card */
    0x1c1c1e, /* line */
    0x3e7bf0, /* hover */
    0x000000, /* scrim */
    0xffffff, /* chisel_lit */
    0xd6d6da, /* chisel_dark */
    0x3e7bf0, /* glow */
    0x3e7bf0, /* lapis */
    "rgba(255, 255, 255, 1)", "rgba(255, 255, 255, 0)", "rgba(0, 0, 0, 0)",
    NULL,
    NULL },
  { "stock-night", FALSE,
    { /* roles */
      [NEO_PRIMARY] = 0x7da6f5,
      [NEO_ON_PRIMARY] = 0x0b1f45,
      [NEO_PRIMARY_CONTAINER] = 0x1f3d78,
      [NEO_ON_PRIMARY_CONTAINER] = 0xd9e5fd,
      [NEO_INVERSE_PRIMARY] = 0x2a62cf,
      [NEO_SECONDARY] = 0xb4bdd1,
      [NEO_ON_SECONDARY] = 0x20283a,
      [NEO_SECONDARY_CONTAINER] = 0x1f3d78,
      [NEO_ON_SECONDARY_CONTAINER] = 0xd9e5fd,
      [NEO_TERTIARY] = 0xf5a66b,
      [NEO_ON_TERTIARY] = 0x4a2206,
      [NEO_TERTIARY_CONTAINER] = 0x6b3410,
      [NEO_ON_TERTIARY_CONTAINER] = 0xfde3d0,
      [NEO_ERROR] = 0xff7b80,
      [NEO_ERROR_CONTAINER] = 0x6e1f23,
      [NEO_SURFACE] = 0x000000,
      [NEO_SURFACE_CONTAINER_LOWEST] = 0x000000,
      [NEO_SURFACE_CONTAINER_LOW] = 0x0e0e10,
      [NEO_SURFACE_CONTAINER] = 0x1a1a1c,
      [NEO_SURFACE_CONTAINER_HIGH] = 0x2a2a2e,
      [NEO_SURFACE_CONTAINER_HIGHEST] = 0x26262a,
      [NEO_SURFACE_BRIGHT] = 0x323236,
      [NEO_ON_SURFACE] = 0xffffff,
      [NEO_ON_SURFACE_VARIANT] = 0x9c9ca3,
      [NEO_OUTLINE] = 0x77777e,
      [NEO_OUTLINE_VARIANT] = 0x3a3a3f,
      [NEO_INVERSE_SURFACE] = 0xf2f2f4,
      [NEO_WHITE] = 0xffffff,
    },
    0xffffff, /* ink */
    0x7da6f5, /* gold */
    0xffffff, /* gold_hi */
    0x3e7bf0, /* accent */
    0x9c9ca3, /* silver */
    0x77777e, /* silver_dim */
    0x000000, /* wall_a */
    0x000000, /* wall_b */
    0x3a3a3f, /* wall_vein */
    0x1a1a1c, /* card */
    0xffffff, /* line */
    0x3e7bf0, /* hover */
    0x000000, /* scrim */
    0x323236, /* chisel_lit */
    0x000000, /* chisel_dark */
    0x3e7bf0, /* glow */
    0x3e7bf0, /* lapis */
    "rgba(26, 26, 28, 1)", "rgba(255, 255, 255, 0)", "rgba(0, 0, 0, 0)",
    NULL,
    NULL },
};
