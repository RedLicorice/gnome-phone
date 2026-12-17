#include "ct-mnv-core.h"

#include <stdlib.h>

static void
test_format (void)
{
  g_autofree char *a = ct_mnv_format ("Persona: {name}, {n} volti, {x}", (const char *const[]) { "name", "Andrea", "n", "3", NULL });
  g_autofree char *b = ct_mnv_format (NULL, NULL);

  g_assert_cmpstr (a, ==, "Persona: Andrea, 3 volti, {x}");
  g_assert_cmpstr (b, ==, "");
}

static void
test_autonomy (void)
{
  g_autofree char *some = ct_mnv_autonomy_join (TRUE, FALSE, TRUE);
  g_autofree char *none = ct_mnv_autonomy_join (FALSE, FALSE, FALSE);
  g_autofree char *all = ct_mnv_autonomy_join (TRUE, TRUE, TRUE);

  g_assert_cmpstr (some, ==, "read,call");
  g_assert_cmpstr (none, ==, "");
  g_assert_cmpstr (all, ==, "read,write,call");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/mnv/format", test_format);
  g_test_add_func ("/mnv/autonomy", test_autonomy);
  return g_test_run ();
}
