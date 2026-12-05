// Compares two harness traces record by record.
//
//   tracecmp [--rel R] [--abs A] [--context N] GOLDEN ACTUAL
//
// Either file may be gzip-compressed. Lines starting with '#' are skipped.
// Records are split into space-separated fields. A field of the form
// name~value is compared as a floating-point number: equal if
// |a - b| <= max(A, R * max(|a|, |b|)); NaN equals NaN. Every other field,
// and the number and order of records and fields, must match exactly.
//
// Exit status: 0 equal, 1 different, 2 usage or I/O error.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    gzFile f;
    const char *path;
    long line;     // physical line number of the last record read
    char *buf;
    size_t cap;
} reader_t;

static double rel_tol = 1e-6, abs_tol = 1e-7;
static int context = 5;

// Reads the next non-comment line without its newline; returns NULL at EOF.
static char *next_record(reader_t *r)
{
    for (;;) {
        size_t len = 0;
        if (!r->buf) {
            r->cap = 4096;
            r->buf = malloc(r->cap);
        }
        r->buf[0] = 0;
        for (;;) {
            if (!gzgets(r->f, r->buf + len, (int)(r->cap - len))) {
                if (len == 0) {
                    return NULL;
                }
                break;
            }
            len += strlen(r->buf + len);
            if (len > 0 && r->buf[len - 1] == '\n') {
                r->buf[--len] = 0;
                break;
            }
            if (len + 1 >= r->cap) {
                r->cap *= 2;
                r->buf = realloc(r->buf, r->cap);
            }
        }
        ++r->line;
        if (r->buf[0] != '#') {
            return r->buf;
        }
    }
}

static int float_equal(const char *a, const char *b, int *used_tolerance)
{
    char *ea, *eb;
    double x = strtod(a, &ea), y = strtod(b, &eb);
    if (*ea || *eb || ea == a || eb == b) {
        return 0;
    }
    if (isnan(x) || isnan(y)) {
        return isnan(x) && isnan(y);
    }
    if (isinf(x) || isinf(y)) {
        return x == y;
    }
    double d = fabs(x - y);
    double lim = fmax(abs_tol, rel_tol * fmax(fabs(x), fabs(y)));
    if (d <= lim) {
        *used_tolerance = 1;
        return 1;
    }
    return 0;
}

// Returns 1 if equal. On a difference, writes the differing field index.
static int records_equal(const char *a, const char *b, int *field, int *used_tolerance)
{
    *field = 0;
    for (;;) {
        size_t la = strcspn(a, " "), lb = strcspn(b, " ");
        if (la != lb || memcmp(a, b, la) != 0) {
            const char *ta = memchr(a, '~', la), *tb = memchr(b, '~', lb);
            if (!ta || !tb || ta - a != tb - b || memcmp(a, b, (size_t)(ta - a)) != 0) {
                return 0;
            }
            char va[64], vb[64];
            size_t na = la - (size_t)(ta - a) - 1, nb = lb - (size_t)(tb - b) - 1;
            if (na >= sizeof(va) || nb >= sizeof(vb)) {
                return 0;
            }
            memcpy(va, ta + 1, na);
            va[na] = 0;
            memcpy(vb, tb + 1, nb);
            vb[nb] = 0;
            if (!float_equal(va, vb, used_tolerance)) {
                return 0;
            }
        }
        a += la;
        b += lb;
        if (!*a || !*b) {
            return !*a && !*b;
        }
        ++a;
        ++b;
        ++*field;
    }
}

typedef struct {
    char **lines;
    long *numbers;
    int n, head;
} ring_t;

static void ring_push(ring_t *r, const char *s, long number)
{
    if (context <= 0) {
        return;
    }
    int i = (r->head + r->n) % context;
    if (r->n == context) {
        i = r->head;
        r->head = (r->head + 1) % context;
    } else {
        ++r->n;
    }
    free(r->lines[i]);
    r->lines[i] = strdup(s);
    r->numbers[i] = number;
}

static void print_field(const char *label, const char *rec, int field)
{
    const char *p = rec;
    for (int i = 0; i < field && p; ++i) {
        p = strchr(p, ' ');
        if (p) {
            ++p;
        }
    }
    if (p) {
        printf("  %s field %d: %.*s\n", label, field + 1, (int)strcspn(p, " "), p);
    }
}

int main(int argc, char **argv)
{
    const char *paths[2] = {NULL, NULL};
    int np = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--rel") && i + 1 < argc) {
            rel_tol = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--abs") && i + 1 < argc) {
            abs_tol = atof(argv[++i]);
        } else if (!strcmp(argv[i], "--context") && i + 1 < argc) {
            context = atoi(argv[++i]);
        } else if (np < 2) {
            paths[np++] = argv[i];
        } else {
            np = 3;
        }
    }
    if (np != 2) {
        fprintf(stderr, "usage: tracecmp [--rel R] [--abs A] [--context N] GOLDEN ACTUAL\n");
        return 2;
    }
    reader_t r[2] = {{0}};
    for (int k = 0; k < 2; ++k) {
        r[k].path = paths[k];
        r[k].f = gzopen(paths[k], "rb");
        if (!r[k].f) {
            fprintf(stderr, "tracecmp: cannot open %s\n", paths[k]);
            return 2;
        }
        gzbuffer(r[k].f, 1 << 18);
    }
    ring_t ring = {calloc((size_t)(context > 0 ? context : 1), sizeof(char *)),
                   calloc((size_t)(context > 0 ? context : 1), sizeof(long)), 0, 0};
    long records = 0, tolerant = 0;
    for (;;) {
        char *a = next_record(&r[0]);
        char *b_raw = next_record(&r[1]);
        if (!a && !b_raw) {
            break;
        }
        int field = 0, used = 0;
        if (a && b_raw && records_equal(a, b_raw, &field, &used)) {
            tolerant += used;
            ++records;
            ring_push(&ring, a, r[0].line);
            continue;
        }
        printf("traces differ at record %ld (golden %s:%ld, actual %s:%ld)\n", records + 1,
               paths[0], r[0].line, paths[1], r[1].line);
        if (ring.n) {
            printf("preceding records (golden):\n");
            for (int i = 0; i < ring.n; ++i) {
                int k = (ring.head + i) % context;
                printf("  %6ld  %s\n", ring.numbers[k], ring.lines[k]);
            }
        }
        printf("golden: %s\n", a ? a : "<end of trace>");
        printf("actual: %s\n", b_raw ? b_raw : "<end of trace>");
        if (a && b_raw) {
            print_field("golden", a, field);
            print_field("actual", b_raw, field);
        }
        return 1;
    }
    printf("equal: %ld records, %ld matched within float tolerance only\n", records, tolerant);
    return 0;
}
