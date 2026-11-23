/* Boards talking to each other (the "remote" module): see link.c */
#pragma once
void link_init(void);   /* after net_start() and cloud_start() */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Raw packets between boards (inverter module, mode "remote"): a read link to <peer>'s
 * signal <sig> that also carries the packet bytes. -1 = no room. */
int  link_packet_open(const char *peer, const char *sig);
void link_packet_close(int slot);
/* the newest packet if its number differs from *seq (then *seq is updated) */
bool link_packet_get(int slot, uint32_t *seq, char *txt, size_t cap);   /* "seq:b64,..." */
/* for the module's info: link alive, its age (s, -1 never), how (LAN / broker), error text */
void link_packet_state(int slot, bool *online, int *age_s, bool *local, char *err, size_t errlen);
