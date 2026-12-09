/* Art engine kernels in C (decision 2026-12-07, PROJE_REHBERI 3.6).
 *
 * The specification is the Python laboratory (lab/classify.py): these
 * functions compute the same numbers, only faster; testbench/equivalence.py
 * checks it on real frames. Behaviour is changed in lab/ first, never here.
 *
 * basi_prepare: lab/classify.py preprocess() up to the contrast stretch, and
 * the cells' mean colours, in one pass over the canvas, bit for bit as
 * OpenCV: grey = (9798 R + 19235 G + 3735 B + 2^14) >> 15 (cvtColor, 8 bit),
 * 2x2 area = (sum + 2) >> 2, median 3x3 (border replicate), colour =
 * rint(sum * (1/area)) in float (INTER_AREA, whole cells).
 * basi_stretch: the min-max stretch, in double as NumPy does it.
 * basi_apply_light: lab/light.py Light.apply()'s per-pixel part: delta[grey]
 * added to every pixel's R, G, B (grey as cvtColor), rounded half to even in
 * float32 as NumPy does (#043, #044).
 * basi_cell_stats: lab/fill.py cell_stats() (the letter fill's flatness):
 * the canvas area-reduced by 2 ((sum + 2) >> 2 per channel), then per cell
 * the mean and the colour std over its samples. The sums are whole numbers
 * below 2^24, so float holds them exactly and the result equals OpenCV's.
 *
 * basi_cell_features: the per-cell measurements of lab/classify.py analyse()
 * from the preprocessed grey image, in one pass over the pixels, without the
 * full-resolution temporaries the Python version needs (np.where per
 * direction, three blurred images, ten area resizes):
 *   Sobel 3x3 (border reflect-101), letterbox margin cleared, magnitude,
 *   edge direction bin from OpenCV's fast atan2 (cv2.phase; same bins),
 *   Gaussian sigma 2 (17 taps, OpenCV's kernel) of gx, gy and |g| for the
 *   roof test, and the cell means INTER_AREA gives for whole cells.
 * Plain loops the compiler vectorises; the rows are split into bands for a
 * few POSIX threads that sleep, not spin, between frames (the worker's
 * library threads spun: #036). libc + libm + pthreads only. */
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BASI_KERNELS_VERSION 5

int basi_kernels_version(void);
int basi_cell_features(const float *grey, int width, int height, int cell_w, int cell_h,
                       const int *region, int margin, float sigma,
                       float *votes, float *level, float *cancel, float *inside, float *luma);
void basi_set_threads(int threads);
int basi_prepare(const unsigned char *rgb, int width, int height, int step, int cell_w, int cell_h,
                 unsigned char *grey, unsigned char *colour);
void basi_stretch(const unsigned char *grey, long count, double low, double high, int apply, float *out);
int basi_cell_stats(const unsigned char *rgb, int width, int height, int cell_w, int cell_h,
                    float *mean, float *std);
void basi_apply_light(unsigned char *rgb, int width, int height, long row_bytes, const float *delta);

int basi_kernels_version(void)
{
    return BASI_KERNELS_VERSION;
}

/* border reflect-101 (OpenCV's default): -1 -> 1, n -> n - 2 */
static int reflect101(int i, int n)
{
    if (n == 1)
        return 0;
    while (i < 0 || i >= n)
        i = i < 0 ? -i : 2 * n - 2 - i;
    return i;
}

/* OpenCV's fast atan2 in degrees (core/src/mathfuncs_core: atan_f32),
   written without branches (min / max pick the same operands as its two
   cases, so the results are identical) to let the loop vectorise */
#define ATAN_P1 (0.9997878412794807f * (float)(180.0 / M_PI))
#define ATAN_P3 (-0.3258083974640975f * (float)(180.0 / M_PI))
#define ATAN_P5 (0.1555786518463281f * (float)(180.0 / M_PI))
#define ATAN_P7 (-0.04432655554792128f * (float)(180.0 / M_PI))

static inline float fast_atan2_deg(float y, float x)
{
    float ax = fabsf(x), ay = fabsf(y);
    float low = ax >= ay ? ay : ax, high = ax >= ay ? ax : ay;
    float c = low / (high + (float)DBL_EPSILON), c2 = c * c;
    float a = (((ATAN_P7 * c2 + ATAN_P5) * c2 + ATAN_P3) * c2 + ATAN_P1) * c;
    a = ax >= ay ? a : 90.f - a;
    a = x < 0 ? 180.f - a : a;
    return y < 0 ? 360.f - a : a;
}

/* OpenCV getGaussianKernel(n, sigma) for float images: double, then float */
static void gaussian_kernel(float *kernel, int n, double sigma)
{
    double values[64], sum = 0.0, scale = -0.5 / (sigma * sigma);
    for (int i = 0; i < n; i++) {
        double x = i - (n - 1) * 0.5;
        values[i] = exp(scale * x * x);
        sum += values[i];
    }
    for (int i = 0; i < n; i++)
        kernel[i] = (float)(values[i] / sum);
}

/* one frame's job, shared by the band threads */
struct job {
    const float *grey;
    int width, height, cell_w, cell_h, cols;
    int x0, x1, y0, y1;                 /* inside: [y0, y1) x [x0, x1) */
    int taps, half;
    const float *kernel;
    float *gx, *gy, *magnitude, *hx, *hy, *hm;
    float *votes, *level, *inside, *luma, *resultant_sum, *spread_sum;
};

struct band {
    struct job *job;
    int stage;
    int row0, row1;                     /* pixel rows, whole cell rows */
    float *scratch;                     /* width + 2 * half + 3 * width floats */
};

/* stage 1: Sobel, letterbox, magnitude, direction votes and the plain cell sums */
static void stage_gradients(const struct job *j, int row0, int row1, float *scratch)
{
    int w = j->width;
    float *dxs = scratch, *dys = scratch + w;
    unsigned char *bins = (unsigned char *)(scratch + 2 * w);
    for (int y = row0; y < row1; y++) {
        const float *up = j->grey + (size_t)reflect101(y - 1, j->height) * w;
        const float *mid = j->grey + (size_t)y * w;
        const float *down = j->grey + (size_t)reflect101(y + 1, j->height) * w;
        float *gx = j->gx + (size_t)y * w, *gy = j->gy + (size_t)y * w, *m = j->magnitude + (size_t)y * w;
        /* interior columns, then the two border columns (reflect-101) */
        for (int x = 1; x < w - 1; x++) {
            dxs[x] = (up[x + 1] - up[x - 1]) + 2.f * (mid[x + 1] - mid[x - 1]) + (down[x + 1] - down[x - 1]);
            dys[x] = (down[x - 1] + 2.f * down[x] + down[x + 1]) - (up[x - 1] + 2.f * up[x] + up[x + 1]);
        }
        for (int e = 0; e < 2; e++) {
            int x = e ? w - 1 : 0, l = reflect101(x - 1, w), r = reflect101(x + 1, w);
            dxs[x] = (up[r] - up[l]) + 2.f * (mid[r] - mid[l]) + (down[r] - down[l]);
            dys[x] = (down[l] + 2.f * down[x] + down[r]) - (up[l] + 2.f * up[x] + up[r]);
        }
        int row_in = y >= j->y0 && y < j->y1;
        int lo = row_in ? j->x0 : 0, hi = row_in ? j->x1 : 0;
        for (int x = 0; x < w; x++) {
            float keep = (x >= lo && x < hi) ? 1.f : 0.f;
            float dx = dxs[x] * keep, dy = dys[x] * keep;
            gx[x] = dx;
            gy[x] = dy;
            m[x] = sqrtf(dx * dx + dy * dy);
            float angle = fast_atan2_deg(dy, dx) + (90.0f + 22.5f);
            bins[x] = (unsigned char)((int)(angle * (1.0f / 45.0f)) & 3);
        }
        size_t cell_row = (size_t)(y / j->cell_h) * j->cols;
        for (int c = 0; c < j->cols; c++) {
            size_t at = cell_row + c;
            float v[4] = { 0.f, 0.f, 0.f, 0.f }, mag = 0.f, lum = 0.f;
            for (int x = c * j->cell_w; x < (c + 1) * j->cell_w; x++) {
                v[bins[x]] += m[x];
                mag += m[x];
                lum += mid[x];
            }
            for (int k = 0; k < 4; k++)
                j->votes[at * 4 + k] += v[k];
            j->level[at] += mag;
            j->luma[at] += lum;
            int in_lo = c * j->cell_w > lo ? c * j->cell_w : lo;
            int in_hi = (c + 1) * j->cell_w < hi ? (c + 1) * j->cell_w : hi;
            j->inside[at] += in_hi > in_lo ? (float)(in_hi - in_lo) : 0.f;
        }
    }
}

/* The kernel is symmetric: w[half - k] (a + b) instead of two products. */

/* stage 2: Gaussian along the rows of gx, gy, |g| (reflect-101 padding) */
static void stage_blur_rows(const struct job *j, int row0, int row1, float *scratch)
{
    int w = j->width, half = j->half;
    const float *kernel = j->kernel;
    float *row = scratch;
    const float *planes[3] = { j->gx, j->gy, j->magnitude };
    float *outs[3] = { j->hx, j->hy, j->hm };
    for (int y = row0; y < row1; y++)
        for (int p = 0; p < 3; p++) {
            const float *src = planes[p] + (size_t)y * w;
            for (int i = 0; i < half; i++) {
                row[i] = src[reflect101(i - half, w)];
                row[half + w + i] = src[reflect101(w + i, w)];
            }
            memcpy(row + half, src, (size_t)w * sizeof *row);
            float *out = outs[p] + (size_t)y * w;
            const float *centre = row + half;
            for (int x = 0; x < w; x++)
                out[x] = kernel[half] * centre[x];
            for (int k = 1; k <= half; k++) {
                float weight = kernel[half - k];
                const float *left = centre - k, *right = centre + k;
                for (int x = 0; x < w; x++)
                    out[x] += weight * (left[x] + right[x]);
            }
        }
}

/* stage 3: Gaussian down the columns; roof test sums per cell. Worked in
   blocks of columns, top to bottom, so the taps' rows stay in the cache
   (one new row per output row instead of all of them from memory) */
#define COLUMN_BLOCK 256
static void stage_blur_columns(const struct job *j, int row0, int row1, float *scratch)
{
    int w = j->width, half = j->half;
    const float *kernel = j->kernel;
    int block = COLUMN_BLOCK / j->cell_w * j->cell_w;
    if (block < j->cell_w)
        block = j->cell_w;
    if (block > w)
        block = w;
    float *bx = scratch, *by = scratch + block, *bm = scratch + 2 * block;
    for (int xb = 0; xb < w; xb += block) {
        int n = w - xb < block ? w - xb : block;
        for (int y = row0; y < row1; y++) {
            size_t at = (size_t)y * w + xb;
            const float *cx = j->hx + at, *cy = j->hy + at, *cm = j->hm + at;
            for (int x = 0; x < n; x++) {
                bx[x] = kernel[half] * cx[x];
                by[x] = kernel[half] * cy[x];
                bm[x] = kernel[half] * cm[x];
            }
            for (int k = 1; k <= half; k++) {
                size_t up = (size_t)reflect101(y - k, j->height) * w + xb;
                size_t down = (size_t)reflect101(y + k, j->height) * w + xb;
                float weight = kernel[half - k];
                const float *ux = j->hx + up, *uy = j->hy + up, *um = j->hm + up;
                const float *dx = j->hx + down, *dy = j->hy + down, *dm = j->hm + down;
                for (int x = 0; x < n; x++) {
                    bx[x] += weight * (ux[x] + dx[x]);
                    by[x] += weight * (uy[x] + dy[x]);
                    bm[x] += weight * (um[x] + dm[x]);
                }
            }
            size_t cell_row = (size_t)(y / j->cell_h) * j->cols + (size_t)(xb / j->cell_w);
            for (int c = 0; c < n / j->cell_w; c++) {
                float res = 0.f, spread = 0.f;
                for (int x = c * j->cell_w; x < (c + 1) * j->cell_w; x++) {
                    res += sqrtf(bx[x] * bx[x] + by[x] * by[x]);
                    spread += bm[x];
                }
                j->resultant_sum[cell_row + c] += res;
                j->spread_sum[cell_row + c] += spread;
            }
        }
    }
}

static void *run_band(void *arg)
{
    struct band *b = arg;
    if (b->stage == 1)
        stage_gradients(b->job, b->row0, b->row1, b->scratch);
    else if (b->stage == 2)
        stage_blur_rows(b->job, b->row0, b->row1, b->scratch);
    else
        stage_blur_columns(b->job, b->row0, b->row1, b->scratch);
    return NULL;
}

#define MAX_THREADS 8
static int thread_count;                /* 0: decide from the machine */

void basi_set_threads(int threads)
{
    thread_count = threads < 1 ? 0 : threads > MAX_THREADS ? MAX_THREADS : threads;
}

static int threads_to_use(void)
{
    if (thread_count)
        return thread_count;
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    return cores >= 4 ? 4 : cores >= 2 ? 2 : 1;     /* leave cores for the terminal */
}

/* run one stage over the rows, split into bands of whole cell rows */
static int run_stage(struct job *j, int stage, struct band *bands, int count)
{
    int cell_rows = j->height / j->cell_h, done = 0;
    pthread_t threads[MAX_THREADS];
    int started[MAX_THREADS] = { 0 };
    for (int i = 0; i < count; i++) {
        int next = cell_rows * (i + 1) / count;
        bands[i].job = j;
        bands[i].stage = stage;
        bands[i].row0 = done * j->cell_h;
        bands[i].row1 = next * j->cell_h;
        done = next;
        if (i > 0 && pthread_create(&threads[i], NULL, run_band, &bands[i]) == 0)
            started[i] = 1;
    }
    run_band(&bands[0]);
    for (int i = 1; i < count; i++) {
        if (started[i])
            pthread_join(threads[i], NULL);
        else
            run_band(&bands[i]);        /* no thread: do it here */
    }
    return 0;
}

/* work buffers, kept between calls (the worker calls from one thread) */
static float *work;
static size_t work_size;

static float *work_buffer(size_t floats)
{
    if (floats > work_size) {
        float *grown = realloc(work, floats * sizeof *grown);
        if (!grown)
            return NULL;
        work = grown;
        work_size = floats;
    }
    return work;
}

/* grey: (height, width) float32, row-major; width = cols * cell_w,
 * height = rows * cell_h. region: {x, y, width, height} of the image in grey
 * pixels, or NULL. Outputs (rows, cols), votes (rows, cols, 4). 0 = ok. */
int basi_cell_features(const float *grey, int width, int height, int cell_w, int cell_h,
                       const int *region, int margin, float sigma,
                       float *votes, float *level, float *cancel, float *inside, float *luma)
{
    if (width < 3 || height < 3 || cell_w <= 0 || cell_h <= 0
        || width % cell_w || height % cell_h || sigma <= 0.f)
        return -1;
    int cols = width / cell_w, rows = height / cell_h;
    /* OpenCV: ksize = round(sigma * 4 * 2 + 1) | 1 for float images */
    int taps = ((int)lround(sigma * 8.0 + 1.0)) | 1, half = taps / 2;
    if (taps > 63)
        return -1;
    float kernel[64];
    gaussian_kernel(kernel, taps, sigma);

    struct job j = { .grey = grey, .width = width, .height = height, .cell_w = cell_w,
                     .cell_h = cell_h, .cols = cols, .x0 = 0, .x1 = width, .y0 = 0, .y1 = height,
                     .taps = taps, .half = half, .kernel = kernel };
    if (region) {               /* rows / columns outside are cleared (letterbox) */
        j.x0 = region[0] + margin;
        j.y0 = region[1] + margin;
        j.x1 = region[0] + region[2] - margin;
        j.y1 = region[1] + region[3] - margin;
        if (j.x0 < 0) j.x0 = 0;
        if (j.y0 < 0) j.y0 = 0;
        if (j.x1 < 0) j.x1 = 0;
        if (j.y1 < 0) j.y1 = 0;
    }

    int count = threads_to_use();
    if (count > rows)
        count = rows;
    size_t plane = (size_t)width * height, cells = (size_t)rows * cols;
    size_t per_band = (size_t)width * 3 + 2 * (size_t)half + 16;
    float *buffers = work_buffer(6 * plane + cells + per_band * count);
    if (!buffers)
        return -2;
    j.gx = buffers;
    j.gy = j.gx + plane;
    j.magnitude = j.gy + plane;
    j.hx = j.magnitude + plane;
    j.hy = j.hx + plane;
    j.hm = j.hy + plane;
    j.spread_sum = j.hm + plane;
    j.votes = votes;
    j.level = level;
    j.inside = inside;
    j.luma = luma;
    j.resultant_sum = cancel;           /* cancel holds the sums until the end */
    memset(votes, 0, cells * 4 * sizeof *votes);
    memset(level, 0, cells * sizeof *level);
    memset(inside, 0, cells * sizeof *inside);
    memset(luma, 0, cells * sizeof *luma);
    memset(cancel, 0, cells * sizeof *cancel);
    memset(j.spread_sum, 0, cells * sizeof *j.spread_sum);

    struct band bands[MAX_THREADS];
    for (int i = 0; i < count; i++)
        bands[i].scratch = j.spread_sum + cells + per_band * i;
    run_stage(&j, 1, bands, count);
    run_stage(&j, 2, bands, count);
    run_stage(&j, 3, bands, count);

    /* sums -> means (INTER_AREA over whole cells), cancel ratio */
    float scale = 1.f / (float)(cell_w * cell_h);
    for (size_t c = 0; c < cells; c++) {
        for (int k = 0; k < 4; k++)
            votes[c * 4 + k] *= scale;
        level[c] *= scale;
        inside[c] *= scale;
        luma[c] *= scale;
        float spread = j.spread_sum[c] * scale;
        cancel[c] = (cancel[c] * scale) / (spread > 1e-6f ? spread : 1e-6f);
    }
    return 0;
}

/* generic row bands: fn(ctx, first, end) over [0, units), split for threads */
struct span {
    void (*fn)(void *ctx, int first, int end);
    void *ctx;
    int first, end;
};

static void *run_span(void *arg)
{
    struct span *s = arg;
    s->fn(s->ctx, s->first, s->end);
    return NULL;
}

static void parallel(void (*fn)(void *, int, int), void *ctx, int units)
{
    int count = threads_to_use();
    if (count > units)
        count = units;
    if (count < 1)
        count = 1;
    struct span spans[MAX_THREADS];
    pthread_t threads[MAX_THREADS];
    int started[MAX_THREADS] = { 0 };
    for (int i = 0; i < count; i++) {
        spans[i] = (struct span){ fn, ctx, units * i / count, units * (i + 1) / count };
        if (i > 0 && pthread_create(&threads[i], NULL, run_span, &spans[i]) == 0)
            started[i] = 1;
    }
    run_span(&spans[0]);
    for (int i = 1; i < count; i++) {
        if (started[i])
            pthread_join(threads[i], NULL);
        else
            run_span(&spans[i]);
    }
}

struct prepare_job {
    const unsigned char *rgb;
    int width, height, step, cell_w, cell_h, cols, gw, gh;
    unsigned char *small, *grey, *colour;
};

/* grey of one canvas row: OpenCV's 8-bit cvtColor RGB2GRAY */
static void grey_row(const unsigned char *p, int width, unsigned short *out)
{
    for (int x = 0; x < width; x++)
        out[x] = (unsigned short)((9798u * p[3 * x] + 19235u * p[3 * x + 1] + 3735u * p[3 * x + 2] + 16384u) >> 15);
}

/* cell rows [first, end): grey (area-reduced by step) and the mean colours */
static void prepare_cells(void *arg, int first, int end)
{
    struct prepare_job *j = arg;
    int w = j->width;
    unsigned short *line = malloc(2 * (size_t)w * sizeof *line);
    unsigned int *sums = malloc((size_t)j->cols * 3 * sizeof *sums);
    if (!line || !sums) {
        free(line);
        free(sums);
        return;
    }
    float inverse_area = 1.f / (float)(j->cell_w * j->cell_h);
    for (int cell_row = first; cell_row < end; cell_row++) {
        memset(sums, 0, (size_t)j->cols * 3 * sizeof *sums);
        for (int y = cell_row * j->cell_h; y < (cell_row + 1) * j->cell_h; y++) {
            const unsigned char *p = j->rgb + (size_t)y * w * 3;
            for (int c = 0; c < j->cols; c++) {
                const unsigned char *q = p + (size_t)c * j->cell_w * 3;
                unsigned r = 0, g = 0, b = 0;
                for (int k = 0; k < j->cell_w; k++) {
                    r += q[3 * k];
                    g += q[3 * k + 1];
                    b += q[3 * k + 2];
                }
                sums[3 * c] += r;
                sums[3 * c + 1] += g;
                sums[3 * c + 2] += b;
            }
            unsigned short *mine = line + (size_t)(y % 2) * w;
            grey_row(p, w, mine);
            if (j->step == 1) {
                unsigned char *out = j->small + (size_t)y * j->gw;
                for (int x = 0; x < w; x++)
                    out[x] = (unsigned char)mine[x];
            } else if (y % 2 == 1) {        /* 2x2 area: (sum + 2) >> 2 */
                const unsigned short *above = line, *below = line + w;
                unsigned char *out = j->small + (size_t)(y / 2) * j->gw;
                for (int x = 0; x < j->gw; x++)
                    out[x] = (unsigned char)((above[2 * x] + above[2 * x + 1] + below[2 * x] + below[2 * x + 1] + 2) >> 2);
            }
        }
        unsigned char *row = j->colour + (size_t)cell_row * j->cols * 3;
        for (int i = 0; i < j->cols * 3; i++)
            row[i] = (unsigned char)lrintf((float)sums[i] * inverse_area);
    }
    free(line);
    free(sums);
}

#define SORT2(a, b) do { unsigned char lo_ = a < b ? a : b; b = a < b ? b : a; a = lo_; } while (0)

/* rows [first, end) of the 3x3 median (border replicate), a 19-exchange
   network (the median of 9), branch free so the loop vectorises */
static void median_rows(void *arg, int first, int end)
{
    struct prepare_job *j = arg;
    int w = j->gw;
    unsigned char *pad = malloc(3 * ((size_t)w + 2));
    if (!pad)
        return;
    for (int y = first; y < end; y++) {
        const unsigned char *src[3] = { j->small + (size_t)(y > 0 ? y - 1 : 0) * w, j->small + (size_t)y * w,
                                        j->small + (size_t)(y < j->gh - 1 ? y + 1 : j->gh - 1) * w };
        unsigned char *r[3];
        for (int i = 0; i < 3; i++) {
            r[i] = pad + (size_t)i * (w + 2);
            memcpy(r[i] + 1, src[i], (size_t)w);
            r[i][0] = src[i][0];
            r[i][w + 1] = src[i][w - 1];
        }
        unsigned char *out = j->grey + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            unsigned char p0 = r[0][x], p1 = r[0][x + 1], p2 = r[0][x + 2];
            unsigned char p3 = r[1][x], p4 = r[1][x + 1], p5 = r[1][x + 2];
            unsigned char p6 = r[2][x], p7 = r[2][x + 1], p8 = r[2][x + 2];
            SORT2(p1, p2); SORT2(p4, p5); SORT2(p7, p8); SORT2(p0, p1); SORT2(p3, p4); SORT2(p6, p7);
            SORT2(p1, p2); SORT2(p4, p5); SORT2(p7, p8); SORT2(p0, p3); SORT2(p5, p8); SORT2(p4, p7);
            SORT2(p3, p6); SORT2(p1, p4); SORT2(p2, p5); SORT2(p4, p7); SORT2(p4, p2); SORT2(p6, p4);
            SORT2(p4, p2);
            out[x] = p4;
        }
    }
    free(pad);
}

/* canvas (height, width, 3) RGB -> grey (height / step, width / step) after
   the area reduction and the 3x3 median; colour (rows, cols, 3) cell means.
   step: 1 or 2. 0 = ok */
int basi_prepare(const unsigned char *rgb, int width, int height, int step, int cell_w, int cell_h,
                 unsigned char *grey, unsigned char *colour)
{
    if ((step != 1 && step != 2) || cell_w <= 0 || cell_h <= 0 || width % cell_w || height % cell_h
        || cell_w % step || cell_h % step || width < step || height < step)
        return -1;
    struct prepare_job j = { .rgb = rgb, .width = width, .height = height, .step = step,
                             .cell_w = cell_w, .cell_h = cell_h, .cols = width / cell_w,
                             .gw = width / step, .gh = height / step, .grey = grey, .colour = colour };
    j.small = malloc((size_t)j.gw * j.gh);
    if (!j.small)
        return -2;
    parallel(prepare_cells, &j, height / cell_h);
    parallel(median_rows, &j, j.gh);
    free(j.small);
    return 0;
}

/* grey -> float: clip((g - low) * float(255 / (high - low)), 0, 255) in double
   when apply (lab: NumPy promotes to float64), else the grey value itself */
void basi_stretch(const unsigned char *grey, long count, double low, double high, int apply, float *out)
{
    if (!apply) {
        for (long i = 0; i < count; i++)
            out[i] = (float)grey[i];
        return;
    }
    double scale = (double)(float)(255.0 / (high - low));
    for (long i = 0; i < count; i++) {
        double v = ((double)grey[i] - low) * scale;
        out[i] = (float)(v < 0.0 ? 0.0 : v > 255.0 ? 255.0 : v);
    }
}

struct stats_job {
    const unsigned char *rgb;
    int width, height, cell_w, cell_h, cols;
    float *mean, *std;
};

/* cell rows [first, end): sums of the 2x2-reduced samples and their squares */
static void stats_cells(void *arg, int first, int end)
{
    struct stats_job *j = arg;
    int w = j->width;
    unsigned int *sum = malloc((size_t)j->cols * 6 * sizeof *sum);    /* 3 sums, 3 sums of squares */
    if (!sum)
        return;
    float inverse = 1.f / (float)((j->cell_w / 2) * (j->cell_h / 2));
    for (int cell_row = first; cell_row < end; cell_row++) {
        memset(sum, 0, (size_t)j->cols * 6 * sizeof *sum);
        for (int y = cell_row * j->cell_h; y < (cell_row + 1) * j->cell_h; y += 2) {
            const unsigned char *a = j->rgb + (size_t)y * w * 3, *b = a + (size_t)w * 3;
            for (int x = 0; x < w; x += 2) {
                unsigned int *cell = sum + (size_t)(x / j->cell_w) * 6;
                for (int ch = 0; ch < 3; ch++) {
                    unsigned v = (a[3 * x + ch] + a[3 * x + 3 + ch] + b[3 * x + ch] + b[3 * x + 3 + ch] + 2) >> 2;
                    cell[ch] += v;
                    cell[3 + ch] += v * v;
                }
            }
        }
        for (int c = 0; c < j->cols; c++) {
            size_t at = (size_t)cell_row * j->cols + c;
            const unsigned int *cell = sum + (size_t)c * 6;
            float variance[3];
            for (int ch = 0; ch < 3; ch++) {
                float m = (float)cell[ch] * inverse, m2 = (float)cell[3 + ch] * inverse;
                j->mean[at * 3 + ch] = m;
                float v = m2 - m * m;
                variance[ch] = v > 0.f ? v : 0.f;
            }
            j->std[at] = sqrtf((variance[0] + variance[1] + variance[2]) / 3.f);
        }
    }
    free(sum);
}

/* canvas (height, width, 3) RGB -> mean (rows, cols, 3), std (rows, cols); 0 = ok */
int basi_cell_stats(const unsigned char *rgb, int width, int height, int cell_w, int cell_h,
                    float *mean, float *std)
{
    if (cell_w < 2 || cell_h < 2 || cell_w % 2 || cell_h % 2 || width % cell_w || height % cell_h)
        return -1;
    struct stats_job j = { rgb, width, height, cell_w, cell_h, width / cell_w, mean, std };
    parallel(stats_cells, &j, height / cell_h);
    return 0;
}

struct light_job {
    unsigned char *rgb;
    int width;
    long row_bytes;
    const float *delta;
};

static void light_rows(void *arg, int first, int end)
{
    struct light_job *j = arg;
    for (int y = first; y < end; y++) {
        unsigned char *p = j->rgb + (size_t)y * (size_t)j->row_bytes;
        for (int x = 0; x < j->width; x++, p += 3) {
            unsigned grey = (9798u * p[0] + 19235u * p[1] + 3735u * p[2] + 16384u) >> 15;
            float d = j->delta[grey];
            for (int c = 0; c < 3; c++) {
                float v = rintf((float)p[c] + d);
                p[c] = (unsigned char)(v < 0.f ? 0.f : v > 255.f ? 255.f : v);
            }
        }
    }
}

/* rgb: the region's first pixel; row_bytes: the full image's row length */
void basi_apply_light(unsigned char *rgb, int width, int height, long row_bytes, const float *delta)
{
    struct light_job j = { rgb, width, row_bytes, delta };
    parallel(light_rows, &j, height);
}
