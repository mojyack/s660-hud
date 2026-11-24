// hud: sample game-style HUD for the S660 head unit's HDMI input.
//
// Draws in a 480x272 logical canvas (= the HU panel's native resolution). SDL stretches that to
// the window, so in fullscreen on the 720x480 HDMI output the HU (wide setting) maps it back ~1:1.
// All strokes are >= 2px because 1px detail is lost in the HU's 720x480 -> 480x272 rescale.
//
//   hud [-f] [--stdin] [--font PATH] [--bold PATH]
//     -f        fullscreen (use this on the HU output)
//     --stdin   take values from stdin instead of the built-in demo drive, one or more
//               "key=value" per line: speed=km/h rpm=rpm boost=kPa(gauge) accel=% brake=kPa
//   keys: F = toggle fps, Esc/Q = quit
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define W 480
#define H 272

// ---- gauge ranges ----
#define RPM_MAX 9000.0f
#define RPM_RED 7700.0f   // S660 redline
#define RPM_SHIFT0 6000.0f // first shift light
#define BOOST_MIN -100.0f // kPa gauge
#define BOOST_MAX 120.0f
#define BRAKE_FULL 4000.0f // kPa shown as 100%

typedef struct {
    float speed, rpm, boost, accel, brake;
} Values;

typedef struct {
    Uint8 r, g, b, a;
} Col;

static const Col C_BG0 = {8, 14, 26, 255}, C_BG1 = {2, 3, 8, 255};
static const Col C_DIM = {40, 52, 70, 255}, C_TXT = {235, 242, 250, 255}, C_SUB = {130, 150, 175, 255};
static const Col C_CYAN = {0, 220, 255, 255}, C_ORANGE = {255, 150, 0, 255}, C_RED = {255, 40, 40, 255};
static const Col C_GREEN = {60, 255, 110, 255}, C_BLUE = {60, 140, 255, 255};

static SDL_Renderer *R;
static TTF_TextEngine *TE;
static TTF_Font *F_BIG, *F_MID, *F_SM, *F_XS;

static SDL_FColor fc(Col c) { return (SDL_FColor){c.r / 255.f, c.g / 255.f, c.b / 255.f, c.a / 255.f}; }
static Col mix(Col a, Col b, float t) {
    return (Col){(Uint8)(a.r + (b.r - a.r) * t), (Uint8)(a.g + (b.g - a.g) * t), (Uint8)(a.b + (b.b - a.b) * t),
                 (Uint8)(a.a + (b.a - a.a) * t)};
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- primitives ----
static void quad(SDL_FPoint p[4], Col c0, Col c1) { // c0 on p0/p1, c1 on p2/p3
    SDL_Vertex v[4];
    for(int i = 0; i < 4; i++) v[i] = (SDL_Vertex){p[i], fc(i < 2 ? c0 : c1), {0, 0}};
    static const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(R, NULL, v, 4, idx, 6);
}

static void rect(float x, float y, float w, float h, Col c) {
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(R, &(SDL_FRect){x, y, w, h});
}

static void vgrad(float x, float y, float w, float h, Col top, Col bot) {
    SDL_FPoint p[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    quad(p, top, bot);
}

// ring segment, angles in degrees, clockwise from +x (screen coords)
static void arc(float cx, float cy, float r0, float r1, float a0, float a1, Col c) {
    int n = (int)(fabsf(a1 - a0) / 3.f) + 1;
    for(int i = 0; i < n; i++) {
        float t0 = (a0 + (a1 - a0) * i / n) * SDL_PI_F / 180.f, t1 = (a0 + (a1 - a0) * (i + 1) / n) * SDL_PI_F / 180.f;
        SDL_FPoint p[4] = {{cx + r1 * cosf(t0), cy + r1 * sinf(t0)},
                           {cx + r1 * cosf(t1), cy + r1 * sinf(t1)},
                           {cx + r0 * cosf(t1), cy + r0 * sinf(t1)},
                           {cx + r0 * cosf(t0), cy + r0 * sinf(t0)}};
        quad(p, c, c);
    }
}

static void line(float x0, float y0, float x1, float y1, float w, Col c) {
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if(l <= 0) return;
    float nx = -dy / l * w / 2, ny = dx / l * w / 2;
    SDL_FPoint p[4] = {{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}};
    quad(p, c, c);
}

// align: 0=left 1=center 2=right ; y is the top of the text box
static void text(TTF_Font *f, const char *s, float x, float y, int align, Col c) {
    TTF_Text *t = TTF_CreateText(TE, f, s, 0);
    if(!t) return;
    int w, h;
    TTF_GetTextSize(t, &w, &h);
    TTF_SetTextColor(t, c.r, c.g, c.b, c.a);
    TTF_DrawRendererText(t, x - (align == 1 ? w / 2.f : align == 2 ? (float)w : 0), y);
    TTF_DestroyText(t);
}

// ---- widgets ----
#define TACH_CX 240.f
#define TACH_CY 150.f
#define TACH_A0 135.f
#define TACH_SWEEP 270.f

static void draw_tach(float rpm, float t) {
    const int segs = 54;
    const float r0 = 100, r1 = 120, gap = 1.6f, seg = TACH_SWEEP / segs;
    float lit = rpm / RPM_MAX * segs;
    bool over = rpm >= RPM_RED;
    // outer glow ring
    arc(TACH_CX, TACH_CY, r1 + 3, r1 + 5, TACH_A0, TACH_A0 + TACH_SWEEP, C_DIM);
    arc(TACH_CX, TACH_CY, r0 - 5, r0 - 3, TACH_A0, TACH_A0 + TACH_SWEEP, C_DIM);
    for(int i = 0; i < segs; i++) {
        float a = TACH_A0 + i * seg, srpm = (i + 0.5f) / segs * RPM_MAX;
        Col on = srpm >= RPM_RED ? C_RED : srpm >= RPM_SHIFT0 ? C_ORANGE : mix(C_BLUE, C_CYAN, (float)i / segs);
        Col off = srpm >= RPM_RED ? (Col){70, 14, 18, 255} : (Col){24, 34, 50, 255};
        float f = clampf(lit - i, 0, 1);
        Col c = mix(off, on, f);
        if(over && f > 0 && fmodf(t, 0.12f) < 0.06f) c = C_TXT; // limiter flash
        // taller segments toward the top end, like a racing tach
        float rr0 = r0 + (1.f - (float)i / segs) * 6;
        arc(TACH_CX, TACH_CY, rr0, r1, a + gap / 2, a + seg - gap / 2, c);
    }
    // major ticks + labels (x1000)
    for(int k = 0; k <= (int)(RPM_MAX / 1000); k++) {
        float a = (TACH_A0 + k * 1000 / RPM_MAX * TACH_SWEEP) * SDL_PI_F / 180.f;
        float ca = cosf(a), sa = sinf(a);
        Col c = k * 1000 >= RPM_RED - 700 ? C_RED : C_SUB;
        line(TACH_CX + ca * 88, TACH_CY + sa * 88, TACH_CX + ca * 95, TACH_CY + sa * 95, 2.5f, c);
        char b[4];
        snprintf(b, sizeof b, "%d", k);
        text(F_XS, b, TACH_CX + ca * 77, TACH_CY + sa * 77 - 8, 1, c);
    }
    // needle tip marker on the outer edge
    float a = (TACH_A0 + clampf(rpm / RPM_MAX, 0, 1) * TACH_SWEEP) * SDL_PI_F / 180.f;
    line(TACH_CX + cosf(a) * (r0 - 8), TACH_CY + sinf(a) * (r0 - 8), TACH_CX + cosf(a) * (r1 + 8),
         TACH_CY + sinf(a) * (r1 + 8), 4, C_TXT);
}

static void draw_center(const Values *v) {
    char b[16];
    snprintf(b, sizeof b, "%d", (int)(v->speed + 0.5f));
    text(F_BIG, b, TACH_CX, TACH_CY - 52, 1, C_TXT);
    text(F_SM, "km/h", TACH_CX, TACH_CY + 22, 1, C_SUB);
    snprintf(b, sizeof b, "%d", (int)(v->rpm / 10 + 0.5f) * 10);
    Col rc = v->rpm >= RPM_RED ? C_RED : v->rpm >= RPM_SHIFT0 ? C_ORANGE : C_CYAN;
    text(F_MID, b, TACH_CX, TACH_CY + 52, 1, rc);
    text(F_XS, "RPM", TACH_CX, TACH_CY + 80, 1, C_SUB);
}

static void draw_shift_lights(float rpm, float t) {
    const int n = 10;
    const float w = 20, gap = 4, x0 = W / 2.f - (n * w + (n - 1) * gap) / 2, y = 4, h = 8;
    bool flash = rpm >= RPM_RED && fmodf(t, 0.16f) < 0.08f;
    for(int i = 0; i < n; i++) {
        float th = RPM_SHIFT0 + (RPM_RED - RPM_SHIFT0) * i / n;
        Col on = i < 4 ? C_GREEN : i < 8 ? C_ORANGE : C_RED;
        Col c = rpm >= RPM_RED ? (flash ? C_BLUE : (Col){20, 30, 60, 255}) : rpm >= th ? on : (Col){28, 34, 44, 255};
        rect(x0 + i * (w + gap), y, w, h, c);
    }
}

// vertical bar with label, value text and peak-hold marker
static void vbar(float x, float y, float w, float h, float frac, float zero_frac, Col c, float peak_frac) {
    rect(x - 2, y - 2, w + 4, h + 4, C_DIM);
    rect(x, y, w, h, (Col){10, 14, 22, 255});
    const int segs = 24;
    float sh = h / segs;
    for(int i = 0; i < segs; i++) {
        float s0 = (float)i / segs, s1 = (float)(i + 1) / segs;
        float lo = fminf(zero_frac, frac), hi = fmaxf(zero_frac, frac);
        float cov = clampf((fminf(hi, s1) - fmaxf(lo, s0)) / (s1 - s0), 0, 1);
        Col on = mix(mix(c, (Col){0, 0, 0, 255}, 0.35f), c, s1);
        rect(x + 2, y + h - (i + 1) * sh + 1, w - 4, sh - 2, mix((Col){22, 28, 40, 255}, on, cov));
    }
    if(zero_frac > 0) rect(x - 5, y + h - zero_frac * h - 1.5f, w + 10, 3, C_TXT);
    if(peak_frac >= 0) rect(x - 1, y + h - peak_frac * h - 1.5f, w + 2, 3, C_TXT);
}

static void draw_boost(float boost, float peak) {
    const float x = 34, y = 58, w = 30, h = 170;
    float span = BOOST_MAX - BOOST_MIN;
    float f = clampf((boost - BOOST_MIN) / span, 0, 1), z = -BOOST_MIN / span;
    Col c = boost > 0 ? C_ORANGE : C_CYAN;
    text(F_SM, "BOOST", 49, 22, 1, C_SUB);
    vbar(x, y, w, h, f, z, c, clampf((peak - BOOST_MIN) / span, 0, 1));
    char b[16];
    snprintf(b, sizeof b, "%+.0f", boost);
    text(F_MID, b, x + w / 2, y + h + 2, 1, boost > 0 ? C_ORANGE : C_TXT);
    text(F_XS, "kPa", x + w + 8, y + h * (1 - z) - 8, 0, C_SUB);
}

static void draw_pedals(float accel, float brake) {
    const float y = 58, w = 30, h = 170;
    char b[16];
    // throttle
    text(F_SM, "THR", 395, 22, 1, C_SUB);
    vbar(380, y, w, h, clampf(accel / 100, 0, 1), 0, C_GREEN, -1);
    snprintf(b, sizeof b, "%d", (int)(accel + 0.5f));
    text(F_SM, b, 395, y + h + 6, 1, C_GREEN);
    // brake
    float bf = clampf(brake / BRAKE_FULL, 0, 1);
    text(F_SM, "BRK", 445, 22, 1, C_SUB);
    vbar(430, y, w, h, bf, 0, C_RED, -1);
    snprintf(b, sizeof b, "%d", (int)(bf * 100 + 0.5f));
    text(F_SM, b, 445, y + h + 6, 1, C_RED);
}

static void draw_bg(void) {
    vgrad(0, 0, W, H, C_BG0, C_BG1);
    // subtle frame
    rect(0, 0, W, 2, C_DIM);
    rect(0, H - 2, W, 2, C_DIM);
    rect(0, 0, 2, H, C_DIM);
    rect(W - 2, 0, 2, H, C_DIM);
}

// ---- demo drive simulation (S660-ish 6MT) ----
typedef struct {
    float t, speed, brake, accel, boost;
    int gear, phase; // 0 launch/accel, 1 cruise, 2 brake, 3 stopped
    float phase_t;
} Sim;

static const float GEAR_K[7] = {0, 135, 82, 58, 45, 37, 31}; // rpm per km/h

static void sim_step(Sim *s, float dt, Values *out) {
    s->t += dt;
    s->phase_t += dt;
    float rpm = fmaxf(900, s->speed * GEAR_K[s->gear]);
    float acc_target = 0, brk_target = 0;
    switch(s->phase) {
    case 0: // full send, short-shift sometimes
        acc_target = 100;
        if(rpm > 7500 && s->gear < 5) s->gear++;
        if(s->speed > 140 || s->phase_t > 14) s->phase = 1, s->phase_t = 0;
        break;
    case 1: acc_target = 25 + 8 * sinf(s->t * 2); if(s->phase_t > 3) s->phase = 2, s->phase_t = 0; break;
    case 2:
        brk_target = s->speed > 40 ? 2600 : 1200;
        if(rpm < 2200 && s->gear > 1) s->gear--;
        if(s->speed < 0.5f) s->speed = 0, s->phase = 3, s->phase_t = 0, s->gear = 1;
        break;
    case 3: brk_target = 800; acc_target = s->phase_t > 1.2f && s->phase_t < 1.6f ? 40 : 0; // a blip
        if(s->phase_t > 2.5f) s->phase = 0, s->phase_t = 0;
        break;
    }
    s->accel += (acc_target - s->accel) * fminf(1, dt * 8);
    s->brake += (brk_target - s->brake) * fminf(1, dt * 6);
    // boost: vacuum at closed throttle, builds with rpm under load
    float spool = clampf((rpm - 1800) / 2200, 0, 1);
    float boost_target = s->accel < 5 ? -65 : -60 + s->accel / 100 * (60 + 95 * spool);
    if(s->phase == 3) boost_target = s->accel > 5 ? -30 : -58;
    s->boost += (boost_target - s->boost) * fminf(1, dt * (boost_target > s->boost ? 3 : 8));
    // longitudinal dynamics (very rough)
    float drive = s->accel / 100 * 18.f / (0.6f + s->gear * 0.4f) * (rpm < 7700 ? 1 : 0);
    float decel = s->brake / 1000 * 9.f + 0.6f + s->speed * s->speed * 0.0004f;
    s->speed = fmaxf(0, s->speed + (drive - decel) * dt * 3.6f);
    if(s->phase == 3) rpm = 900 + s->accel * 60; // free rev in neutral
    else rpm = fmaxf(900, s->speed * GEAR_K[s->gear]);
    *out = (Values){s->speed, rpm, s->boost, s->accel, s->brake};
}

// ---- stdin input ----
static void stdin_poll(Values *v) {
    static char buf[4096];
    static size_t len;
    for(;;) {
        ssize_t n = read(0, buf + len, sizeof buf - 1 - len);
        if(n <= 0) break;
        len += n;
        buf[len] = 0;
        char *nl;
        while((nl = strchr(buf, '\n'))) {
            *nl = 0;
            for(char *tok = strtok(buf, " \t,"); tok; tok = strtok(NULL, " \t,")) {
                char *eq = strchr(tok, '=');
                if(!eq) continue;
                *eq = 0;
                float f = strtof(eq + 1, NULL);
                if(!strcmp(tok, "speed")) v->speed = f;
                else if(!strcmp(tok, "rpm")) v->rpm = f;
                else if(!strcmp(tok, "boost")) v->boost = f;
                else if(!strcmp(tok, "accel")) v->accel = f;
                else if(!strcmp(tok, "brake")) v->brake = f;
            }
            size_t used = nl + 1 - buf;
            memmove(buf, nl + 1, len - used + 1);
            len -= used;
        }
        if(len == sizeof buf - 1) len = 0; // garbage, drop
    }
}

static TTF_Font *open_font(const char *path, float size) {
    TTF_Font *f = TTF_OpenFont(path, size);
    if(!f) {
        fprintf(stderr, "font %s: %s\n", path, SDL_GetError());
        exit(1);
    }
    TTF_SetFontHinting(f, TTF_HINTING_LIGHT);
    return f;
}

int main(int argc, char **argv) {
    bool fullscreen = false, use_stdin = false, show_fps = true;
    const char *font = "/usr/share/fonts/noto/NotoSans-Bold.ttf";
    const char *bold = "/usr/share/fonts/noto/NotoSans-BlackItalic.ttf";
    for(int i = 1; i < argc; i++) {
        if(!strcmp(argv[i], "-f")) fullscreen = true;
        else if(!strcmp(argv[i], "--stdin")) use_stdin = true;
        else if(!strcmp(argv[i], "--font") && i + 1 < argc) font = argv[++i];
        else if(!strcmp(argv[i], "--bold") && i + 1 < argc) bold = argv[++i];
        else {
            fprintf(stderr, "usage: %s [-f] [--stdin] [--font PATH] [--bold PATH]\n", argv[0]);
            return 1;
        }
    }
    if(use_stdin) fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);

    if(!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        fprintf(stderr, "init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win;
    if(!SDL_CreateWindowAndRenderer("s660 hud", W, H, SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0),
                                    &win, &R)) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(R, 1);
    // render at panel resolution; stretch (not letterbox) to whatever the output is (720x480 on the HU)
    SDL_SetRenderLogicalPresentation(R, W, H, SDL_LOGICAL_PRESENTATION_STRETCH);
    SDL_SetDefaultTextureScaleMode(R, SDL_SCALEMODE_LINEAR);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    TE = TTF_CreateRendererTextEngine(R);
    F_BIG = open_font(bold, 64);
    F_MID = open_font(bold, 24);
    F_SM = open_font(font, 15);
    F_XS = open_font(font, 13);

    Sim sim = {.gear = 1, .phase = 3};
    Values in = {0, 900, -60, 0, 0}, disp = in;
    float boost_peak = BOOST_MIN, peak_t = 0;
    Uint64 prev = SDL_GetTicksNS(), fps_t0 = prev;
    int frames = 0;
    float fps = 0;
    bool run = true;
    while(run) {
        SDL_Event e;
        while(SDL_PollEvent(&e)) {
            if(e.type == SDL_EVENT_QUIT) run = false;
            if(e.type == SDL_EVENT_KEY_DOWN) {
                if(e.key.key == SDLK_ESCAPE || e.key.key == SDLK_Q) run = false;
                if(e.key.key == SDLK_F) show_fps = !show_fps;
            }
        }
        Uint64 now = SDL_GetTicksNS();
        float dt = (now - prev) / 1e9f, t = now / 1e9f;
        prev = now;
        if(dt > 0.1f) dt = 0.1f;

        if(use_stdin) stdin_poll(&in);
        else sim_step(&sim, dt, &in);
        // input arrives at ~10 Hz from the car; smooth it for 60 fps display
        float k = 1 - expf(-dt / 0.06f);
        disp.speed += (in.speed - disp.speed) * k;
        disp.rpm += (in.rpm - disp.rpm) * k;
        disp.boost += (in.boost - disp.boost) * k;
        disp.accel += (in.accel - disp.accel) * k;
        disp.brake += (in.brake - disp.brake) * k;
        if(disp.boost > boost_peak) boost_peak = disp.boost, peak_t = t;
        else if(t - peak_t > 2) boost_peak = fmaxf(disp.boost, boost_peak - 60 * dt);

        draw_bg();
        draw_shift_lights(disp.rpm, t);
        draw_tach(disp.rpm, t);
        draw_center(&disp);
        draw_boost(disp.boost, boost_peak);
        draw_pedals(disp.accel, disp.brake);
        if(show_fps) {
            char b[32];
            snprintf(b, sizeof b, "%.0f fps", fps);
            text(F_XS, b, W - 6, 3, 2, C_SUB);
            text(F_XS, use_stdin ? "LIVE" : "DEMO", 6, 3, 0, use_stdin ? C_GREEN : C_ORANGE);
        }
        SDL_RenderPresent(R);

        frames++;
        if(now - fps_t0 >= 1000000000ull) {
            fps = frames * 1e9f / (now - fps_t0);
            frames = 0;
            fps_t0 = now;
        }
    }
    TTF_Quit();
    SDL_Quit();
    return 0;
}
