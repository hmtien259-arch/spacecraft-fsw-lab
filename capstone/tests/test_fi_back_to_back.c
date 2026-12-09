/* capstone/tests/test_fi_back_to_back.c - SW-FI-02, injection inert when inactive (Session 17).
 *
 * "With no injection active, a test build shall behave exactly as a nominal build: the same inputs
 * give byte-identical downlinked telemetry." The capstone gate runs the same scenario twice: once
 * linked against the nominal product archive (FI_ACTIVE() is the constant 0, no injector exists) and
 * once against the -DFSW_TEST archive (hooks call fault_active(), nothing injected), each writing its
 * downlink capture (HARNESS_CAPTURE_OUT, harness.c). This program compares the two captures: every
 * packet, every byte, and the cycle it arrived in.
 *
 * Usage: test_fi_back_to_back <nominal.bin> <fswtest.bin> [<nominal.bin> <fswtest.bin> ...]
 * Run by tools/capstone_gates.sh test (not by the generic test loop: it needs the two captures).
 */
#include "harness.h"

#include <stdio.h>
#include <string.h>

#define B2B_MAX_BYTES 65536u

static size_t load(const char *path, uint8_t *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) { printf("cannot open %s\n", path); return 0; }
    const size_t n = fread(buf, 1, cap, f);
    (void) fclose(f);
    return n;
}

/* Counts the packets in a capture (cycle u32 | len u16 | bytes); 0 if malformed. */
static unsigned packets(const uint8_t *b, size_t n) {
    unsigned k = 0;
    size_t i = 0;
    while (i + 6u <= n) {
        const size_t len = ((size_t) b[i + 4u] << 8) | b[i + 5u];
        if (len == 0u || i + 6u + len > n) { return 0; }
        i += 6u + len;
        k++;
    }
    return i == n ? k : 0u;
}

static void test_no_injection_back_to_back(const char *nominal, const char *fswtest) {
    static uint8_t a[B2B_MAX_BYTES], b[B2B_MAX_BYTES];
    const size_t na = load(nominal, a, sizeof(a)), nb = load(fswtest, b, sizeof(b));
    const unsigned pa = packets(a, na);
    CHECK(na > 0u && na < sizeof(a) && pa > 0u); /* a real, complete capture: not vacuously equal */
    const int same = na == nb && memcmp(a, b, na) == 0;
    CHECK(same);
    if (!same) {
        size_t i = 0;
        while (i < na && i < nb && a[i] == b[i]) { ++i; }
        printf("  %s and %s differ: %zu vs %zu bytes, first difference at byte %zu\n", nominal, fswtest, na, nb, i);
    } else {
        printf("  %s: %u packets, %zu bytes, identical in both builds\n", nominal, pa, na);
    }
}

int main(int argc, char **argv) {
    if (argc < 3 || (argc - 1) % 2 != 0) {
        printf("usage: %s <nominal.bin> <fswtest.bin> [...]\n", argv[0]);
        return 2;
    }
    for (int i = 1; i + 1 < argc; i += 2) { test_no_injection_back_to_back(argv[i], argv[i + 1]); }
    return harness_summary("FI-BACK-TO-BACK");
}
