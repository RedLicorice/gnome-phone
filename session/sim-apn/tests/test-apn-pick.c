/* apn-pick.c on a small provider database (serviceproviders.xml beside this file): the order in which an APN is chosen. */
#include "apn-pick.h"

static char *database;

static void
expect (const char *operator_id, const char *spn, const char *network, const char *name, const char *apn,
        const char *user, const char *password)
{
  g_autoptr (SimApn) got = sim_apn_pick (database, operator_id, spn, network);
  g_assert_cmpstr (got->name, ==, name);
  g_assert_cmpstr (got->apn, ==, apn);
  g_assert_cmpstr (got->user, ==, user);
  g_assert_cmpstr (got->password, ==, password);
}

/* a virtual operator is found by the SIM's own name, in its country, though it is listed under another code */
static void
test_spn (void)
{
  expect ("26203", "LycaMobile", "o2 - de", "LycaMobile", "data.lycamobile.de", "lmde", "plus & more");
}

/* without a SIM name, the network's own; its MMS-only APN is never the one for data */
static void
test_network_name (void)
{
  expect ("26203", "", "o2 - de", "o2 - de", "internet.o2", "", "");
}

/* a network that calls itself by its code is no name: what most providers under the code use */
static void
test_majority (void)
{
  expect ("26203", "", "26203", "Mobile data", "internet", "", "");
}

/* a correction measured on the phone wins over the database; a code nobody lists gets "internet" */
static void
test_override_and_fallback (void)
{
  expect ("26223", "", "Vodafone.de", "Vodafone.de", "internet", "", "");
  expect ("99901", "", "", "Mobile data", "internet", "", "");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  database = g_test_build_filename (G_TEST_DIST, "serviceproviders.xml", NULL);
  g_test_add_func ("/sim-apn/spn", test_spn);
  g_test_add_func ("/sim-apn/network-name", test_network_name);
  g_test_add_func ("/sim-apn/majority", test_majority);
  g_test_add_func ("/sim-apn/override-fallback", test_override_and_fallback);
  return g_test_run ();
}
