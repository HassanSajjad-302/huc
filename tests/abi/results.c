// Opaque helpers for the runtime tests. The cost probes see declarations only.
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

struct Table {
    char *data;
    unsigned long len;
    unsigned long cap;
};

static char events[32];
static unsigned used;

static void record(char event) {
    assert(used + 1 < sizeof events);
    events[used++] = event;
    events[used] = 0;
}

bool table_events(const char *expected) {
    int ok = strcmp(events, expected) == 0;
    used = 0;
    events[0] = 0;
    return ok;
}

void table_init(void *slot, unsigned long n) {
    struct Table t = {NULL, 0, n};
    memcpy(slot, &t, sizeof t);
    record(n ? 'I' : 'E');
}

void table_fill(void *slot) {
    struct Table t;
    memcpy(&t, slot, sizeof t);
    t.len = t.cap;
    memcpy(slot, &t, sizeof t);
    record('F');
}

void table_drop(void *slot) {
    struct Table t;
    memcpy(&t, slot, sizeof t);
    record(t.cap ? 'D' : 'd');
}

int scan(void *slot, const char *text) {
    record('S');
    if (!*text)
        return 0;
    table_fill(slot);
    return 1;
}

static int calls;

long weigh(int i) {
    assert(i == calls);
    ++calls;
    return 3L * i - 7;
}

int weigh_count(void) {
    int n = calls;
    calls = 0;
    return n;
}

static const float values[16] = {0.0f,
                                 -0.0f,
                                 1.5f,
                                 -2.75f,
                                 0x1p-149f,
                                 -0x1p-126f,
                                 0x1.fffffep127f,
                                 -0x1.fffffep127f,
                                 0x1p-126f,
                                 0x1p-120f,
                                 0.1f,
                                 -9.1f,
                                 INFINITY,
                                 -INFINITY,
                                 NAN,
                                 23.0f};

void matrix_init(float *p) {
    memcpy(p, values, sizeof values);
}

bool check_scale(const float *input, const float *output, float k) {
    if (memcmp(input, values, sizeof values))
        return 0;
    for (int i = 0; i < 16; ++i) {
        float expected = values[i] * k;
        // Compare signed zeros bitwise. NaN payloads can differ.
        if (isnan(expected) ? !isnan(output[i]) : memcmp(output + i, &expected, sizeof expected))
            return 0;
    }
    return 1;
}

void block_prepare(unsigned char *p, int seed) {
    for (int i = 0; i < 4096; ++i)
        p[i] = (unsigned char)(seed + 3 * i);
}

static int stamps;

void stamp(unsigned char *p) {
    *p = 97;
    ++stamps;
}

int stamp_count(void) {
    return stamps;
}
