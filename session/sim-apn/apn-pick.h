/* apn-pick: which APN a SIM's mobile data profile gets, from mobile-broadband-provider-info's database (see apn-pick.c). */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  char *name;       /* the profile's name: the SIM's operator */
  char *apn;
  char *user;       /* "" when the provider has none */
  char *password;   /* "" when the provider has none */
} SimApn;

/* The profile for a SIM: its network code (MCC + MNC) @operator_id, the SIM's own name for its operator @spn ("" when it
 * has none), the name the network gives itself @network (""); @database is serviceproviders.xml. Never NULL. */
SimApn *sim_apn_pick (const char *database, const char *operator_id, const char *spn, const char *network);
void sim_apn_free (SimApn *apn);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (SimApn, sim_apn_free)

G_END_DECLS
