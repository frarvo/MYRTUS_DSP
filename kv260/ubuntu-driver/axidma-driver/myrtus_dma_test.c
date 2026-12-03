/*
 * myrtus_dma_test.c - Stage 5 hardware test for the MYRTUS_DSP EMG envelope IP
 * on the KV260, through the uniss_dma driver (/dev/uniss_dma) built from the
 * edited axidma.c.
 *
 * Channel layout comes from the overlay: channel 0 = MM2S (axi_dma_0),
 * channel 1 = S2MM (axi_dma_1). The program probes each channel's direction at
 * start-up and refuses to run if the layout is different.
 *
 * Golden reference: TDATA_Hex in the HLS-generated expected CSV, and nothing else.
 * No value is computed here. Comparison is by exact 32-bit pattern.
 *
 * Framing (from the HLS source): transaction 0 is one reset beat (TLAST=1) and
 * produces one zero word. Each later transaction is 40 beats with TLAST=1 on
 * beat 39 only, and produces one word. Each transaction is sent as its own MM2S
 * transfer, so TLAST framing is exact. Chunking for speed is a later step.
 *
 * Not checked by this program:
 *   - TLAST, TKEEP and TSTRB on the output side (the driver does not report them).
 *   - Ch1_Fixed_Q15 / Ch2_Fixed_Q15 (derived from TDATA, not compared separately).
 *
 * Build:   gcc -O2 -Wall -Wextra -o myrtus_dma_test myrtus_dma_test.c
 * Dry run (no hardware, validates the CSVs):
 *          ./myrtus_dma_test --dry-run input.csv expected.csv
 * Partial: sudo ./myrtus_dma_test input.csv expected.csv --max-txn 1
 *          (reset + first frame, smoke test only, not the full gate)
 * Full:    sudo ./myrtus_dma_test input.csv expected.csv
 * Options: --mm2s N (default 0)  --s2mm N (default 1)  --dev PATH (default /dev/uniss_dma)
 * Exit:    0 PASS, 1 FAIL (mismatch, timeout, DMA error, or extra output), 2 input/usage error.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* ---- uniss_dma ioctl interface, must match axidma.c ---------------------- */
#define DMA_MAGIC                   'D'
#define IOCTL_SELECT_CHANNEL        _IOW(DMA_MAGIC, 0, int)            /* value, not pointer */
#define IOCTL_DMA_WRITE_BUFFER      _IOW(DMA_MAGIC, 1, unsigned char *)
#define IOCTL_DMA_READ_BUFFER       _IOR(DMA_MAGIC, 2, unsigned char *)
#define IOCTL_DMA_START_TRANSFER    _IOW(DMA_MAGIC, 3, size_t)         /* byte count, not pointer */
#define IOCTL_READ_STATUS_REGISTER  _IOR(DMA_MAGIC, 4, unsigned int *)
#define IOCTL_DMA_RESET             _IOW(DMA_MAGIC, 5, size_t)
#define IOCTL_DMA_RESET_ALL         _IOW(DMA_MAGIC, 6, size_t)

#define DMA_BUF_SIZE      65535u   /* the driver copies this many bytes per buffer ioctl */
#define DMA_HALTED        0x1u     /* DMASR bit 0 */
#define DMA_IDLE          0x2u     /* DMASR bit 1 */
#define DMA_ERR_MASK      0x70u    /* DMASR bits 4..6: DMAIntErr, DMASlvErr, DMADecErr */
#define FRAME_BEATS       40
#define KEEP_FULL         0xFu     /* TKEEP for a full 32-bit word */
#define WAIT_LIMIT_NS     2000000000LL /* 2 s per wait */
#define MAX_FIELDS        16
#define MAX_PRINT_MISMATCH 10

typedef struct {
    uint32_t *words;   /* TDATA of every input beat, in file order */
    size_t    nwords;
    size_t    cap;
    long      ntxn;    /* transactions 0 .. ntxn-1 */
} input_t;

static int cur_ch = -1; /* the driver's selected channel is global, so cache it */

/* ---- small helpers -------------------------------------------------------- */

static void die_usage(void)
{
    fprintf(stderr,
        "usage: myrtus_dma_test [--dry-run] [--mm2s N] [--s2mm N] [--max-txn N] [--dev PATH]\n"
        "                       input_words.csv expected_output.csv\n");
    exit(2);
}

static void strip_eol(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
}

/* Split a line in place on commas. Returns the number of fields (at most max). */
static int split_csv(char *line, char *f[], int max)
{
    int n = 0;
    char *p = line;
    for (;;) {
        if (n >= max)
            return n;
        f[n++] = p;
        char *c = strchr(p, ',');
        if (!c)
            return n;
        *c = '\0';
        p = c + 1;
    }
}

static int parse_long(const char *s, long *v)
{
    char *e;
    errno = 0;
    *v = strtol(s, &e, 10);
    return (e == s || *e != '\0' || errno) ? -1 : 0;
}

static int parse_hex32(const char *s, uint32_t *v)
{
    char *e;
    unsigned long x;
    errno = 0;
    x = strtoul(s, &e, 16);
    if (e == s || *e != '\0' || errno || x > 0xFFFFFFFFul)
        return -1;
    *v = (uint32_t)x;
    return 0;
}

static long txn_len(long t)
{
    return (t == 0) ? 1 : FRAME_BEATS;
}

static void nap_us(long us)
{
    struct timespec ts = { us / 1000000L, (us % 1000000L) * 1000L };
    nanosleep(&ts, NULL);
}

static long long now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* ---- CSV loading and framing validation (no hardware) ---------------------- */

static int load_input(const char *path, input_t *in, size_t *keep_bad, uint32_t *first_bad_keep)
{
    FILE *fp = fopen(path, "r");
    char *line = NULL, *f[MAX_FIELDS];
    size_t cap = 0;
    int nf, c_txn = -1, c_beat = -1, c_data = -1, c_keep = -1, c_last = -1;
    long lineno = 1, cur = -1, beats = 0;
    int rc = -1;

    if (!fp) {
        perror(path);
        return -1;
    }
    if (getline(&line, &cap, fp) < 0) {
        fprintf(stderr, "%s: empty file\n", path);
        goto out;
    }
    strip_eol(line);
    nf = split_csv(line, f, MAX_FIELDS);
    for (int i = 0; i < nf; i++) {
        if (!strcmp(f[i], "Transaction")) c_txn = i;
        else if (!strcmp(f[i], "Beat")) c_beat = i;
        else if (!strcmp(f[i], "TDATA_Hex")) c_data = i;
        else if (!strcmp(f[i], "TKEEP_Hex")) c_keep = i;
        else if (!strcmp(f[i], "TLAST")) c_last = i;
    }
    if (c_txn < 0 || c_beat < 0 || c_data < 0 || c_keep < 0 || c_last < 0) {
        fprintf(stderr, "%s: header lacks Transaction/Beat/TDATA_Hex/TKEEP_Hex/TLAST\n", path);
        goto out;
    }

    while (getline(&line, &cap, fp) >= 0) {
        long txn, beat, last;
        uint32_t data, keep;
        lineno++;
        strip_eol(line);
        if (line[0] == '\0')
            continue;
        nf = split_csv(line, f, MAX_FIELDS);
        if (nf <= c_last || nf <= c_keep || nf <= c_data || nf <= c_beat || nf <= c_txn) {
            fprintf(stderr, "%s:%ld: too few fields\n", path, lineno);
            goto out;
        }
        if (parse_long(f[c_txn], &txn) || parse_long(f[c_beat], &beat) ||
            parse_long(f[c_last], &last) || parse_hex32(f[c_data], &data) ||
            parse_hex32(f[c_keep], &keep)) {
            fprintf(stderr, "%s:%ld: cannot parse a field\n", path, lineno);
            goto out;
        }

        if (txn == cur + 1) {
            if (cur >= 0 && beats != txn_len(cur)) {
                fprintf(stderr, "%s:%ld: transaction %ld has %ld beats, expected %ld\n",
                        path, lineno, cur, beats, txn_len(cur));
                goto out;
            }
            cur = txn;
            beats = 0;
        } else if (txn != cur) {
            fprintf(stderr, "%s:%ld: transaction %ld out of order (current %ld)\n",
                    path, lineno, txn, cur);
            goto out;
        }

        if (beat != beats) {
            fprintf(stderr, "%s:%ld: transaction %ld beat %ld, expected beat %ld\n",
                    path, lineno, txn, beat, beats);
            goto out;
        }
        long want_last = (beats == txn_len(cur) - 1) ? 1 : 0;
        if (last != want_last) {
            fprintf(stderr, "%s:%ld: TLAST=%ld on transaction %ld beat %ld, expected %ld\n",
                    path, lineno, last, txn, beat, want_last);
            goto out;
        }
        if (keep != KEEP_FULL) {
            if (*keep_bad == 0)
                *first_bad_keep = keep;
            (*keep_bad)++;
        }

        if (in->nwords == in->cap) {
            size_t ncap = in->cap ? in->cap * 2 : 4096;
            uint32_t *p = realloc(in->words, ncap * sizeof(uint32_t));
            if (!p) {
                fprintf(stderr, "out of memory\n");
                goto out;
            }
            in->words = p;
            in->cap = ncap;
        }
        in->words[in->nwords++] = data;
        beats++;
    }

    if (cur < 0 || beats != txn_len(cur)) {
        fprintf(stderr, "%s: last transaction is incomplete\n", path);
        goto out;
    }
    in->ntxn = cur + 1;
    rc = 0;
out:
    free(line);
    fclose(fp);
    return rc;
}

static int load_expected(const char *path, uint32_t **exp_out, size_t *nexp_out)
{
    FILE *fp = fopen(path, "r");
    char *line = NULL, *f[MAX_FIELDS];
    size_t cap = 0, n = 0, ecap = 0;
    uint32_t *exp = NULL;
    int nf, c_txn = -1, c_data = -1, rc = -1;
    long lineno = 1, row = 0;

    if (!fp) {
        perror(path);
        return -1;
    }
    if (getline(&line, &cap, fp) < 0) {
        fprintf(stderr, "%s: empty file\n", path);
        goto out;
    }
    strip_eol(line);
    nf = split_csv(line, f, MAX_FIELDS);
    for (int i = 0; i < nf; i++) {
        if (!strcmp(f[i], "Transaction")) c_txn = i;
        else if (!strcmp(f[i], "TDATA_Hex")) c_data = i;
    }
    if (c_txn < 0 || c_data < 0) {
        fprintf(stderr, "%s: header lacks Transaction/TDATA_Hex\n", path);
        goto out;
    }

    while (getline(&line, &cap, fp) >= 0) {
        long txn;
        uint32_t v;
        lineno++;
        strip_eol(line);
        if (line[0] == '\0')
            continue;
        nf = split_csv(line, f, MAX_FIELDS);
        if (nf <= c_txn || nf <= c_data) {
            fprintf(stderr, "%s:%ld: too few fields\n", path, lineno);
            goto out;
        }
        if (parse_long(f[c_txn], &txn) || parse_hex32(f[c_data], &v)) {
            fprintf(stderr, "%s:%ld: cannot parse a field\n", path, lineno);
            goto out;
        }
        if (txn != row) {
            fprintf(stderr, "%s:%ld: transaction %ld where %ld was expected\n",
                    path, lineno, txn, row);
            goto out;
        }
        if (n == ecap) {
            size_t ncap = ecap ? ecap * 2 : 4096;
            uint32_t *p = realloc(exp, ncap * sizeof(uint32_t));
            if (!p) {
                fprintf(stderr, "out of memory\n");
                goto out;
            }
            exp = p;
            ecap = ncap;
        }
        exp[n++] = v;
        row++;
    }
    *exp_out = exp;
    *nexp_out = n;
    exp = NULL;
    rc = 0;
out:
    free(exp);
    free(line);
    fclose(fp);
    return rc;
}

/* ---- driver access --------------------------------------------------------- */

static int dev_select(int fd, int ch)
{
    if (ch == cur_ch)
        return 0;
    if (ioctl(fd, IOCTL_SELECT_CHANNEL, (unsigned long)ch) < 0) {
        fprintf(stderr, "select channel %d failed: %s\n", ch, strerror(errno));
        return -1;
    }
    cur_ch = ch;
    return 0;
}

static int dma_status(int fd, int ch, uint32_t *st)
{
    unsigned int v = 0;
    if (dev_select(fd, ch))
        return -1;
    if (ioctl(fd, IOCTL_READ_STATUS_REGISTER, &v) < 0) {
        fprintf(stderr, "read status of channel %d failed: %s\n", ch, strerror(errno));
        return -1;
    }
    *st = v;
    return 0;
}

static int start_transfer(int fd, int ch, size_t bytes, const char *what)
{
    if (dev_select(fd, ch))
        return -1;
    if (ioctl(fd, IOCTL_DMA_START_TRANSFER, bytes) < 0) {
        /* The driver returns -2 for a sync timeout. Through ioctl that shows as errno ENOENT. */
        fprintf(stderr, "%s: START of %zu bytes failed: %s "
                "(driver sync timeout shows as ENOENT: channel was busy or not halting)\n",
                what, bytes, strerror(errno));
        return -1;
    }
    return 0;
}

/* Wait until the channel is running-and-idle means the transfer has completed. */
static int wait_done(int fd, int ch, const char *what)
{
    long long t0 = now_ns();
    for (;;) {
        uint32_t st;
        if (dma_status(fd, ch, &st))
            return -1;
        if (st & DMA_ERR_MASK) {
            fprintf(stderr, "%s: DMA error, DMASR=0x%08x\n", what, st);
            return -1;
        }
        if (!(st & DMA_HALTED) && (st & DMA_IDLE))
            return 0;
        if (now_ns() - t0 > WAIT_LIMIT_NS) {
            fprintf(stderr, "%s: timeout after 2 s, DMASR=0x%08x\n", what, st);
            return -1;
        }
        nap_us(20);
    }
}

static int probe_channels(int fd, int mm2s, int s2mm, unsigned char *ubuf)
{
    if (dev_select(fd, mm2s))
        return -1;
    if (ioctl(fd, IOCTL_DMA_WRITE_BUFFER, ubuf) < 0) {
        fprintf(stderr, "channel %d is not MM2S (write buffer refused)\n", mm2s);
        return -1;
    }
    if (dev_select(fd, s2mm))
        return -1;
    if (ioctl(fd, IOCTL_DMA_WRITE_BUFFER, ubuf) == 0) {
        fprintf(stderr, "channel %d accepted a write buffer, so it is MM2S, not S2MM\n", s2mm);
        return -1;
    }
    if (ioctl(fd, IOCTL_DMA_READ_BUFFER, ubuf) < 0) {
        fprintf(stderr, "channel %d is not S2MM (read buffer refused)\n", s2mm);
        return -1;
    }
    return 0;
}

/* One transaction: arm S2MM for one word, send the input as one MM2S transfer, collect the word. */
static int run_txn(int fd, int mm2s, int s2mm, const uint32_t *in, size_t n,
                   uint32_t *got, unsigned char *ubuf)
{
    if (start_transfer(fd, s2mm, 4, "S2MM output"))
        return -1;
    /* Guard against a stale "idle" read: an armed S2MM with no data yet must show busy. */
    {
        uint32_t st;
        if (dma_status(fd, s2mm, &st))
            return -1;
        if (st & DMA_IDLE) {
            fprintf(stderr, "S2MM output: armed but DMASR shows idle (0x%08x), not trusting the read\n", st);
            return -1;
        }
    }

    memcpy(ubuf, in, n * sizeof(uint32_t));
    if (dev_select(fd, mm2s))
        return -1;
    if (ioctl(fd, IOCTL_DMA_WRITE_BUFFER, ubuf) < 0) {
        perror("WRITE_BUFFER");
        return -1;
    }
    if (start_transfer(fd, mm2s, n * sizeof(uint32_t), "MM2S input"))
        return -1;

    if (wait_done(fd, s2mm, "S2MM output"))
        return -1;
    if (dev_select(fd, s2mm))
        return -1;
    if (ioctl(fd, IOCTL_DMA_READ_BUFFER, ubuf) < 0) {
        perror("READ_BUFFER");
        return -1;
    }
    memcpy(got, ubuf, sizeof(uint32_t));

    if (wait_done(fd, mm2s, "MM2S input"))
        return -1;
    return 0;
}

/* After the last transaction, arm S2MM for one more word and check that nothing arrives. */
static int check_no_extra_output(int fd, int s2mm)
{
    uint32_t st;
    if (start_transfer(fd, s2mm, 4, "S2MM extra-output probe"))
        return -1;
    nap_us(50000);
    if (dma_status(fd, s2mm, &st))
        return -1;
    if ((st & DMA_IDLE) && !(st & DMA_HALTED))
        return 1;               /* a word arrived with no input: extra output */
    if (dev_select(fd, s2mm) == 0)
        ioctl(fd, IOCTL_DMA_RESET, 0); /* leave the channel clean */
    cur_ch = -1;
    return 0;
}

/* ---- main ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    const char *dev = "/dev/uniss_dma";
    const char *in_path = NULL, *exp_path = NULL;
    int mm2s = 0, s2mm = 1, dry = 0;
    long max_txn = -1;
    input_t in = {0};
    uint32_t *exp = NULL;
    size_t nexp = 0, keep_bad = 0;
    uint32_t first_bad_keep = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dry-run")) dry = 1;
        else if (!strcmp(argv[i], "--mm2s") && i + 1 < argc) mm2s = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--s2mm") && i + 1 < argc) s2mm = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-txn") && i + 1 < argc) max_txn = atol(argv[++i]);
        else if (!strcmp(argv[i], "--dev") && i + 1 < argc) dev = argv[++i];
        else if (!in_path) in_path = argv[i];
        else if (!exp_path) exp_path = argv[i];
        else die_usage();
    }
    if (!in_path || !exp_path)
        die_usage();

    /* 1. Load and validate the inputs (no hardware). */
    if (load_input(in_path, &in, &keep_bad, &first_bad_keep)) {
        fprintf(stderr, "INPUT ERROR: %s\n", in_path);
        return 2;
    }
    if (load_expected(exp_path, &exp, &nexp)) {
        fprintf(stderr, "INPUT ERROR: %s\n", exp_path);
        return 2;
    }
    if ((long)nexp != in.ntxn) {
        fprintf(stderr, "INPUT ERROR: %zu expected words for %ld transactions\n", nexp, in.ntxn);
        return 2;
    }
    if (keep_bad) {
        fprintf(stderr, "INPUT ERROR: %zu beats have TKEEP != F (first 0x%x); the DMA sends full words\n",
                keep_bad, first_bad_keep);
        return 2;
    }

    long frames = in.ntxn - 1;
    printf("input : %zu beat words, %ld transactions (1 reset + %ld frames of %d beats)\n",
           in.nwords, in.ntxn, frames, FRAME_BEATS);
    printf("expect: %zu words (TDATA_Hex from %s)\n", nexp, exp_path);
    printf("framing and TKEEP checks: OK\n");

    if (dry) {
        printf("DRY RUN: no hardware touched\n");
        free(in.words);
        free(exp);
        return 0;
    }

    /* 2. Run on hardware. */
    long limit = in.ntxn;
    if (max_txn >= 0 && max_txn + 1 < limit)
        limit = max_txn + 1;
    int full = (limit == in.ntxn);

    unsigned char *ubuf = calloc(1, DMA_BUF_SIZE + 1);
    if (!ubuf) {
        fprintf(stderr, "out of memory\n");
        return 2;
    }
    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        perror(dev);
        return 1;
    }

    int driver_error = 0, extra = 0;
    long run = 0;
    size_t checked = 0, mism = 0;

    if (ioctl(fd, IOCTL_DMA_RESET_ALL, 0) < 0) {
        perror("RESET_ALL");
        driver_error = 1;
    }
    if (!driver_error && probe_channels(fd, mm2s, s2mm, ubuf))
        driver_error = 1;

    for (long t = 0; !driver_error && t < limit; t++) {
        size_t start = (t == 0) ? 0 : 1 + (size_t)(t - 1) * FRAME_BEATS;
        size_t n = (size_t)txn_len(t);
        uint32_t got = 0;

        if (run_txn(fd, mm2s, s2mm, in.words + start, n, &got, ubuf)) {
            fprintf(stderr, "transaction %ld: driver or timeout error, run aborted\n", t);
            driver_error = 1;
            break;
        }
        run++;
        checked++;
        if (t > 0 && t % 500 == 0) {
            printf("progress: %ld of %ld transactions, %zu mismatches so far\n", t, limit, mism);
            fflush(stdout);
        }
        if (got != exp[t]) {
            if (mism < MAX_PRINT_MISMATCH)
                printf("MISMATCH transaction %ld: expected 0x%08x got 0x%08x\n", t, exp[t], got);
            mism++;
        }
    }

    if (!driver_error) {
        int r = check_no_extra_output(fd, s2mm);
        if (r < 0)
            driver_error = 1;
        else if (r == 1)
            extra = 1;
    }
    close(fd);
    free(ubuf);

    int pass = !driver_error && !extra && mism == 0 && checked > 0 &&
               run == limit && checked == (size_t)run;

    printf("\nrun   : %s, transactions %ld of %ld (%s)\n",
           full ? "FULL" : "PARTIAL", run, in.ntxn,
           full ? "the full gate" : "NOT the full 3131-word gate");
    printf("words : %zu compared, %zu mismatches, %s\n", checked, mism,
           extra ? "EXTRA output after the last transaction" : "no extra output");
    printf("errors: %s\n", driver_error ? "yes (see above)" : "none");
    printf("RESULT: %s\n", pass ? "PASS" : "FAIL");

    free(in.words);
    free(exp);
    return pass ? 0 : 1;
}