/* sim-apn: gives every SIM a mobile data profile of its own, as Android provisions a SIM's APNs when it loads.
 *
 * ModemManager reports the SIM; NetworkManager brings mobile data up, but only through a gsm connection, and without
 * one the Mobile data tile has nothing to switch on. For a SIM that no connection applies to, this adds one: named
 * after the SIM's operator, its APN from mobile-broadband-provider-info (apn-pick.c says which), pinned to that SIM
 * (gsm.sim-id), on by default and at home only (Android's defaults: mobile data on, roaming off). A connection someone
 * made by hand is left alone, and so is a SIM that already has one.
 *
 * It waits for the modem to register, so the network's name is known. */
#include <libmm-glib.h>
#include <NetworkManager.h>

#include "apn-pick.h"

typedef struct {
  NMClient *nm;
  MMManager *mm;
  GHashTable *done;   /* SIMs seen in this run, by their ICCID */
} Provisioner;

typedef struct {
  char *label;
  char *operator_id;
  char *spn;
  char *apn;
} Adding;

static const char *
or_empty (const char *s)
{
  return s ? s : "";
}

/* --- NetworkManager */

/* Whether NetworkManager would bring @connection up on this SIM */
static gboolean
applies (NMConnection *connection, const char *sim_id, const char *operator_id)
{
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (connection);
  const char *pinned, *op;

  if (!gsm)
    return FALSE;
  pinned = nm_setting_gsm_get_sim_id (gsm);
  if (pinned && *pinned)
    return g_strcmp0 (pinned, sim_id) == 0;
  op = nm_setting_gsm_get_sim_operator_id (gsm);
  return !op || !*op || g_strcmp0 (op, operator_id) == 0;
}

static void
on_added (GObject *source, GAsyncResult *res, gpointer data)
{
  Adding *a = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (NMRemoteConnection) added = nm_client_add_connection_finish (NM_CLIENT (source), res, &error);

  if (added)
    g_message ("added \"%s\" for SIM %s (%s), APN %s", a->label, a->operator_id, *a->spn ? a->spn : "no name", a->apn);
  else
    g_message ("could not add a profile for SIM %s: %s", a->operator_id, error->message);
  g_free (a->label);
  g_free (a->operator_id);
  g_free (a->spn);
  g_free (a->apn);
  g_free (a);
}

static void
add_profile (Provisioner *self, const char *sim_id, const char *operator_id, const char *spn, const char *network)
{
  g_autoptr (SimApn) apn = sim_apn_pick (PROVIDERS_DATABASE, operator_id, spn, network);
  const GPtrArray *connections = nm_client_get_connections (self->nm);
  g_autoptr (GHashTable) taken = g_hash_table_new (g_str_hash, g_str_equal);
  g_autofree char *uuid = nm_utils_uuid_generate ();
  g_autoptr (NMConnection) connection = nm_simple_connection_new ();
  NMSetting *s_con = nm_setting_connection_new ();
  NMSetting *s_gsm = nm_setting_gsm_new ();
  NMSetting *s_ip4 = nm_setting_ip4_config_new ();
  NMSetting *s_ip6 = nm_setting_ip6_config_new ();
  Adding *a = g_new0 (Adding, 1);

  for (guint i = 0; i < connections->len; i++)
    g_hash_table_add (taken, (gpointer) nm_connection_get_id (connections->pdata[i]));
  a->label = g_strdup (apn->name);
  for (int n = 2; g_hash_table_contains (taken, a->label); n++) {
    g_free (a->label);
    a->label = g_strdup_printf ("%s %d", apn->name, n);
  }
  a->operator_id = g_strdup (operator_id);
  a->spn = g_strdup (spn);
  a->apn = g_strdup (apn->apn);

  g_object_set (s_con, NM_SETTING_CONNECTION_ID, a->label, NM_SETTING_CONNECTION_UUID, uuid,
                NM_SETTING_CONNECTION_TYPE, NM_SETTING_GSM_SETTING_NAME, NM_SETTING_CONNECTION_AUTOCONNECT, TRUE, NULL);
  nm_connection_add_setting (connection, s_con);

  g_object_set (s_gsm, NM_SETTING_GSM_APN, apn->apn, NM_SETTING_GSM_SIM_ID, sim_id,
                NM_SETTING_GSM_SIM_OPERATOR_ID, operator_id, NM_SETTING_GSM_HOME_ONLY, TRUE, NULL);
  if (*apn->user)
    g_object_set (s_gsm, NM_SETTING_GSM_USERNAME, apn->user, NULL);
  if (*apn->password)
    g_object_set (s_gsm, NM_SETTING_GSM_PASSWORD, apn->password, NULL);
  nm_connection_add_setting (connection, s_gsm);

  g_object_set (s_ip4, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP4_CONFIG_METHOD_AUTO, NULL);
  nm_connection_add_setting (connection, s_ip4);
  /* IPv4 only for now: the modem's IPv6 (a v4v6 bearer, rmnet0 passing v6) is not done yet, and asking for it would
   * fail the whole connection */
  g_object_set (s_ip6, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP6_CONFIG_METHOD_IGNORE, NULL);
  nm_connection_add_setting (connection, s_ip6);

  nm_client_add_connection_async (self->nm, connection, TRUE, NULL, on_added, a);
}

/* --- ModemManager */

static void
check (Provisioner *self, MMObject *obj, MMModem *modem)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (MMSim) sim = NULL;
  const char *sim_path = mm_modem_get_sim_path (modem);
  const char *sim_id, *operator_id, *spn, *network = "";
  MMModem3gpp *gpp;
  const GPtrArray *connections;

  if (mm_modem_get_state (modem) < MM_MODEM_STATE_REGISTERED || !sim_path || g_strcmp0 (sim_path, "/") == 0)
    return;
  sim = mm_modem_get_sim_sync (modem, NULL, &error);
  if (!sim) {
    g_warning ("could not read the SIM %s: %s", sim_path, error->message);
    return;
  }
  sim_id = or_empty (mm_sim_get_identifier (sim));
  operator_id = or_empty (mm_sim_get_operator_identifier (sim));
  spn = or_empty (mm_sim_get_operator_name (sim));
  gpp = mm_object_peek_modem_3gpp (obj);
  if (gpp)
    network = or_empty (mm_modem_3gpp_get_operator_name (gpp));
  if (!*sim_id || !*operator_id || g_hash_table_contains (self->done, sim_id))
    return;
  g_hash_table_add (self->done, g_strdup (sim_id));

  connections = nm_client_get_connections (self->nm);
  for (guint i = 0; i < connections->len; i++)
    if (applies (connections->pdata[i], sim_id, operator_id))
      return;
  add_profile (self, sim_id, operator_id, spn, network);
}

static void
on_modem_changed (GDBusProxy *modem, GVariant *changed, GStrv invalidated, gpointer data)
{
  MMObject *obj = data;
  check (g_object_get_data (G_OBJECT (obj), "provisioner"), obj, MM_MODEM (modem));
}

static void
watch (Provisioner *self, MMObject *obj)
{
  MMModem *modem = mm_object_peek_modem (obj);

  if (!modem)
    return;
  /* the SIM is read some time after the modem shows up; its state changes say when to look again */
  g_object_set_data (G_OBJECT (obj), "provisioner", self);
  g_signal_connect_object (modem, "g-properties-changed", G_CALLBACK (on_modem_changed), obj, 0);
  check (self, obj, modem);
}

static void
on_object_added (GDBusObjectManager *manager, GDBusObject *obj, gpointer data)
{
  watch (data, MM_OBJECT (obj));
}

int
main (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) bus = NULL;
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  Provisioner self = { .done = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL) };
  GList *objects;

  self.nm = nm_client_new (NULL, &error);
  if (self.nm)
    bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
  if (bus)
    self.mm = mm_manager_new_sync (bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, NULL, &error);
  if (!self.mm) {
    g_printerr ("sim-apn: %s\n", error->message);
    return 1;
  }
  g_signal_connect (self.mm, "object-added", G_CALLBACK (on_object_added), &self);
  objects = g_dbus_object_manager_get_objects (G_DBUS_OBJECT_MANAGER (self.mm));
  for (GList *l = objects; l; l = l->next)
    watch (&self, l->data);
  g_list_free_full (objects, g_object_unref);

  g_main_loop_run (loop);
  return 0;
}
