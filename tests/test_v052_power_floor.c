// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
/* Regression test for [B1]: default-initialized v0.5.2 M3Power enforces
 * built-in battery > 10% write floor (floor == 11) with ZERO external floor pokes. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "m3_power_status_compat.h"

static Z5PowerSnapshotV1 g_snap;
static Z5External g_ext;

static bool stub_read(const Z5PowerCache *cache, Z5PowerSnapshotV1 *out_s, Z5External *out_e) {
    (void)cache;
    *out_s = g_snap;
    *out_e = g_ext;
    return true;
}

static void set_batt(uint8_t pct, bool ext_on) {
    memset(&g_snap, 0, sizeof g_snap);
    memset(&g_ext, 0, sizeof g_ext);
    g_snap.abi = Z5_POWER_ABI;
    g_snap.bytes = sizeof g_snap;
    g_snap.valid = 1;
    g_snap.battery_status = Z5_BATT_OK;
    g_snap.grip_attached = 0;
    g_snap.active_slot = 0;
    g_snap.slot[0].valid = 1;
    g_snap.slot[0].charge_pct = pct;
    g_ext.known = ext_on ? 1 : 0;
    g_ext.active = ext_on ? 1 : 0;
}

int main(void) {
    /* Exact default initializer from port-z5ii/m3_services.c under Z5_V052 */
    M3Power p = {
        .cache = NULL,
        .read = stub_read,
        .users = { [M3_POWER_USERS - 1] = { .owner = UINT64_MAX, .floor = 11 } },
    };

    /* Battery <= 10% MUST be refused WITHOUT any manual users[0].floor poke */
    set_batt(5, false);
    assert(m3_power_file_refused(&p) == true);
    set_batt(10, false);
    assert(m3_power_file_refused(&p) == true);

    /* Battery >= 11% MUST be permitted */
    set_batt(11, false);
    assert(m3_power_file_refused(&p) == false);
    set_batt(85, false);
    assert(m3_power_file_refused(&p) == false);

    /* External power MUST be permitted even if slot pct is low */
    set_batt(5, true);
    assert(m3_power_file_refused(&p) == false);

    /* Attaching/detaching an external module must NOT clobber slot M3_POWER_USERS-1 */
    assert(m3_power_attach(&p, 0x1234u) == FX_OK);
    m3_power_detach(&p, 0x1234u);
    set_batt(10, false);
    assert(m3_power_file_refused(&p) == true);

    puts("PASS v052 default power floor (>10% battery enforced without harness poke)");
    return 0;
}
