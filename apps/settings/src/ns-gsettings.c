/* ns-gsettings: see ns-gsettings.h */
#include "ns-gsettings.h"

GSettings *
ns_settings (const char *schema)
{
  GSettingsSchemaSource *src = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) sc = src ? g_settings_schema_source_lookup (src, schema, TRUE) : NULL;
  return sc ? g_settings_new_full (sc, NULL, NULL) : NULL;
}

gboolean
ns_settings_exists (const char *schema)
{
  GSettingsSchemaSource *src = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) sc = src ? g_settings_schema_source_lookup (src, schema, TRUE) : NULL;
  return sc != NULL;
}

gboolean
ns_has_key (GSettings *s, const char *key)
{
  g_autoptr (GSettingsSchema) sc = NULL;
  if (!s)
    return FALSE;
  g_object_get (s, "settings-schema", &sc, NULL);
  return g_settings_schema_has_key (sc, key);
}
