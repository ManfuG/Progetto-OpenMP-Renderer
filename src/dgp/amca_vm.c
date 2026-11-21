/* AMCA VM: variante del generatore originale, C17 + OpenMP + libpng.
 * gcc -O3 -march=native -std=c17 -fopenmp -Wall -Wextra -Wpedantic amca.c -o amca $(pkg-config --cflags --libs libpng) -lm
 * ./amca data/original4096.png 4096 1000000 42
 * Default 1024, 1000000, seed 42. Raggi interi 50..250.
 * Ricerca approssimata dei candidati, verifica esatta dei vincitori, tile disgiunti.
 * CSV annidati, senza sovrascrittura; checkpoint binario per riprendere.
 * Non garantisce N miglioramenti positivi. Usare lo stesso eseguibile per riprendere.
 * Non usare -ffast-math. Risultati possono differire dal generatore originale.
 */
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <omp.h>
#include <png.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define RMIN 50
#define RMAX 250
#define CANDIDATES 12
#define SAMPLE_STEP 8
#define STALL_LIMIT 2000
#define COARSE_TILE 640
#define FINE_TILE 384

typedef struct { double c[3]; } Pixel;
typedef struct {
    int x, y, r;
    Pixel color;
    double alpha, gain;
} Circle;

static int spans[RMAX + 1][2 * RMAX + 1];

static void fail(const char *message)
{
    fprintf(stderr, "Errore: %s\n", message);
    exit(EXIT_FAILURE);
}

static void *allocate(size_t n, size_t size)
{
    if (n > SIZE_MAX / size) fail("dimensione allocazione non valida");
    void *p = malloc(n * size);
    if (!p) fail("memoria insufficiente");
    return p;
}

static uint64_t random_u64(uint64_t *state)
{
    uint64_t z = (*state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static double uniform(uint64_t *state)
{
    return (random_u64(state) >> 11) * 0x1.0p-53;
}

static uint64_t number(const char *text)
{
    char *end;
    errno = 0;
    uint64_t n = strtoull(text, &end, 10);
    if (!*text || *text == '-' || *end || errno) fail("argomento numerico non valido");
    return n;
}

/* Media d'area: non perde i dettagli fra campioni durante il downsampling. */
static Pixel *load_target(const char *path, int w)
{
    png_image image = { .version = PNG_IMAGE_VERSION };
    if (!png_image_begin_read_from_file(&image, path)) fail(image.message);
    image.format = PNG_FORMAT_RGB;
    unsigned char *bytes = allocate(PNG_IMAGE_SIZE(image), 1);
    png_color white = {255, 255, 255};
    if (!png_image_finish_read(&image, &white, bytes, 0, NULL)) fail(image.message);
    Pixel *target = allocate((size_t)w * w, sizeof(*target));
    const double sx = (double)image.width / w, sy = (double)image.height / w;
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < w; ++y) {
        double top = y * sy, bottom = (y + 1) * sy;
        for (int x = 0; x < w; ++x) {
            double left = x * sx, right = (x + 1) * sx;
            Pixel sum = {{0, 0, 0}};
            for (int iy = (int)top; iy < (int)ceil(bottom); ++iy) {
                double wy = fmin(bottom, iy + 1.0) - fmax(top, iy);
                for (int ix = (int)left; ix < (int)ceil(right); ++ix) {
                    double weight = wy * (fmin(right, ix + 1.0) - fmax(left, ix));
                    size_t p = ((size_t)iy * image.width + ix) * 3;
                    for (int c = 0; c < 3; ++c) sum.c[c] += weight * bytes[p + c];
                }
            }
            for (int c = 0; c < 3; ++c) sum.c[c] /= 255.0 * sx * sy;
            target[(size_t)y * w + x] = sum;
        }
    }
    free(bytes);
    png_image_free(&image);
    return target;
}

/* Colore ottimo a opacita a: clamp(mean(I) + mean(T-I)/a, 0, 1).
 * Per ciascuna proposta di colore risolviamo anche la ricerca lineare esatta
 * dell'opacita: alpha = clamp(<T-I,c-I>/||c-I||^2, 0, 1).
 * La proposta adattiva resta utile anche quando l'errore diventa molto piccolo.
 */
static Circle evaluate(int x, int y, int r, const Pixel *target,
                       const Pixel *canvas, int w, int step)
{
    double si[3] = {0}, sii[3] = {0}, se[3] = {0}, sei[3] = {0};
    int n = 0;
    for (int dy = -r; dy <= r; dy += step) {
        int dxmax = spans[r][dy + RMAX];
        size_t row = (size_t)(y + dy) * w + x;
        #pragma omp simd reduction(+:si[:3],sii[:3],se[:3],sei[:3],n)
        for (int dx = -dxmax; dx <= dxmax; dx += step) {
            const Pixel *i = &canvas[row + dx], *t = &target[row + dx];
            for (int c = 0; c < 3; ++c) {
                double v = i->c[c], e = t->c[c] - v;
                si[c] += v; sii[c] += v*v; se[c] += e; sei[c] += e*v;
            }
            ++n;
        }
    }
    double adaptive = fmax(fabs(se[0]), fmax(fabs(se[1]), fabs(se[2]))) / n;
    double proposals[] = {1.0, 0.25, adaptive > 0 ? adaptive : 1.0};
    Circle best = {.x = x, .y = y, .r = r};
    for (int p = 0; p < 3; ++p) {
        Pixel color;
        double a = 0, b = 0;
        for (int c = 0; c < 3; ++c) {
            double v = fmin(1.0, fmax(0.0, (si[c] + se[c] / proposals[p]) / n));
            color.c[c] = v;
            a += v * se[c] - sei[c];
            b += n * v * v - 2 * v * si[c] + sii[c];
        }
        if (a <= 0 || b <= 0) continue;
        double alpha = fmin(1.0, a / b);
        if (!(alpha > 0)) continue;
        /* Ricalcola c*(alpha) dopo la ricerca lineare: il colore esportato
         * e sempre ottimo per l'opacita effettivamente scelta. */
        a = 0;
        b = 0;
        for (int c = 0; c < 3; ++c) {
            double v = fmin(1.0, fmax(0.0, si[c] / n + (se[c] / n) / alpha));
            color.c[c] = v;
            a += v * se[c] - sei[c];
            b += n * v * v - 2 * v * si[c] + sii[c];
        }
        double gain = alpha * (2 * a - alpha * b);
        if (gain > best.gain) {
            best.color = color;
            best.alpha = alpha;
            best.gain = gain;
        }
    }
    return best;
}

/* Verifica diretta, senza sottrarre due SSE quasi uguali. Usa esattamente
 * l'aggiornamento rappresentabile che verra applicato al canvas. */
static double paint(const Circle *circle, const Pixel *target, Pixel *canvas,
                    int w, bool apply)
{
    if (apply) {
        for (int dy = -circle->r; dy <= circle->r; ++dy) {
            int dxmax = spans[circle->r][dy + RMAX];
            Pixel *row = canvas + (size_t)(circle->y + dy) * w + circle->x;
            #pragma omp simd
            for (int dx = -dxmax; dx <= dxmax; ++dx)
                for (int c = 0; c < 3; ++c) {
                    double old = row[dx].c[c];
                    row[dx].c[c] = fma(circle->alpha, circle->color.c[c] - old, old);
                }
        }
        return 0;
    }
    double gain = 0;
    int r = circle->r;
    for (int dy = -r; dy <= r; ++dy) {
        int dxmax = spans[r][dy + RMAX];
        size_t row = (size_t)(circle->y + dy) * w + circle->x;
        #pragma omp simd reduction(+:gain)
        for (int dx = -dxmax; dx <= dxmax; ++dx) {
            Pixel *i = &canvas[row + dx];
            const Pixel *t = &target[row + dx];
            for (int c = 0; c < 3; ++c) {
                double old = i->c[c];
                double next = fma(circle->alpha, circle->color.c[c] - old, old);
                double d = next - old;
                gain += d * (2 * (t->c[c] - old) - d);

            }
        }
    }
    return gain;
}

static void save(const Circle *circles, int count, int w, bool resume)
{
    char dir[64], path[128], temp[160];
    snprintf(dir, sizeof(dir), "data/%dx%d", w, w);
    if (mkdir("data", 0755) && errno != EEXIST) fail(strerror(errno));
    if (mkdir(dir, 0755) && errno != EEXIST) fail(strerror(errno));
    const char *suffix = count == 10000 ? "10k" : count == 100000 ? "100k" : "1m";
    snprintf(path, sizeof(path), "%s/circles_%s.csv", dir, suffix);
    /* Un CSV gia finalizzato nello stesso run non si riscrive. */
    if (resume && access(path, F_OK) == 0) return;
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "w");
    if (!file) fail(strerror(errno));
    bool ok = fputs("x,y,z,r,R,G,B,alpha\n", file) >= 0;
    for (int k = 0; k < count && ok; ++k) {
        const Circle *c = &circles[k];
        ok = fprintf(file, "%.1f,%.1f,%.17g,%d,%.17g,%.17g,%.17g,%.17g\n",
                     c->x + 0.5, c->y + 0.5, (k + 1.0) / 1000000.0, c->r,
                     c->color.c[0], c->color.c[1], c->color.c[2], c->alpha) > 0;
    }
    if (fclose(file)) ok = false;
    if (!ok) {
        remove(temp);
        fail("scrittura CSV fallita");
    }
    if (link(temp, path)) { remove(temp); fail(strerror(errno)); }
    remove(temp);
    printf("\n%s: %d cerchi\n", path, count);
    fflush(stdout);
}

/* Ripartizione cooperativa dei thread tra le tre scene (launcher opzionale). */
static void rebalance(int w)
{
    const char *dir = getenv("AMCA_ACTIVE_DIR"), *budget = getenv("AMCA_CPU_BUDGET");
    if (!dir || !budget) return;
    int cpus = (int)number(budget), active = 0, rank = 0;
    const int widths[] = {1024, 2048, 4096};
    for (int i = 0; i < 3; ++i) {
        char path[4096];
        int len = snprintf(path, sizeof(path), "%s/%d.active", dir, widths[i]);
        if (len < 0 || (size_t)len >= sizeof(path)) fail("percorso active troppo lungo");
        if (access(path, F_OK) == 0) {
            if (widths[i] < w) ++rank;
            ++active;
        }
    }
    if (active > 0 && cpus >= active)
        omp_set_num_threads(cpus / active + (rank < cpus % active));
}

static uint64_t input_hash(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) fail("impossibile leggere la fotografia");
    unsigned char buf[65536];
    uint64_t hash = UINT64_C(14695981039346656037);
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        for (size_t i = 0; i < n; ++i) hash = (hash ^ buf[i]) * UINT64_C(1099511628211);
    if (ferror(f)) fail("lettura fotografia fallita");
    fclose(f);
    return hash;
}

typedef struct {
    uint64_t magic, width, total, seed, hash, batch, k, pixel_size, circle_size;
} Checkpoint;
#define CHECKPOINT_MAGIC UINT64_C(0x414d4341564d3033)

static void checkpoint_write(const char *path, Checkpoint h, const Pixel *canvas,
                             const Circle *circles, size_t pixels)
{
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) fail("impossibile scrivere checkpoint");
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1
           && fwrite(canvas, sizeof(*canvas), pixels, f) == pixels
           && fwrite(circles, sizeof(*circles), h.k, f) == h.k;
    if (fclose(f)) ok = false;
    if (!ok || rename(tmp, path)) { remove(tmp); fail("checkpoint non salvato"); }
}

static Checkpoint checkpoint_read(const char *path, Checkpoint expected,
                                  Pixel *canvas, Circle *circles, size_t pixels)
{
    FILE *f = fopen(path, "rb");
    if (!f) fail("impossibile aprire checkpoint");
    Checkpoint h;
    if (fread(&h, sizeof(h), 1, f) != 1 || h.magic != expected.magic ||
        h.width != expected.width || h.total != expected.total || h.seed != expected.seed ||
        h.hash != expected.hash || h.pixel_size != expected.pixel_size ||
        h.circle_size != expected.circle_size || h.k > h.total ||
        fread(canvas, sizeof(*canvas), pixels, f) != pixels ||
        fread(circles, sizeof(*circles), h.k, f) != h.k || fgetc(f) != EOF || ferror(f))
        fail("checkpoint incompatibile o incompleto");
    fclose(f);
    return h;
}

int main(int argc, char **argv)
{
    if (argc > 5) fail("uso: amca [fotografia.png [risoluzione [numero_cerchi [seed]]]]");
    const char *input = argc > 1 ? argv[1] : "data/original4096.png";
    uint64_t width = argc > 2 ? number(argv[2]) : 1024;
    uint64_t count = argc > 3 ? number(argv[3]) : 1000000;
    uint64_t seed = argc > 4 ? number(argv[4]) : 42;
    if (width != 1024 && width != 2048 && width != 4096) fail("risoluzione non prevista");
    if (count != 10000 && count != 100000 && count != 1000000) fail("conteggio non previsto");
    const int w = (int)width, total = (int)count;
    char checkpoint_path[64];
    snprintf(checkpoint_path,sizeof(checkpoint_path),".amca-%d.checkpoint",w);
    bool resume = access(checkpoint_path,F_OK)==0;
    Checkpoint state = {CHECKPOINT_MAGIC,width,count,seed,input_hash(input),0,0,sizeof(Pixel),sizeof(Circle)};
    omp_set_dynamic(0);
    rebalance(w);
    const int counts[] = {10000,100000,1000000};
    const char *names[] = {"10k","100k","1m"};
    for (int i=0;i<3;++i) if (counts[i]<=total) {
        char path[128]; snprintf(path,sizeof(path),"data/%dx%d/circles_%s.csv",w,w,names[i]);
        if (!resume && access(path,F_OK)==0) fail("CSV gia presente: usare una directory di lavoro nuova");
    }
    double start = omp_get_wtime();
    size_t pixels = (size_t)w * w;
    Pixel *target = load_target(input, w);
    Pixel *canvas = allocate(pixels, sizeof(*canvas));
    float *importance = allocate(pixels, sizeof(*importance));
    Circle *circles = allocate((size_t)total, sizeof(*circles));
    int max_side = (w + FINE_TILE - 1) / FINE_TILE + 1;
    Circle *selected = allocate((size_t)max_side * max_side, sizeof(*selected));
    double initial_error = 0;
    #pragma omp parallel for schedule(static) reduction(+:initial_error)
    for (int y = 0; y < w; ++y) {
        for (int x = 0; x < w; ++x) {
            size_t p = (size_t)y * w + x;
            canvas[p] = (Pixel){{1, 1, 1}};
            double gradient = 0;
            int right = x + 1 < w ? x + 1 : x;
            int down = y + 1 < w ? y + 1 : y;
            for (int c = 0; c < 3; ++c) {
                double v = target[p].c[c];
                gradient += fabs(v - target[(size_t)y * w + right].c[c]);
                gradient += fabs(v - target[(size_t)down * w + x].c[c]);
                initial_error += (1 - v) * (1 - v);
            }
            importance[p] = (float)(1e-6 + 0.02 * gradient);
        }
    }
    if (initial_error == 0) fail("fotografia gia bianca: nessun cerchio puo migliorare l'errore");
    for (int r = RMIN; r <= RMAX; ++r)
        for (int dy = -r; dy <= r; ++dy)
            spans[r][dy + RMAX] = (int)sqrt((double)(r * r - dy * dy));

    int k = 0;
    uint64_t batch = 0;
    if (resume) {
        state = checkpoint_read(checkpoint_path,state,canvas,circles,pixels);
        k = (int)state.k; batch = state.batch;
        fprintf(stderr,"Ripresa %dx%d da %d cerchi\n",w,w,k);
        for (int i=0;i<3;++i)
            if (k>=counts[i]) save(circles,counts[i],w,true);
    }
    const int start_k = k;
    int stalled = 0;
    double last_progress = -10, last_checkpoint = omp_get_wtime();
    while (k < total) {
        ++batch;
        int side = (k < 10000 || batch % 16 == 0) ? COARSE_TILE : FINE_TILE;
        uint64_t grid = seed ^ (batch * UINT64_C(0xd1b54a32d192ed03));
        int ox = (int)(uniform(&grid) * side), oy = (int)(uniform(&grid) * side);
        int cols = (w + ox + side - 1) / side;
        int rows = (w + oy + side - 1) / side;
        int tiles = rows * cols;
        #pragma omp parallel for schedule(dynamic,1)
        for (int j = 0; j < tiles; ++j) {
            selected[j] = (Circle){0};
            int left = (j % cols) * side - ox, top = (j / cols) * side - oy;
            int right = left + side < w ? left + side : w;
            int bottom = top + side < w ? top + side : w;
            if (left < 0) left = 0;
            if (top < 0) top = 0;
            int cw = right - left - 2 * RMIN, ch = bottom - top - 2 * RMIN;
            if (cw <= 0 || ch <= 0) continue;
            uint64_t rng = seed ^ (batch * UINT64_C(0x9e3779b97f4a7c15))
                                ^ ((uint64_t)j * UINT64_C(0x94d049bb133111eb));
            Circle best = {0}, finalists[3] = {{0}}, fallback = {0};
            for (int candidate = 0; candidate < CANDIDATES; ++candidate) {
                /* Torneo locale: campiona 8 centri e privilegia il residuo. */
                int x = 0, y = 0;
                double best_weight = -1;
                for (int t = 0; t < 8; ++t) {
                    int xx = left + RMIN + (int)(uniform(&rng) * cw);
                    int yy = top + RMIN + (int)(uniform(&rng) * ch);
                    size_t p = (size_t)yy * w + xx;
                    double weight = importance[p];
                    for (int c = 0; c < 3; ++c) {
                        double e = target[p].c[c] - canvas[p].c[c];
                        weight += e*e;
                    }
                    if (weight > best_weight) { best_weight = weight; x = xx; y = yy; }
                }
                int limit = RMAX;
                if (x - left < limit) limit = x - left;
                if (right - 1 - x < limit) limit = right - 1 - x;
                if (y - top < limit) limit = y - top;
                if (bottom - 1 - y < limit) limit = bottom - 1 - y;
                int r = RMIN + (int)(uniform(&rng) * (limit - RMIN + 1));
                Circle trial = evaluate(x, y, r, target, canvas, w, SAMPLE_STEP);
                fallback = trial;
                for (int q = 0; q < 3; ++q) if (trial.gain > finalists[q].gain) {
                    for (int u = 2; u > q; --u) finalists[u] = finalists[u-1];
                    finalists[q] = trial; break;
                }
            }
            /* Ricontrollo esatto: il campionamento serve solo al ranking. */
            for (int q = 0; q < 3; ++q) {
                if (!(finalists[q].gain > 0)) continue;
                Circle trial = evaluate(finalists[q].x, finalists[q].y, finalists[q].r,
                                        target, canvas, w, 1);
                if (trial.gain > 0) trial.gain = paint(&trial, target, canvas, w, false);
                if (trial.gain > 0) { best = trial; break; }
            }
            /* Fallback: un disco minimo valutato esattamente se tutti i finalisti falliscono. */
            if (!(best.gain > 0) && fallback.r >= RMIN) {
                Circle trial = evaluate(fallback.x, fallback.y, RMIN, target, canvas, w, 1);
                if (trial.gain > 0) trial.gain = paint(&trial, target, canvas, w, false);
                if (trial.gain > 0) best = trial;
            }
            selected[j] = best;
        }
        int before = k;
        /* Commit canonico, poi paint parallelo su tile disgiunti. */
        for (int j = 0; j < tiles; ++j) {
            if (k == total || !(selected[j].gain > 0)) {
                selected[j].gain = 0; continue;
            }
            circles[k++] = selected[j];
        }
        #pragma omp parallel for schedule(dynamic,1)
        for (int j = 0; j < tiles; ++j)
            if (selected[j].gain > 0) paint(&selected[j], target, canvas, w, true);
        stalled = k == before ? stalled + 1 : 0;
        double now = omp_get_wtime(), elapsed = now - start;
        bool milestone = false;
        for (int i=0;i<3;++i) if (before < counts[i] && k >= counts[i]) milestone = true;
        if (milestone || now - last_checkpoint >= 60 || stalled >= STALL_LIMIT) {
            state.k = (uint64_t)k; state.batch = batch;
            checkpoint_write(checkpoint_path,state,canvas,circles,pixels);
            last_checkpoint = omp_get_wtime();
        }
        if (milestone)
            for (int i=0;i<3;++i) if (before < counts[i] && k >= counts[i])
                save(circles,counts[i],w,resume);
        if (elapsed - last_progress >= 2 || k == total) {
            int bars = 30 * k / total;
            fprintf(stderr, "\r%dx%d [", w, w);
            for (int i = 0; i < 30; ++i) fputc(i < bars ? '#' : '-', stderr);
            fprintf(stderr, "] %d/%d %.2f%% | %.0fs | %.1f cerchi/s | %d thread", k, total,
                    100.0*k/total, elapsed, (k-start_k)/fmax(elapsed,0.001), omp_get_max_threads());
            fflush(stderr); last_progress = elapsed;
            rebalance(w);
        }
        if (stalled >= STALL_LIMIT) {
            fprintf(stderr, "\nStagnazione: %d cerchi accettati su %d. Nessun padding.\n", k,total);
            return EXIT_FAILURE;
        }
    }
    fputc('\n', stderr);
    double final_error = 0;
    #pragma omp parallel for schedule(static) reduction(+:final_error)
    for (size_t p = 0; p < pixels; ++p)
        for (int c = 0; c < 3; ++c) {
            double e = target[p].c[c] - canvas[p].c[c];
            final_error += e * e;
        }
    printf("seed=%" PRIu64 " batch=%" PRIu64 " thread=%d SSE=%.12g -> %.12g tempo=%.3fs\n",
           seed, batch, omp_get_max_threads(), initial_error, final_error, omp_get_wtime() - start);
    free(selected);
    free(circles);
    free(importance);
    free(canvas);
    free(target);
    if (remove(checkpoint_path) && errno != ENOENT) fail("rimozione checkpoint fallita");
    return EXIT_SUCCESS;
}
