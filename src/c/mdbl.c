#include <pebble.h>

#define PERSIST_KEY_INTERVAL  1
#define PERSIST_KEY_WAKEUP_ID 2
#define PERSIST_KEY_VOLUME    3
#define PERSIST_KEY_SOUND     4

static const int INTERVALS_MIN[] = {-1, 1, 3, 5, 10, 30};
static const char *INTERVAL_TITLES[] = {
    "OFF", "Every 1 min", "Every 3 min",
    "Every 5 min", "Every 10 min", "Every 30 min"
};
#define NUM_INTERVALS 6
#define DEFAULT_INTERVAL_IDX 3

static const uint8_t VOLUMES[] = {20, 40, 60, 80, 100};
static const char *VOLUME_TITLES[] = {"20%", "40%", "60%", "80%", "100%"};
#define NUM_VOLUMES 5
#define DEFAULT_VOLUME_IDX 2

typedef enum {
    SOUND_SIMPLE = 0,
    SOUND_BEETHOVEN_5,
    SOUND_WESTMINSTER,
    SOUND_ODE_TO_JOY,
    SOUND_NOKIA,
    SOUND_MARIO,
    SOUND_WIND_BELL,
    NUM_SOUNDS
} SoundType;
static const char *SOUND_TITLES[] = {
    "Simple",
    "Symphony No.5",
    "Westminster",
    "Ode to Joy",
    "Nokia Tune",
    "Mario",
    "Wind Bell"
};
#define DEFAULT_SOUND_IDX 0
#define NOTE_REST 0

/* Melody durations — bell window stays up until melody finishes */
static const uint16_t SOUND_DURATIONS_MS[NUM_SOUNDS] = {
    950,   /* Simple      */
    1000,  /* Symphony 5  */
    3700,  /* Westminster */
    3150,  /* Ode to Joy  */
    1550,  /* Nokia       */
    2550,  /* Mario       */
    2400,  /* Wind Bell   */
};

static int s_interval_index = DEFAULT_INTERVAL_IDX;
static int s_volume_index   = DEFAULT_VOLUME_IDX;
static int s_sound_index    = DEFAULT_SOUND_IDX;

/* Simple bell: two-voice chord (E5+B5) with decay envelope */
#define BASE_VEL_A0 110
#define BASE_VEL_A1  40
#define BASE_VEL_B0  75
#define BASE_VEL_B1  28
static SpeakerNote  s_bell_a[2];
static SpeakerNote  s_bell_b[2];
static SpeakerTrack s_bell_tracks[2];

/* Shared buffer for single-voice melodies */
#define MAX_MELODY_NOTES 10
static SpeakerNote  s_melody_notes[MAX_MELODY_NOTES];
static SpeakerTrack s_melody_track;

/* Beethoven Symphony No. 5: G4-G4-G4-Eb4 */
static const uint8_t  s_beet5_p[] = {67, 67, 67, 63};
static const uint16_t s_beet5_d[] = {150, 150, 150, 500};
/* Westminster half-hour: Pat2 F4-A4-G4-C4, Pat3 F4-G4-A4-F4 */
static const uint8_t  s_west_p[]  = {65, 69, 67, 60, 65, 67, 69, 65};
static const uint16_t s_west_d[]  = {380, 380, 380, 650, 380, 380, 380, 650};
/* Ode to Joy (first phrase): E4-E4-F4-G4-G4-F4-E4-D4 at ~85 BPM */
static const uint8_t  s_ode_p[]   = {64, 64, 65, 67, 67, 65, 64, 62};
static const uint16_t s_ode_d[]   = {350, 350, 350, 350, 350, 350, 350, 700};
/* Nokia Tune: E5-D5-F#4-G#4-C#5-B4-D4-E4 */
static const uint8_t  s_nokia_p[] = {76, 74, 66, 68, 73, 71, 62, 64};
static const uint16_t s_nokia_d[] = {150, 150, 150, 150, 150, 150, 150, 450};
/* Super Mario Bros 1-1: E5-E5-[rest]-E5-[rest]-C5-E5-G5-[rest]-G4 */
static const uint8_t  s_mario_p[] = {76, 76, NOTE_REST, 76, NOTE_REST, 72, 76, 79, NOTE_REST, 67};
static const uint16_t s_mario_d[] = {140, 140, 140, 140, 140, 140, 280, 560, 280, 560};

static Window *s_main_window;
static Window *s_interval_window;
static Window *s_volume_window;
static Window *s_sound_window;
static Window *s_bell_window;

static SimpleMenuLayer *s_root_menu_layer;
static SimpleMenuLayer *s_interval_menu_layer;
static SimpleMenuLayer *s_volume_menu_layer;
static SimpleMenuLayer *s_sound_menu_layer;

/* Bell window layers */
static TextLayer *s_bell_time_layer;
static TextLayer *s_bell_info_layer;
static AppTimer  *s_auto_exit_timer;

static char s_bell_time_buf[6];   /* "HH:MM" */
static char s_bell_info_buf[32];  /* "BearBell  Sat 05/03" */

static char s_interval_subtitle[24];
static char s_volume_subtitle[8];
static char s_sound_subtitle[20];

static SimpleMenuItem    s_root_items[3];
static SimpleMenuSection s_root_sections[1];
static SimpleMenuItem    s_interval_items[NUM_INTERVALS];
static SimpleMenuSection s_interval_sections[1];
static SimpleMenuItem    s_volume_items[NUM_VOLUMES];
static SimpleMenuSection s_volume_sections[1];
static SimpleMenuItem    s_sound_items[NUM_SOUNDS];
static SimpleMenuSection s_sound_sections[1];

/* ---- Forward declarations ---- */
static void rebuild_root_items(void);
static void rebuild_interval_items(void);
static void rebuild_volume_items(void);
static void rebuild_sound_items(void);
static void interval_select_callback(int index, void *context);
static void volume_select_callback(int index, void *context);
static void sound_select_callback(int index, void *context);
static void root_select_callback(int index, void *context);

/* ---- Settings ---- */

static void load_settings(void) {
    s_interval_index = DEFAULT_INTERVAL_IDX;
    int sv = persist_read_int(PERSIST_KEY_INTERVAL);
    if (sv != 0) {
        for (int i = 0; i < NUM_INTERVALS; i++)
            if (INTERVALS_MIN[i] == sv) { s_interval_index = i; break; }
    }
    s_volume_index = DEFAULT_VOLUME_IDX;
    int vv = persist_read_int(PERSIST_KEY_VOLUME);
    for (int i = 0; i < NUM_VOLUMES; i++)
        if (VOLUMES[i] == (uint8_t)vv) { s_volume_index = i; break; }
    int ss = persist_read_int(PERSIST_KEY_SOUND);
    if (ss > 0 && ss < NUM_SOUNDS) s_sound_index = ss;
}

/* ---- Bell / Melody ---- */

static void play_melody(const uint8_t *pitches, const uint16_t *durations,
                        int len, SpeakerWaveform waveform) {
    uint8_t vol = VOLUMES[s_volume_index];
    uint8_t vel = (uint8_t)(90 * vol / 100);
    for (int i = 0; i < len && i < MAX_MELODY_NOTES; i++) {
        bool is_rest = (pitches[i] == NOTE_REST);
        s_melody_notes[i] = (SpeakerNote){
            is_rest ? 1 : pitches[i], waveform, durations[i], is_rest ? 1 : vel, 0
        };
    }
    s_melody_track = (SpeakerTrack){s_melody_notes, (uint32_t)len, NULL};
    speaker_play_tracks(&s_melody_track, 1, 100);
}

static void play_bell(void) {
    switch ((SoundType)s_sound_index) {
        case SOUND_SIMPLE: {
            uint8_t vol = VOLUMES[s_volume_index];
            s_bell_a[0] = (SpeakerNote){76, SpeakerWaveformSine, 500, (uint8_t)(BASE_VEL_A0*vol/100), 0};
            s_bell_a[1] = (SpeakerNote){76, SpeakerWaveformSine, 400, (uint8_t)(BASE_VEL_A1*vol/100), 0};
            s_bell_b[0] = (SpeakerNote){83, SpeakerWaveformSine, 500, (uint8_t)(BASE_VEL_B0*vol/100), 0};
            s_bell_b[1] = (SpeakerNote){83, SpeakerWaveformSine, 400, (uint8_t)(BASE_VEL_B1*vol/100), 0};
            s_bell_tracks[0] = (SpeakerTrack){s_bell_a, 2, NULL};
            s_bell_tracks[1] = (SpeakerTrack){s_bell_b, 2, NULL};
            speaker_play_tracks(s_bell_tracks, 2, 100);
            break;
        }
        case SOUND_BEETHOVEN_5:
            play_melody(s_beet5_p, s_beet5_d, 4, SpeakerWaveformSquare);
            break;
        case SOUND_WESTMINSTER:
            play_melody(s_west_p, s_west_d, 8, SpeakerWaveformTriangle);
            break;
        case SOUND_ODE_TO_JOY:
            play_melody(s_ode_p, s_ode_d, 8, SpeakerWaveformSine);
            break;
        case SOUND_NOKIA:
            play_melody(s_nokia_p, s_nokia_d, 8, SpeakerWaveformTriangle);
            break;
        case SOUND_MARIO:
            play_melody(s_mario_p, s_mario_d, 10, SpeakerWaveformSquare);
            break;
        case SOUND_WIND_BELL: {
            uint8_t vol = VOLUMES[s_volume_index];
            uint8_t v0 = (uint8_t)(90 * vol / 100);
            uint8_t v1 = (uint8_t)(54 * vol / 100);
            uint8_t v2 = (uint8_t)(25 * vol / 100);
            uint8_t v3 = (uint8_t)(10 * vol / 100);
            if (v3 < 1) v3 = 1;
            /* チリーン × 2: step-decay simulates bell resonance */
            s_melody_notes[0] = (SpeakerNote){108, SpeakerWaveformSine,  80, v0, 0};
            s_melody_notes[1] = (SpeakerNote){108, SpeakerWaveformSine, 200, v1, 0};
            s_melody_notes[2] = (SpeakerNote){108, SpeakerWaveformSine, 350, v2, 0};
            s_melody_notes[3] = (SpeakerNote){108, SpeakerWaveformSine, 400, v3, 0};
            s_melody_notes[4] = (SpeakerNote){  1, SpeakerWaveformSine, 180,  1, 0};
            s_melody_notes[5] = (SpeakerNote){108, SpeakerWaveformSine,  80, v0, 0};
            s_melody_notes[6] = (SpeakerNote){108, SpeakerWaveformSine, 200, v1, 0};
            s_melody_notes[7] = (SpeakerNote){108, SpeakerWaveformSine, 350, v2, 0};
            s_melody_notes[8] = (SpeakerNote){108, SpeakerWaveformSine, 500, v3, 0};
            s_melody_track = (SpeakerTrack){s_melody_notes, 9, NULL};
            speaker_play_tracks(&s_melody_track, 1, 100);
            break;
        }
        default:
            break;
    }
}

/* ---- Wakeup ---- */

static void schedule_next_wakeup(void) {
    wakeup_cancel_all();
    if (INTERVALS_MIN[s_interval_index] <= 0) {
        persist_write_int(PERSIST_KEY_WAKEUP_ID, 0);
        return;
    }
    time_t next = time(NULL) + (time_t)(INTERVALS_MIN[s_interval_index] * 60);
    WakeupId id = wakeup_schedule(next, 0, true);
    if (id >= 0) persist_write_int(PERSIST_KEY_WAKEUP_ID, (int32_t)id);
}

/* ---- Bell notification window ---- */

static void auto_exit_callback(void *context) {
    s_auto_exit_timer = NULL;
    window_stack_pop_all(true);
}

static void bell_window_load(Window *window) {
    Layer *root = window_get_root_layer(window);
    GRect b = layer_get_bounds(root);
    window_set_background_color(window, GColorBlack);

    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    strftime(s_bell_time_buf, sizeof(s_bell_time_buf), "%H:%M", t);
    char date_buf[12];
    strftime(date_buf, sizeof(date_buf), "%m/%d", t);
    snprintf(s_bell_info_buf, sizeof(s_bell_info_buf), "BearBell  %s", date_buf);

    int16_t cy = b.size.h / 2;

    /* Time — large, centered */
    s_bell_time_layer = text_layer_create(GRect(0, cy - 30, b.size.w, 54));
    text_layer_set_background_color(s_bell_time_layer, GColorClear);
    text_layer_set_text_color(s_bell_time_layer, GColorWhite);
    text_layer_set_font(s_bell_time_layer, fonts_get_system_font(FONT_KEY_ROBOTO_BOLD_SUBSET_49));
    text_layer_set_text_alignment(s_bell_time_layer, GTextAlignmentCenter);
    text_layer_set_text(s_bell_time_layer, s_bell_time_buf);
    layer_add_child(root, text_layer_get_layer(s_bell_time_layer));

    /* "BearBell  MM/DD" — small, below time */
    s_bell_info_layer = text_layer_create(GRect(0, cy + 28, b.size.w, 28));
    text_layer_set_background_color(s_bell_info_layer, GColorClear);
    text_layer_set_text_color(s_bell_info_layer, GColorWhite);
    text_layer_set_font(s_bell_info_layer, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
    text_layer_set_text_alignment(s_bell_info_layer, GTextAlignmentCenter);
    text_layer_set_text(s_bell_info_layer, s_bell_info_buf);
    layer_add_child(root, text_layer_get_layer(s_bell_info_layer));
}

static void bell_window_unload(Window *window) {
    text_layer_destroy(s_bell_time_layer);
    text_layer_destroy(s_bell_info_layer);
    s_bell_time_layer = NULL;
    s_bell_info_layer = NULL;
    window_destroy(s_bell_window);
    s_bell_window = NULL;
}

static void show_bell_window(void) {
    s_bell_window = window_create();
    window_set_window_handlers(s_bell_window, (WindowHandlers){
        .load = bell_window_load, .unload = bell_window_unload,
    });
    window_stack_push(s_bell_window, false);
    uint32_t ms = (uint32_t)SOUND_DURATIONS_MS[s_sound_index] + 300;
    s_auto_exit_timer = app_timer_register(ms, auto_exit_callback, NULL);
}

/* ---- Interval child window ---- */

static void rebuild_interval_items(void) {
    for (int i = 0; i < NUM_INTERVALS; i++) {
        s_interval_items[i] = (SimpleMenuItem){
            .title    = INTERVAL_TITLES[i],
            .subtitle = (i == s_interval_index) ? "ON" : NULL,
            .callback = interval_select_callback,
        };
    }
}

static void interval_select_callback(int index, void *context) {
    s_interval_index = index;
    persist_write_int(PERSIST_KEY_INTERVAL, INTERVALS_MIN[index]);
    schedule_next_wakeup();
    if (INTERVALS_MIN[index] > 0) play_bell();
    window_stack_pop(true);
}

static void interval_window_load(Window *window) {
    Layer *root = window_get_root_layer(window);
    GRect b = layer_get_bounds(root);
    rebuild_interval_items();
    s_interval_sections[0] = (SimpleMenuSection){
        .title = "Interval", .items = s_interval_items, .num_items = NUM_INTERVALS,
    };
    s_interval_menu_layer = simple_menu_layer_create(b, window, s_interval_sections, 1, NULL);
    simple_menu_layer_set_selected_index(s_interval_menu_layer, s_interval_index, false);
    layer_add_child(root, simple_menu_layer_get_layer(s_interval_menu_layer));
}

static void interval_window_unload(Window *window) {
    simple_menu_layer_destroy(s_interval_menu_layer);
    s_interval_menu_layer = NULL;
}

/* ---- Volume child window ---- */

static void rebuild_volume_items(void) {
    for (int i = 0; i < NUM_VOLUMES; i++) {
        s_volume_items[i] = (SimpleMenuItem){
            .title    = VOLUME_TITLES[i],
            .subtitle = (i == s_volume_index) ? "ON" : NULL,
            .callback = volume_select_callback,
        };
    }
}

static void volume_select_callback(int index, void *context) {
    s_volume_index = index;
    persist_write_int(PERSIST_KEY_VOLUME, VOLUMES[index]);
    rebuild_volume_items();
    if (s_volume_menu_layer)
        layer_mark_dirty(simple_menu_layer_get_layer(s_volume_menu_layer));
    play_bell();
}

static void volume_window_load(Window *window) {
    Layer *root = window_get_root_layer(window);
    GRect b = layer_get_bounds(root);
    rebuild_volume_items();
    s_volume_sections[0] = (SimpleMenuSection){
        .title = "Volume", .items = s_volume_items, .num_items = NUM_VOLUMES,
    };
    s_volume_menu_layer = simple_menu_layer_create(b, window, s_volume_sections, 1, NULL);
    simple_menu_layer_set_selected_index(s_volume_menu_layer, s_volume_index, false);
    layer_add_child(root, simple_menu_layer_get_layer(s_volume_menu_layer));
}

static void volume_window_unload(Window *window) {
    simple_menu_layer_destroy(s_volume_menu_layer);
    s_volume_menu_layer = NULL;
}

/* ---- Sound child window ---- */

static void rebuild_sound_items(void) {
    for (int i = 0; i < NUM_SOUNDS; i++) {
        s_sound_items[i] = (SimpleMenuItem){
            .title    = SOUND_TITLES[i],
            .subtitle = (i == s_sound_index) ? "ON" : NULL,
            .callback = sound_select_callback,
        };
    }
}

static void sound_select_callback(int index, void *context) {
    s_sound_index = index;
    persist_write_int(PERSIST_KEY_SOUND, index);
    rebuild_sound_items();
    if (s_sound_menu_layer)
        layer_mark_dirty(simple_menu_layer_get_layer(s_sound_menu_layer));
    play_bell();
}

static void sound_window_load(Window *window) {
    Layer *root = window_get_root_layer(window);
    GRect b = layer_get_bounds(root);
    rebuild_sound_items();
    s_sound_sections[0] = (SimpleMenuSection){
        .title = "Sound", .items = s_sound_items, .num_items = NUM_SOUNDS,
    };
    s_sound_menu_layer = simple_menu_layer_create(b, window, s_sound_sections, 1, NULL);
    simple_menu_layer_set_selected_index(s_sound_menu_layer, s_sound_index, false);
    layer_add_child(root, simple_menu_layer_get_layer(s_sound_menu_layer));
}

static void sound_window_unload(Window *window) {
    simple_menu_layer_destroy(s_sound_menu_layer);
    s_sound_menu_layer = NULL;
}

/* ---- Root window ---- */

static void rebuild_root_items(void) {
    strncpy(s_interval_subtitle, INTERVAL_TITLES[s_interval_index], sizeof(s_interval_subtitle)-1);
    snprintf(s_volume_subtitle, sizeof(s_volume_subtitle), "%d%%", VOLUMES[s_volume_index]);
    strncpy(s_sound_subtitle, SOUND_TITLES[s_sound_index], sizeof(s_sound_subtitle)-1);
    s_root_items[0] = (SimpleMenuItem){
        .title="Interval", .subtitle=s_interval_subtitle, .callback=root_select_callback};
    s_root_items[1] = (SimpleMenuItem){
        .title="Volume", .subtitle=s_volume_subtitle, .callback=root_select_callback};
    s_root_items[2] = (SimpleMenuItem){
        .title="Sound", .subtitle=s_sound_subtitle, .callback=root_select_callback};
}

static void root_select_callback(int index, void *context) {
    if (index == 0)      window_stack_push(s_interval_window, true);
    else if (index == 1) window_stack_push(s_volume_window, true);
    else                 window_stack_push(s_sound_window, true);
}

static void main_window_appear(Window *window) {
    rebuild_root_items();
    if (s_root_menu_layer)
        layer_mark_dirty(simple_menu_layer_get_layer(s_root_menu_layer));
}

static void main_window_load(Window *window) {
    Layer *root = window_get_root_layer(window);
    GRect b = layer_get_bounds(root);
    rebuild_root_items();
    s_root_sections[0] = (SimpleMenuSection){
        .title = "BearBell", .items = s_root_items, .num_items = 3,
    };
    s_root_menu_layer = simple_menu_layer_create(b, window, s_root_sections, 1, NULL);
    layer_add_child(root, simple_menu_layer_get_layer(s_root_menu_layer));
}

static void main_window_unload(Window *window) {
    simple_menu_layer_destroy(s_root_menu_layer);
    s_root_menu_layer = NULL;
}

/* ---- Wakeup handler (fires when wakeup occurs while app is in foreground) ---- */

static void wakeup_handler(WakeupId id, int32_t cookie) {
    play_bell();
    schedule_next_wakeup();
    show_bell_window();
}

/* ---- Init / deinit ---- */

static void init(void) {
    load_settings();

    s_interval_window = window_create();
    window_set_window_handlers(s_interval_window, (WindowHandlers){
        .load = interval_window_load, .unload = interval_window_unload,
    });
    s_volume_window = window_create();
    window_set_window_handlers(s_volume_window, (WindowHandlers){
        .load = volume_window_load, .unload = volume_window_unload,
    });
    s_sound_window = window_create();
    window_set_window_handlers(s_sound_window, (WindowHandlers){
        .load = sound_window_load, .unload = sound_window_unload,
    });
    s_main_window = window_create();
    window_set_window_handlers(s_main_window, (WindowHandlers){
        .load = main_window_load,
        .appear = main_window_appear,
        .unload = main_window_unload,
    });
    window_stack_push(s_main_window, true);
    wakeup_service_subscribe(wakeup_handler);
}

static void deinit(void) {
    if (s_auto_exit_timer) app_timer_cancel(s_auto_exit_timer);
    window_destroy(s_main_window);
    window_destroy(s_interval_window);
    window_destroy(s_volume_window);
    window_destroy(s_sound_window);
}

int main(void) {
    if (launch_reason() == APP_LAUNCH_WAKEUP) {
        load_settings();
        play_bell();
        schedule_next_wakeup();
        show_bell_window();
        wakeup_service_subscribe(wakeup_handler);
        app_event_loop();
        if (s_auto_exit_timer) app_timer_cancel(s_auto_exit_timer);
    } else {
        init();
        if (INTERVALS_MIN[s_interval_index] > 0) {
            WakeupId old = persist_read_int(PERSIST_KEY_WAKEUP_ID);
            if (old <= 0 || !wakeup_query(old, NULL))
                schedule_next_wakeup();
        }
        app_event_loop();
        deinit();
    }
}
