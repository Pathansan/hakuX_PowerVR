#include "native/core/xdvdir.h"
#include "hle_test.h"

#include <stdlib.h>

#define N 3000u
static uint8_t dir[N * 20];
static unsigned got, stop_at;
static bool sorted;
static unsigned last;

static bool entry(void *opaque, const uint8_t *e)
{
    char name[8] = "";
    memcpy(name, e + 14, e[13]);
    const unsigned v = (unsigned)atoi(name);
    sorted &= !got || v > last;
    last = v;
    return ++got != stop_at;
}

static void put(unsigned i, unsigned left, unsigned right)
{
    uint8_t *e = dir + i * 20;
    memset(e, 0, 20);
    e[0] = (uint8_t)(left * 5);
    e[1] = (uint8_t)(left * 5 >> 8);
    e[2] = (uint8_t)(right * 5);
    e[3] = (uint8_t)(right * 5 >> 8);
    e[13] = 5;
    char name[8];
    snprintf(name, sizeof(name), "%05u", i);
    memcpy(e + 14, name, 5);
}

static void walk(uint32_t size)
{
    got = 0;
    sorted = true;
    nc_xdvdir_walk(dir, size, entry, NULL);
}

static void test_chain(void)
{
    for (unsigned i = 0; i < N; i++) {
        put(i, 0, i + 1 < N ? i + 1 : 0);
    }
    stop_at = 0;
    walk(sizeof(dir));
    HT_EQ_INT(got, N);
    HT_CHECK(sorted);
    stop_at = 77;
    walk(sizeof(dir));
    HT_EQ_INT(got, 77);
    stop_at = 0;
}

static void test_left(void)
{
    for (unsigned i = 0; i < N; i++) {
        put(i, i + 1 < N ? i + 1 : 0, 0);
    }
    walk(sizeof(dir));
    HT_EQ_INT(got, N);
    HT_EQ_INT(last, 0);                     /* the root, after all to its left */
}

static void test_tree(void)
{
    put(0, 1, 2);
    put(1, 0, 0);
    put(2, 0xFFFF / 5, 0);                  /* 0xFFFF: none, as 0 */
    walk(60);
    HT_EQ_INT(got, 3);
    HT_EQ_INT(last, 2);
}

/* links that loop, leave the directory or an entry cut off at its end */
static void test_damaged(void)
{
    for (unsigned i = 0; i < 100; i++) {
        put(i, (i * 7) % 100, (i * 13 + 1) % 100);
    }
    walk(2000);
    HT_CHECK(got > 0 && got <= 100);
    put(0, 1, 3000);
    put(1, 1, 0);
    walk(40);
    HT_EQ_INT(got, 2);
    for (uint32_t size = 0; size < 40; size++) {
        uint8_t *exact = malloc(size + 1);  /* its own block: an overrun shows under ASan */
        memcpy(exact, dir, size);
        got = 0;
        nc_xdvdir_walk(exact, size, entry, NULL);
        HT_EQ_INT(got, size >= 39 ? 2 : size >= 19);
        free(exact);
    }
    memset(dir, 0xFF, 2048);
    walk(2048);
    HT_EQ_INT(got, 0);                      /* an empty folder: all padding */
}

int main(void)
{
    HT_RUN(test_chain);
    HT_RUN(test_left);
    HT_RUN(test_tree);
    HT_RUN(test_damaged);
    HT_DONE();
}
