#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

typedef struct { uint8_t r, g, b; } Color;
typedef struct { char ch; uint8_t r, g, b; bool bold; } Cell;

static const Color BG     = { 0x28, 0x28, 0x28 };
static const Color DARK   = { 0x50, 0x49, 0x45 };
static const Color GRAY   = { 0x92, 0x83, 0x74 };
static const Color SAND   = { 0xA8, 0x99, 0x84 };
static const Color CREAM  = { 0xEB, 0xDB, 0xB2 };
static const Color YELLOW = { 0xD8, 0xA6, 0x57 };
static const Color ORANGE = { 0xE7, 0x8A, 0x4E };
static const Color RED    = { 0xEA, 0x69, 0x62 };
static const Color GREEN_D= { 0x6C, 0x78, 0x2E };
static const Color BROWN  = { 0x7C, 0x50, 0x36 };

typedef struct {
    float x, y;
    float vx, vy;
    float age, life;
    bool active;
} Spark;

#define MAX_SPARKS 70
#define MAX_STARS 90

static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_resized = 1;
static struct termios g_old_tty;
static bool g_tty_saved = false;

static void handle_sigint(int s) { (void)s; g_running = 0; }
static void handle_sigwinch(int s) { (void)s; g_resized = 1; }

static void restore_tty(void) {
    if (g_tty_saved) { tcsetattr(STDIN_FILENO, TCSADRAIN, &g_old_tty); g_tty_saved = false; }
    const char *seq = "\033[0m\033[?25h\033[?1049l";
    (void)!write(STDOUT_FILENO, seq, strlen(seq));
}

static double rand_d(void) { return (double)rand() / (double)RAND_MAX; }
static int rand_ri(int lo, int hi) { return hi <= lo ? lo : lo + (rand() % (hi - lo + 1)); }
static uint8_t lerp_u8(uint8_t a, uint8_t b, double t) {
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return (uint8_t)(a + (b - a) * t);
}
static Color blend_c(Color a, Color b, double t) {
    return (Color){ lerp_u8(a.r, b.r, t), lerp_u8(a.g, b.g, t), lerp_u8(a.b, b.b, t) };
}
static void get_term_size(int *cols, int *rows) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col; *rows = ws.ws_row;
    } else { *cols = 80; *rows = 24; }
}
static double now_sec(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}
static void put_cell(Cell *fb, int cols, int rows, int x, int y, char ch, Color c, bool bold) {
    if (x < 0 || x >= cols || y < 0 || y >= rows || ch == ' ') return;
    fb[y * cols + x] = (Cell){ ch, c.r, c.g, c.b, bold };
}
typedef struct { char *data; size_t len, cap; } Buf;
static void buf_append(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 32768;
        while (ncap < b->len + n + 1) ncap *= 2;
        char *p = realloc(b->data, ncap); if (!p) return;
        b->data = p; b->cap = ncap;
    }
    memcpy(b->data + b->len, s, n); b->len += n; b->data[b->len] = '\0';
}

static Color heat_color(double v) {
    /* v in 0..1 */
    if (v > 0.82) return blend_c(YELLOW, CREAM, (v - 0.82) / 0.18);
    if (v > 0.55) return blend_c(ORANGE, YELLOW, (v - 0.55) / 0.27);
    if (v > 0.28) return blend_c(RED, ORANGE, (v - 0.28) / 0.27);
    if (v > 0.10) return blend_c(DARK, RED, (v - 0.10) / 0.18);
    return BG;
}

int main(void) {
    srand((unsigned int)(time(NULL) ^ getpid()));
    struct sigaction sa_i = {0}; sa_i.sa_handler = handle_sigint;
    sigaction(SIGINT, &sa_i, NULL); sigaction(SIGTERM, &sa_i, NULL);
    struct sigaction sa_w = {0}; sa_w.sa_handler = handle_sigwinch;
    sigaction(SIGWINCH, &sa_w, NULL);

    if (tcgetattr(STDIN_FILENO, &g_old_tty) == 0) {
        g_tty_saved = true;
        struct termios raw = g_old_tty;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_cc[VMIN] = 0; raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSADRAIN, &raw);
    }
    atexit(restore_tty);

    char init_seq[128];
    int init_len = snprintf(init_seq, sizeof(init_seq), "\033[?1049h\033[?25l\033[48;2;%u;%u;%um\033[2J\033[H", BG.r, BG.g, BG.b);
    (void)!write(STDOUT_FILENO, init_seq, (size_t)init_len);

    int cols = 80, rows = 24;
    Cell *fb = NULL, *prev_fb = NULL;
    float *heat = NULL, *next_heat = NULL;
    Spark sparks[MAX_SPARKS];
    int star_x[MAX_STARS], star_y[MAX_STARS];
    float star_p[MAX_STARS];
    memset(sparks, 0, sizeof(sparks));

    int fw = 36, fh = 14;
    bool paused = false;
    bool stoke = false;
    double stoke_until = 0.0;
    Buf out = {0};
    double last_time = now_sec(), t_elapsed = 0.0;
    double next_spark = last_time + 0.1;

    while (g_running) {
        double now = now_sec();
        double dt = now - last_time; if (dt > 0.1) dt = 0.1;
        last_time = now;

        for (;;) {
            fd_set rfds; FD_ZERO(&rfds); FD_SET(STDIN_FILENO, &rfds);
            struct timeval tv = {0, 0};
            if (select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv) <= 0) break;
            unsigned char ch = 0;
            if (read(STDIN_FILENO, &ch, 1) <= 0) break;
            if (ch == 'q' || ch == 'Q' || ch == 27 || ch == 3) { g_running = 0; break; }
            else if (ch == ' ' || ch == 'p' || ch == 'P') paused = !paused;
            else if (ch == 'r' || ch == 'R') g_resized = 1;
            else if (ch == 'f' || ch == 'F') { stoke = true; stoke_until = now + 0.7; }
        }
        if (!g_running) break;
        if (stoke && now >= stoke_until) stoke = false;

        if (g_resized) {
            g_resized = 0;
            get_term_size(&cols, &rows);
            free(fb); free(prev_fb); free(heat); free(next_heat);
            size_t total = (size_t)cols * (size_t)rows;
            fb = calloc(total, sizeof(Cell));
            prev_fb = calloc(total, sizeof(Cell));
            for (size_t i = 0; i < total; i++) prev_fb[i].ch = 0;
            fw = cols / 2; if (fw < 24) fw = 24; if (fw > 56) fw = 56;
            fh = rows - 8; if (fh < 8) fh = 8; if (fh > 18) fh = 18;
            heat = calloc((size_t)fw * (size_t)fh, sizeof(float));
            next_heat = calloc((size_t)fw * (size_t)fh, sizeof(float));
            for (int i = 0; i < MAX_STARS; i++) {
                star_x[i] = rand_ri(0, cols - 1);
                star_y[i] = rand_ri(0, rows > 10 ? rows / 2 : 2);
                star_p[i] = (float)(rand_d() * 6.28318);
            }
            memset(sparks, 0, sizeof(sparks));
            char clr[48];
            int clen = snprintf(clr, sizeof(clr), "\033[48;2;%u;%u;%um\033[2J", BG.r, BG.g, BG.b);
            (void)!write(STDOUT_FILENO, clr, (size_t)clen);
        }

        if (!paused && fb && prev_fb && heat) {
            t_elapsed += dt;
            int fx0 = (cols - fw) / 2;
            int fy_base = rows - 4;

            /* Alimentar base de fuego */
            for (int x = 0; x < fw; x++) {
                double dist = fabs((double)(x - fw / 2)) / (double)(fw / 2);
                double intensity = (1.0 - dist * dist);
                if (intensity < 0.0) intensity = 0.0;
                float val = (float)(intensity * (stoke ? 1.15 : 0.92) * (0.7 + rand_d() * 0.55));
                if (val > 1.0f) val = 1.0f;
                heat[(fh - 1) * fw + x] = val;
            }
            /* Propagación hacia arriba */
            for (int y = 0; y < fh - 1; y++) {
                for (int x = 0; x < fw; x++) {
                    int x1 = (x > 0) ? x - 1 : x;
                    int x2 = (x < fw - 1) ? x + 1 : x;
                    float avg = (heat[(y + 1) * fw + x] * 2.0f +
                                 heat[(y + 1) * fw + x1] +
                                 heat[(y + 1) * fw + x2]) * 0.25f;
                    float cool = (float)((stoke ? 0.04 : 0.065) + rand_d() * 0.055);
                    float nv = avg - cool;
                    if (nv < 0.0f) nv = 0.0f;
                    int shift = rand_ri(-1, 1);
                    int tx = x + shift;
                    if (tx < 0) tx = 0;
                    if (tx >= fw) tx = fw - 1;
                    next_heat[y * fw + tx] = nv;
                }
            }
            for (int y = 0; y < fh - 1; y++) {
                memcpy(&heat[y * fw], &next_heat[y * fw], (size_t)fw * sizeof(float));
            }

            /* Chispas */
            if (now >= next_spark) {
                for (int i = 0; i < MAX_SPARKS; i++) {
                    if (sparks[i].active) continue;
                    sparks[i].active = true;
                    sparks[i].x = (float)(cols / 2 + rand_ri(-fw / 3, fw / 3));
                    sparks[i].y = (float)(fy_base - rand_ri(1, 4));
                    sparks[i].vx = (float)((rand_d() - 0.5) * 6.0);
                    sparks[i].vy = -(float)((stoke ? 10.0 : 6.0) + rand_d() * 6.0);
                    sparks[i].age = 0.0f;
                    sparks[i].life = (float)(0.8 + rand_d() * 1.4);
                    break;
                }
                next_spark = now + (stoke ? 0.04 : 0.12) + rand_d() * 0.08;
            }
            for (int i = 0; i < MAX_SPARKS; i++) {
                Spark *s = &sparks[i];
                if (!s->active) continue;
                s->age += (float)dt;
                s->x += s->vx * (float)dt + sinf((float)t_elapsed * 4.0f + i) * (float)(dt * 1.8);
                s->y += s->vy * (float)dt;
                if (s->age >= s->life || s->y < 0) s->active = false;
            }

            for (int i = 0; i < cols * rows; i++) fb[i] = (Cell){ ' ', BG.r, BG.g, BG.b, false };

            /* Estrellas coloridas y luna de fondo */
            static const Color scol[5] = { {0xEB,0xDB,0xB2}, {0xD8,0xA6,0x57}, {0x7D,0xAE,0xA3}, {0xD3,0x86,0x9B}, {0x89,0xB4,0x82} };
            for (int i = 0; i < MAX_STARS; i++) {
                double tw = sin(t_elapsed * 1.8 + star_p[i]);
                if (tw < -0.6) continue;
                put_cell(fb, cols, rows, star_x[i], star_y[i], (tw > 0.4 && i % 5 == 0) ? '*' : ((i % 9 == 0) ? '+' : '.'), (i % 3 == 0) ? scol[i % 5] : GRAY, tw > 0.45);
            }
            if (cols > 24 && rows > 10) {
                put_cell(fb, cols, rows, cols - 10, 2, '(', CREAM, true);
                put_cell(fb, cols, rows, cols - 10, 1, '.', YELLOW, false);
                put_cell(fb, cols, rows, cols - 10, 3, '\'', YELLOW, false);
            }

            /* Pinos silueta a los lados del campamento */
            for (int px = 5; px < cols - 4; px += 14) {
                if (px > cols / 2 - fw / 2 - 6 && px < cols / 2 + fw / 2 + 6) continue;
                put_cell(fb, cols, rows, px, fy_base + 1, '|', BROWN, false);
                put_cell(fb, cols, rows, px - 1, fy_base, '/', GREEN_D, false);
                put_cell(fb, cols, rows, px,     fy_base, '|', GREEN_D, false);
                put_cell(fb, cols, rows, px + 1, fy_base, '\\', GREEN_D, false);
                put_cell(fb, cols, rows, px - 1, fy_base - 1, '/', GREEN_D, false);
                put_cell(fb, cols, rows, px,     fy_base - 1, '^', (px % 28 == 5) ? YELLOW : GREEN_D, true);
                put_cell(fb, cols, rows, px + 1, fy_base - 1, '\\', GREEN_D, false);
                put_cell(fb, cols, rows, px,     fy_base - 2, '^', ORANGE, false);
            }

            /* Humo sutil elevándose sobre la fogata */
            for (int s = 0; s < 5; s++) {
                int sy = fy_base - fh - 1 - ((int)(t_elapsed * 3.0 + s * 2) % 5);
                int sx = cols / 2 + (int)(sin(t_elapsed * 1.4 + s * 1.7) * 4.0);
                put_cell(fb, cols, rows, sx, sy, (s % 2 == 0) ? '~' : '.', DARK, false);
            }

            /* Suelo oscuro y piedras alrededor */
            for (int x = 0; x < cols; x++) {
                char gc = (x % 7 == 0) ? '^' : ((x % 3 == 0) ? '_' : '.');
                put_cell(fb, cols, rows, x, fy_base + 2, gc, (x % 7 == 0) ? GREEN_D : DARK, false);
            }

            /* Llamas */
            static const char *ramp = " .:-=+*#%@";
            for (int y = 0; y < fh; y++) {
                for (int x = 0; x < fw; x++) {
                    float v = heat[y * fw + x];
                    if (v <= 0.11f) continue;
                    int ri = (int)(v * 9.0f);
                    if (ri > 9) ri = 9;
                    put_cell(fb, cols, rows, fx0 + x, fy_base - fh + y, ramp[ri], heat_color(v), v > 0.6f);
                }
            }

            /* Troncos y brasas */
            int log_w = fw / 2; if (log_w > 22) log_w = 22;
            int lx0 = (cols - log_w) / 2;
            for (int i = 0; i < log_w; i++) {
                char c0 = (i == 0 || i == log_w - 1) ? '(' : ((i % 4 == 0) ? '~' : '=');
                char c1 = (i == 0 || i == log_w - 1) ? ')' : ((i % 3 == 0) ? '#' : '_');
                put_cell(fb, cols, rows, lx0 + i, fy_base,     c0, (i % 5 == 0) ? ORANGE : BROWN, false);
                put_cell(fb, cols, rows, lx0 + i, fy_base + 1, c1, (i % 4 == 0) ? RED : DARK, false);
            }
            for (int i = -3; i <= 3; i += 2) {
                put_cell(fb, cols, rows, lx0 + i * 2,     fy_base + 1, 'o', GRAY, false);
                put_cell(fb, cols, rows, lx0 + log_w + i, fy_base + 1, 'o', SAND, false);
            }

            /* Luciérnagas en el borde del bosque */
            for (int f = 0; f < 8; f++) {
                double gl = sin(t_elapsed * 3.2 + f * 1.9);
                if (gl < 0.0) continue;
                int fx = (f < 4) ? (6 + f * 5 + (int)(sin(t_elapsed + f) * 2)) : (cols - 8 - (f - 4) * 5 + (int)(cos(t_elapsed + f) * 2));
                int fy = fy_base - 1 - (f % 4);
                if (fx > 1 && fx < cols - 1) {
                    put_cell(fb, cols, rows, fx, fy, (gl > 0.55) ? '*' : '.', (gl > 0.55) ? CREAM : YELLOW, true);
                }
            }

            /* Chispas */
            for (int i = 0; i < MAX_SPARKS; i++) {
                Spark *s = &sparks[i];
                if (!s->active) continue;
                double t = (double)s->age / (double)s->life;
                char ch = (t < 0.35) ? '*' : ((t < 0.7) ? '+' : '.');
                Color sc = blend_c((t < 0.3) ? CREAM : YELLOW, RED, t);
                put_cell(fb, cols, rows, (int)s->x, (int)s->y, ch, sc, t < 0.4);
            }

            /* Render incremental */
            out.len = 0; char tmp[64];
            int lr = -1, lg = -1, lb = -1, lbold = -1;
            int nbg = snprintf(tmp, sizeof(tmp), "\033[48;2;%u;%u;%um", BG.r, BG.g, BG.b);
            buf_append(&out, tmp, (size_t)nbg);
            for (int y = 0; y < rows; y++) {
                for (int x = 0; x < cols; x++) {
                    int idx = y * cols + x;
                    Cell *c = &fb[idx], *p = &prev_fb[idx];
                    if (c->ch == p->ch && c->r == p->r && c->g == p->g && c->b == p->b && c->bold == p->bold) continue;
                    int n = snprintf(tmp, sizeof(tmp), "\033[%d;%dH", y + 1, x + 1);
                    buf_append(&out, tmp, (size_t)n);
                    if (c->r != lr || c->g != lg || c->b != lb || (int)c->bold != lbold) {
                        n = snprintf(tmp, sizeof(tmp), "\033[%d;38;2;%u;%u;%um", c->bold ? 1 : 0, c->r, c->g, c->b);
                        buf_append(&out, tmp, (size_t)n);
                        lr = c->r; lg = c->g; lb = c->b; lbold = (int)c->bold;
                    }
                    buf_append(&out, &c->ch, 1); *p = *c;
                }
            }
            if (out.len > (size_t)nbg) (void)!write(STDOUT_FILENO, out.data, out.len);
        }
        struct timespec ts = { 0, 40000000L }; /* ~25 FPS orgánico */
        nanosleep(&ts, NULL);
    }
    free(fb); free(prev_fb); free(heat); free(next_heat); free(out.data);
    return 0;
}
