/* neo-keyring-rekey: give the login keyring the new lock-screen password.
 *
 * The lock screen sends the user's password (the PIN, or the pattern's dots as digits) through PAM, and
 * pam_gnome_keyring unlocks the login keyring with it, but only while the keyring has that same password. Neo Settings
 * changes the account password through AccountsService, which never sees the old one, and gnome-keyring refuses to
 * change a keyring's password without it, even while it is unlocked. So, while it is unlocked, this copies every
 * secret out of the login keyring, makes a new login keyring with the new password and puts the secrets back. The old
 * file is kept as login.keyring.before-rekey-<time>.
 *
 * Run as the session user. The new password is the first line on stdin; an optional second line is the current one:
 * with it gnome-keyring changes the password in place, and the copying is only the fallback (a keyring that had
 * drifted from the account password). Exit 0 = done, 2 = the login keyring is locked (unlock it first), 1 = anything
 * else.
 *
 * libsecret has no call for gnome-keyring's master-password interface, so this speaks the Secret Service D-Bus API
 * itself, through a "plain" session (the secrets never leave the session bus). */
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <gio/gio.h>

#define BUS_NAME "org.freedesktop.secrets"
#define SERVICE "/org/freedesktop/secrets"
#define LOGIN SERVICE "/collection/login"
#define S_SERVICE "org.freedesktop.Secret.Service"
#define S_COLL "org.freedesktop.Secret.Collection"
#define S_ITEM "org.freedesktop.Secret.Item"
#define GNOME "org.gnome.keyring.InternalUnsupportedGuiltRiddenInterface"

static GDBusConnection *bus;
static char *session;

typedef struct {
  GVariant *label;        /* s */
  GVariant *attributes;   /* a{ss} */
  GVariant *value;        /* ay */
  char *content_type;
} Item;

static G_NORETURN void
die (int code, const char *format, ...)
{
  va_list args;

  fputs ("neo-keyring-rekey: ", stderr);
  va_start (args, format);
  vfprintf (stderr, format, args);
  va_end (args);
  fputc ('\n', stderr);
  exit (code);
}

static GVariant *
call (const char *path, const char *iface, const char *method, GVariant *args, const char *reply, GError **error)
{
  return g_dbus_connection_call_sync (bus, BUS_NAME, path, iface, method, args, G_VARIANT_TYPE (reply),
                                      G_DBUS_CALL_FLAGS_NONE, -1, NULL, error);
}

/* A call that must work: its failure ends the program */
static GVariant *
must (const char *path, const char *iface, const char *method, GVariant *args, const char *reply)
{
  g_autoptr (GError) error = NULL;
  GVariant *result = call (path, iface, method, args, reply, &error);

  if (!result)
    die (1, "%s", error->message);
  return result;
}

static GVariant *
prop (const char *path, const char *iface, const char *name)
{
  g_autoptr (GVariant) reply = must (path, "org.freedesktop.DBus.Properties", "Get",
                                     g_variant_new ("(ss)", iface, name), "(v)");
  GVariant *value;

  g_variant_get (reply, "(v)", &value);
  return value;
}

/* A secret for the session: (session, parameters, value, content type) */
static GVariant *
secret (GVariant *value, const char *content_type)
{
  return g_variant_new ("(o@ay@ays)", session, g_variant_new_array (G_VARIANT_TYPE_BYTE, NULL, 0), value, content_type);
}

static GVariant *
text_secret (const char *text)
{
  return secret (g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, text, strlen (text), 1), "text/plain");
}

/* A line of stdin without its newline; "" at the end */
static char *
read_line (void)
{
  char *line = NULL;
  size_t size = 0;
  ssize_t len = getline (&line, &size, stdin);

  if (len <= 0) {
    free (line);
    return g_strdup ("");
  }
  while (len > 0 && line[len - 1] == '\n')
    line[--len] = '\0';
  return line;
}

/* The login keyring's file as it is, before anything changes; no backup, no change. $HOME is not trusted: under
 * setpriv or sudo it is someone else's */
static void
back_up (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *stamp = g_date_time_format (now, "%Y%m%d-%H%M%S");
  struct passwd *pw = getpwuid (getuid ());
  g_autofree char *src_path = NULL, *backup_path = NULL;
  g_autoptr (GFile) src = NULL, backup = NULL;
  g_autoptr (GFileInfo) src_info = NULL, backup_info = NULL;

  if (!pw)
    die (1, "no account for uid %u", (unsigned) getuid ());
  src_path = g_build_filename (pw->pw_dir, ".local", "share", "keyrings", "login.keyring", NULL);
  backup_path = g_strdup_printf ("%s.before-rekey-%s", src_path, stamp);
  src = g_file_new_for_path (src_path);
  backup = g_file_new_for_path (backup_path);
  if (!g_file_copy (src, backup, G_FILE_COPY_OVERWRITE | G_FILE_COPY_ALL_METADATA, NULL, NULL, NULL, &error))
    die (1, "%s", error->message);
  src_info = g_file_query_info (src, G_FILE_ATTRIBUTE_STANDARD_SIZE, 0, NULL, &error);
  if (src_info)
    backup_info = g_file_query_info (backup, G_FILE_ATTRIBUTE_STANDARD_SIZE, 0, NULL, &error);
  if (!backup_info)
    die (1, "%s", error->message);
  if (g_file_info_get_size (backup_info) != g_file_info_get_size (src_info))
    die (1, "the backup %s is incomplete; nothing changed", backup_path);
}

/* Every secret of the login keyring, which must be unlocked */
static GPtrArray *
take_items (void)
{
  GPtrArray *items = g_ptr_array_new ();
  g_autoptr (GVariant) locked = prop (LOGIN, S_COLL, "Locked");
  g_autoptr (GVariant) paths = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_autoptr (GVariant) secrets = NULL;
  GVariantIter iter;
  const char *path;

  if (g_variant_get_boolean (locked)) {
    fputs ("neo-keyring-rekey: the login keyring is locked\n", stderr);
    exit (2);
  }
  paths = prop (LOGIN, S_COLL, "Items");
  if (g_variant_n_children (paths) == 0)
    return items;
  reply = must (SERVICE, S_SERVICE, "GetSecrets", g_variant_new ("(@aoo)", paths, session), "(a{o(oayays)})");
  secrets = g_variant_get_child_value (reply, 0);
  g_variant_iter_init (&iter, paths);
  while (g_variant_iter_next (&iter, "&o", &path)) {
    g_autoptr (GVariant) found = g_variant_lookup_value (secrets, path, G_VARIANT_TYPE ("(oayays)"));
    Item *item = g_new0 (Item, 1);

    if (!found)
      die (1, "no secret for %s", path);
    item->value = g_variant_get_child_value (found, 2);
    g_variant_get_child (found, 3, "s", &item->content_type);
    item->label = prop (path, S_ITEM, "Label");
    item->attributes = prop (path, S_ITEM, "Attributes");
    g_ptr_array_add (items, item);
  }
  return items;
}

int
main (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *password = read_line ();
  g_autofree char *old = read_line ();
  g_autoptr (GVariant) opened = NULL, collections = NULL, created_reply = NULL;
  g_autoptr (GPtrArray) items = NULL;
  GVariantBuilder label;
  const char *created;
  gboolean have_login;

  if (!*password)
    die (1, "no password on stdin");
  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!bus)
    die (1, "%s", error->message);

  opened = must (SERVICE, S_SERVICE, "OpenSession", g_variant_new ("(sv)", "plain", g_variant_new_string ("")),
                 "(vo)");
  g_variant_get (opened, "(vo)", NULL, &session);

  collections = prop (SERVICE, S_SERVICE, "Collections");
  have_login = FALSE;
  for (gsize i = 0; i < g_variant_n_children (collections); i++) {
    g_autoptr (GVariant) c = g_variant_get_child_value (collections, i);
    have_login |= strcmp (g_variant_get_string (c, NULL), LOGIN) == 0;
  }

  if (have_login && *old) {
    g_autoptr (GVariant) changed = call (SERVICE, GNOME, "ChangeWithMasterPassword",
                                         g_variant_new ("(o@(oayays)@(oayays))", LOGIN, text_secret (old),
                                                        text_secret (password)),
                                         "()", &error);
    if (changed) {
      puts ("neo-keyring-rekey: login keyring password changed");
      return 0;
    }
    fprintf (stderr, "neo-keyring-rekey: in-place change refused (%s), copying instead\n", error->message);
    g_clear_error (&error);
  }

  items = have_login ? take_items () : g_ptr_array_new ();
  if (have_login) {
    back_up ();
    g_variant_unref (must (LOGIN, S_COLL, "Delete", NULL, "(o)"));
  }

  /* gnome-keyring names the collection (and its file) after the label: "login" gives login.keyring, the one
   * pam_gnome_keyring unlocks */
  g_variant_builder_init (&label, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&label, "{sv}", "org.freedesktop.Secret.Collection.Label", g_variant_new_string ("login"));
  created_reply = must (SERVICE, GNOME, "CreateWithMasterPassword",
                        g_variant_new ("(a{sv}@(oayays))", &label, text_secret (password)), "(o)");
  g_variant_get (created_reply, "(&o)", &created);
  /* the secrets go back in first, wherever the keyring ended up: they exist nowhere else now */
  for (guint i = 0; i < items->len; i++) {
    Item *item = items->pdata[i];
    GVariantBuilder props;

    g_variant_builder_init (&props, G_VARIANT_TYPE ("a{sv}"));
    g_variant_builder_add (&props, "{sv}", S_ITEM ".Label", item->label);
    g_variant_builder_add (&props, "{sv}", S_ITEM ".Attributes", item->attributes);
    g_variant_unref (must (created, S_COLL, "CreateItem",
                           g_variant_new ("(a{sv}@(oayays)b)", &props, secret (item->value, item->content_type), TRUE),
                           "(oo)"));
  }
  g_variant_unref (must (SERVICE, S_SERVICE, "SetAlias", g_variant_new ("(so)", "default", created), "()"));
  if (strcmp (created, LOGIN) != 0)
    die (1, "the new keyring is %s, not %s: the lock screen will not unlock it", created, LOGIN);
  printf ("neo-keyring-rekey: login keyring has the new password (%u secrets carried over)\n", items->len);
  return 0;
}
