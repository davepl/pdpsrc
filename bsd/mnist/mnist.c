/* MNIST on a 16-bit machine. ANSI C, 8-bit bytes, no floating point. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BINS     (8 * 8 * 8)
#define DIGITS   10
#define MARGIN   20000L
#define EPOCHS   10

static unsigned char image[28 * 28];
static short hist[BINS];
static short weight[BINS][DIGITS];
static short total[BINS][DIGITS];
static int samples;

static void fail(const char *message)
{
    fprintf(stderr, "mnist: %s\n", message);
    exit(1);
}

/* A gradient votes for the four surrounding cells. Centers are four
 * pixels apart. The integer interpolation weights sum to 16. */
static void vote(short *p, int u, int v, int amount)
{
    p[0]  += amount * (4-u) * (4-v);
    p[8]  += amount * u * (4-v);
    p[64] += amount * (4-u) * v;
    p[72] += amount * u * v;
}

static void features(void)
{
    int x, y, i, dx, dy, east, south, diag;
    short *p;

    memset(hist, 0, sizeof hist);
    for (y = 1; y < 27; ++y) {
        for (x = 1; x < 27; ++x) {
            i = y * 28 + x;
            dx = (int)image[i+1] - image[i-1];
            dy = (int)image[i+28] - image[i-28];
            east = dx < 0 ? 4 : 0;
            south = dy < 0 ? 6 : 2;
            diag = (dx < 0) == (dy < 0) ? east + 1 : (east + 7) % 8;
            dx = abs(dx) / 4;
            dy = abs(dy) / 4;
            if (dx == 0 && dy == 0)
                continue;

            /* Split into an axis component and a diagonal component.
             * Directions run clockwise from east (0) to northeast (7). */
            p = hist + (y / 4 * 8 + x / 4) * 8;
            if (dx > dy)
                vote(p + east, x%4, y%4, dx-dy);
            else if (dy > dx)
                vote(p + south, x%4, y%4, dy-dx);
            if (dx && dy)
                vote(p + diag, x%4, y%4, dx < dy ? dx : dy);
        }
    }

    /* Each bin is at most 63 * 16 * 16. Compute floor(16*h/(h+512))
     * without overflowing a 16-bit int. This compresses strong edges. */
    for (i = 0; i < BINS; ++i)
        if (hist[i])
            hist[i] = 15 - 8191 / (hist[i] + 512);
}

/* A negative label selects inference. During training, update against
 * the strongest competing digit even on a correct but close call. */
static int classify(int label)
{
    long score[DIGITS];
    int i, d, best, rival, h;
    short *w;

    features();
    for (d = 0; d < DIGITS; ++d)
        score[d] = 0;
    for (i = 0; i < BINS; ++i) {
        h = hist[i];
        if (h) {
            w = weight[i];
            for (d = 0; d < DIGITS; ++d)
                score[d] += h * w[d];
        }
    }
    best = 0;
    for (d = 1; d < DIGITS; ++d)
        if (score[d] > score[best])
            best = d;
    if (label < 0)
        return best;

    rival = label == 0 ? 1 : 0;
    for (d = 0; d < DIGITS; ++d)
        if (d != label && score[d] > score[rival])
            rival = d;
    if (score[label] - score[rival] < MARGIN) {
        for (i = 0; i < BINS; ++i) {
            w = weight[i];
            /* Leave room for a final step of up to 15. */
            if (w[label] < 2032)
                w[label] += hist[i];
            if (w[rival] > -2032)
                w[rival] -= hist[i];
        }
    }
    return best;
}

/* Up to six snapshots per epoch, ten epochs. 60 * (2046/4) < 32767. */
static void snapshot(void)
{
    int i, d, v;

    ++samples;
    for (i = 0; i < BINS; ++i)
        for (d = 0; d < DIGITS; ++d) {
            v = weight[i][d];
            total[i][d] += v < 0 ? -(abs(v)/4) : v/4;
        }
}

static FILE *openfile(const char *path, const char *mode)
{
    FILE *f = fopen(path, mode);
    if (!f) {
        perror(path);
        exit(1);
    }
    return f;
}

static void checkend(FILE *f)
{
    if (getc(f) != EOF || ferror(f))
        fail("unexpected trailing data or read error");
}

/* One byte per parameter, encoded with zero at 128. Average the
 * snapshots and divide by 16, with symmetric rounding, on export. */
static void model(const char *path, int save)
{
    FILE *f;
    int i, d, v, scale;
    char magic[4];

    f = openfile(path, save ? "wb" : "rb");
    if (save) {
        if (fwrite("HOG1", 1, 4, f) != 4)
            fail("cannot write model");
    } else if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "HOG1", 4))
        fail("invalid model header");

    scale = samples * 4;
    for (i = 0; i < BINS; ++i)
        for (d = 0; d < DIGITS; ++d) {
            if (save) {
                v = total[i][d];
                v = (v < 0 ? -1 : 1) * ((abs(v) + scale/2) / scale);
                if (v > 127)
                    v = 127;
                if (putc(v + 128, f) == EOF)
                    fail("cannot write model");
            } else {
                v = getc(f);
                if (v == EOF)
                    fail("truncated model");
                weight[i][d] = v - 128;
            }
        }
    if (!save)
        checkend(f);
    if (fclose(f))
        fail("error closing model");
}

/* Decode the big-endian IDX fields a byte at a time, including on
 * mixed-endian machines. Only nonnegative signed 32-bit fields occur. */
static long field(FILE *f)
{
    int i, c;
    long n = 0;

    for (i = 0; i < 4; ++i) {
        c = getc(f);
        if (c == EOF || (i == 0 && c > 127))
            fail("invalid or truncated IDX header");
        n = n * 256 + c;
    }
    return n;
}

static void display(void)
{
    int i;
    for (i = 0; i < 784; ++i) {
        putchar(" .:-=+*#%@"[image[i] * 10 / 256]);
        if (i % 28 == 27)
            putchar('\n');
    }
}

static void report(long right, long n)
{
    long pct;
    printf("%ld/%ld correct", right, n);
    if (n <= 200000L) {
        pct = (right * 10000L + n/2) / n;
        printf(" (%ld.%02ld%%)", pct / 100, pct % 100);
    }
    putchar('\n');
}

static void run(const char *images, const char *labels, int train, int show)
{
    FILE *im, *lab;
    long n, left, step, right;
    int label, digit;

    im = openfile(images, "rb");
    if (field(im) != 2051)
        fail("expected uncompressed IDX images");
    n = field(im);
    if (n == 0 ||
        field(im) != 28 || field(im) != 28)
        fail("expected uncompressed IDX images, 28 by 28");
    lab = NULL;
    if (labels) {
        lab = openfile(labels, "rb");
        if (field(lab) != 2049 || field(lab) != n)
            fail("expected matching IDX labels");
    }

    right = 0;
    step = (n - 1) / 6 + 1;
    for (left = n; left > 0; --left) {
        if (fread(image, 1, sizeof image, im) != sizeof image)
            fail("truncated image data");
        label = -1;
        if (lab) {
            label = getc(lab);
            if (label < 0 || label >= DIGITS)
                fail("missing or invalid label");
        }
        digit = classify(train ? label : -1);
        if (train && (left - 1) % step == 0)
            snapshot();
        if (lab)
            right += digit == label;
        else if (show) {
            display();
            printf("Prediction: %d\n", digit);
        } else
            printf("%d\n", digit);
    }
    checkend(im);
    fclose(im);
    if (lab) {
        checkend(lab);
        fclose(lab);
        report(right, n);
    }
}

int main(int argc, char **argv)
{
    int epoch, epochs, show;
    const char *file = "mnist.dat";

    if ((argc == 5 || argc == 6) && !strcmp(argv[1], "train")) {
        epochs = EPOCHS;
        if (argc == 6) {
            if (!strcmp(argv[5], "10"))
                epochs = 10;
            else if (argv[5][0] >= '1' && argv[5][0] <= '9' && !argv[5][1])
                epochs = argv[5][0] - '0';
            else
                fail("epochs must be 1 through 10");
        }
        for (epoch = 1; epoch <= epochs; ++epoch) {
            printf("Epoch %d  ", epoch);
            fflush(stdout);
            run(argv[2], argv[3], 1, 0);
        }
        model(argv[4], 1);
    } else if ((argc == 4 || argc == 5) && !strcmp(argv[1], "test")) {
        model(argc == 5 ? argv[4] : file, 0);
        run(argv[2], argv[3], 0, 0);
    } else if ((argc == 3 || argc == 4) &&
               ((show = !strcmp(argv[1], "show")) || !strcmp(argv[1], "predict"))) {
        model(argc == 4 ? argv[3] : file, 0);
        run(argv[2], NULL, 0, show);
    } else {
        fprintf(stderr, "Usage: mnist train images labels output [epochs]\n"
                        "       mnist test images labels [model]\n"
                        "       mnist predict images [model]\n"
                        "       mnist show images [model]\n");
        return 1;
    }
    return 0;
}
