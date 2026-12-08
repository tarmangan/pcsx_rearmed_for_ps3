/* Game list, settings and the in-game menu, drawn on the overlay. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/systime.h>
#include "common.h"
#include "core_hooks.h"
#include "hwr/hwr.h"

#define MAX_GAMES 2000
static char *games[MAX_GAMES];
static int ngames, scanned;
static unsigned char own_cfg[MAX_GAMES];    /* the game has configs/<game>.ini */

static void check_own_settings(void)
{
    int i;
    for (i = 0; i < ngames; i++) {
        char key[256], *dot;
        const char *b = strrchr(games[i], '/');
        snprintf(key, sizeof key, "%s", b ? b + 1 : games[i]);
        if ((dot = strrchr(key, '.'))) *dot = 0;
        own_cfg[i] = (unsigned char)config_game_exists(key);
    }
}

static const char *scan_dirs[] = {
    APP_DIR "/roms", "/dev_hdd0/PSXISO", "/dev_hdd0/ROMS/PSX", "/dev_hdd0/ROMS/PS1", "/dev_hdd0/roms/psx",
    "/dev_usb000/PSXISO", "/dev_usb000/ROMS/PSX", "/dev_usb000/roms/psx",
    "/dev_usb001/PSXISO", "/dev_usb001/ROMS/PSX", "/dev_usb001/roms/psx", NULL };

static const char *ext_of(const char *n) { const char *d = strrchr(n, '.'); return d ? d + 1 : ""; }

static int is_ext(const char *n, const char *e) { return !strcasecmp(ext_of(n), e); }

/* names listed in the .m3u playlists of a directory (those discs are reached
   through the playlist, so they are not listed separately) */
#define MAX_LISTED 64
static char listed[MAX_LISTED][256];
static int nlisted;

static void read_m3u(const char *dir, const char *name)
{
    char path[1300], line[300];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!(f = fopen(path, "r"))) return;
    while (nlisted < MAX_LISTED && fgets(line, sizeof line, f)) {
        char *e = line + strlen(line), *b;
        while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        if (!line[0] || line[0] == '#') continue;
        b = strrchr(line, '/');
        snprintf(listed[nlisted++], sizeof listed[0], "%s", b ? b + 1 : line);
    }
    fclose(f);
}

static int is_listed(const char *name)
{
    int i;
    for (i = 0; i < nlisted; i++) if (!strcasecmp(listed[i], name)) return 1;
    return 0;
}

#define MAX_DIR_ENTRIES 4096

/* one directory: read it once, then decide what to show */
static void scan(const char *dir, int depth)
{
    static const char *exts[] = { "cue", "chd", "pbp", "m3u", "ccd", "iso", "img", "bin", "exe", NULL };
    char **names = NULL;
    unsigned char *isdir = NULL;
    int n = 0, i, has_sheet = 0;
    DIR *d;
    struct dirent *de;

    app_poll_system();
    WHERE("menu: scanning folders");
    if (app_exit_requested || !(d = opendir(dir))) return;
    names = malloc(MAX_DIR_ENTRIES * sizeof *names);
    isdir = malloc(MAX_DIR_ENTRIES);
    if (!names || !isdir) { closedir(d); free(names); free(isdir); return; }
    while ((de = readdir(d)) && n < MAX_DIR_ENTRIES) {
        if (de->d_name[0] == '.') continue;
        names[n] = strdup(de->d_name);
        if (!names[n]) break;
        isdir[n] = de->d_type == DT_DIR;
        if (de->d_type == DT_UNKNOWN) {          /* filesystem without d_type: ask */
            char path[1300]; struct stat st;
            snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
            isdir[n] = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
        }
        n++;
    }
    closedir(d);

    nlisted = 0;
    for (i = 0; i < n; i++) {
        if (isdir[i]) continue;
        if (is_ext(names[i], "cue") || is_ext(names[i], "ccd")) has_sheet = 1;
        if (is_ext(names[i], "m3u")) read_m3u(dir, names[i]);
    }
    for (i = 0; i < n && ngames < MAX_GAMES; i++) {
        int k;
        if (isdir[i]) continue;
        for (k = 0; exts[k]; k++) if (is_ext(names[i], exts[k])) break;
        if (!exts[k]) continue;
        /* track files described by a .cue/.ccd next to them */
        if ((is_ext(names[i], "bin") || is_ext(names[i], "img")) && has_sheet) continue;
        if (is_listed(names[i])) continue;
        {
            char path[1300];
            snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            games[ngames++] = strdup(path);
        }
    }
    if (depth < 2)
        for (i = 0; i < n; i++)
            if (isdir[i]) {
                char path[1300];
                snprintf(path, sizeof path, "%s/%s", dir, names[i]);
                scan(path, depth + 1);
            }
    for (i = 0; i < n; i++) free(names[i]);
    free(names); free(isdir);
}

static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static int cmp_games(const void *a, const void *b) { return strcasecmp(base_name(*(char *const *)a), base_name(*(char *const *)b)); }

static void rescan(void)
{
    int i;
    for (i = 0; i < ngames; i++) free(games[i]);
    ngames = 0;
    for (i = 0; scan_dirs[i]; i++) scan(scan_dirs[i], 0);
    qsort(games, ngames, sizeof *games, cmp_games);
    scanned = 1;
    logf_("menu: %d games found\n", ngames);
}

/* ---------------- drawing helpers ---------------- */
#define C_TEXT   0xffe8e8e8
#define C_DIM    0xff9098a8
#define C_ACCENT 0xffffd24a
#define C_PANEL  0xe0141a26
#define C_SEL    0xff2c3a58

static const char *menu_name = "game list";

static void frame_begin(int over_game)
{
    video_begin();
    WHERE("menu: system callbacks");
    app_poll_system();
    WHERE("menu: reading pads");
    input_poll();
    if (input_pressed()) {
        char b[96];
        logf_("menu (%s): pressed %s\n", menu_name, input_names(input_pressed(), b, sizeof b));
    }
    WHERE("menu: drawing");
    if (over_game) {
        /* the game picture behind the menu: no smoothing passes (SPU smoothing
           re-run for every menu frame held the menu at 20 fps) */
        video_redraw_quick(1);
        hooks_redraw_last_frame();
        video_redraw_quick(0);
    }
    else video_clear(0xff0c1018);
    video_overlay_clear();
}

static void frame_end(void)
{
    video_draw_overlay();
    video_present();
}

/* text stays inside this margin (many TVs cut off the edges of the picture) */
#define MARGIN 64

static void header(const char *title, const char *sub)
{
    ovl_fill(0, 0, OVL_W, 64, 0xff182238);
    ovl_text(MARGIN, 17, title, C_ACCENT);
    if (sub) ovl_text(OVL_W - MARGIN - ovl_text_width(sub), 17, sub, C_DIM);
}

static void footer(const char *s)
{
    ovl_fill(0, OVL_H - 52, OVL_W, 52, 0xff182238);
    ovl_text(MARGIN, OVL_H - 41, s, C_DIM);
}

/* two-line footer (the game list) */
static void footer2(const char *a, const char *b)
{
    ovl_fill(0, OVL_H - 84, OVL_W, 84, 0xff182238);
    ovl_text(MARGIN, OVL_H - 76, a, C_DIM);
    ovl_text(MARGIN, OVL_H - 44, b, C_DIM);
}

/* text cut with "..." so it ends before the right margin */
static void text_fit(int x, int y, const char *s, uint32_t argb)
{
    char b[256];
    int max = (OVL_W - MARGIN - x) / ovl_text_width("W");
    if (ovl_text_chars(s) <= max || max < 4) { ovl_text(x, y, s, argb); return; }
    snprintf(b, sizeof b, "%s", s);
    ovl_text_cut(b, max - 3);
    strcat(b, "...");
    ovl_text(x, y, b, argb);
}

/* ---------------- settings ---------------- */
static const char *filter_names[] = { "Nítido (nearest)", "Suave (bilinear)", "FXAA (RSX)", "Suavizado en SPUs", "Bilinear nítido", "CRT",
                                      "CRT, plano", "Scanlines", "Rejilla LCD", "Compuesto (sin tramado)", "Enfocar (CAS)" };
/* menu order of the FILTER_* values */
static const int filter_order[] = { FILTER_SHARP, FILTER_SHARP_BILINEAR, FILTER_SMOOTH, FILTER_FXAA, FILTER_FXAA_SPU, FILTER_SHARPEN,
                                    FILTER_DEDITHER, FILTER_SCANLINES, FILTER_CRT, FILTER_CRT_FLAT, FILTER_LCD };
static const char *colour_names[] = { "Normal", "Vívido", "Escala de grises", "Sepia", "Daltonismo: rojo (protan)",
                                      "Daltonismo: verde (deutan)", "Daltonismo: azul (tritan)" };
static const char *texf_names[] = { "Nearest", "Bilinear", "Bilinear nítido" };
static const char *aspect_names[] = { "4:3", "Estirar a la pantalla", "14:9", "Zoom 14:9", "Zoom 16:9" };
/* menu order of the ASPECT_* values */
static const int aspect_order[] = { ASPECT_4_3, ASPECT_14_9, ASPECT_ZOOM_14_9, ASPECT_ZOOM, ASPECT_FULL };

typedef struct { const char *label; const char *help; } item_t;
/* the rows of the settings page: setting_value / setting_change_ go by these */
enum { S_CPU, S_RENDERER, S_FILTER, S_COLOUR, S_MIRROR, S_MIRROR_STICK, S_MIRROR_RSTICK, S_MIRROR_DPAD, S_MIRROR_L1R1, S_MIRROR_L2R2,
       S_TEXF, S_SPRITEF, S_ASPECT, S_SCREEN, S_FRAMESKIP, S_DITHER, S_FPS, S_GPU_THREAD, S_STICK_DPAD,
       S_STICK_BUTTONS, S_VIBRATION, S_MDEC, S_CPU_CLOCK, S_AUDIO, S_SKIP_INTRO, S_PAL60, S_BOOT_LOGO,
       S_SPEED_LIMIT, S_VRAM_CHECK, S_DEBUG_LOG };
static const item_t settings_items[] = {
    [S_CPU] = { "CPU", "Dynarec es mucho más rápido. 2 hilos: experimental, puede colgar juegos." },
    [S_RENDERER] = { "Renderizador", "RSX dibuja el 3D a más resolución en la GPU de la PS3 (experimental)." },
    [S_FILTER] = { "Filtro de imagen", "Cómo se escala la imagen a tu TV, y estilos de TV como CRT." },
    [S_COLOUR] = { "Color", "Estilo de color, o ayuda para distinguir colores con daltonismo." },
    [S_MIRROR] = { "Modo espejo", "Invierte la imagen de izquierda a derecha (los controles, abajo)." },
    [S_MIRROR_STICK] = { "  Espejo: analógico izq.", "Con el modo espejo: invierte el eje X del analógico izquierdo." },
    [S_MIRROR_RSTICK] = { "  Espejo: analógico der.", "Con el modo espejo: invierte el eje X del analógico derecho." },
    [S_MIRROR_DPAD] = { "  Espejo: cruceta", "Con el modo espejo: izquierda y derecha de la cruceta se invierten." },
    [S_MIRROR_L1R1] = { "  Espejo: L1 / R1", "Con el modo espejo: L1 y R1 se intercambian." },
    [S_MIRROR_L2R2] = { "  Espejo: L2 / R2", "Con el modo espejo: L2 y R2 se intercambian." },
    [S_TEXF] = { "Filtro de texturas", "Suaviza texturas (en casi todos los juegos, personajes también). RSX 2x+." },
    [S_SPRITEF] = { "Filtro de sprites", "Suaviza sprites: textos, menús y algunos juegos 2D. RSX 2x o más." },
    [S_ASPECT] = { "Relación de aspecto", "El zoom mantiene la forma de la PS1 y recorta arriba y abajo." },
    [S_SCREEN] = { "Tamaño de pantalla", "Apretá X para achicar o agrandar la imagen hasta que entre en tu TV." },
    [S_FRAMESKIP] = { "Salto de cuadros", "Auto saltea cuadros en escenas pesadas. Solo renderizador Software." },
    [S_DITHER] = { "Tramado (dithering)", "El tramado de la PS1 (renderizador Software y RSX)." },
    [S_FPS] = { "Mostrar FPS", "" },
    [S_GPU_THREAD] = { "Hilo de GPU", "Renderizador Software en el segundo hilo de la CPU de la PS3: más rápido." },
    [S_STICK_DPAD] = { "Analógico izq. como cruceta", "El analógico izquierdo también aprieta la cruceta (juegos digitales)." },
    [S_STICK_BUTTONS] = { "Analógico der. como botones", "Analógico derecho arriba/abajo/izq./der.: Triángulo/X/Cuadrado/Círculo." },
    [S_VIBRATION] = { "Vibración", "Vibración del control en los juegos que la usan (DualShock 3)." },
    [S_MDEC] = { "Decodificar videos", "SPUs: los SPU del Cell decodifican los videos mientras el PPU emula." },
    [S_CPU_CLOCK] = { "Velocidad CPU de PS1", "Más rápida: más fluidos los juegos que iban lentos. Alguno puede fallar." },
    [S_AUDIO] = { "Sonido si va lento", "Ralentizar: el sonido se frena con el juego en vez de entrecortarse." },
    [S_SKIP_INTRO] = { "Saltear videos de intro", "Saltea videos en los primeros 3 minutos (aprieta Start/X; adelanta)." },
    [S_PAL60] = { "Juegos PAL a 60 Hz", "Los juegos europeos van a 60 Hz: 20% más rápido. Desde el próximo inicio." },
    [S_BOOT_LOGO] = { "Logo de PS1 al iniciar", "Logo de PlayStation al iniciar un juego. Necesita BIOS en USRDIR/system." },
    [S_SPEED_LIMIT] = { "Límite de velocidad", "Normal: se recupera tras un tirón. Estricto: nunca va más rápido." },
    [S_VRAM_CHECK] = { "Chequeo de VRAM (debug)", "Debug: el renderizador Software también dibuja. Pausa > Volcar VRAM." },
    [S_DEBUG_LOG] = { "Log de depuración", "Debug: escribe logs (USRDIR/log.txt, USRDIR/logs) e informes de cuelgues." },
};
#define NSET (int)(sizeof settings_items / sizeof settings_items[0])
#define SET_ROW 27   /* row height (30-pixel font) */
#define SET_VISIBLE 17   /* rows shown above the help line; the list scrolls past them */

static const char *yes_no(int v) { return v ? "Sí" : "No"; }

static void setting_value(int i, char *b, size_t n)
{
    switch (i) {
    case S_CPU: snprintf(b, n, "%s", !cfg.dynarec ? "Intérprete" : cfg.dynarec_thread ? "Dynarec, 2 hilos" : "Dynarec, 1 hilo"); break;
    case S_RENDERER:
        if (cfg.gpu_scale) {
            /* in a game: the resolution it is drawn at now (its picture size times
               the scale); in the game list only the scale (games differ) */
            int w, h, sx = cfg.gpu_scale > 4 ? 4 : cfg.gpu_scale;
            float sy = cfg.gpu_scale > 4 ? 4.5f : (float)cfg.gpu_scale;
            const char *name = cfg.gpu_scale > 4 ? "RSX 4.5x" : cfg.gpu_scale == 4 ? "RSX 4x" : cfg.gpu_scale == 3 ? "RSX 3x" :
                               cfg.gpu_scale == 2 ? "RSX 2x" : "RSX 1x";
            hwr_shown_size(&w, &h);
            {   /* drawn at less when the screen cannot show more (480-line pictures) */
                int ex; float ey;
                hooks_gpu_scale(&ex, &ey);
                if (ex > 0) { sx = ex; sy = ey; }
            }
            if (w > 0 && h > 0) snprintf(b, n, "%s (%dx%d)", name, w * sx, (int)(h * sy + 0.5f));
            else snprintf(b, n, "%s", name);
        } else snprintf(b, n, "Software (nativo)");
        break;
    case S_FILTER: snprintf(b, n, "%s", filter_names[cfg.filter]); break;
    case S_COLOUR: snprintf(b, n, "%s", colour_names[cfg.colour]); break;
    case S_MIRROR: snprintf(b, n, "%s", yes_no(cfg.mirror)); break;
    case S_MIRROR_STICK: snprintf(b, n, "%s", cfg.mirror_stick ? "Invertido" : "Normal"); break;
    case S_MIRROR_RSTICK: snprintf(b, n, "%s", cfg.mirror_rstick ? "Invertido" : "Normal"); break;
    case S_MIRROR_DPAD: snprintf(b, n, "%s", cfg.mirror_dpad ? "Invertida" : "Normal"); break;
    case S_MIRROR_L1R1: snprintf(b, n, "%s", cfg.mirror_l1r1 ? "Intercambiados" : "Normal"); break;
    case S_MIRROR_L2R2: snprintf(b, n, "%s", cfg.mirror_l2r2 ? "Intercambiados" : "Normal"); break;
    case S_TEXF: snprintf(b, n, "%s", texf_names[cfg.tex_filter]); break;
    case S_SPRITEF: snprintf(b, n, "%s", texf_names[cfg.sprite_filter]); break;
    case S_ASPECT: snprintf(b, n, "%s", aspect_names[cfg.aspect]); break;
    case S_SCREEN: snprintf(b, n, "%d%% x %d%%", cfg.screen_w, cfg.screen_h); break;
    case S_FRAMESKIP: snprintf(b, n, "%s", cfg.frameskip ? "Auto" : "No"); break;
    case S_DITHER: snprintf(b, n, "%s", yes_no(cfg.dithering)); break;
    case S_FPS: snprintf(b, n, "%s", yes_no(cfg.show_fps)); break;
    case S_GPU_THREAD: snprintf(b, n, "%s", yes_no(cfg.gpu_thread)); break;
    case S_STICK_DPAD: snprintf(b, n, "%s", yes_no(cfg.stick_dpad)); break;
    case S_STICK_BUTTONS: snprintf(b, n, "%s", yes_no(cfg.stick_buttons)); break;
    case S_VIBRATION: snprintf(b, n, "%s", yes_no(cfg.vibration)); break;
    case S_MDEC: snprintf(b, n, "%s", cfg.spu_mdec ? "SPUs" : "PPU"); break;
    case S_CPU_CLOCK: snprintf(b, n, "%s", cfg.cpu_clock == 2 ? "+75%" : cfg.cpu_clock == 1 ? "+50%" : "Normal"); break;
    case S_AUDIO: snprintf(b, n, "%s", cfg.audio_stretch ? "Ralentizar" : "Mantener tono"); break;
    case S_SKIP_INTRO: snprintf(b, n, "%s", yes_no(cfg.skip_intro)); break;
    case S_PAL60: snprintf(b, n, "%s", yes_no(cfg.pal60)); break;
    case S_BOOT_LOGO: snprintf(b, n, "%s", !cfg.boot_logo ? "No" : hooks_bios_present() ? "Sí" : "Sí (no hay BIOS)"); break;
    case S_SPEED_LIMIT: snprintf(b, n, "%s", cfg.speed_limit == 1 ? "Estricto" : cfg.speed_limit == 2 ? "Sin límite" : "Normal"); break;
    case S_VRAM_CHECK: snprintf(b, n, "%s", yes_no(cfg.vram_check)); break;
    case S_DEBUG_LOG: snprintf(b, n, "%s", yes_no(cfg.debug_log)); break;
    }
}

static void setting_value(int i, char *b, size_t n);
static void setting_change_(int i, int dir, int in_game);
static void screen_size_page(int in_game);
static void setting_change(int i, int dir, int in_game)
{
    char before[64], after[64];
    setting_value(i, before, sizeof before);
    setting_change_(i, dir, in_game);
    setting_value(i, after, sizeof after);
    logf_("settings: %s: %s -> %s%s\n", settings_items[i].label, before, after, in_game ? " (in game)" : "");
}

static void setting_change_(int i, int dir, int in_game)
{
    switch (i) {
    case S_CPU:                                         /* needs a restart of the game */
        if (!in_game) {   /* Dynarec, 2 threads (Lightrec compiles on the PPU's second thread) -> 1 thread -> Interpreter */
            int k = !cfg.dynarec ? 2 : cfg.dynarec_thread ? 0 : 1;
            k = (k + (dir > 0 ? 1 : 2)) % 3;
            cfg.dynarec = k != 2;
            if (k != 2) cfg.dynarec_thread = k == 0;
        }
        break;
    case S_RENDERER: {
        /* Software (native) -> RSX 1x (native, drawn by the RSX) -> 2x -> 3x -> 4x -> 4.5x */
        static const int order[] = { 0, 1, 2, 3, 4, 5 };
        int k = 0;
        while (k < 5 && order[k] != cfg.gpu_scale) k++;
        k = (k + (dir > 0 ? 1 : 5)) % 6;
        cfg.gpu_scale = order[k];
        break;
    }
    case S_FILTER: {
        int k = 0, n = (int)(sizeof filter_order / sizeof filter_order[0]);
        while (k < n - 1 && filter_order[k] != cfg.filter) k++;
        cfg.filter = filter_order[(k + (dir > 0 ? 1 : n - 1)) % n];
        break;
    }
    case S_COLOUR: cfg.colour = (cfg.colour + (dir > 0 ? 1 : COLOUR_COUNT - 1)) % COLOUR_COUNT; break;
    case S_MIRROR: cfg.mirror ^= 1; video_borders_dirty(); break;
    case S_MIRROR_STICK: cfg.mirror_stick ^= 1; break;
    case S_MIRROR_RSTICK: cfg.mirror_rstick ^= 1; break;
    case S_MIRROR_DPAD: cfg.mirror_dpad ^= 1; break;
    case S_MIRROR_L1R1: cfg.mirror_l1r1 ^= 1; break;
    case S_MIRROR_L2R2: cfg.mirror_l2r2 ^= 1; break;
    case S_TEXF: cfg.tex_filter = (cfg.tex_filter + (dir > 0 ? 1 : TEXF_COUNT - 1)) % TEXF_COUNT; break;
    case S_SPRITEF: cfg.sprite_filter = (cfg.sprite_filter + (dir > 0 ? 1 : TEXF_COUNT - 1)) % TEXF_COUNT; break;
    case S_ASPECT: {
        int k = 0, n = (int)(sizeof aspect_order / sizeof aspect_order[0]);
        while (k < n - 1 && aspect_order[k] != cfg.aspect) k++;
        cfg.aspect = aspect_order[(k + (dir > 0 ? 1 : n - 1)) % n];
        break;
    }
    case S_SCREEN: screen_size_page(in_game); break;
    case S_FRAMESKIP: cfg.frameskip ^= 1; break;
    case S_DITHER: cfg.dithering ^= 1; break;
    case S_FPS: cfg.show_fps ^= 1; break;
    case S_GPU_THREAD: cfg.gpu_thread ^= 1; break;
    case S_STICK_DPAD: cfg.stick_dpad ^= 1; break;
    case S_STICK_BUTTONS: cfg.stick_buttons ^= 1; break;
    case S_VIBRATION: cfg.vibration ^= 1; break;
    case S_MDEC: cfg.spu_mdec ^= 1; break;
    case S_CPU_CLOCK: cfg.cpu_clock = (cfg.cpu_clock + (dir > 0 ? 1 : 2)) % 3; break;
    case S_AUDIO: cfg.audio_stretch ^= 1; break;
    case S_SKIP_INTRO: cfg.skip_intro ^= 1; break;
    case S_PAL60: cfg.pal60 ^= 1; break;
    case S_BOOT_LOGO: cfg.boot_logo ^= 1; break;
    case S_SPEED_LIMIT: cfg.speed_limit = (cfg.speed_limit + (dir > 0 ? 1 : 2)) % 3; break;
    case S_VRAM_CHECK: cfg.vram_check ^= 1; break;
    case S_DEBUG_LOG: cfg.debug_log ^= 1; break;
    }
}

/* Screen size: the whole picture (game and menus, see video.c screen_area) is
   shrunk or stretched until the frame drawn at the edges of the overlay just
   fits the TV. Changes show at once; X or O keeps them, Square resets. */
static void screen_size_page(int in_game)
{
    logf_("menu: screen size\n");
    while (!app_exit_requested) {
        uint32_t p;
        char b[64];
        int i, cx = OVL_W / 2, y = OVL_H / 2 - 105;
        frame_begin(in_game);            /* in game: the game shows behind */
        p = input_pressed();
        {   /* a held direction repeats after a moment */
            static int held_frames;
            uint32_t h = (input_pad(0)->buttons | input_pad(1)->buttons) & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN);
            held_frames = h ? held_frames + 1 : 0;
            if (held_frames > 20 && held_frames % 3 == 0) p |= h;
        }
        if ((p & PAD_LEFT) && cfg.screen_w > SCREEN_MIN) cfg.screen_w--;
        if ((p & PAD_RIGHT) && cfg.screen_w < SCREEN_MAX) cfg.screen_w++;
        if ((p & PAD_DOWN) && cfg.screen_h > SCREEN_MIN) cfg.screen_h--;
        if ((p & PAD_UP) && cfg.screen_h < SCREEN_MAX) cfg.screen_h++;
        if (p & PAD_SQUARE) cfg.screen_w = cfg.screen_h = 100;
        if (p & (PAD_CROSS | PAD_CIRCLE | PAD_TRIANGLE)) { config_save(); video_borders_dirty(); return; }
        /* the frame: the overlay's edges, with corner marks and edge arrows */
        ovl_fill(0, 0, OVL_W, 4, 0xffffffff); ovl_fill(0, OVL_H - 4, OVL_W, 4, 0xffffffff);
        ovl_fill(0, 0, 4, OVL_H, 0xffffffff); ovl_fill(OVL_W - 4, 0, 4, OVL_H, 0xffffffff);
        ovl_fill(4, 4, 60, 8, C_ACCENT); ovl_fill(4, 4, 8, 60, C_ACCENT);
        ovl_fill(OVL_W - 64, 4, 60, 8, C_ACCENT); ovl_fill(OVL_W - 12, 4, 8, 60, C_ACCENT);
        ovl_fill(4, OVL_H - 12, 60, 8, C_ACCENT); ovl_fill(4, OVL_H - 64, 8, 60, C_ACCENT);
        ovl_fill(OVL_W - 64, OVL_H - 12, 60, 8, C_ACCENT); ovl_fill(OVL_W - 12, OVL_H - 64, 8, 60, C_ACCENT);
        for (i = 0; i < 12; i++) {       /* arrows pointing at the middle of each edge */
            ovl_fill(cx - i, 8 + i, 2 * i + 1, 1, C_ACCENT);
            ovl_fill(cx - i, OVL_H - 9 - i, 2 * i + 1, 1, C_ACCENT);
            ovl_fill(8 + i, OVL_H / 2 - i, 1, 2 * i + 1, C_ACCENT);
            ovl_fill(OVL_W - 9 - i, OVL_H / 2 - i, 1, 2 * i + 1, C_ACCENT);
        }
        ovl_fill(cx - 420, y - 24, 840, 278, C_PANEL);
        ovl_text(cx - ovl_text_width("Tamaño de pantalla") / 2, y, "Tamaño de pantalla", C_ACCENT);
        snprintf(b, sizeof b, "Ancho %d%%    Alto %d%%", cfg.screen_w, cfg.screen_h);
        ovl_text(cx - ovl_text_width(b) / 2, y + 45, b, C_TEXT);
        ovl_text(cx - ovl_text_width("Ajustá hasta que los cuatro bordes del") / 2, y + 95, "Ajustá hasta que los cuatro bordes del", C_DIM);
        ovl_text(cx - ovl_text_width("marco apenas se vean en tu TV.") / 2, y + 125, "marco apenas se vean en tu TV.", C_DIM);
        ovl_text(cx - ovl_text_width("Izq./Der. ancho   Arriba/Abajo alto") / 2, y + 170, "Izq./Der. ancho   Arriba/Abajo alto", C_TEXT);
        ovl_text(cx - ovl_text_width("Cuadrado restablecer   X listo") / 2, y + 200, "Cuadrado restablecer   X listo", C_TEXT);
        frame_end();
    }
}

static void draw_settings(int sel, int y0, int in_game)
{
    static int top;                      /* first row shown: the selection stays in view */
    int i, rows = NSET < SET_VISIBLE ? NSET : SET_VISIBLE;
    if (sel < top) top = sel;
    if (sel >= top + rows) top = sel - rows + 1;
    if (top > NSET - rows) top = NSET - rows;
    if (top < 0) top = 0;
    for (i = top; i < top + rows; i++) {
        char v[64];
        int y = y0 + (i - top) * SET_ROW;
        if (i == sel) ovl_fill(30, y - 1, OVL_W - 60, SET_ROW, C_SEL);
        ovl_text(50, y, settings_items[i].label, i == sel ? C_ACCENT : C_TEXT);
        setting_value(i, v, sizeof v);
        ovl_text(520, y, "<", C_DIM);
        ovl_text(550, y, v, ((in_game && i == S_CPU) || (!cfg.mirror && i >= S_MIRROR_STICK && i <= S_MIRROR_L2R2)) ? C_DIM : C_TEXT);
        ovl_text(560 + ovl_text_width(v), y, ">", C_DIM);
    }
    {   /* more rows above / below: a triangle at the right of the first / last row */
        int k, ax = OVL_W - 64;
        for (k = 0; k < 9; k++) {
            if (top > 0)                         /* pointing up, at the first row */
                ovl_fill(ax - k, y0 + 6 + k, 2 * k + 1, 1, C_ACCENT);
            if (top + rows < NSET)               /* pointing down, at the last row */
                ovl_fill(ax - k, y0 + (rows - 1) * SET_ROW + 20 - k, 2 * k + 1, 1, C_ACCENT);
        }
    }
    ovl_text(50, y0 + rows * SET_ROW + 12, settings_items[sel].help, C_DIM);
    if (sel == S_CPU) ovl_text(50, y0 + rows * SET_ROW + 40, in_game ? "(la CPU se cambia desde la lista de juegos)"
                                                                  : "Intérprete si un juego anda mal.", C_DIM);
}

static void settings_screen(void)
{
    int sel = 0;
    logf_("menu: settings\n");
    menu_name = "settings";
    while (!app_exit_requested) {
        uint32_t p;
        frame_begin(0);
        p = input_pressed();
        if (p & PAD_UP) sel = (sel + NSET - 1) % NSET;
        if (p & PAD_DOWN) sel = (sel + 1) % NSET;
        if (p & (PAD_LEFT | PAD_CROSS)) setting_change(sel, p & PAD_LEFT ? -1 : 1, 0);
        if (p & PAD_RIGHT) setting_change(sel, 1, 0);
        if (p & (PAD_CIRCLE | PAD_TRIANGLE)) {
            config_save();
            logf_("menu: back to game list\n");
            menu_name = "game list";
            return;
        }
        header("Ajustes para todos los juegos", NULL);
        draw_settings(sel, 84, 0);
        {
            char b[200];
            snprintf(b, sizeof b, "BIOS: %s", hooks_bios_status());
            ovl_text(50, OVL_H - 82, b, C_DIM);
        }
        footer("Arriba/Abajo elegir    Izq./Der. cambiar    Círculo volver");
        frame_end();
    }
}

/* ---------------- game list ---------------- */
int disc_probe(char *label, size_t n);     /* disc.c */
void disc_identify_start(void);
int  disc_identify_result(char *title, size_t n);
void disc_identify_wait(void);
static char disc_msg[128], disc_msg2[128];   /* one or two lines over the game list */
static int disc_msg_frames;
extern int disc_needs_cfw;               /* disc.c */

/* the PS1 disc in the console's drive: the volume name names its save states and
   own settings; NULL (and a message) if it cannot be read */
/* a black PS1 disc, 28 pixels across, at x, y (top left); bg: the row's colour */
static void disc_icon(int x, int y, uint32_t bg)
{
    int i, j;
    for (j = 0; j < 29; j++)
        for (i = 0; i < 29; i++) {
            int dx = i - 14, dy = j - 14, d = dx * dx + dy * dy;
            uint32_t c;
            if (d > 14 * 14) continue;
            c = d > 13 * 13 ? 0xff808080        /* rim */
              : d > 6 * 6 ? (dx + dy < -6 && d > 9 * 9 ? 0xff303038 : 0xff0c0c10)   /* black, a faint shine */
              : d > 3 * 3 ? 0xff5a5a5a          /* hub */
              : bg;                             /* hole */
            ovl_fill(x + i, y + j, 1, 1, c);
        }
}

static const char *start_disc(void)
{
    static char disc_path[64];
    char label[40];
    int k;
    frame_begin(0);                     /* the drive may take a few seconds to spin up */
    header(APP_TITLE, NULL);
    ovl_text(MARGIN, 110, "Leyendo el disco...", C_TEXT);
    frame_end();
    disc_identify_wait();               /* the game list's check must not read at the same time */
    if (disc_probe(label, sizeof label)) {
        for (k = 0; label[k]; k++)
            if (label[k] == '/' || label[k] == '.' || label[k] == ':' || label[k] == '\\') label[k] = '_';
        snprintf(disc_path, sizeof disc_path, "cdrom://%s", label);
        logf_("menu: starting the disc (%s)\n", disc_path);
        return disc_path;
    }
    if (disc_needs_cfw) {
        snprintf(disc_msg, sizeof disc_msg, "Jugar desde el disco necesita custom firmware (CFW).");
        snprintf(disc_msg2, sizeof disc_msg2, "Con HEN, pasá el disco a una imagen en una PC.");
        disc_msg_frames = 360;
    } else {
        snprintf(disc_msg, sizeof disc_msg, "No se pudo leer el disco (el Log de depuración dice por qué).");
        disc_msg2[0] = 0;
        disc_msg_frames = 240;
    }
    return NULL;
}

/* ---- copying the disc in the drive to the HDD (disc.c) ---- */
struct disc_copy;
struct disc_copy *disc_copy_begin(const char *dir, const char *name, char *err, size_t errn);
int disc_copy_step(struct disc_copy *c, unsigned ms, uint32_t *done, uint32_t *total);
const char *disc_copy_error(struct disc_copy *c);
const char *disc_copy_cue(struct disc_copy *c);
void disc_copy_end(struct disc_copy *c);
#define COPY_DIR "/dev_hdd0/PSXISO"     /* one of the folders the game list scans */

/* a message until X or O is pressed */
static void copy_message(const char *title, const char *a, const char *b, const char *c)
{
    while (!app_exit_requested) {
        uint32_t p;
        frame_begin(0);
        p = input_pressed();
        header("Copiar disco al HDD", NULL);
        text_fit(MARGIN, 110, title, C_ACCENT);
        if (a) text_fit(MARGIN, 170, a, C_TEXT);
        if (b) text_fit(MARGIN, 210, b, C_TEXT);
        if (c) text_fit(MARGIN, 250, c, C_DIM);
        footer("X aceptar");
        frame_end();
        if (p & (PAD_CROSS | PAD_CIRCLE)) return;
    }
}

/* the disc's game name as a file name: no characters the file systems refuse */
static void copy_file_name(const char *title, char *out, size_t n)
{
    size_t j = 0;
    for (; *title && j + 1 < n; title++) {
        char ch = *title;
        if ((unsigned char)ch < 32 || strchr("\\/*?\"<>|", ch)) continue;
        if (ch == ':') ch = '-';
        if (ch == ' ' && (j == 0 || out[j - 1] == ' ')) continue;
        out[j++] = ch;
    }
    while (j && (out[j - 1] == ' ' || out[j - 1] == '.')) j--;
    out[j] = 0;
    if (!j) snprintf(out, n, "Disco PS1");
}

/* asks, then copies with a progress bar; 1 and cue = the new .cue if it was copied */
static int copy_disc(const char *title, char *cue, size_t cue_n)
{
    char name[128], dest[256], err[640], line[128];
    struct disc_copy *c;
    uint32_t done = 0, total = 0;
    uint64_t t0, cancel_at = 0;
    int r = 1;
    copy_file_name(title, name, sizeof name);
    snprintf(dest, sizeof dest, COPY_DIR "/%s.cue", name);
    for (;;) {                          /* confirm */
        uint32_t p;
        if (app_exit_requested) return 0;
        frame_begin(0);
        p = input_pressed();
        header("Copiar disco al HDD", NULL);
        text_fit(MARGIN, 110, title, C_ACCENT);
        ovl_text(MARGIN, 170, "Copia el disco entero al HDD como", C_TEXT);
        text_fit(MARGIN + 32, 210, dest, C_TEXT);
        ovl_text(MARGIN, 270, "La copia aparece después en la lista de juegos y carga", C_DIM);
        ovl_text(MARGIN, 306, "desde el HDD: sin pausas mientras la lectora busca.", C_DIM);
        ovl_text(MARGIN, 342, "Tarda unos minutos y ocupa hasta 700 MB.", C_DIM);
        footer("X copiar    Círculo volver");
        frame_end();
        if (p & PAD_CIRCLE) return 0;
        if (p & PAD_CROSS) break;
    }
    frame_begin(0);                     /* the drive may take a few seconds to spin up */
    header("Copiar disco al HDD", NULL);
    text_fit(MARGIN, 110, title, C_ACCENT);
    ovl_text(MARGIN, 170, "Leyendo el disco...", C_TEXT);
    frame_end();
    if (!(c = disc_copy_begin(COPY_DIR, name, err, sizeof err))) {
        if (disc_needs_cfw)
            copy_message(title, "Copiar el disco necesita custom firmware (CFW).",
                         "Con HEN, pasá el disco a una imagen en una PC.", NULL);
        else
            copy_message(title, "No se pudo empezar la copia:", err, NULL);
        return 0;
    }
    t0 = sysGetSystemTime();
    while (r == 1) {
        uint32_t p;
        uint64_t now;
        double secs, mbs;
        if (app_exit_requested) break;
        frame_begin(0);
        p = input_pressed();
        r = disc_copy_step(c, 150, &done, &total);   /* most of the time reading, the screen about 6 times a second */
        now = sysGetSystemTime();
        if (p & PAD_CIRCLE) {
            if (cancel_at && now - cancel_at < 3000000) break;
            cancel_at = now;
        }
        header("Copiar disco al HDD", NULL);
        text_fit(MARGIN, 110, title, C_ACCENT);
        text_fit(MARGIN, 170, dest, C_DIM);
        {   /* the bar */
            int w = OVL_W - 2 * MARGIN, f = total ? (int)((uint64_t)w * done / total) : 0;
            ovl_fill(MARGIN, 240, w, 36, C_SEL);
            ovl_fill(MARGIN, 240, f, 36, C_ACCENT);
        }
        secs = (now - t0) / 1e6;
        mbs = secs > 0.5 ? done * 2352.0 / 1048576.0 / secs : 0.0;
        if (mbs > 0.01 && total > done) {
            int left = (int)((total - done) * 2352.0 / 1048576.0 / mbs);
            snprintf(line, sizeof line, "%u de %u MB   %.1f MB/s   faltan unos %d:%02d",
                     (unsigned)(done * 2352ull >> 20), (unsigned)(total * 2352ull >> 20), mbs, left / 60, left % 60);
        } else
            snprintf(line, sizeof line, "%u de %u MB", (unsigned)(done * 2352ull >> 20), (unsigned)(total * 2352ull >> 20));
        ovl_text(MARGIN, 300, line, C_TEXT);
        footer(cancel_at && now - cancel_at < 3000000 ? "Apretá Círculo otra vez para detener la copia" : "Círculo detener");
        frame_end();
    }
    if (r == 0) {
        snprintf(cue, cue_n, "%s", disc_copy_cue(c));
        disc_copy_end(c);
        copy_message(title, "Copiado al HDD:", dest, "Ya está en la lista de juegos.");
        return 1;
    }
    if (r < 0) snprintf(err, sizeof err, "%s", disc_copy_error(c));
    disc_copy_end(c);                   /* (removes the unfinished file) */
    if (r < 0) copy_message(title, "La copia falló:", err, "Se borró el archivo incompleto.");
    else if (!app_exit_requested) copy_message(title, "Copia detenida.", "Se borró el archivo incompleto.", NULL);
    return 0;
}

/* list entry 0 is the disc in the drive, entries 1.. the game files */
const char *menu_run(void)
{
    static int sel = -1, top;
    const int rows = 12;
    if (!scanned) rescan();
    check_own_settings();               /* may have changed in the game just played */
    if (sel < 0 || sel > ngames) sel = ngames ? 1 : 0;   /* the first game file, as before */
    disc_identify_start();              /* which game is in the drive (in the background) */
    while (!app_exit_requested) {
        uint32_t p;
        int i, n = ngames + 1, y0 = 90;
        char sub[64];
        frame_begin(0);
        p = input_pressed();
        if (p & PAD_UP) sel = (sel + n - 1) % n;
        if (p & PAD_DOWN) sel = (sel + 1) % n;
        if (p & PAD_L1) sel = sel > rows ? sel - rows : 0;
        if (p & PAD_R1) sel = sel + rows < n ? sel + rows : n - 1;
        if (p & PAD_CROSS) {
            if (sel == 0) { const char *d = start_disc(); if (d) return d; continue; }
            logf_("menu: starting %s\n", games[sel - 1]);
            return games[sel - 1];
        }
        if ((p & PAD_CIRCLE) && sel == 0) {   /* copy the disc to the HDD */
            char t[128], cue[512];
            if (disc_identify_result(t, sizeof t) == 1 && copy_disc(t[0] ? t : "Disco PS1", cue, sizeof cue)) {
                rescan(); check_own_settings();
                for (i = 0; i < ngames; i++) if (!strcmp(games[i], cue)) sel = i + 1;
            }
            continue;
        }
        if (p & PAD_TRIANGLE) { settings_screen(); continue; }
        if (p & PAD_SQUARE) { rescan(); check_own_settings(); sel = ngames ? 1 : 0; top = 0; disc_identify_start(); continue; }
        if (sel < top) top = sel;
        if (sel >= top + rows) top = sel - rows + 1;

        snprintf(sub, sizeof sub, "%d juego%s", ngames, ngames == 1 ? "" : "s");
        header(APP_TITLE, sub);
        ovl_text(MARGIN + ovl_text_width(APP_TITLE "  "), 17, "v" APP_VERSION, C_DIM);
        for (i = top; i < n && i < top + rows; i++) {
            int y = y0 + (i - top) * 44;
            if (i == sel) ovl_fill(30, y - 6, OVL_W - 60, 42, C_SEL);
            if (i == 0) {               /* the disc in the drive: icon, its game, "del disco" */
                char t[128], nm[160];
                int r = disc_identify_result(t, sizeof t), max;
                const char *tag = r == 1 ? "del disco" : "";
                disc_icon(MARGIN, y - 1, i == sel ? C_SEL : 0xff000000);
                if (r < 0) snprintf(nm, sizeof nm, "Revisando la lectora...");
                else if (r == 0) snprintf(nm, sizeof nm, "No hay un disco de PS1 en la lectora");
                else if (r == 2) snprintf(nm, sizeof nm, "Disco en la lectora (no se pudo leer)");
                else snprintf(nm, sizeof nm, "%s", t[0] ? t : "Disco PS1");
                max = (OVL_W - 2 * MARGIN - 44 - ovl_text_width(tag) - ovl_text_width(" ")) / ovl_text_width("W");
                if (ovl_text_chars(nm) > max && max > 3) { ovl_text_cut(nm, max - 3); strcat(nm, "..."); }
                ovl_text(MARGIN + 44, y, nm, r == 1 ? (i == sel ? C_ACCENT : C_TEXT) : C_DIM);
                if (tag[0]) ovl_text(OVL_W - MARGIN - ovl_text_width(tag), y, tag, C_DIM);
            } else if (own_cfg[i - 1]) {
                ovl_text(OVL_W - MARGIN - ovl_text_width("ajustes propios"), y, "ajustes propios", C_DIM);
                {   /* the name ends before the tag */
                    char nm[256];
                    int max = (OVL_W - 2 * MARGIN - ovl_text_width("ajustes propios ")) / ovl_text_width("W");
                    const char *s = base_name(games[i - 1]);
                    if (ovl_text_chars(s) > max && max > 3) { snprintf(nm, sizeof nm, "%s", s); ovl_text_cut(nm, max - 3); strcat(nm, "..."); s = nm; }
                    ovl_text(MARGIN, y, s, i == sel ? C_ACCENT : C_TEXT);
                }
            } else text_fit(MARGIN, y, base_name(games[i - 1]), i == sel ? C_ACCENT : C_TEXT);
        }
        if (!ngames) {                  /* below the disc entry */
            ovl_text(MARGIN, 170, "No se encontraron juegos.", C_TEXT);
            ovl_text(MARGIN, 220, "Poné archivos .cue/.bin, .chd, .pbp, .iso o .m3u en alguna de:", C_DIM);
            for (i = 0; scan_dirs[i] && i < 6; i++) ovl_text(MARGIN + 32, 260 + i * 36, scan_dirs[i], C_TEXT);
            ovl_text(MARGIN, 490, "BIOS (opcional, mejor compatibilidad):", C_DIM);
            ovl_text(MARGIN + 32, 526, APP_DIR "/system/scph5501.bin", C_TEXT);
        }
        if (disc_msg_frames > 0) {
            disc_msg_frames--;
            if (disc_msg2[0]) {
                ovl_fill(30, OVL_H - 176, OVL_W - 60, 80, C_SEL);
                ovl_text(MARGIN, OVL_H - 170, disc_msg, C_ACCENT);
                ovl_text(MARGIN, OVL_H - 134, disc_msg2, C_TEXT);
            } else {
                ovl_fill(30, OVL_H - 140, OVL_W - 60, 44, C_SEL);
                ovl_text(MARGIN, OVL_H - 134, disc_msg, C_ACCENT);
            }
        }
        footer2(sel == 0 && disc_identify_result(NULL, 0) == 1
                    ? "X jugar   Círculo copiar al HDD   Triángulo ajustes   Cuadrado buscar"
                    : "X jugar    Triángulo ajustes    Cuadrado buscar    L1/R1 página",
                "En el juego: L3+R3 (apretar los dos analógicos) abre el menú");
        frame_end();
    }
    return NULL;
}

/* ---------------- in-game menu ---------------- */
extern int game_save_state(int slot);
extern int game_load_state(int slot);
extern const char *game_state_info(int slot, char *out, size_t n);
extern int game_dump_vram(void);
extern void game_reset(void);
extern void game_settings_changed(void);

int menu_ingame(void)
{
    static const char *items[] = { "Continuar", "Guardar estado", "Cargar estado", "Reiniciar", "Ajustes", "Ajustes propios del juego",
                                   "Salir a la lista de juegos", "Volcar VRAM (debug)" };
    int N = cfg.vram_check ? 8 : 7;
    static int slot;             /* kept while the app runs */
    int sel = 0, settings = 0, ssel = 0;
    const char *msg = NULL;
    char info[40] = "";
    logf_("menu: in-game menu opened\n");
    menu_name = "in-game";
    game_state_info(slot, info, sizeof info);
    while (!app_exit_requested) {
        uint32_t p;
        int i;
        frame_begin(!settings);          /* the settings page covers the whole screen */
        p = input_pressed();
        if (settings) {
            if (p & PAD_UP) ssel = (ssel + NSET - 1) % NSET;
            if (p & PAD_DOWN) ssel = (ssel + 1) % NSET;
            if (p & (PAD_LEFT | PAD_RIGHT | PAD_CROSS)) { setting_change(ssel, p & PAD_LEFT ? -1 : 1, 1); game_settings_changed(); }
            if (p & (PAD_CIRCLE | PAD_TRIANGLE)) { settings = 0; config_save(); }
            ovl_fill(0, 0, OVL_W, OVL_H, C_PANEL);
            header(config_game_active() ? "Ajustes de este juego" : "Ajustes para todos los juegos", NULL);
            draw_settings(ssel, 84, 1);
            footer("Arriba/Abajo elegir    Izq./Der. cambiar    Círculo volver");
            frame_end();
            continue;
        }
        if (p & PAD_UP) sel = (sel + N - 1) % N;
        if (p & PAD_DOWN) sel = (sel + 1) % N;
        if ((sel == 1 || sel == 2) && (p & (PAD_LEFT | PAD_RIGHT))) {
            slot = (slot + (p & PAD_LEFT ? 9 : 1)) % 10;
            game_state_info(slot, info, sizeof info);
            msg = NULL;
        }
        if (p & PAD_CIRCLE) { menu_name = "game list"; logf_("menu: resume\n"); return 0; }
        if (p & PAD_CROSS) {
            switch (sel) {
            case 0: menu_name = "game list"; logf_("menu: resume\n"); return 0;
            case 1:
                msg = game_save_state(slot) ? "Estado guardado" : "No se pudo guardar";
                game_state_info(slot, info, sizeof info);
                break;
            case 2: if (game_load_state(slot)) return 0; msg = "Esta ranura está vacía"; break;
            case 3: game_reset(); return 0;
            /* finish this frame (the paused menu) first: starting another one without
               presenting this one made the screen blink */
            case 4: settings = 1; ssel = 0; break;
            case 5:
                config_game_enable(!config_game_active());
                game_settings_changed();
                msg = config_game_active() ? "Los cambios ahora valen solo para este juego" : "Este juego usa los ajustes de todos los juegos";
                break;
            case 6: menu_name = "game list"; logf_("menu: quit to game list\n"); return 1;
            case 7: {
                static char dm[64];
                int n = game_dump_vram();
                if (n) snprintf(dm, sizeof dm, "Volcado %d guardado en USRDIR/dumps", n);
                msg = n ? dm : "Falló el volcado (ver el log)";
                break;
            }
            }
        }
        ovl_fill(190, 110, 900, 130 + N * 46 + (msg ? 50 : 0), C_PANEL);
        ovl_text(220, 132, "Pausa", C_ACCENT);
        for (i = 0; i < N; i++) {
            int y = 180 + i * 46;
            char line[80];
            if (i == 1 || i == 2) snprintf(line, sizeof line, "%s   < ranura %d >", items[i], slot);
            else if (i == 5) snprintf(line, sizeof line, "%s: %s", items[i], config_game_active() ? "Sí" : "No");
            else snprintf(line, sizeof line, "%s", items[i]);
            if (i == sel) ovl_fill(205, y - 7, 870, 42, C_SEL);
            ovl_text(230, y, line, i == sel ? C_ACCENT : C_TEXT);
        }
        {
            char l2[80];
            snprintf(l2, sizeof l2, "Ranura %d: %s", slot, info);
            ovl_text(230, 180 + N * 46 + 6, l2, C_DIM);
        }
        if (msg) ovl_text(230, 180 + N * 46 + 56, msg, C_ACCENT);
        frame_end();
    }
    return 1;
}
