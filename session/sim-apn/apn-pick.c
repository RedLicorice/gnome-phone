/* apn-pick: which APN a SIM's mobile data profile gets. In this order:
 *  1. a correction measured on this phone (OVERRIDES), where the database's APN is refused;
 *  2. a provider whose name is the SIM's own name for its operator (the SPN). That is how Android matches a virtual
 *     operator: the database lists those under their own network code only, and a Lycamobile SIM numbered on o2's
 *     26203 is in no list under that code;
 *  3. a provider with the name the network gives itself, when the SIM has none;
 *  4. the APN most providers under the SIM's network code agree on;
 *  5. "internet".
 * The database (mobile-broadband-provider-info's serviceproviders.xml) is read with GLib's GMarkup, as libnma reads it. */
#include "apn-pick.h"

#include <string.h>

/* network code -> APN, where the database's is refused on this phone */
static const struct {
  const char *operator_id;
  const char *apn;
} OVERRIDES[] = {
  { "26223", "internet" },   /* 1&1 / PremiumSIM, roaming on Vodafone: web.vodafone.de is refused (2026-10-29) */
};

typedef struct {
  char *apn;
  char *user;
  char *password;
} Apn;

typedef struct {
  GPtrArray *names;   /* char *: its <name>s */
  GPtrArray *codes;   /* char *: MCC + MNC of its <network-id>s */
  Apn *internet;      /* its first APN for data (not MMS), or NULL */
} Provider;

typedef struct {
  GPtrArray *providers;   /* Provider * */
  Provider *provider;     /* the <provider> being read */
  Apn *apn;               /* the <apn> being read */
  gboolean apn_used;      /* it has a <usage> */
  gboolean apn_internet;  /* one of them is "internet" */
  GString *text;          /* the text of the <name>, <username> or <password> being read */
} Reader;

static void
apn_free (Apn *apn)
{
  if (!apn)
    return;
  g_free (apn->apn);
  g_free (apn->user);
  g_free (apn->password);
  g_free (apn);
}

static void
provider_free (Provider *p)
{
  g_ptr_array_unref (p->names);
  g_ptr_array_unref (p->codes);
  apn_free (p->internet);
  g_free (p);
}

static const char *
attribute (const char **names, const char **values, const char *wanted)
{
  for (int i = 0; names[i]; i++)
    if (strcmp (names[i], wanted) == 0)
      return values[i];
  return NULL;
}

static gboolean
in (GMarkupParseContext *context, const char *wanted)
{
  const GSList *stack = g_markup_parse_context_get_element_stack (context);
  return stack && stack->next && strcmp (stack->next->data, wanted) == 0;
}

/* <name> of a provider, <username> or <password> of an APN: the elements whose text is read */
static gboolean
read_text (GMarkupParseContext *context, const char *element)
{
  if (strcmp (element, "name") == 0)
    return in (context, "provider");
  return (strcmp (element, "username") == 0 || strcmp (element, "password") == 0) && in (context, "apn");
}

static void
on_start (GMarkupParseContext *context, const char *element, const char **names, const char **values, gpointer data,
          GError **error)
{
  Reader *r = data;

  if (strcmp (element, "provider") == 0) {
    r->provider = g_new0 (Provider, 1);
    r->provider->names = g_ptr_array_new_with_free_func (g_free);
    r->provider->codes = g_ptr_array_new_with_free_func (g_free);
  } else if (!r->provider) {
    return;
  } else if (strcmp (element, "network-id") == 0) {
    const char *mcc = attribute (names, values, "mcc"), *mnc = attribute (names, values, "mnc");
    if (mcc && mnc)
      g_ptr_array_add (r->provider->codes, g_strconcat (mcc, mnc, NULL));
  } else if (strcmp (element, "apn") == 0) {
    apn_free (r->apn);
    r->apn = g_new0 (Apn, 1);
    r->apn->apn = g_strdup (attribute (names, values, "value"));
    r->apn_used = r->apn_internet = FALSE;
  } else if (strcmp (element, "usage") == 0 && r->apn) {
    r->apn_used = TRUE;
    r->apn_internet |= g_strcmp0 (attribute (names, values, "type"), "internet") == 0;
  } else if (read_text (context, element)) {
    g_string_truncate (r->text, 0);
  }
}

static void
on_text (GMarkupParseContext *context, const char *text, gsize len, gpointer data, GError **error)
{
  Reader *r = data;
  g_string_append_len (r->text, text, len);
}

static void
on_end (GMarkupParseContext *context, const char *element, gpointer data, GError **error)
{
  Reader *r = data;

  if (!r->provider)
    return;
  if (strcmp (element, "provider") == 0) {
    g_ptr_array_add (r->providers, r->provider);
    r->provider = NULL;
  } else if (strcmp (element, "name") == 0 && read_text (context, element)) {
    g_ptr_array_add (r->provider->names, g_strdup (r->text->str));
  } else if (r->apn && strcmp (element, "username") == 0 && read_text (context, element)) {
    if (!r->apn->user)
      r->apn->user = g_strdup (r->text->str);
  } else if (r->apn && strcmp (element, "password") == 0 && read_text (context, element)) {
    if (!r->apn->password)
      r->apn->password = g_strdup (r->text->str);
  } else if (r->apn && strcmp (element, "apn") == 0) {
    /* the provider's APN for data is its first one that is not only for something else (MMS) */
    if (!r->provider->internet && (!r->apn_used || r->apn_internet)) {
      r->provider->internet = r->apn;
      if (!r->apn->apn)
        r->apn->apn = g_strdup ("");
      if (!r->apn->user)
        r->apn->user = g_strdup ("");
      if (!r->apn->password)
        r->apn->password = g_strdup ("");
    } else {
      apn_free (r->apn);
    }
    r->apn = NULL;
  }
}

/* Every provider in @database; none when it cannot be read */
static GPtrArray *
read_providers (const char *database)
{
  static const GMarkupParser parser = { on_start, on_end, on_text, NULL, NULL };
  g_autoptr (GError) error = NULL;
  g_autofree char *xml = NULL;
  gsize len = 0;
  Reader r = { .providers = g_ptr_array_new_with_free_func ((GDestroyNotify) provider_free),
               .text = g_string_new (NULL) };
  GMarkupParseContext *context = g_markup_parse_context_new (&parser, 0, &r, NULL);

  if (!g_file_get_contents (database, &xml, &len, &error) ||
      !g_markup_parse_context_parse (context, xml, len, &error) || !g_markup_parse_context_end_parse (context, &error)) {
    g_message ("no provider database: %s", error->message);
    g_ptr_array_set_size (r.providers, 0);
  }
  g_markup_parse_context_free (context);
  if (r.provider)
    provider_free (r.provider);
  apn_free (r.apn);
  g_string_free (r.text, TRUE);
  return r.providers;
}

/* 'LycaMobile', 'Lycamobile' and 'lyca mobile' all read 'lycamobile' */
static char *
normalized (const char *name)
{
  g_autofree char *lower = g_utf8_strdown (name, -1);
  GString *out = g_string_new (NULL);

  for (const char *c = lower; *c; c++)
    if ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9'))
      g_string_append_c (out, *c);
  return g_string_free (out, FALSE);
}

static gboolean
is_number (const char *s)
{
  if (!*s)
    return FALSE;
  for (; *s; s++)
    if (!g_ascii_isdigit (*s))
      return FALSE;
  return TRUE;
}

static gboolean
has_code (Provider *p, const char *code, gboolean prefix)
{
  for (guint i = 0; i < p->codes->len; i++)
    if (prefix ? g_str_has_prefix (p->codes->pdata[i], code) : strcmp (p->codes->pdata[i], code) == 0)
      return TRUE;
  return FALSE;
}

/* The internet APN of a provider in country @mcc whose name is @wanted (normalized), or NULL */
static Apn *
by_name (GPtrArray *providers, const char *mcc, const char *wanted)
{
  if (!*wanted)
    return NULL;
  for (guint i = 0; i < providers->len; i++) {
    Provider *p = providers->pdata[i];
    if (!p->internet || !has_code (p, mcc, TRUE))
      continue;
    for (guint n = 0; n < p->names->len; n++) {
      g_autofree char *have = normalized (p->names->pdata[n]);
      if (*have && (strcmp (have, wanted) == 0 || g_str_has_prefix (wanted, have) || g_str_has_prefix (have, wanted)))
        return p->internet;
    }
  }
  return NULL;
}

static gboolean
same_apn (Apn *a, Apn *b)
{
  return strcmp (a->apn, b->apn) == 0 && strcmp (a->user, b->user) == 0 && strcmp (a->password, b->password) == 0;
}

/* The APN most providers under @operator_id use; of those as many, the first */
static Apn *
by_code (GPtrArray *providers, const char *operator_id)
{
  g_autoptr (GPtrArray) candidates = g_ptr_array_new ();
  Apn *best = NULL;
  guint best_count = 0;

  for (guint i = 0; i < providers->len; i++) {
    Provider *p = providers->pdata[i];
    if (p->internet && has_code (p, operator_id, FALSE))
      g_ptr_array_add (candidates, p->internet);
  }
  for (guint i = 0; i < candidates->len; i++) {
    guint count = 0;
    for (guint j = 0; j < candidates->len; j++)
      count += same_apn (candidates->pdata[i], candidates->pdata[j]);
    if (count > best_count) {
      best = candidates->pdata[i];
      best_count = count;
    }
  }
  return best;
}

static SimApn *
sim_apn_new (const char *name, const char *apn, const char *user, const char *password)
{
  SimApn *out = g_new0 (SimApn, 1);
  out->name = g_strdup (name);
  out->apn = g_strdup (apn);
  out->user = g_strdup (user);
  out->password = g_strdup (password);
  return out;
}

void
sim_apn_free (SimApn *apn)
{
  if (!apn)
    return;
  g_free (apn->name);
  g_free (apn->apn);
  g_free (apn->user);
  g_free (apn->password);
  g_free (apn);
}

SimApn *
sim_apn_pick (const char *database, const char *operator_id, const char *spn, const char *network)
{
  g_autoptr (GPtrArray) providers = NULL;
  g_autofree char *mcc = g_strndup (operator_id, 3);
  g_autofree char *wanted = normalized (spn);
  const char *name = *spn ? spn : *network && !is_number (network) ? network : "Mobile data";
  Apn *apn;

  for (gsize i = 0; i < G_N_ELEMENTS (OVERRIDES); i++)
    if (strcmp (OVERRIDES[i].operator_id, operator_id) == 0)
      return sim_apn_new (name, OVERRIDES[i].apn, "", "");

  providers = read_providers (database);
  /* the SIM's own operator; else, a SIM without a name, the network's (a code like "26203" is no name) */
  apn = by_name (providers, mcc, wanted);
  if (!apn && !*spn && !is_number (network)) {
    g_autofree char *network_name = normalized (network);
    apn = by_name (providers, mcc, network_name);
  }
  /* the network code: what most of the providers under it use */
  if (!apn)
    apn = by_code (providers, operator_id);
  return apn ? sim_apn_new (name, apn->apn, apn->user, apn->password) : sim_apn_new (name, "internet", "", "");
}
