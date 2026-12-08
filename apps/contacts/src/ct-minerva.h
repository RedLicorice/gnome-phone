/* QuickContact's Minerva section: everything Minerva keeps about the contact, on the contact's own page.
 *
 * Her role line; her notebook (view, and Modifica in Neo Prompt); the channels of the registry as IM rows of the
 * contact (add, change, remove) and, for a channel that describes one, its invitation, not built yet, as a row that
 * says so; how many face samples there are and whether her voice is known, recording and forgetting the voice,
 * learning it with the PIN and forgetting the learned clips.
 *
 * The person is the contact: its UID is her id (`people by-contact`), and her name is the contact's. Everything
 * goes through ct-mnv.h; the texts, sizes and poll interval are the data's. While the section shows it asks again
 * every poll_s seconds, so a notebook changed elsewhere, or a voice being recorded, shows here. Slow actions show
 * ct_busy's line. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* NULL when minerva-config is not installed; the card stays hidden until `people ui` answers */
GtkWidget *ct_minerva_card_new    (GtkWidget *window, const char *uid);
/* the contact's name now (a new person's name, the editor's title) and the card title's theme colour (ARGB) */
void       ct_minerva_card_update (GtkWidget *card, const char *name, guint32 title_argb);

G_END_DECLS
