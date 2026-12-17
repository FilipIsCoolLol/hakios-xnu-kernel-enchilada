/* Host-only test: no device, credentials, or firmware required.
 * cc -std=c11 -O2 -Wall -Wextra -Werror wifi/lx/tests/tkip-group-test.c -o /tmp/lx-gtk-test
 * /tmp/lx-gtk-test
 */
#include <assert.h>
#include <stdio.h>
#include "../src/lx_wpa.c"

static void init(struct lx_wpa *sta, struct lx_wpa *ap, unsigned cipher)
{
    static const uint8_t rsn[] = {48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
    static uint8_t station_rsn[sizeof(rsn)];
    memset(sta, 0, sizeof(*sta));
    memset(ap, 0, sizeof(*ap));
    memcpy(station_rsn, rsn, sizeof(rsn));
    station_rsn[7] = cipher == 0 ? 4 : cipher;
    sta->rsn = station_rsn;
    sta->rsn_length = sizeof(rsn);
    sta->group_cipher = cipher;
    sta->own[0] = ap->peer[0] = 2;
    sta->peer[0] = ap->own[0] = 4;
    memset(sta->own_nonce, 0x11, 32);
    memset(ap->own_nonce, 0x22, 32);
    memset(sta->pmk, 0x33, 32);
    memset(ap->pmk, 0x33, 32);
    memcpy(ap->peer_nonce, sta->own_nonce, 32);
    derive(ap);
    uint8_t msg[256], reply[256];
    unsigned n = lx_wpa_ap_first(ap, msg), out;
    const char *why;
    assert(lx_wpa_message(sta, msg, n, reply, &out, &why) == LX_WPA_ANSWER);
    derive(ap);
}

/* Construct a signed and wrapped synthetic GTK message. The station uses
 * the real parser, MIC verification, AES unwrap and EAPOL replay checks. */
static unsigned gtk_message(struct lx_wpa *ap, uint8_t *msg,
                            unsigned len, unsigned index, uint8_t fill, int pairwise)
{
    uint8_t data[48] = {0xdd, 0, 0, 15, 172, 1, 0, 0};
    uint8_t wrapped[56];
    assert(len <= 32);
    data[1] = 6 + len;
    data[6] = index;
    memset(data + 8, fill, len);
    unsigned total = 8 + len;
    if (total % 8) {
        data[total++] = 0xdd;
        while (total % 8) data[total++] = 0;
    }
    aes_wrap(ap->kek, data, total, wrapped);
    return ap_message(ap, 2 | INFO_ACK | INFO_MIC | INFO_SECURE | INFO_ENCRYPTED |
        (pairwise ? INFO_PAIRWISE | INFO_INSTALL : 0), wrapped, total + 8, msg);
}

static void test(unsigned cipher, unsigned expected)
{
    struct lx_wpa sta, ap;
    uint8_t msg[256], reply[256], saved[32];
    unsigned n, out;
    const char *why;
    init(&sta, &ap, cipher);

    /* Valid message 3 and a valid later group-key change. */
    n = gtk_message(&ap, msg, expected, 1, 0x54, 1);
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_KEYS);
    assert(sta.group_index == 1 && sta.group_length == expected && out > 0);
    for (unsigned i = 0; i < expected; i++) assert(sta.group[i] == 0x54);
    for (unsigned i = expected; i < 32; i++) assert(sta.group[i] == 0);
    n = gtk_message(&ap, msg, expected, 2, 0x67, 0);
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_GROUP);
    assert(sta.group_index == 2 && sta.group_length == expected && out > 0);
    memcpy(saved, sta.group, sizeof(saved));

    /* Exact replay is refused. */
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_BAD && out == 0);
    /* Wrong length, invalid key index, bad MIC: all leave old key unchanged. */
    n = gtk_message(&ap, msg, expected == 32 ? 16 : 32, 1, 0x99, 0);
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_BAD && out == 0);
    n = gtk_message(&ap, msg, expected, 0, 0x99, 0);
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_BAD && out == 0);
    n = gtk_message(&ap, msg, expected, 3, 0x99, 0);
    msg[AT_MIC] ^= 1;
    assert(lx_wpa_message(&sta, msg, n, reply, &out, &why) == LX_WPA_BAD && out == 0);
    assert(sta.group_index == 2 && sta.group_length == expected);
    assert(memcmp(sta.group, saved, 32) == 0);
}

int main(void)
{
    test(0, 16);
    test(4, 16);
    test(2, 32);
    puts("PASS: CCMP and TKIP GTK message parsing, rekey, replay, length/index/MIC rejection");
    return 0;
}
