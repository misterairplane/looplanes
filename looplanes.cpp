// looplanes, a level-5 sequencer for the open-field base.
//
// Hold shift on the sequencer page and play: every shifted note is recorded into
// a lane for its pitch, exactly where it was played (nothing is quantised). The
// first take sets the loop: its length, and from it a tempo between 50 and 180
// bpm at which the loop is a quarter bar, a half bar or 1 to 16 whole bars
// (nearest 120). Later takes overdub on that loop: a played pitch replaces what
// its lane's playhead passes over while the take lasts, and a new pitch gets a
// new lane. Each lane has its own speed, offset, trims, mute, pitch and a
// "reset every" length that brings its playhead back to its trim in.
//
// The orange knob's press starts and stops every lane. On the tape screen a key
// played without shift plays the lanes from the top while it is held, transposed
// by the key: the keyboard's lower C at the octave of the first take is the true
// pitch. Shift + T4 commits: from the selected lane's next note, what every lane
// plays is written into it at 1.00x, untrimmed, so that the loop started again
// from the left sounds as it did.
//
// This pack patches nothing. It uses only the base's level-5 sequencer ask and
// level-4 page painting. All timing is in 96-pulse quarter notes (96 ppqn).
//
// Threads: `key` may run on the audio thread, `tick` on the sequencer thread,
// and frame/input on the display/key threads. Shared changes are made inside
// short op1f_mask sections; base note calls are always made outside them.

#include "build_r6e_card.h"

typedef unsigned int u32;
typedef int s32;
typedef unsigned char u8;
typedef unsigned short u16;

extern "C" const Op1fCard op1f_card_looplanes OP1F_NAMED("op1f_card_looplanes");

// ---------------------------------------------------------------------------
// Limits and hardware names

enum { HOSTS = 2, LANES = 24, NOTES_PER_LANE = 64, REC_NOTES = 96, HELD_KEYS = 8 };
enum { FRAME_LEVEL_4 = 40, INPUT_LEVEL_4 = 40, TICK_LEVEL_5 = 32, KEY_LEVEL_5 = 32 };

enum { KNOB_BLUE = 0, KNOB_OCHRE = 1, KNOB_GREY = 2, KNOB_ORANGE = 3, KNOBS = 4 };
enum { KEY_T1 = 6, KEY_T2 = 7, KEY_T3 = 8, KEY_T4 = 9 };
enum { KEY_LEFT = 36, KEY_RIGHT = 37 };
enum { CLICK0 = 54, PRESS0 = 61 };

enum { ASK_SEQUENCER = 0 };
enum { PULSES_QN = 96, BAR_PULSES = 4 * PULSES_QN, SPEED_MIN = 25, SPEED_MAX = 200, SPEED_ONE = 100 };

// The first take's tempo is found between these (bpm in hundredths), as near the
// middle as its length allows. Every length looplanes uses is one of LOOP_BEATS
// (in quarter notes): 1/4, 1/2, 1, 2, 4, 8 or 16 bars. A take is at most
// MOST_BEATS at the slowest tempo: 16 bars at 50 bpm, 77 seconds. The unit's own
// tempo range is 40 to 220, which the bpm knob keeps to.
enum { BPM_LOW = 5000, BPM_MIDDLE = 12000, BPM_HIGH = 18000, MOST_BEATS = 64 };
static const u8 LOOP_BEATS[] = { 1, 2, 4, 8, 16, 32, 64 };
// What the bpm knob may set (hundredths).
enum { BPM_SET_LOW = 4000, BPM_SET_HIGH = 22000 };
// The longest "reset every", in quarter notes (16 bars); a found fit may be this
// far from whole cycles, in 1/256 pulses (3 pulses). A reset is a LOOP_BEATS
// length too: by hand any of them, found only half the loop or a whole number
// of loops (1, 2, 4 ...).
enum { RESET_MOST = 64, RESET_SLACK_Q8 = 3 * 256 };
// The frame's mode on the tape screen, where keys transpose the lanes.
enum { MODE_TAPE = 2, MODE_SEQUENCER = 7 };

// The keyboard key (0 to 23 from the left, F first) that plays the true pitch.
enum { TRUE_PITCH_KEY = 7, MIDI_TRUE_PITCH = 60 };

// Layout of the 480x220 page. Every word is a text part of looplanes.svg (made by
// picture.py, whose numbers must agree with these); lines and notes are painted.
enum {
    STAFF_Y = 44, ROW_H = 14, ROW_VISIBLE = 9,
    STAFF_X = 64, STAFF_W = 366,
    HEAD_LINE_Y = 38, FOOT_Y = 192
};

// The field palette. The notes use a light ochre close to the stock pattern
// sequencer, with eight steps from quiet to loud for velocity.
static const unsigned OCHRE = OP1F_COLOUR(0x8a, 0x65, 0x3c);
static const unsigned GREY = OP1F_COLOUR(0xa2, 0xa4, 0xa6);
static const unsigned LIGHT_GREY = OP1F_COLOUR(0xcd, 0xd0, 0xc2);
static const unsigned DARK_GREY = OP1F_COLOUR(0x37, 0x3d, 0x42);
static const unsigned LINE_GREY = OP1F_COLOUR(0x25, 0x29, 0x2d);
static const unsigned BLACK = OP1F_COLOUR(0, 0, 0);
static const unsigned BAND_GROUND = OP1F_COLOUR(0x10, 0x13, 0x18);   // ll_sel's fill
static const unsigned LIGHT_BLUE = OP1F_COLOUR(0x4c, 0x7d, 0xa8);
static const unsigned RED = OP1F_COLOUR(0xe5, 0x28, 0x17);

static const unsigned NOTE_COLOUR[8] = {
    OP1F_COLOUR(0x66, 0x4a, 0x2c),
    OP1F_COLOUR(0x8a, 0x65, 0x3c),
    OP1F_COLOUR(0xa8, 0x80, 0x4c),
    OP1F_COLOUR(0xc0, 0x98, 0x5e),
    OP1F_COLOUR(0xd0, 0xac, 0x70),
    OP1F_COLOUR(0xdd, 0xbd, 0x86),
    OP1F_COLOUR(0xe8, 0xcb, 0x99),
    OP1F_COLOUR(0xf2, 0xdd, 0xb2)
};

static const char NOTE_NAME[12][3] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

// ---------------------------------------------------------------------------
// Data

struct Note {
    u32 start;       // pulse offset in the lane's own timeline
    u32 length;      // pulses
    u32 session;     // the take that made it, for undo / redo
    u32 gone;        // the take that recorded over it, 0 for none
    u8 velocity;
    u8 held;         // an overdub's note whose key is still down (it grows, and does not sound)
    u8 pad1, pad2;
};

struct Lane {
    u32 id;
    u32 session;
    u32 start;       // trim in point
    u32 end;         // trim out point
    u32 offset;      // whole-lane timing offset, wrapped into [0, loop)
    u32 speed_h;     // speed in hundredths, 25..200
    u32 speed_q8;    // speed in 1/256ths, for the playhead
    volatile s32 pos_q8;
    // An overdub of this lane in the take `punch`: the playhead where the first
    // key of the take went down, the clock count then and the playhead's step.
    u32 punch;
    u32 punch_from_q8;
    u32 punch_count;
    u32 punch_delta;
    // "Reset every": every reset_beats quarter notes (0 for never) of the loop's
    // time the playhead goes back to its trim in. reset_hand: set by hand, else
    // found from the lane's speed and trims. reset_left_q8 counts down to the
    // next reset in 1/256 loop pulses. A commit keeps here the lane's playhead
    // and its next reset at the note the commit waited for.
    s32 reset_left_q8;
    s32 commit_pos_q8;
    s32 commit_left_q8;
    u8 reset_beats;
    u8 reset_hand;
    u8 note;
    u8 active;
    u8 muted;
    u8 count;
    u8 pad0, pad1;
    Note notes[NOTES_PER_LANE];
};

struct Host {
    Lane lanes[LANES];
    u32 lane_count;
    u32 next_id;
    u32 selected_id;
    u32 last_session;
    u32 session_limit;
    s32 octave;         // keyboard octave, counted from the start
    s32 rec_octave;     // the keyboard octave of the first take
    s32 transpose;      // semitones, set by the last key that played the lanes
    u32 loop_len;       // pulses, set by the first take; every lane is this long
    u32 loop_tempo;     // the clock's tempo during the first take (bpm hundredths)
    u32 beats;          // the loop is this many quarter notes at bpm_found
    u32 beat_q8;        // one quarter note of the loop in 1/256 pulses
    u32 kept_beats;     // after a halving: the length whose notes are still kept
    u32 run_q8;         // loop time since the lanes last started, 1/256 pulses
    u32 bpm_found;      // bpm hundredths
    u32 bpm_set;        // bpm hundredths the loops play at
    u32 global_q8;      // every playhead's step, from bpm_set and the clock's tempo
    s32 master_q8;      // a playhead at speed 1, where new lanes of an overdub begin
    u8 running;         // started (orange press, or a take) and not stopped
    u8 held;            // keys held that play the lanes
    u8 commit_wait;     // a commit waits for the selected lane's next note
    u8 commit_ready;    // ... and has met it: the frame writes the lanes
    u8 kill_note;       // a note the tick stops (its number + 1), 0 for none
    u8 pad0, pad1, pad2;
    u32 erase_id;       // shift + T3 held: the lane whose playhead erases, 0 for none
    u32 erase_session;  // the undo step its erasing is
    u32 erased;         // notes it erased
    s32 held_key[HELD_KEYS];
    u8 seq_on[128];
    u8 aud_on[128];
    u8 aud_count[128];
    u32 seq_end[128];
};

struct Rec {
    u32 start;        // first take: pulses from the take's start
    u32 length;
    u32 lane_id;      // overdub: the lane of this pitch, 0 for a new lane
    u32 phase;        // overdub: the lane's (or master) playhead at the key-down, 1/256 pulses
    u32 delta;        // that playhead's step per clock pulse, in 1/256ths
    u32 down;         // the clock count at the key-down
    s32 key;
    u8 note;
    u8 velocity;
    u8 active;
    u32 lstart;       // overdub: where its note went in the lane (the note is written at the key-down)
};

static Host hosts[HOSTS];
static Rec recs[REC_NOTES];
static u8 host_ready[HOSTS];

static void ensure_host(u32 host) {
    if (host >= (u32)HOSTS || host_ready[host]) return;
    host_ready[host] = 1;
    hosts[host].global_q8 = 256;
    hosts[host].bpm_found = BPM_MIDDLE;
    hosts[host].bpm_set = BPM_MIDDLE;
    hosts[host].loop_tempo = BPM_MIDDLE;
}

// Written by `key`; read by the frame.
static volatile u32 rec_count;
static volatile u32 rec_start_count;
static volatile u32 rec_started_ms;
static volatile u32 rec_session;
static volatile u32 rec_host;
static volatile u8 recording;
static volatile u8 rec_first;     // this take makes the loop (no lane is there)
static volatile u8 need_purge;

// Written by `shown`; read by input and frame.
static volatile u8 page_active;
static volatile u8 view_host;
// Written by the frame; read by `key`.
static volatile u8 screen_mode;
// The pack's setting "shift rec" (shift + COM, T1, PACKS): 0 hold (a take lasts
// while shift is held), 1 tap (shift and a key start it, keys without shift
// are recorded too, and the next press of shift ends it).
static volatile u8 rec_tap;
static u8 rec_shift_up;       // tap: shift has come up since the take began
// The setting "auto double": 0 off (the start), 1 an overdub still going at the
// loop's end doubles the loop.
static volatile u8 auto_double;
enum { SHIFT_TAP_MS = 500 };
// Tap: a press of shift alone (nothing else with it) on the page starts an overdub.
static volatile u8 shift_used;   // something was done with shift during this press
static u8 shift_was;             // shift as the last frame saw it
static u8 shift_armed;           // this press may start an overdub when it comes up
static u32 shift_down_ms;

// The base's options (base 32), asked for weakly: an older base runs the pack
// with the setting at its start, hold.
extern "C" int __attribute__((weak)) looplanes_option_of(const Op1fCard* card, unsigned option) asm("op1f_option");

// Written by `tick`; read by `key` and frame.
static volatile u32 now_count[HOSTS];
static volatile u32 now_tempo[HOSTS];

// The frame may not call note helpers. Actions that need hanging notes stopped
// raise this flag; the next tick does the calls under its own thread rules.
static volatile u8 panic_flag[HOSTS];

// Input writes these small words; the frame applies them. This keeps the input
// callback quick on the key thread (and harmless if it is ever called on audio).
static volatile s32 pending_offset;
static volatile s32 pending_speed;
static volatile s32 pending_bpm;
static volatile s32 pending_start;
static volatile s32 pending_end;
static volatile s32 pending_pitch;
static volatile s32 pending_reset;
static volatile s32 pending_select;
static volatile s32 pending_snap;      // the largest coarse speed step this frame, to snap to
static volatile s32 pending_bpm_snap;  // the same for the bpm
static volatile u32 pending_actions;
static volatile u32 pending_host;

enum {
    ACT_CLEAR = 1u << 0,
    ACT_MUTE = 1u << 1,
    ACT_TRIM = 1u << 2,
    ACT_SPEED = 1u << 4,
    ACT_UNDO = 1u << 6,
    ACT_REDO = 1u << 7,
    ACT_RESET_AUTO = 1u << 8,
    ACT_PLAY = 1u << 9,
    ACT_OFFSET_ZERO = 1u << 10,
    ACT_COMMIT = 1u << 11,
    ACT_HALVE = 1u << 12,
    ACT_DOUBLE = 1u << 13,
    ACT_ERASE_ON = 1u << 14,
    ACT_ERASE_OFF = 1u << 15,
};

static struct {
    u32 first[2];      // first visible lane drawn on each host
} ui;

// ---------------------------------------------------------------------------
// Small helpers (no runtime integer division)

static u32 udiv(u32 n, u32 d) {
    if (!d) return 0;
    u32 q = 0, r = 0;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
            q |= 1u << i;
        }
    }
    return q;
}

static u32 clamp_u32(u32 v, u32 lo, u32 hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static s32 abs_s32(s32 v) {
    return v < 0 ? -v : v;
}

static u32 speed_q8(u32 h) {
    return udiv(h * 256u, 100u);
}

static unsigned note_colour(u32 velocity) {
    u32 i = velocity >> 4;
    if (i > 7u) i = 7u;
    return NOTE_COLOUR[i];
}

static u32 wrap_len(s32 v, u32 len) {
    if (!len) return 0;
    while (v < 0) v += (s32)len;
    while ((u32)v >= len) v -= (s32)len;
    return (u32)v;
}

// The longest first take, in clock pulses at `tempo`: MOST_BEATS at BPM_LOW.
static u32 most_take(u32 tempo) {
    return udiv(tempo * (u32)(MOST_BEATS * PULSES_QN), (u32)BPM_LOW);
}

// v mod d, for the frame (not the tick).
static u32 umod(u32 v, u32 d) {
    return d ? v - udiv(v, d) * d : 0u;
}

static u32 effective_start(const Host* h, const Lane* l, const Note* n) {
    return wrap_len((s32)(n->start + l->offset), h->loop_len);
}

// A note past the loop's end (in the half a halving hid) is kept but not live.
// An overdub writes its notes into the lanes as they are played: its take counts
// as there while it runs.
static u32 in_take(const Host* h, u32 session) {
    return recording && !rec_first && session == rec_session && h == &hosts[rec_host & 1u];
}

static u32 session_in(const Host* h, u32 session) {
    return session <= h->session_limit || in_take(h, session);
}

static u32 note_live(const Host* h, const Note* n) {
    if (!session_in(h, n->session)) return 0;
    if (n->start >= h->loop_len) return 0;
    return !(n->gone && session_in(h, n->gone));
}

// A lane is shown only while it has a note to play: one emptied by erasing,
// by an overdub, or by a halving that hid all its notes is gone from the page
// (undo, or a doubling, brings it back; a commit removes it for good).
static u32 lane_shown(const Host* h, const Lane* l) {
    if (!session_in(h, l->session)) return 0;
    if (recording && l->punch && l->punch == rec_session) return 1;   // being overdubbed
    for (u32 n = 0; n < (u32)l->count; ++n)
        if (note_live(h, &l->notes[n])) return 1;
    return 0;
}

static Lane* visible_lane(Host* h, u32 slot) {
    u32 seen = 0;
    for (u32 i = 0; i < h->lane_count; ++i) {
        if (!lane_shown(h, &h->lanes[i])) continue;
        if (seen == slot) return &h->lanes[i];
        ++seen;
    }
    return 0;
}

static u32 visible_count(const Host* h) {
    u32 n = 0;
    for (u32 i = 0; i < h->lane_count; ++i)
        if (lane_shown(h, &h->lanes[i])) ++n;
    return n;
}

static u32 selected_slot(const Host* h) {
    u32 seen = 0;
    for (u32 i = 0; i < h->lane_count; ++i) {
        if (!lane_shown(h, &h->lanes[i])) continue;
        if (h->lanes[i].id == h->selected_id) return seen;
        ++seen;
    }
    return 0;
}

static Lane* selected_lane(Host* h) {
    return visible_lane(h, selected_slot(h));
}

static void select_fallback(Host* h) {
    u32 n = visible_count(h);
    if (!n) {
        h->selected_id = 0;
        return;
    }
    u32 slot = selected_slot(h);
    if (slot >= n) slot = n - 1;
    Lane* l = visible_lane(h, slot);
    h->selected_id = l ? l->id : 0;
}

// The selected lane went (emptied): select the shown lane nearest it in pitch.
static void keep_selection(Host* h) {
    Lane* best = 0;
    u32 best_d = 0x7fffffffu, note = 0, found = 0;
    for (u32 i = 0; i < h->lane_count; ++i) {
        if (h->lanes[i].id != h->selected_id) continue;
        if (lane_shown(h, &h->lanes[i])) return;
        note = h->lanes[i].note;
        found = 1;
    }
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        if (!lane_shown(h, l)) continue;
        if (!found) { best = l; break; }
        u32 d = l->note > note ? l->note - note : note - l->note;
        if (d < best_d) { best_d = d; best = l; }
    }
    if (best) h->selected_id = best->id;
}

static void sort_lanes(Host* h) {
    // High notes on top, like a piano roll. Insertion sort over at most 24.
    for (u32 i = 1; i < h->lane_count; ++i) {
        Lane key = h->lanes[i];
        u32 j = i;
        while (j > 0) {
            Lane* a = &h->lanes[j - 1];
            if (a->note > key.note || (a->note == key.note && a->id < key.id)) break;
            h->lanes[j] = *a;
            --j;
        }
        h->lanes[j] = key;
    }
}

static u32 reset_period(const Host* h, const Lane* l) {
    return (u32)l->reset_beats * h->beat_q8;
}

// Every lane from its trim in, its resets counted from then, and the master
// playhead from 0. Masked.
static void restart_lanes(Host* h) {
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        l->pos_q8 = (s32)(l->start << 8) - 1;
        l->reset_left_q8 = (s32)reset_period(h, l);
    }
    h->master_q8 = -1;
    h->run_q8 = 0;
}

// The playheads' step: bpm_set against the found bpm, and the clock's tempo now
// against its tempo during the first take, so that a loop keeps its speed when
// the tape's tempo changes and moves only with the bpm knob.
static u32 global_step(const Host* h, u32 tempo) {
    if (!h->loop_len || !h->bpm_found || !tempo) return 256u;
    u32 g = udiv(h->bpm_set << 8, h->bpm_found);
    g = udiv(g * h->loop_tempo, tempo);
    return g ? g : 1u;
}

// The first take's tempo and length: of LOOP_BEATS, the count whose tempo lies in
// BPM_LOW..BPM_HIGH and nearest BPM_MIDDLE. A take shorter than a quarter note at
// BPM_HIGH is made one at BPM_HIGH (its length grows to that).
static void find_tempo(Host* h, u32 len, u32 tempo) {
    u32 best_n = 0, best_bpm = 0, best_gap = 0xffffffffu;
    for (u32 i = 0; i < (u32)sizeof LOOP_BEATS; ++i) {
        u32 n = LOOP_BEATS[i];
        u32 bpm = udiv(n * tempo * (u32)PULSES_QN, len);
        if (bpm < (u32)BPM_LOW || bpm > (u32)BPM_HIGH) continue;
        u32 gap = bpm > (u32)BPM_MIDDLE ? bpm - (u32)BPM_MIDDLE : (u32)BPM_MIDDLE - bpm;
        if (gap < best_gap) { best_gap = gap; best_n = n; best_bpm = bpm; }
    }
    if (!best_n) {
        best_n = 1;
        best_bpm = BPM_HIGH;
        len = udiv(tempo * (u32)PULSES_QN, (u32)BPM_HIGH);
    }
    h->loop_len = len;
    h->loop_tempo = tempo;
    h->beats = best_n;
    h->beat_q8 = udiv(len << 8, best_n);
    h->kept_beats = best_n;
    h->bpm_found = best_bpm;
    h->bpm_set = best_bpm;
}

// A lane's own cycle in loop time (1/256 pulses): its trims played at its speed.
static u32 lane_cycle(const Lane* l) {
    return udiv((l->end - l->start) * 25600u, l->speed_h ? l->speed_h : (u32)SPEED_ONE);
}

// The reset that fits a lane: none at its full loop and 1.00x; else the shortest
// of half the loop, the loop, two loops, four ... (up to 16 bars) that holds a
// whole number of its cycles, so that nothing is cut; and if none does, the
// shortest of them that holds one cycle.
static u32 best_reset(const Host* h, const Lane* l) {
    if (!h->beat_q8) return 0;
    if (l->speed_h == (u32)SPEED_ONE && l->start == 0 && l->end == h->loop_len) return 0;
    u32 c = lane_cycle(l);
    if (!c) return 0;
    u32 first = h->beats >> 1 ? h->beats >> 1 : h->beats;
    for (u32 k = first; k <= (u32)RESET_MOST; k <<= 1) {
        u32 t = k * h->beat_q8;
        u32 m = udiv(t + (c >> 1), c);
        if (!m) continue;
        u32 whole = m * c;
        u32 off = whole > t ? whole - t : t - whole;
        if (off <= (u32)RESET_SLACK_Q8) return k;
    }
    for (u32 k = first; k <= (u32)RESET_MOST; k <<= 1)
        if (k * h->beat_q8 + (u32)RESET_SLACK_Q8 >= c) return k;
    return RESET_MOST;
}

// A lane's reset was set: its next reset is counted on the grid from the last
// start. For the frame (it divides). Masked.
static void set_reset(Host* h, Lane* l, u32 beats) {
    if (beats > (u32)RESET_MOST) beats = RESET_MOST;
    if (l->reset_beats == beats) return;
    l->reset_beats = (u8)beats;
    u32 period = reset_period(h, l);
    l->reset_left_q8 = (s32)(period - umod(h->run_q8, period));
}

// After a lane's speed or trims change: a reset not set by hand follows them.
static void refresh_reset(Host* h, Lane* l) {
    if (l->reset_hand) return;
    set_reset(h, l, best_reset(h, l));
}

static void stop_all(u32 host);

// ---------------------------------------------------------------------------
// Recording

static void abort_recording(void) {
    u32 was = op1f_mask();
    recording = 0;
    rec_count = 0;
    need_purge = 0;
    for (u32 hh = 0; hh < (u32)HOSTS; ++hh)
        for (u32 i = 0; i < hosts[hh].lane_count; ++i) hosts[hh].lanes[i].punch = 0;
    op1f_unmask(was);
}

// A new take after undo discards the redo future: lanes and notes of later takes
// go, and so do the marks of later takes on notes they recorded over. Masked.
static void purge_future(Host* h) {
    u32 limit = h->session_limit;
    u32 out = 0;
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        if (l->session > limit) continue;
        u32 k = 0;
        for (u32 n = 0; n < (u32)l->count; ++n) {
            Note note = l->notes[n];
            if (note.session > limit) continue;
            if (note.gone > limit) note.gone = 0;
            l->notes[k++] = note;
        }
        l->count = (u8)k;
        if (out != i) h->lanes[out] = *l;
        ++out;
    }
    h->lane_count = out;
    h->last_session = limit;
}

// Room for a note: a full lane drops the notes recorded over longest ago (their
// undo is lost first).
static Note* new_note(Lane* l) {
    if (l->count < (u8)NOTES_PER_LANE) return &l->notes[l->count++];
    u32 oldest = 0, at = NOTES_PER_LANE;
    for (u32 i = 0; i < (u32)l->count; ++i)
        if (l->notes[i].gone && (at == (u32)NOTES_PER_LANE || l->notes[i].gone < oldest)) {
            oldest = l->notes[i].gone;
            at = i;
        }
    if (at == (u32)NOTES_PER_LANE) return 0;
    for (u32 i = at; i + 1 < (u32)l->count; ++i) l->notes[i] = l->notes[i + 1];
    return &l->notes[l->count - 1];
}

static Lane* make_lane(Host* h, u32 session, u32 note) {
    if (h->lane_count >= (u32)LANES) return 0;
    Lane* lane = &h->lanes[h->lane_count++];
    lane->id = ++h->next_id;
    lane->session = session;
    lane->start = 0;
    lane->end = h->loop_len;
    lane->offset = 0;
    lane->speed_h = SPEED_ONE;
    lane->speed_q8 = 256;
    lane->pos_q8 = h->master_q8;
    lane->punch = 0;
    lane->reset_left_q8 = 0;
    lane->reset_beats = 0;
    lane->reset_hand = 0;
    lane->note = (u8)note;
    lane->active = 1;
    lane->muted = 0;
    lane->count = 0;
    return lane;
}

// Notes the take recorded over: an older note is replaced only where a new note
// of the take covers its onset (held over it), or starts within REPLACE_NEAR
// pulses of it (played on it, a touch early or late). Masked.
enum { REPLACE_NEAR = PULSES_QN / 8 };   // a 32nd note

// The older notes of a lane that the take's note `m` covers are gone (in the take).
static void replace_under(Host* h, Lane* l, const Note* m, u32 session) {
    u32 len = h->loop_len;
    u32 cover = m->length > (u32)REPLACE_NEAR ? m->length : (u32)REPLACE_NEAR;
    for (u32 i = 0; i < (u32)l->count; ++i) {
        Note* n = &l->notes[i];
        if (n->session >= session || !note_live(h, n)) continue;
        u32 after = wrap_len((s32)n->start - (s32)m->start, len);
        u32 before = wrap_len((s32)m->start - (s32)n->start, len);
        if (after < cover || before <= (u32)REPLACE_NEAR) n->gone = session;
    }
}

// The lane note a key of the overdub wrote, 0 if there is none.
static Note* rec_note(Host* h, const Rec* r, Lane** lane) {
    for (u32 k = 0; k < h->lane_count; ++k) {
        Lane* l = &h->lanes[k];
        if (l->id != r->lane_id) continue;
        for (u32 i = 0; i < (u32)l->count; ++i) {
            Note* n = &l->notes[i];
            if (n->session == rec_session && n->held && n->start == r->lstart) {
                if (lane) *lane = l;
                return n;
            }
        }
    }
    return 0;
}

// A key of the overdub comes up (or the take ends with it down): its note is
// done, and replaces what it covers. Masked.
static void rec_note_done(Host* h, const Rec* r, u32 held) {
    Lane* l = 0;
    Note* n = rec_note(h, r, &l);
    if (!n) return;
    u32 plen = udiv(held * r->delta, 256u);
    if (plen > h->loop_len) plen = h->loop_len;
    n->length = plen ? plen : 1u;
    n->held = 0;
    replace_under(h, l, n, rec_session);
}

static void finalise_recording(u32 host) {
    if (!recording) return;
    Host* h = &hosts[host];
    u32 count = rec_count;
    u32 now = now_count[host];
    u32 session = rec_session;

    u32 was = op1f_mask();
    if (!count) {
        // Nothing played (a tap of shift and no notes): no undo step.
        for (u32 k = 0; k < h->lane_count; ++k) h->lanes[k].punch = 0;
        recording = 0;
        need_purge = 0;
        op1f_unmask(was);
        return;
    }
    if (need_purge) {
        purge_future(h);
        need_purge = 0;
    }

    if (!rec_first) {
        for (u32 i = 0; i < count; ++i) {
            const Rec* r = &recs[i];
            if (r->active) rec_note_done(h, r, now > r->down ? now - r->down : 1u);
        }
        u32 first_id = 0;     // the lane last played into stays selected
        for (u32 i = count; i > 0 && !first_id; --i) first_id = recs[i - 1u].lane_id;
        for (u32 k = 0; k < h->lane_count; ++k) h->lanes[k].punch = 0;
        h->last_session = session;
        h->session_limit = session;
        if (first_id) h->selected_id = first_id;
        sort_lanes(h);
        select_fallback(h);
        recording = 0;
        rec_count = 0;
        op1f_unmask(was);
        return;
    }

    u32 len = h->loop_len;
    if (rec_first) {
        len = now > rec_start_count ? now - rec_start_count : 24u;
        if (len < 24u) len = 24u;
        u32 tempo = now_tempo[host] ? now_tempo[host] : (u32)BPM_MIDDLE;
        u32 cap = most_take(tempo);
        if (len > cap) len = cap;
        find_tempo(h, len, tempo);
        len = h->loop_len;
        h->rec_octave = h->octave;
        h->transpose = 0;
        h->master_q8 = 0;
    }

    u32 first_id = 0;
    for (u32 i = 0; i < count; ++i) {
        const Rec* r = &recs[i];
        if (r->note > 127u) continue;
        u32 held = r->active ? (now > r->down ? now - r->down : 1u) : r->length;
        if (!held) held = 1u;
        u32 start, plen;
        Lane* lane = 0;

        if (rec_first) {
            start = r->start;
            if (start >= len) continue;
            plen = held;
            if (start + plen > len) plen = len - start;
            for (u32 k = 0; k < h->lane_count; ++k)
                if (h->lanes[k].session == session && h->lanes[k].note == r->note) { lane = &h->lanes[k]; break; }
            if (!lane) lane = make_lane(h, session, r->note);
        } else {
            if (r->lane_id) {
                for (u32 k = 0; k < h->lane_count; ++k)
                    if (h->lanes[k].id == r->lane_id) { lane = &h->lanes[k]; break; }
            }
            if (!lane) {
                for (u32 k = 0; k < h->lane_count; ++k)
                    if (h->lanes[k].session == session && h->lanes[k].note == r->note) { lane = &h->lanes[k]; break; }
                if (!lane) lane = make_lane(h, session, r->note);
            }
            if (!lane) continue;
            start = wrap_len((s32)(r->phase >> 8) - (s32)lane->offset, len);
            plen = udiv(held * r->delta, 256u);
            if (plen > len) plen = len;
        }
        if (!lane) continue;
        if (!plen) plen = 1u;
        if (!first_id) first_id = lane->id;
        Note* n = new_note(lane);
        if (!n) continue;
        n->start = start;
        n->length = plen;
        n->session = session;
        n->gone = 0;
        n->held = 0;
        n->velocity = r->velocity ? r->velocity : 100u;
    }


    h->last_session = session;
    h->session_limit = session;
    if (first_id) h->selected_id = first_id;
    sort_lanes(h);
    select_fallback(h);
    if (rec_first) {
        restart_lanes(h);
        h->running = 1;
    }
    recording = 0;
    rec_count = 0;
    op1f_unmask(was);
}

// ---------------------------------------------------------------------------
// Note output bookkeeping

static void start_seq_note(u32 host, u32 note, u32 velocity, u32 duration) {
    if (note > 127u || velocity == 0 || velocity > 127u) return;
    u32 was_on;
    u32 was = op1f_mask();
    was_on = hosts[host].seq_on[note];
    hosts[host].seq_on[note] = 1;
    hosts[host].seq_end[note] = now_count[host] + (duration ? duration : 1u);
    op1f_unmask(was);
    if (was_on) op1f_note_off(&op1f_card_looplanes, note, 0);
    if (!hosts[host].aud_on[note])
        op1f_note_on(&op1f_card_looplanes, note, velocity, 0);
}

static void start_aud_note(u32 host, u32 note, u32 velocity) {
    if (note > 127u) return;
    u32 seq_was;
    u32 was = op1f_mask();
    seq_was = hosts[host].seq_on[note];
    hosts[host].seq_on[note] = 0;
    hosts[host].aud_on[note] = 1;
    hosts[host].aud_count[note] = (u8)(hosts[host].aud_count[note] + 1u);
    op1f_unmask(was);
    if (seq_was) op1f_note_off(&op1f_card_looplanes, note, 0);
    if (hosts[host].aud_count[note] == 1)
        op1f_note_on(&op1f_card_looplanes, note, velocity ? velocity : 100u, 0);
}

static void end_aud_note(u32 host, u32 note) {
    if (note > 127u) return;
    u32 gone = 0;
    u32 was = op1f_mask();
    if (hosts[host].aud_count[note]) {
        hosts[host].aud_count[note] = (u8)(hosts[host].aud_count[note] - 1u);
        if (!hosts[host].aud_count[note]) {
            hosts[host].aud_on[note] = 0;
            gone = 1;
        }
    }
    op1f_unmask(was);
    if (gone) op1f_note_off(&op1f_card_looplanes, note, 0);
}

static void stop_all(u32 host) {
    u8 stop[128];
    u32 any = 0;
    u32 was = op1f_mask();
    for (u32 i = 0; i < 128u; ++i) {
        stop[i] = (u8)(hosts[host].seq_on[i] || hosts[host].aud_on[i]);
        if (stop[i]) any = 1;
        hosts[host].seq_on[i] = 0;
        hosts[host].aud_on[i] = 0;
        hosts[host].aud_count[i] = 0;
        hosts[host].seq_end[i] = 0;
    }
    op1f_unmask(was);
    if (!any) return;
    for (u32 i = 0; i < 128u; ++i)
        if (stop[i]) op1f_note_off(&op1f_card_looplanes, i, 0);
}

// Only the sequencer's own notes, so that keys being recorded keep sounding.
static void stop_seq(u32 host) {
    u8 stop[128];
    u32 any = 0;
    u32 was = op1f_mask();
    for (u32 i = 0; i < 128u; ++i) {
        stop[i] = (u8)(hosts[host].seq_on[i] && !hosts[host].aud_on[i]);
        if (stop[i]) any = 1;
        hosts[host].seq_on[i] = 0;
        hosts[host].seq_end[i] = 0;
    }
    op1f_unmask(was);
    if (!any) return;
    for (u32 i = 0; i < 128u; ++i)
        if (stop[i]) op1f_note_off(&op1f_card_looplanes, i, 0);
}

static u32 sounding_note(const Host* h, const Lane* l) {
    s32 n = (s32)l->note + h->transpose;
    if (n < 0 || n > 127) return 999u;
    return (u32)n;
}

static u32 lanes_playing(const Host* h) {
    return (h->running || h->held) && h->loop_len && visible_count(h);
}

// A commit, in the pulse where the selected lane `al` plays its next note
// (`anchor_q8` in its own pulses; `lane_old`: every lane's playhead before this
// pulse, after its reset if it had one). It only notes where each lane's
// playhead and its next reset were at that note, and starts the loop's time
// again there; the frame then writes the lanes (commit_print). In the tick,
// masked.
static void commit_mark(Host* h, const s32* lane_old, u32 al, s32 anchor_q8) {
    u32 global_q8 = h->global_q8;
    Lane* sel = &h->lanes[al];
    s32 dist = anchor_q8 - lane_old[al];
    if (dist <= 0) dist += (s32)((sel->end - sel->start) << 8);
    u32 sdelta = (sel->speed_q8 * global_q8) >> 8;
    if (!sdelta) sdelta = 1;
    u32 t_q8 = udiv((u32)dist << 8, sdelta);        // how far into this pulse the note falls, of 256
    if (t_q8 > 256u) t_q8 = 256u;
    u32 after_q8 = ((256u - t_q8) * global_q8) >> 8; // loop time from the note to the end of this pulse

    for (u32 li = 0; li < h->lane_count; ++li) {
        Lane* l = &h->lanes[li];
        if (!session_in(h, l->session) || l->end <= l->start) continue;
        s32 start_q8 = (s32)(l->start << 8), end_q8 = (s32)(l->end << 8);
        s32 span_q8 = end_q8 - start_q8;
        u32 delta = (l->speed_q8 * global_q8) >> 8;
        s32 a = li == al ? anchor_q8 : lane_old[li] + (s32)((t_q8 * delta) >> 8);
        while (a < start_q8) a += span_q8;
        while (a >= end_q8) a -= span_q8;
        l->commit_pos_q8 = a;
        l->commit_left_q8 = l->reset_left_q8 + (s32)after_q8;
    }
    h->run_q8 = after_q8;
    h->commit_wait = 0;
    h->commit_ready = 1;
}

// What a lane plays from the commit's note for `span_q8` of loop time, written as
// notes at 1.00x from 0 (loop pulses) into `out`. Returns the count; `cut` is
// set when there were more than a lane holds.
static u32 print_lane(const Host* h, const Lane* l, u32 span_q8, Note* out, u32* cut) {
    u32 w_q8 = (l->end - l->start) << 8;
    u32 sp = l->speed_q8 ? l->speed_q8 : 1u;
    if (!w_q8 || !span_q8) return 0;
    u32 cycle = udiv(w_q8 << 8, sp);                 // loop time of one pass through the trims
    if (!cycle) cycle = 1;
    u32 count = 0;
    u32 last = (span_q8 >> 8) ? (span_q8 >> 8) - 1u : 0u;
    u32 period = reset_period(h, l);
    // Stretches between resets: from the note to the lane's next reset, then
    // from each reset (at the trim in) to the next, to the end.
    u32 t0 = 0;
    s32 p = l->commit_pos_q8;
    u32 next = (period && l->commit_left_q8 > 0) ? (u32)l->commit_left_q8 : 0xffffffffu;
    while (t0 < span_q8) {
        u32 t_end = next < span_q8 ? next : span_q8;
        for (u32 base = t0; base < t_end; base += cycle) {
            for (u32 ni = 0; ni < (u32)l->count; ++ni) {
                const Note* n = &l->notes[ni];
                if (!note_live(h, n)) continue;
                u32 s = effective_start(h, l, n);
                if (s < l->start || s >= l->end) continue;
                u32 d = wrap_len((s32)(s << 8) - p, w_q8);
                if (d + 128u > w_q8) d = 0;          // played with the note itself, not a pass later
                u32 t = base + udiv(d << 8, sp);
                // Within half a pulse of the end it is the next stretch's first
                // note (or the next loop's), written there: not twice.
                if (t + 128u >= t_end) continue;
                if (count >= (u32)NOTES_PER_LANE) {
                    *cut = 1;
                    return count;
                }
                Note* o = &out[count++];
                u32 at = (t + 128u) >> 8;
                o->start = at > last ? last : at;
                o->length = udiv(n->length << 8, sp);
                if (!o->length) o->length = 1;
                o->session = 1;
                o->gone = 0;
                o->velocity = n->velocity;
            }
        }
        if (next >= span_q8) break;
        t0 = next;
        p = (s32)(l->start << 8);
        next += period;
    }
    return count;
}

static volatile u8 commit_cut;      // the last commit had more notes than a lane holds

// After a commit: lanes of the same pitch (a lane moved onto another's pitch) are
// made one, its notes together, a note at the same pulse kept once (the louder,
// the longer). A muted lane joins only a muted one, so nothing new is heard.
// Masked.
static void merge_same_pitch(Host* h) {
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* a = &h->lanes[i];
        u32 j = i + 1;
        while (j < h->lane_count) {
            Lane* b = &h->lanes[j];
            if (b->note != a->note || b->muted != a->muted) {
                ++j;
                continue;
            }
            for (u32 k = 0; k < (u32)b->count; ++k) {
                const Note* n = &b->notes[k];
                Note* same = 0;
                for (u32 m = 0; m < (u32)a->count; ++m) {
                    u32 d = a->notes[m].start > n->start ? a->notes[m].start - n->start : n->start - a->notes[m].start;
                    if (d <= 1u) { same = &a->notes[m]; break; }
                }
                if (same) {
                    if (n->velocity > same->velocity) same->velocity = n->velocity;
                    if (n->length > same->length) same->length = n->length;
                } else if (a->count < (u8)NOTES_PER_LANE) {
                    a->notes[a->count++] = *n;
                } else {
                    commit_cut = 1;
                }
            }
            if (h->selected_id == b->id) h->selected_id = a->id;
            for (u32 m = j; m + 1 < h->lane_count; ++m) h->lanes[m] = h->lanes[m + 1];
            --h->lane_count;
        }
    }
}

static Note print_buf[LANES][NOTES_PER_LANE];
static u8 print_count[LANES];
// The commit, written: every lane gets what it plays from the note, at 1.00x, no
// offset, untrimmed, no reset, over exactly the loop, so that every lane starts
// together each time round. The loop doubles once (not past 16 bars) when a
// lane's own repeat (its reset every) is longer than the loop; it never grows
// more. What a halving hid is let go. The lanes then go on from where the
// loop's time is now, so nothing is heard to change. Undo starts again here.
// For the frame.
static void commit_print(u32 host) {
    Host* h = &hosts[host];
    u32 was = op1f_mask();
    h->commit_ready = 0;
    if (h->session_limit < h->last_session) purge_future(h);
    op1f_unmask(was);

    u32 beats = h->beats;
    u32 longer = 0;
    for (u32 i = 0; i < h->lane_count; ++i)
        if (h->lanes[i].reset_beats > beats) longer = 1;
    if (longer && (beats << 1) <= (u32)MOST_BEATS) beats <<= 1;
    u32 len = beats == h->beats ? h->loop_len : (beats * h->beat_q8 + 128u) >> 8;
    u32 cut = 0;
    for (u32 i = 0; i < h->lane_count; ++i)
        print_count[i] = (u8)print_lane(h, &h->lanes[i], len << 8, print_buf[i], &cut);

    was = op1f_mask();
    u32 e = h->run_q8;
    u32 into = umod(e, len << 8);
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        for (u32 k = 0; k < (u32)print_count[i]; ++k) l->notes[k] = print_buf[i][k];
        l->count = print_count[i];
        l->session = 1;
        l->start = 0;
        l->end = len;
        l->offset = 0;
        l->speed_h = SPEED_ONE;
        l->speed_q8 = 256;
        l->punch = 0;
        l->reset_beats = 0;
        l->reset_hand = 0;
        l->reset_left_q8 = 0;
        l->pos_q8 = (s32)into;
    }
    h->loop_len = len;
    h->beats = beats;
    h->kept_beats = beats;
    h->master_q8 = (s32)into;
    h->last_session = 1;
    h->session_limit = 1;
    merge_same_pitch(h);
    {
        u32 out = 0;
        for (u32 i = 0; i < h->lane_count; ++i)
            if (h->lanes[i].count) h->lanes[out++] = h->lanes[i];
        h->lane_count = out;
    }
    keep_selection(h);
    commit_cut = (u8)cut;
    op1f_unmask(was);
}

// ---------------------------------------------------------------------------
// The sequencer's callbacks

extern "C" void looplanes_shown(unsigned where, unsigned how) OP1F_NAMED("looplanes_shown");
extern "C" void looplanes_shown(unsigned where, unsigned how) {
    u8 up = (how & (unsigned)OP1F_SHOWN_UP) ? 1u : 0u;
    page_active = up;
    if (up) view_host = (u8)(where & 1u);
}

extern "C" int looplanes_playing(unsigned host) OP1F_NAMED("looplanes_playing");
extern "C" int looplanes_playing(unsigned host) {
    if (host >= (unsigned)HOSTS) return 1;
    return lanes_playing(&hosts[host]) ? 1 : 0;
}

extern "C" void looplanes_run(unsigned host, unsigned how) OP1F_NAMED("looplanes_run");
extern "C" void looplanes_run(unsigned host, unsigned how) {
    if (host >= (unsigned)HOSTS) return;
    ensure_host(host);
    stop_all(host);
    u32 was = op1f_mask();
    hosts[host].held = 0;
    restart_lanes(&hosts[host]);
    op1f_unmask(was);
    if (how == (unsigned)OP1F_RUN_STOP && recording) abort_recording();
}

extern "C" int looplanes_octave(unsigned host, int steps) OP1F_NAMED("looplanes_octave");
extern "C" int looplanes_octave(unsigned host, int steps) {
    if (host >= (unsigned)HOSTS) return 0;
    ensure_host(host);
    u32 was = op1f_mask();
    s32 v = hosts[host].octave + steps;
    if (v < -8) v = -8;
    if (v > 8) v = 8;
    hosts[host].octave = v;
    op1f_unmask(was);
    return 1;
}

static void start_take(u32 host, u32 ms) {
    Host* h = &hosts[host];
    recording = 1;
    rec_host = host;
    rec_start_count = now_count[host];
    rec_started_ms = ms;
    rec_session = h->last_session + 1u;
    rec_count = 0;
    need_purge = 1;
    // With no lane on the page (the prompt shows) a take starts afresh: it makes
    // the loop, and lanes kept only for undo (all their notes erased) go.
    rec_first = (visible_count(h) && h->loop_len) ? 0u : 1u;
    if (rec_first && h->lane_count) {
        h->lane_count = 0;
        h->last_session = 0;
        h->session_limit = 0;
        h->selected_id = 0;
        rec_session = 1;
    }
    // An overdub plays the loop while it records; a stopped loop starts.
    if (!rec_first && !h->running && !h->held) {
        restart_lanes(h);
        h->running = 1;
    }
}

static void add_rec_note(u32 host, s32 key, u32 note, u32 velocity) {
    Host* h = &hosts[host];
    if (rec_count >= (u32)REC_NOTES || note > 127u) return;
    Rec* r = &recs[rec_count++];
    u32 now = now_count[host];
    r->start = now - rec_start_count;
    r->length = 0;
    r->lane_id = 0;
    r->phase = h->master_q8 < 0 ? 0u : (u32)h->master_q8;
    r->delta = h->global_q8 ? h->global_q8 : 256u;
    r->down = now;
    r->key = key;
    r->note = (u8)note;
    r->velocity = (u8)(velocity ? velocity : 100u);
    r->active = 1;
    if (rec_first) return;
    if (need_purge) {
        // The take's first note: a redo future goes now, not at an empty take.
        purge_future(h);
        need_purge = 0;
        rec_session = h->last_session + 1u;
    }
    Lane* found = 0;
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        if (!session_in(h, l->session) || l->note != note) continue;
        if (!lane_shown(h, l) && l->punch != rec_session) {
            // An empty (gone) lane comes back as a new one would be.
            l->muted = 0;
            l->speed_h = SPEED_ONE;
            l->speed_q8 = 256;
            l->offset = 0;
            l->reset_beats = 0;
            l->reset_hand = 0;
        }
        u32 delta = (l->speed_q8 * h->global_q8) >> 8;
        if (!delta) delta = 1u;
        u32 pos = l->pos_q8 < 0 ? 0u : (u32)l->pos_q8;
        r->lane_id = l->id;
        r->phase = pos;
        r->delta = delta;
        if (l->punch != rec_session) {
            l->punch = rec_session;
            l->punch_from_q8 = pos;
            l->punch_count = now;
            l->punch_delta = delta;
            // An overdubbed lane plays the whole loop again.
            l->start = 0;
            l->end = h->loop_len;
            refresh_reset(h, l);
        }
        found = l;
        break;
    }
    if (!found) {
        // A new pitch: a new lane, placed where the loop is.
        found = make_lane(h, rec_session, note);
        if (!found) return;
        found->punch = rec_session;
        r->lane_id = found->id;
        r->phase = h->master_q8 < 0 ? 0u : (u32)h->master_q8;
        r->delta = h->global_q8 ? h->global_q8 : 256u;
        refresh_reset(h, found);
        sort_lanes(h);
        for (u32 i = 0; i < h->lane_count; ++i)
            if (h->lanes[i].id == r->lane_id) { found = &h->lanes[i]; break; }
    }
    // The selection follows the overdub, so the page scrolls to where you play.
    h->selected_id = found->id;
    Note* n = new_note(found);
    if (!n) return;
    r->lstart = wrap_len((s32)(r->phase >> 8) - (s32)found->offset, h->loop_len);
    n->start = r->lstart;
    n->length = 1;
    n->session = rec_session;
    n->gone = 0;
    n->velocity = r->velocity;
    n->held = 1;
}

// A key without shift on the tape screen plays the lanes from the top, transposed,
// while it is held.
static u32 play_key(u32 host, const Op1fKey* e) {
    Host* h = &hosts[host];
    s32 t;
    if (e->from == (u32)OP1F_FROM_MIDI) t = (s32)e->note - (s32)MIDI_TRUE_PITCH;
    else t = e->key - (s32)TRUE_PITCH_KEY + 12 * (h->octave - h->rec_octave);
    u32 was = op1f_mask();
    if (h->held >= (u8)HELD_KEYS) {
        op1f_unmask(was);
        return 1;
    }
    h->held_key[h->held++] = e->key;
    h->transpose = t;
    restart_lanes(h);
    op1f_unmask(was);
    stop_seq(host);
    return 1;
}

static u32 release_key(u32 host, s32 key) {
    Host* h = &hosts[host];
    u32 found = 0, last = 0;
    u32 was = op1f_mask();
    for (u32 i = 0; i < (u32)h->held; ++i) {
        if (h->held_key[i] != key) continue;
        h->held_key[i] = h->held_key[h->held - 1u];
        --h->held;
        found = 1;
        last = h->held == 0 && !h->running;
        break;
    }
    op1f_unmask(was);
    if (last) stop_seq(host);
    return found;
}

extern "C" int looplanes_key(const Op1fKey* e) OP1F_NAMED("looplanes_key");
extern "C" int looplanes_key(const Op1fKey* e) {
    if (e->bytes < (u32)KEY_LEVEL_5 || e->host >= (u32)HOSTS) return 0;
    u32 host = e->host;
    ensure_host(host);
    Host* h = &hosts[host];

    if (e->what == (u32)OP1F_UP) {
        if (release_key(host, e->key)) return 1;
        u32 stop_note = e->note;
        if (recording && rec_host == host) {
            u32 was = op1f_mask();
            for (u32 i = rec_count; i > 0; --i) {
                Rec* r = &recs[i - 1u];
                if (r->active && r->key == e->key) {
                    u32 now = now_count[host];
                    r->length = now > r->down ? now - r->down : 1u;
                    r->active = 0;
                    if (!rec_first) rec_note_done(h, r, r->length);
                    stop_note = r->note;
                    break;
                }
            }
            op1f_unmask(was);
        }
        end_aud_note(host, stop_note);
        return 1;
    }

    if (e->what != (u32)OP1F_DOWN) return 0;
    if (e->note > 127u || e->velocity == 0 || e->velocity > 127u) return 0;

    // Tap: once a take runs, keys on the page are recorded without shift too.
    u32 tap_take = rec_tap && recording && rec_host == host && page_active;
    if (!e->shift && !tap_take) {
        // Keys play the lanes on every screen but the sequencer page, where
        // they play the instrument as usual (to try ideas over the loop), as
        // they do everywhere while nothing is recorded.
        if (screen_mode == (u8)MODE_SEQUENCER) return 0;
        if (recording || !h->loop_len || !visible_count(h)) return 0;
        return (int)play_key(host, e);
    }
    if (!page_active) return 0;
    if (e->shift) shift_used = 1;

    u32 was = op1f_mask();
    if (!recording) start_take(host, op1f_ms());
    add_rec_note(host, e->key, e->note, e->velocity);
    op1f_unmask(was);

    start_aud_note(host, e->note, e->velocity);
    return 1;
}

// A key of the take is down on this lane now.
static u32 held_on(u32 lane_id) {
    for (u32 i = 0; i < rec_count; ++i)
        if (recs[i].active && recs[i].lane_id == lane_id) return 1;
    return 0;
}

// One clock pulse. The playhead of each lane advances by its own speed times
// the global step; notes whose onset falls in that window sound.
extern "C" void looplanes_tick(const Op1fTick* now) OP1F_NAMED("looplanes_tick");
extern "C" void looplanes_tick(const Op1fTick* now) {
    if (now->bytes < (u32)TICK_LEVEL_5 || now->host >= (u32)HOSTS) return;
    u32 host = now->host;
    ensure_host(host);
    Host* h = &hosts[host];
    now_count[host] = now->count;
    now_tempo[host] = now->tempo;
    h->global_q8 = global_step(h, now->tempo);

    if (panic_flag[host]) {
        panic_flag[host] = 0;
        stop_seq(host);
    }
    if (h->kill_note) {
        u32 k = (u32)h->kill_note - 1u;
        u32 off = 0;
        u32 w = op1f_mask();
        h->kill_note = 0;
        if (k < 128u && h->seq_on[k] && !h->aud_on[k]) {
            h->seq_on[k] = 0;
            h->seq_end[k] = 0;
            off = 1;
        }
        op1f_unmask(w);
        if (off) op1f_note_off(&op1f_card_looplanes, k, 0);
    }

    // Stop sequencer notes whose pulse length has elapsed.
    u8 stop[16];
    u32 stops = 0;
    u32 was = op1f_mask();
    for (u32 i = 0; i < 128u && stops < 16u; ++i) {
        if (h->seq_on[i] && now->count >= h->seq_end[i]) {
            h->seq_on[i] = 0;
            h->seq_end[i] = 0;
            if (!h->aud_on[i]) stop[stops++] = (u8)i;
        }
    }
    op1f_unmask(was);
    for (u32 i = 0; i < stops; ++i) op1f_note_off(&op1f_card_looplanes, stop[i], 0);

    if (!lanes_playing(h)) return;

    struct Trigger { u8 note, velocity; u32 length, speed; };
    Trigger trig[16];
    u32 ntrig = 0;

    was = op1f_mask();
    u32 global_q8 = h->global_q8;
    u32 loop_q8 = h->loop_len << 8;
    s32 m = h->master_q8 + (s32)global_q8;
    while (m >= (s32)loop_q8) m -= (s32)loop_q8;
    h->master_q8 = m;
    h->run_q8 += global_q8;
    u32 punching = recording && rec_host == host;
    // A commit waits for a note of the selected lane: where it falls in this pulse.
    u32 want_commit = h->commit_wait && !h->commit_ready && !punching;
    s32 anchor_q8 = 0;
    u32 anchor_found = 0, anchor_lane = 0;
    s32 lane_old[LANES];
    for (u32 li = 0; li < h->lane_count; ++li) {
        Lane* l = &h->lanes[li];
        lane_old[li] = l->pos_q8;
        if (!session_in(h, l->session)) continue;
        if (l->end <= l->start) continue;

        s32 start_q8s = (s32)(l->start << 8), end_q8s = (s32)(l->end << 8);
        s32 span = end_q8s - start_q8s;
        s32 old = l->pos_q8;
        if (old < start_q8s || old >= end_q8s) old = start_q8s - 1;
        u32 delta = (l->speed_q8 * global_q8) >> 8;
        if (!delta) delta = 1;
        // "Reset every": the playhead goes back to its trim in on the lane's grid.
        if (l->reset_beats) {
            l->reset_left_q8 -= (s32)global_q8;
            if (l->reset_left_q8 <= 0) {
                l->reset_left_q8 += (s32)reset_period(h, l);
                if (l->reset_left_q8 <= 0) l->reset_left_q8 = (s32)reset_period(h, l);
                old = start_q8s - 1;
            }
        }
        lane_old[li] = old;
        s32 pos = old + (s32)delta;
        while (pos >= end_q8s) pos -= span;
        l->pos_q8 = pos;
        u32 erasing = h->erase_id && l->id == h->erase_id;
        u32 silent = !l->active || l->muted;
        // A muted lane plays nothing, but its playhead still erases (shift + T3).
        if (silent && !erasing) continue;
        // An overdub silences the lane's older notes only while a key of its
        // pitch is held (those notes are being replaced).
        u32 overdub = punching && l->punch == rec_session && held_on(l->id);
        u32 is_selected = want_commit && l->id == h->selected_id;

        for (u32 ni = 0; ni < (u32)l->count; ++ni) {
            Note* n = &l->notes[ni];
            if (!note_live(h, n) || n->held) continue;
            // What the playhead passes under a held key is being replaced.
            if (overdub && n->session < rec_session) continue;
            u32 s = effective_start(h, l, n);
            if (s < l->start || s >= l->end) continue;
            s32 sq = (s32)(s << 8);
            u8 cross = 0;
            if (pos >= old) {
                if (sq > old && sq <= pos) cross = 1;
            } else {
                if ((sq > old && sq < end_q8s) || (sq >= start_q8s && sq <= pos)) cross = 1;
            }
            if (!cross) continue;
            if (erasing) {
                // Erased as the playhead reads it (undone as one step).
                n->gone = h->erase_session;
                ++h->erased;
                continue;
            }
            u32 note = sounding_note(h, l);
            if (note > 127u) continue;
            if (is_selected && !anchor_found) {
                anchor_found = 1;
                anchor_lane = li;
                anchor_q8 = sq;
            }
            if (ntrig >= 16u) continue;
            trig[ntrig].note = (u8)note;
            trig[ntrig].velocity = n->velocity;
            trig[ntrig].length = n->length;
            trig[ntrig].speed = delta;
            ++ntrig;
        }
    }
    if (anchor_found) commit_mark(h, lane_old, anchor_lane, anchor_q8);
    op1f_unmask(was);

    // A note's length is in lane pulses; at the lane's step it lasts this many ticks.
    for (u32 i = 0; i < ntrig; ++i) {
        if (h->aud_on[trig[i].note]) continue;
        u32 dur = udiv(trig[i].length * 256u, trig[i].speed);
        if (!dur) dur = 1;
        start_seq_note(host, trig[i].note, trig[i].velocity, dur);
    }
}

// ---------------------------------------------------------------------------
// Input. Everything here is a small word write; the frame does the work.

// Knob curves. Turned at an ordinary pace a knob moves its finest step (0.01x
// speed, one pulse of offset or trim, 0.1 bpm) for every detent; only a quick
// spin takes bigger steps. The pace is the time between detents of the same
// knob, averaged over the last few (each new gap counts a half), so one quick
// detent never jumps; turning back the other way starts fine again. Each row is
// {average gap at least ms, step}: the first row the pace is not below wins.
struct Curve { u16 ms; u16 step; };
enum { CURVE_ROWS = 5 };
//                                       ordinary                     quick spin
static const Curve SPEED_CURVE[CURVE_ROWS] = { {40, 1}, {25, 2}, {16, 5}, {10, 10}, {0, 25} };    // hundredths
static const Curve PULSE_CURVE[CURVE_ROWS] = { {40, 1}, {25, 2}, {16, 4}, {10, 8}, {0, 16} };     // pulses
static const Curve BPM_CURVE[CURVE_ROWS] = { {40, 10}, {25, 20}, {16, 50}, {10, 100}, {0, 500} }; // bpm hundredths

static u32 last_turn_ms[KNOBS];
static s32 last_turn_dir[KNOBS];
static u32 turn_pace[KNOBS];      // averaged ms between detents

static u32 curve_step(const Curve* c, u32 dt) {
    for (u32 i = 0; i < (u32)CURVE_ROWS; ++i)
        if (dt >= c[i].ms) return c[i].step;
    return c[CURVE_ROWS - 1].step;
}

enum { TURN_OFFSET, TURN_SPEED, TURN_START, TURN_END, TURN_BPM, TURN_PITCH, TURN_SELECT, TURN_RESET };
enum { CURVE_ONE, CURVE_SPEED, CURVE_PULSE, CURVE_BPM };

static void add_pending(u32 what, s32 amount) {
    switch (what) {
    case TURN_OFFSET: pending_offset = pending_offset + amount; break;
    case TURN_SPEED: pending_speed = pending_speed + amount; break;
    case TURN_START: pending_start = pending_start + amount; break;
    case TURN_END: pending_end = pending_end + amount; break;
    case TURN_BPM: pending_bpm = pending_bpm + amount; break;
    case TURN_PITCH: pending_pitch = pending_pitch + amount; break;
    case TURN_RESET: pending_reset = pending_reset + amount; break;
    case TURN_SELECT: pending_select = pending_select + amount; break;
    default: break;
    }
}

static void knob_turn(const Op1fInput* e, u32 what, u32 curve) {
    u32 knob = e->key < (u32)KNOBS ? e->key : 0u;
    s32 dir = e->turn >= 0 ? 1 : -1;
    u32 detents = (u32)abs_s32(e->turn) >> 10;
    if (!detents) detents = 1;
    u32 now = op1f_ms();
    u32 gap = now - last_turn_ms[knob];
    if (detents > 1u) gap = udiv(gap, detents);          // several detents at once: a quick turn
    if (gap > 200u) gap = 200u;                            // anything slower is simply slow
    if (last_turn_dir[knob] != dir) turn_pace[knob] = 200u;
    else turn_pace[knob] = (turn_pace[knob] + gap) >> 1;
    u32 dt = turn_pace[knob];
    last_turn_ms[knob] = now;
    last_turn_dir[knob] = dir;
    u32 step = 1;
    if (curve == (u32)CURVE_SPEED) step = curve_step(SPEED_CURVE, dt);
    else if (curve == (u32)CURVE_PULSE) step = curve_step(PULSE_CURVE, dt);
    else if (curve == (u32)CURVE_BPM) step = curve_step(BPM_CURVE, dt);
    add_pending(what, dir * (s32)(detents * step));
    // A coarse step lands on its own grid (1.25x, 120.0 bpm ...).
    if (curve == (u32)CURVE_SPEED && step > 1u && step > (u32)pending_snap) pending_snap = (s32)step;
    if (curve == (u32)CURVE_BPM && step > 10u && step > (u32)pending_bpm_snap) pending_bpm_snap = (s32)step;
    pending_host = view_host;
}

extern "C" int looplanes_input(const Op1fInput* e) OP1F_NAMED("looplanes_input");
extern "C" int looplanes_input(const Op1fInput* e) {
    if (e->bytes < (u32)INPUT_LEVEL_4) return 0;
    if (e->what == (u32)OP1F_UP) {
        // The end of an erase (shift + T3 held), with shift or without.
        if (e->key == (u32)KEY_T3) pending_actions |= ACT_ERASE_OFF;
        return 1;
    }
    if (!e->mine) return 0;
    if (e->shift || e->what == (u32)OP1F_DOWN_SHIFT) shift_used = 1;

    if (e->what == (u32)OP1F_DOWN || e->what == (u32)OP1F_DOWN_SHIFT) {
        u32 shifted = e->shift || e->what == (u32)OP1F_DOWN_SHIFT;
        // T1-T4 are the page's own tools; they never leave the sequencer page.
        // With shift they are a second layer: halve, double, erase, commit.
        if (e->key >= (u32)KEY_T1 && e->key <= (u32)KEY_T4) {
            pending_host = view_host;
            if (shifted) {
                if (e->key == (u32)KEY_T1) pending_actions |= ACT_HALVE;
                else if (e->key == (u32)KEY_T2) pending_actions |= ACT_DOUBLE;
                else if (e->key == (u32)KEY_T3) pending_actions |= ACT_ERASE_ON;
                else if (e->key == (u32)KEY_T4) pending_actions |= ACT_COMMIT;
            } else if (e->key == (u32)KEY_T1) pending_actions |= ACT_CLEAR;
            else if (e->key == (u32)KEY_T2) pending_actions |= ACT_MUTE;
            else if (e->key == (u32)KEY_T3) pending_actions |= ACT_TRIM;
            else pending_actions |= ACT_SPEED;
            return 1;
        }
        if (e->key >= (u32)PRESS0 && e->key < (u32)(PRESS0 + KNOBS)) {
            u32 k = e->key - (u32)PRESS0;
            pending_host = view_host;
            if (k == (u32)KNOB_BLUE) pending_actions |= ACT_RESET_AUTO;
            else if (k == (u32)KNOB_OCHRE) pending_actions |= ACT_OFFSET_ZERO;
            else if (k == (u32)KNOB_ORANGE) pending_actions |= ACT_PLAY;
            return 1;
        }
        if (e->key == (u32)KEY_RIGHT && shifted) {
            pending_host = view_host;
            pending_actions |= ACT_REDO;
            return 1;
        }
        if (e->key == (u32)KEY_LEFT && shifted) {
            pending_host = view_host;
            pending_actions |= ACT_UNDO;
            return 1;
        }
    }

    if (e->key >= (u32)CLICK0 && e->key < (u32)(CLICK0 + KNOBS)) return 1;

    if (e->what == (u32)OP1F_TURN) {
        if (e->key >= (u32)KNOBS) return 0;
        pending_host = view_host;
        if (e->shift) {
            if (e->key == (u32)KNOB_BLUE) knob_turn(e, TURN_START, CURVE_PULSE);
            else if (e->key == (u32)KNOB_OCHRE) knob_turn(e, TURN_END, CURVE_PULSE);
            else if (e->key == (u32)KNOB_GREY) knob_turn(e, TURN_PITCH, CURVE_ONE);
            else if (e->key == (u32)KNOB_ORANGE) knob_turn(e, TURN_BPM, CURVE_BPM);
        } else {
            if (e->key == (u32)KNOB_OCHRE) knob_turn(e, TURN_OFFSET, CURVE_PULSE);
            else if (e->key == (u32)KNOB_ORANGE) knob_turn(e, TURN_SPEED, CURVE_SPEED);
            else if (e->key == (u32)KNOB_GREY) knob_turn(e, TURN_SELECT, CURVE_ONE);
            else if (e->key == (u32)KNOB_BLUE) knob_turn(e, TURN_RESET, CURVE_ONE);
        }
        return 1;
    }

    return 0;
}

// ---------------------------------------------------------------------------
// The page: looplanes.svg holds every word as a text part (the unit's own
// letters); the frame sets those texts and paints lines and notes over them.

static void* doc;          // looplanes.svg, or 0 when it could not be made
static void* sel_part;     // the selected lane's band
static u8 doc_asked;
static u8 stood;           // the stand-in page has been set
static s32 sel_moved = -2;   // -2: not yet placed, so the first call hides or moves it

static u32 put_text(char* out, u32 at, u32 room, const char* text) {
    while (*text && at + 1 < room) out[at++] = *text++;
    out[at] = 0;
    return at;
}

static u32 put_u32(char* out, u32 at, u32 room, u32 v, u32 digits) {
    char tmp[12];
    u32 n = 0;
    if (!digits) digits = 1;
    while (v && n < 12u) {
        u32 d = udiv(v, 10u);
        tmp[n++] = (char)('0' + (v - d * 10u));
        v = d;
    }
    while (n < digits && n < 12u) tmp[n++] = '0';
    if (!n) tmp[n++] = '0';
    while (n && at + 1 < room) out[at++] = tmp[--n];
    out[at] = 0;
    return at;
}

static u32 put_speed(char* out, u32 at, u32 room, u32 h) {
    u32 whole = udiv(h, 100u);
    u32 frac = h - whole * 100u;
    at = put_u32(out, at, room, whole, 1);
    if (at + 1 < room) out[at++] = '.';
    at = put_u32(out, at, room, frac, 2);
    return at;
}

// A bpm in hundredths, shown to a tenth.
static u32 put_bpm(char* out, u32 at, u32 room, u32 h) {
    u32 tenths = udiv(h + 5u, 10u);
    u32 whole = udiv(tenths, 10u);
    at = put_u32(out, at, room, whole, 1);
    if (at + 1 < room) out[at++] = '.';
    at = put_u32(out, at, room, tenths - whole * 10u, 1);
    return at;
}

static u32 put_signed(char* out, u32 at, u32 room, s32 v) {
    at = put_text(out, at, room, v < 0 ? "-" : "+");
    return put_u32(out, at, room, (u32)abs_s32(v), 1);
}

// A length in quarter notes as bars: 1/4, 1/2, 3/4, 1, 1 1/4 ... 16.
static u32 put_beats(char* out, u32 at, u32 room, u32 beats) {
    static const char* const QUARTER[4] = { "", "1/4", "1/2", "3/4" };
    u32 whole = beats >> 2, part = beats & 3u;
    if (whole) at = put_u32(out, at, room, whole, 1);
    if (whole && part) at = put_text(out, at, room, " ");
    if (part) at = put_text(out, at, room, QUARTER[part]);
    return at;
}

static void note_title(char* out, u32 note) {
    u32 at = 0;
    u32 oct = udiv(note, 12u);
    u32 idx = note - oct * 12u;
    at = put_text(out, at, 24, NOTE_NAME[idx]);
    if (oct) at = put_u32(out, at, 24, oct - 1u, 1);
    else at = put_text(out, at, 24, "-1");
    out[at] = 0;
}

// Texts are set through the firmware, which finds the part by name at every
// call; that costs milliseconds a frame for sixty parts. So each part's last
// text is kept here and the firmware is asked only when it changes.
enum { TEXT_SLOTS = 72, TEXT_ROOM = 40 };
static char text_name[TEXT_SLOTS][8];
static char text_last[TEXT_SLOTS][TEXT_ROOM];
static u8 text_used;

static u32 same(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static void say_one(const char* name, const char* text, unsigned align) {
    if (!doc) return;
    u32 slot = TEXT_SLOTS;
    for (u32 i = 0; i < (u32)text_used; ++i)
        if (same(text_name[i], name)) { slot = i; break; }
    if (slot < (u32)TEXT_SLOTS && same(text_last[slot], text)) return;
    if (!op1f_text_set(doc, name, text, 0, align)) return;
    if (slot == (u32)TEXT_SLOTS) {
        if (text_used >= (u8)TEXT_SLOTS) return;
        slot = text_used++;
        put_text(text_name[slot], 0, sizeof text_name[slot], name);
    }
    // A text too long for the slot is never matched again, so it is re-sent.
    u32 at = put_text(text_last[slot], 0, TEXT_ROOM, text);
    if (text[at]) text_last[slot][0] = 1;
}

// A text part: its name is `stem` and a digit.
static void say(const char* stem, u32 n, const char* text, unsigned align) {
    char name[8];
    u32 at = put_text(name, 0, sizeof name, stem);
    if (n < 10u) { name[at++] = (char)('0' + n); name[at] = 0; }
    say_one(name, text, align);
}

// Straight lines as boxes: the box fill is much cheaper than the general line.
static void hline(void* c, int x0, int x1, int y, unsigned colour) {
    op1f_paint_box(c, x0, y, x1 - x0 + 1, 1, colour);
}

static void vline(void* c, int x, int y0, int y1, unsigned colour) {
    op1f_paint_box(c, x, y0, 1, y1 - y0 + 1, colour);
}

// Painting cut to the columns x0..x1 (a held picture needs only what changed
// repainted). A box, cut.
static void box_cut(void* c, int x, int y, int w, int h, unsigned col, int x0, int x1) {
    if (x < x0) { w -= x0 - x; x = x0; }
    if (x + w - 1 > x1) w = x1 - x + 1;
    if (w > 0) op1f_paint_box(c, x, y, w, h, col);
}

// A bar from pulse `s`, `dur` long, wrapping at the right edge.
static void paint_bar(void* c, u32 x, u32 wpx, int y, int bh, unsigned col, int x0, int x1) {
    if (wpx < 2u) wpx = 2u;
    if (wpx > (u32)STAFF_W) wpx = STAFF_W;
    u32 right = x + wpx;
    if (right <= (u32)(STAFF_X + STAFF_W)) {
        box_cut(c, (int)x, y, (int)wpx, bh, col, x0, x1);
    } else {
        u32 first = (u32)(STAFF_X + STAFF_W) - x;
        box_cut(c, (int)x, y, (int)first, bh, col, x0, x1);
        box_cut(c, STAFF_X, y, (int)(right - (u32)(STAFF_X + STAFF_W)), bh, col, x0, x1);
    }
}

static unsigned lane_note_colour(const Lane* l, u32 s, u8 velocity) {
    u32 dim = !l->active || l->muted;
    u32 inside = s >= l->start && s < l->end;
    return dim || !inside ? DARK_GREY : note_colour(velocity);
}

static int lane_head_x(const Lane* l, u32 scale) {
    s32 pos = l->pos_q8 < 0 ? 0 : l->pos_q8;
    u32 px = STAFF_X + (((u32)pos >> 8) * scale >> 8);
    if (px > STAFF_X + STAFF_W) px = STAFF_X + STAFF_W;
    return (int)px;
}

// What a lane row shows but its playhead, as one number: a held picture whose
// row was painted with the same number needs only the playhead moved.
static u32 lane_look(const Host* h, const Lane* l, u32 selected, u32 scale) {
    u32 v = 2166136261u;
#define LOOK_MIX(x) (v = (v ^ (u32)(x)) * 16777619u)
    LOOK_MIX(l->id);
    LOOK_MIX(selected | (!l->active || l->muted) << 1);
    LOOK_MIX(scale);
    LOOK_MIX(l->start);
    LOOK_MIX(l->end);
    for (u32 i = 0; i < (u32)l->count; ++i) {
        const Note* n = &l->notes[i];
        if (!note_live(h, n)) continue;
        u32 st = effective_start(h, l, n);
        LOOK_MIX(st);
        LOOK_MIX(n->length);
        LOOK_MIX(n->velocity);
    }
#undef LOOK_MIX
    return v;
}

// Lines and notes of one lane row, cut to the columns x0..x1; with `ground`, its
// ground first (a held picture is not cleared). Its words are set by the caller.
static void paint_lane(void* c, Host* h, Lane* l, u32 row, u32 selected, u32 scale, int x0, int x1, u32 ground) {
    int y = STAFF_Y + (int)row * ROW_H;
    if (ground) box_cut(c, STAFF_X, y, STAFF_W + 1, ROW_H - 1, selected ? BAND_GROUND : BLACK, x0, x1);
    box_cut(c, STAFF_X, y + ROW_H - 2, STAFF_W + 1, 1, selected ? GREY : LINE_GREY, x0, x1);

    int sx = STAFF_X + (int)((l->start * scale) >> 8);
    int ex = STAFF_X + (int)((l->end * scale) >> 8);
    box_cut(c, sx, y + 1, 1, ROW_H - 3, selected ? LIGHT_BLUE : DARK_GREY, x0, x1);
    box_cut(c, ex, y + 1, 1, ROW_H - 3, selected ? OCHRE : DARK_GREY, x0, x1);

    u32 dim = !l->active || l->muted;
    int bh = selected ? 6 : 5;
    for (u32 i = 0; i < (u32)l->count; ++i) {
        Note* note = &l->notes[i];
        if (!note_live(h, note)) continue;
        u32 s = effective_start(h, l, note);
        paint_bar(c, STAFF_X + ((s * scale) >> 8), ((note->length ? note->length : 1u) * scale) >> 8, y + 3, bh,
                  lane_note_colour(l, s, note->velocity), x0, x1);
    }

    int px = lane_head_x(l, scale);
    box_cut(c, px, y, 1, ROW_H - 1, selected ? LIGHT_GREY : (dim ? DARK_GREY : GREY), x0, x1);
}

static void say_row(u32 row, const char* name, u32 bright, const char* mark, const char* speed, u32 lit) {
    say("ll_n", row, bright ? name : "", OP1F_LEFT);
    say("ll_d", row, bright ? "" : name, OP1F_LEFT);
    say("ll_m", row, mark, OP1F_LEFT);
    say("ll_s", row, lit ? speed : "", OP1F_RIGHT);
    say("ll_t", row, lit ? "" : speed, OP1F_RIGHT);
}

static void place_band(s32 row) {
    if (!sel_part || row == sel_moved) return;
    sel_moved = row;
    if (row < 0) {
        op1f_show(sel_part, 0);
        return;
    }
    int m[9] = { 1024, 0, 0, 0, 1024, 0, 0, row * ROW_H * 1024, 1024 };
    op1f_move(sel_part, m);
    op1f_show(sel_part, 1);
}

// The first take as it is played: one row a pitch, the page's width growing with it.
static void paint_first_take(void* c, u32 host) {
    u32 count = rec_count;
    if (count > (u32)REC_NOTES) count = REC_NOTES;
    u32 now = now_count[host];
    u32 pos = now > rec_start_count ? now - rec_start_count : 0u;
    u32 view = pos + (pos >> 2);
    if (view < (u32)BAR_PULSES) view = BAR_PULSES;
    u32 scale = udiv((u32)STAFF_W << 8, view);

    u8 pitches[ROW_VISIBLE];
    u32 np = 0;
    for (u32 i = 0; i < count && np < (u32)ROW_VISIBLE; ++i) {
        u8 p = recs[i].note;
        u32 seen = 0;
        for (u32 k = 0; k < np; ++k) if (pitches[k] == p) seen = 1;
        if (!seen) pitches[np++] = p;
    }
    for (u32 i = 1; i < np; ++i) {
        u8 key = pitches[i];
        u32 j = i;
        while (j > 0 && pitches[j - 1] < key) {
            pitches[j] = pitches[j - 1];
            --j;
        }
        pitches[j] = key;
    }

    place_band(-1);
    say_one("ll_h1", np ? "" : "recording", OP1F_CENTRE);
    say_one("ll_h2", "", OP1F_CENTRE);

    for (u32 r = 0; r < (u32)ROW_VISIBLE; ++r) {
        if (r >= np) {
            say_row(r, "", 1, "", "", 1);
            continue;
        }
        u8 pitch = pitches[r];
        int y = STAFF_Y + (int)r * ROW_H;
        hline(c, STAFF_X, STAFF_X + STAFF_W, y + ROW_H - 2, LINE_GREY);
        char name[12];
        note_title(name, pitch);
        u32 held = 0;
        for (u32 i = 0; i < count; ++i) {
            const Rec* e = &recs[i];
            if (e->note != pitch) continue;
            u32 dur = e->active ? (pos > e->start ? pos - e->start : 1u) : e->length;
            paint_bar(c, STAFF_X + ((e->start * scale) >> 8), ((dur ? dur : 1u) * scale) >> 8, y + 3, 6, note_colour(e->velocity),
                      STAFF_X, STAFF_X + STAFF_W);
            if (e->active) held = 1;
        }
        say_row(r, name, 1, "", held ? "rec" : "", 0);
    }

    u32 px = STAFF_X + ((pos * scale) >> 8);
    if (px > (u32)(STAFF_X + STAFF_W)) px = STAFF_X + STAFF_W;
    if (np) vline(c, (int)px, STAFF_Y, STAFF_Y + (int)np * ROW_H - 1, RED);
}

static void show_arrows(u32 up, u32 down);

// What the page looks like outside the lane area (which is painted whole every
// frame): while it stays the same the picture may be held (see hold_page).
enum { LOOK_NO_HOLD = 1u << 31 };
static u32 look_sig = LOOK_NO_HOLD;
static u8 frame_held;      // this frame's canvas is the held picture of two frames before
static u8 frame_picture;   // which of the display's two pictures it is
// What each row of each picture was last painted with: its look and its playhead.
static u32 row_look[2][ROW_VISIBLE];
static short row_head[2][ROW_VISIBLE];
static u16 row_kept[2];    // rows whose look is known for that picture

static void paint_staff(void* c, Host* h) {
    u32 host = h == &hosts[1] ? 1u : 0u;
    if (recording && rec_first && rec_host == host) {
        look_sig = LOOK_NO_HOLD;
        show_arrows(0, 0);
        paint_first_take(c, host);
        return;
    }
    u32 n = visible_count(h);
    say_one("ll_h1", n ? "" : (rec_tap ? "shift and play notes to record" : "hold shift and play notes"), OP1F_CENTRE);
    say_one("ll_h2", n ? "" : (rec_tap ? "press shift again to close the loop" : "to record a loop"), OP1F_CENTRE);

    u32 sel_slot = selected_slot(h);
    u32 first = ui.first[host];
    if (sel_slot < first) first = sel_slot;
    if (sel_slot >= first + (u32)ROW_VISIBLE) first = sel_slot - (u32)ROW_VISIBLE + 1u;
    ui.first[host] = first;
    // Hidden during an overdub, where the red dots are.
    u32 dubbing = recording && rec_host == host;
    show_arrows(!dubbing && first > 0, !dubbing && first + (u32)ROW_VISIBLE < n);
    u32 scale = h->loop_len ? udiv((u32)STAFF_W << 8, h->loop_len) : 0u;

    // A whole picture is cleared by the firmware, with the band's ground drawn,
    // and every row is painted. A held one is the picture of two frames before:
    // a row that looks as it did then has only its playhead moved (the column
    // where it was painted again); any other row is painted with its ground.
    s32 band = -1;
    u32 pic = frame_picture & 1u;
    if (!frame_held) row_kept[pic] = 0;
    u32 dots = 0;
    for (u32 row = 0; row < (u32)ROW_VISIBLE; ++row) {
        u32 slot = first + row;
        Lane* l = slot < n ? visible_lane(h, slot) : 0;
        if (!l) {
            say_row(row, "", 1, "", "", 1);
            continue;
        }
        u32 selected = l->id == h->selected_id;
        if (selected) band = (s32)row;
        u32 look = lane_look(h, l, selected, scale);
        int head = lane_head_x(l, scale);
        if (frame_held && (row_kept[pic] >> row & 1u) && row_look[pic][row] == look) {
            int was = row_head[pic][row];
            if (was != head) {
                paint_lane(c, h, l, row, selected, scale, was, was, 1);
                paint_lane(c, h, l, row, selected, scale, head, head, 0);
            }
        } else {
            paint_lane(c, h, l, row, selected, scale, STAFF_X, STAFF_X + STAFF_W, frame_held);
        }
        row_look[pic][row] = look;
        row_head[pic][row] = (short)head;
        row_kept[pic] |= (u16)(1u << row);

        char name[12];
        note_title(name, l->note);
        char sp[12];
        u32 at = put_speed(sp, 0, sizeof sp, l->speed_h);
        put_text(sp, at, sizeof sp, "x");
        u32 dub = recording && l->punch == rec_session;
        say_row(row, name, l->active && !l->muted, l->muted ? "m" : "", sp, selected);
        if (dub && !l->muted) {
            dots |= 1u << row;
            // Being overdubbed: a small red dot beside the name.
            static const u8 half[7] = { 1, 2, 3, 3, 3, 2, 1 };
            int cy = STAFF_Y + (int)row * ROW_H + 5;
            for (int k = 0; k < 7; ++k)
                hline(c, 47 - half[k], 47 + half[k], cy - 3 + k, RED);
        }
    }
    place_band(band);
    if (band >= 0) {
        int y = STAFF_Y + band * ROW_H;
        hline(c, 8, 471, y - 1, GREY);
        hline(c, 8, 471, y + ROW_H - 1, GREY);
    }
    look_sig = (u32)(band + 1) | dots << 5 | (n ? 1u : 0u) << 16 | host << 17 | (first & 0xffu) << 18;
}

// Holding the page's picture (base 33): the firmware then leaves out clearing
// and drawing the whole document in the next frame, its costliest part. Asked
// only once the look outside the lane area has stayed the same for three
// frames, so that both of the display's pictures have it. Any change of a text
// or a part draws the page whole anyway (the base sees those). Asked for weakly:
// an older base draws every frame whole, as before.
extern "C" int __attribute__((weak)) looplanes_page_hold(const Op1fCard* card, unsigned redraw) asm("op1f_page_hold");
static u32 look_last = LOOK_NO_HOLD;
static u32 look_stable;

static void hold_page(void) {
    if (look_sig != look_last) {
        look_last = look_sig;
        look_stable = 0;
        return;
    }
    if (look_stable < 2u) {
        ++look_stable;
        return;
    }
    if (look_sig & (u32)LOOK_NO_HOLD) return;
    int (*hold)(const Op1fCard*, unsigned) = looplanes_page_hold;
    if (hold) hold(&op1f_card_looplanes, 0);
}

// The knob strip: what each knob does now and its value, in the knob's colour.
static void say_knobs(const Host* h, u32 shift) {
    Lane* sel = selected_lane((Host*)h);
    char v[16];
    u32 at;

    // Blue: reset every (press: found again); with shift, trim in.
    if (shift) {
        put_u32(v, 0, sizeof v, sel ? sel->start : 0u, 1);
        say("ll_k", 0, "trim in", OP1F_CENTRE);
    } else {
        if (!sel) put_text(v, 0, sizeof v, "-");
        else if (!sel->reset_beats) put_text(v, 0, sizeof v, "off");
        else {
            at = put_beats(v, 0, sizeof v, sel->reset_beats);
            put_text(v, at, sizeof v, sel->reset_beats > 4u ? " bars" : " bar");
        }
        say("ll_k", 0, sel && !sel->reset_hand ? "auto reset" : "reset every", OP1F_CENTRE);
    }
    say("ll_v", 0, v, OP1F_CENTRE);

    // Ochre: offset (press: back to 0); with shift, trim out.
    if (shift) {
        put_u32(v, 0, sizeof v, sel ? sel->end : 0u, 1);
        say("ll_k", 1, "trim out", OP1F_CENTRE);
    } else {
        at = put_text(v, 0, sizeof v, "+");
        put_u32(v, at, sizeof v, sel ? sel->offset : 0u, 1);
        say("ll_k", 1, "offset", OP1F_CENTRE);
    }
    say("ll_v", 1, v, OP1F_CENTRE);

    // Grey: select lane; with shift, the selected lane's pitch.
    say("ll_k", 2, shift ? "pitch" : "lane select", OP1F_CENTRE);
    if (sel) note_title(v, sel->note);
    else put_text(v, 0, sizeof v, "-");
    say("ll_v", 2, v, OP1F_CENTRE);

    // Orange: lane speed, press starts and stops; with shift, the bpm.
    if (shift) {
        say("ll_k", 3, "bpm", OP1F_CENTRE);
        put_bpm(v, 0, sizeof v, h->bpm_set);
    } else {
        say("ll_k", 3, "speed", OP1F_CENTRE);
        at = put_speed(v, 0, sizeof v, sel ? sel->speed_h : SPEED_ONE);
        put_text(v, at, sizeof v, "x");
    }
    say("ll_v", 3, v, OP1F_CENTRE);
}

// Bottom right: the take's time while recording; else the loop's length and bpm
// (the tempo to set the tape to), the transposition and whether it is stopped.
static void say_status(const Host* h, u32 ms) {
    char v[TEXT_ROOM];
    u32 at = 0;
    const char* grey = "";
    const char* red = "";
    const char* ochre = "";
    if (recording) {
        if (rec_first) {
            at = put_text(v, 0, sizeof v, "rec ");
            at = put_speed(v, at, sizeof v, udiv(ms - rec_started_ms, 10u));
            put_text(v, at, sizeof v, "s");
        } else {
            put_text(v, 0, sizeof v, "overdub");
        }
        red = v;
    } else if (h->commit_wait) {
        put_text(v, 0, sizeof v, "commit at the next note");
        red = v;
    } else if (h->loop_len && visible_count(h)) {
        u32 playing = lanes_playing(h);
        if (!playing) at = put_text(v, at, sizeof v, "stopped  ");
        if (h->transpose) {
            at = put_signed(v, at, sizeof v, h->transpose);
            at = put_text(v, at, sizeof v, "  ");
        }
        at = put_beats(v, at, sizeof v, h->beats);
        at = put_text(v, at, sizeof v, h->beats > 4u ? " bars  " : " bar  ");
        at = put_bpm(v, at, sizeof v, h->bpm_set);
        put_text(v, at, sizeof v, " bpm");
        if (playing) ochre = v; else grey = v;
    }
    say_one("ll_st", grey, OP1F_RIGHT);
    say_one("ll_sr", red, OP1F_RIGHT);
    say_one("ll_so", ochre, OP1F_RIGHT);
}

// The four keys under the screen; with shift, their second layer.
static void say_tools(u32 shift) {
    say("ll_f", 0, shift ? "halve loop" : "clear lane", OP1F_CENTRE);
    say("ll_f", 1, shift ? "double loop" : "mute lane", OP1F_CENTRE);
    say("ll_f", 2, shift ? "erase" : "reset trim", OP1F_CENTRE);
    say("ll_f", 3, shift ? "commit" : "reset speed", OP1F_CENTRE);
}

// Top right: the unit's own play mark, dim while stopped and lit while playing.
static void* play_part[2];
static s32 play_shown = -1;

// The arrows for lanes above and below the rows shown.
static void* arrow_part[2];
static signed char arrow_shown[2] = { -1, -1 };

static void show_arrows(u32 up, u32 down) {
    u32 want[2] = { up, down };
    for (u32 i = 0; i < 2u; ++i) {
        if (!arrow_part[i] || arrow_shown[i] == (signed char)want[i]) continue;
        arrow_shown[i] = (signed char)want[i];
        op1f_show(arrow_part[i], want[i] ? 1 : 0);
    }
}

static void show_playing(u32 playing) {
    if ((s32)playing == play_shown || !play_part[0] || !play_part[1]) return;
    play_shown = (s32)playing;
    op1f_show(play_part[0], playing ? 0 : 1);
    op1f_show(play_part[1], playing ? 1 : 0);
}

// Shift + T3 held: the selected lane's playhead erases what it reads. First the
// notes it is in now, then every note it reaches until T3 comes up. One undo
// step; nothing erased leaves no step. For the frame.
static void start_erase(Host* h, u32 host) {
    Lane* l = selected_lane(h);
    if (!l || !h->loop_len) return;
    u32 was = op1f_mask();
    if (h->session_limit < h->last_session) purge_future(h);
    u32 session = h->last_session + 1u;
    h->last_session = session;
    h->session_limit = session;
    h->erase_session = session;
    h->erased = 0;
    u32 span = l->end - l->start;
    s32 pos_q8 = l->pos_q8 < (s32)(l->start << 8) ? (s32)(l->start << 8) : l->pos_q8;
    u32 pos = (u32)pos_q8 >> 8;
    for (u32 i = 0; i < (u32)l->count; ++i) {
        Note* n = &l->notes[i];
        if (!note_live(h, n)) continue;
        u32 st = effective_start(h, l, n);
        if (st < l->start || st >= l->end || !span) continue;
        u32 into = wrap_len((s32)pos - (s32)st, span);
        if (into < (n->length ? n->length : 1u)) {
            n->gone = session;
            ++h->erased;
            u32 k = sounding_note(h, l);
            if (k < 128u) h->kill_note = (u8)(k + 1u);
        }
    }
    h->erase_id = l->id;
    op1f_unmask(was);
    (void)host;
}

static void end_erase(Host* h) {
    if (!h->erase_id) return;
    u32 was = op1f_mask();
    h->erase_id = 0;
    if (!h->erased && h->last_session == h->erase_session && h->session_limit == h->erase_session) {
        --h->last_session;
        --h->session_limit;
    }
    op1f_unmask(was);
}

// Halve the loop (its second half is hidden, kept until a commit) or double it:
// first back to what a halving hid, else the loop is played twice into the
// new length. Not past 16 bars or under a quarter bar. Lanes untrimmed at the
// end follow the new end; resets found by looplanes are found again. Undo of a
// take still covers the copies made by a doubling. For the frame.
static void resize_loop(Host* h, u32 grow) {
    if (!h->loop_len || !h->beats) return;
    u32 old_beats = h->beats, old_len = h->loop_len;
    u32 beats = grow ? old_beats << 1 : old_beats >> 1;
    if (!beats || beats > (u32)MOST_BEATS) return;
    // From whole quarter notes of the first take: its own length comes back exact.
    u32 len = (beats * h->beat_q8 + 128u) >> 8;
    u32 copy = grow && beats > h->kept_beats;
    u32 was = op1f_mask();
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        if (copy) {
            u32 n0 = l->count;
            for (u32 k = 0; k < n0; ++k) {
                Note c = l->notes[k];
                if (c.start >= old_len || l->count >= (u8)NOTES_PER_LANE) continue;
                c.start += old_len;
                l->notes[l->count++] = c;
            }
        }
        u32 full = l->end == old_len && l->start == 0;
        if (grow ? full : l->end > len) l->end = len;
        if (l->start >= l->end) l->start = 0;
        if (l->offset >= len) l->offset = umod(l->offset, len);
    }
    h->beats = beats;
    h->loop_len = len;
    if (copy || h->kept_beats < beats) h->kept_beats = beats;
    for (u32 i = 0; i < h->lane_count; ++i) refresh_reset(h, &h->lanes[i]);
    if (h->master_q8 >= (s32)(len << 8)) h->master_q8 = (s32)umod((u32)h->master_q8, len << 8);
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        if (l->pos_q8 >= (s32)(l->end << 8)) l->pos_q8 = (s32)(l->start << 8) - 1;
    }
    op1f_unmask(was);
}

// An overdub still going as the loop comes to its end doubles the loop (up to
// 16 bars), so the take goes on into the new half instead of over the start.
// The frame cannot meet the end to the pulse, so it doubles a few frames before
// it; a take that ends before the end after all halves the loop back.
static u32 grow_end_q8;      // the end the last doubling was for, until the master passes it
static u8 grow_copied;       // that doubling copied the loop (rather than show a hidden half)

static void take_grows(Host* h, u32 host) {
    if (!h->loop_len || h->master_q8 < 0) return;
    u32 m = (u32)h->master_q8;
    if (grow_end_q8) {
        if (m >= grow_end_q8) grow_end_q8 = 0;      // passed: the doubling stays
        return;
    }
    u32 loop_q8 = h->loop_len << 8;
    if ((h->beats << 1) > (u32)MOST_BEATS) return;
    // About three frames of the loop's time (a frame is 1/60 s; tempo in bpm
    // hundredths gives tempo / 3750 clock pulses a frame), and a pulse more.
    u32 tempo = now_tempo[host] ? now_tempo[host] : (u32)BPM_MIDDLE;
    u32 margin = udiv(tempo * h->global_q8 * 3u, 3750u) + 256u;
    if (m + margin < loop_q8) return;
    grow_end_q8 = loop_q8;
    grow_copied = (h->beats << 1) > h->kept_beats;
    resize_loop(h, 1);
}

static void take_ended_grow(Host* h) {
    if (!grow_end_q8) return;
    u32 back = h->master_q8 >= 0 && (u32)h->master_q8 < grow_end_q8;
    grow_end_q8 = 0;
    if (!back) return;
    resize_loop(h, 0);
    if (!grow_copied) return;
    // The copies it made go again, so a later doubling copies the loop as it is.
    u32 was = op1f_mask();
    for (u32 i = 0; i < h->lane_count; ++i) {
        Lane* l = &h->lanes[i];
        u32 k = 0;
        for (u32 n = 0; n < (u32)l->count; ++n)
            if (l->notes[n].start < h->loop_len) l->notes[k++] = l->notes[n];
        l->count = (u8)k;
    }
    h->kept_beats = h->beats;
    op1f_unmask(was);
}

// A value after a coarse step, moved on to a multiple of that step in the
// direction it was going (1.03 turned up fast by 0.25 lands on 1.25, not 1.28).
static s32 snap_to(s32 v, s32 snap, s32 dir) {
    if (snap <= 1 || v <= 0) return v;
    s32 q = (s32)udiv((u32)v, (u32)snap) * snap;
    if (q == v) return v;
    return dir > 0 ? q : q + snap;
}

static void apply_pending(void) {
    u32 acts, host;
    s32 po, ps, pb, pst, pen, ppitch, preset, psel, snap, bsnap;
    u32 was = op1f_mask();
    host = pending_host & 1u;
    acts = pending_actions;
    po = pending_offset; ps = pending_speed; pb = pending_bpm;
    pst = pending_start; pen = pending_end; ppitch = pending_pitch; preset = pending_reset;
    psel = pending_select; snap = pending_snap; bsnap = pending_bpm_snap;
    pending_actions = 0;
    pending_offset = pending_speed = pending_bpm = 0;
    pending_start = pending_end = pending_pitch = pending_reset = 0;
    pending_select = pending_snap = pending_bpm_snap = 0;
    op1f_unmask(was);

    ensure_host(host);
    Host* h = &hosts[host];
    keep_selection(h);

    if (recording && rec_host == host) acts &= ~(u32)(ACT_UNDO | ACT_REDO);
    if (acts & ACT_UNDO) {
        if (h->session_limit > 0) {
            --h->session_limit;
            panic_flag[host] = 1;
            was = op1f_mask();
            restart_lanes(h);
            op1f_unmask(was);
            select_fallback(h);
        }
    }
    if (acts & ACT_REDO) {
        if (h->session_limit < h->last_session) {
            ++h->session_limit;
            panic_flag[host] = 1;
            select_fallback(h);
        }
    }
    if (acts & ACT_PLAY) {
        was = op1f_mask();
        if (lanes_playing(h)) {
            h->running = 0;
            h->held = 0;
            panic_flag[host] = 1;
        } else {
            restart_lanes(h);
            h->running = 1;
        }
        op1f_unmask(was);
    }

    if (acts & ACT_ERASE_OFF) end_erase(h);
    if ((acts & ACT_ERASE_ON) && !recording && !h->erase_id) start_erase(h, host);
    if ((acts & ACT_HALVE) && !recording && !h->commit_wait) resize_loop(h, 0);
    if ((acts & ACT_DOUBLE) && !recording && !h->commit_wait) resize_loop(h, 1);
    if (acts & ACT_COMMIT) {
        // Pressed again while it waits, it is called off.
        was = op1f_mask();
        if (h->commit_wait) h->commit_wait = 0;
        else if (lanes_playing(h) && !recording) h->commit_wait = 1;
        op1f_unmask(was);
    }
    if (pb && h->loop_len) {
        s32 v = snap_to((s32)h->bpm_set + pb, bsnap, pb);
        if (v < (s32)BPM_SET_LOW) v = BPM_SET_LOW;
        if (v > (s32)BPM_SET_HIGH) v = BPM_SET_HIGH;
        h->bpm_set = (u32)v;
    }

    if (psel) {
        u32 n = visible_count(h);
        if (n) {
            // Rows run from high notes at the top: turning left goes down the
            // page, as shift + grey moves a lane down in pitch.
            s32 slot = (s32)selected_slot(h) - psel;
            // It stops at the top and bottom lanes; it does not wrap round.
            if (slot < 0) slot = 0;
            if (slot >= (s32)n) slot = (s32)n - 1;
            Lane* pick = visible_lane(h, (u32)slot);
            if (pick) h->selected_id = pick->id;
        }
    }

    Lane* l = selected_lane(h);
    if (!l) return;

    was = op1f_mask();
    if (acts & ACT_CLEAR) {
        u32 id = l->id;
        u32 out = 0;
        for (u32 i = 0; i < h->lane_count; ++i)
            if (h->lanes[i].id != id) h->lanes[out++] = h->lanes[i];
        h->lane_count = out;
        h->selected_id = 0;
        select_fallback(h);
        panic_flag[host] = 1;
    } else {
        u32 timing = 0;      // speed or trims changed: a found reset follows
        if (acts & ACT_MUTE) l->muted = l->muted ? 0u : 1u;
        if (acts & ACT_TRIM) {
            l->start = 0;
            l->end = h->loop_len;
                    l->pos_q8 = -1;
            timing = 1;
        }
        if (acts & ACT_SPEED) {
            l->speed_h = SPEED_ONE;
            l->speed_q8 = 256;
            timing = 1;
        }
        if (acts & ACT_OFFSET_ZERO) l->offset = 0;
        if (po) l->offset = wrap_len((s32)l->offset + po, h->loop_len);
        if (ps) {
            s32 v = snap_to((s32)l->speed_h + ps, snap, ps);
            l->speed_h = clamp_u32((u32)(v < (s32)SPEED_MIN ? (s32)SPEED_MIN : v), SPEED_MIN, SPEED_MAX);
            l->speed_q8 = speed_q8(l->speed_h);
            timing = 1;
        }
        if (pst) {
            s32 v = (s32)l->start + pst;
            if (v < 0) v = 0;
            if ((u32)v >= l->end) v = (s32)l->end - 1;
            if (v < 0) v = 0;
            l->start = (u32)v;
                    if (l->pos_q8 < (s32)(l->start << 8)) l->pos_q8 = (s32)(l->start << 8) - 1;
            timing = 1;
        }
        if (pen) {
            s32 v = (s32)l->end + pen;
            if (v <= (s32)l->start) v = (s32)l->start + 1;
            if ((u32)v > h->loop_len) v = (s32)h->loop_len;
            l->end = (u32)v;
                    if (l->pos_q8 >= (s32)(l->end << 8)) l->pos_q8 = (s32)(l->start << 8) - 1;
            timing = 1;
        }
        if (acts & ACT_RESET_AUTO) {
            l->reset_hand = 0;
            timing = 1;
        }
        if (preset) {
            // By hand: off, 1/4, 1/2, 1, 2, 4, 8, 16 bars.
            s32 v = (s32)l->reset_beats;
            for (s32 k = abs_s32(preset); k > 0; --k) {
                if (preset > 0) {
                    s32 up = 1;
                    while (up <= v) up <<= 1;
                    v = up;
                } else {
                    s32 down = 0;
                    for (s32 b = 1; b < v; b <<= 1) down = b;
                    v = down;
                }
                if (v > (s32)RESET_MOST) v = RESET_MOST;
            }
            l->reset_hand = 1;
            set_reset(h, l, (u32)v);
        }
        if (timing) refresh_reset(h, l);
        if (ppitch) {
            // The lane moves to its new pitch, and its row with it.
            s32 v = (s32)l->note + ppitch;
            if (v < 0) v = 0;
            if (v > 127) v = 127;
            if ((u32)v != l->note) {
                l->note = (u8)v;
                sort_lanes(h);
                panic_flag[host] = 1;
            }
        }
    }
    op1f_unmask(was);
}

extern "C" void looplanes_frame(const Op1fFrame* now) OP1F_NAMED("looplanes_frame");
extern "C" void looplanes_frame(const Op1fFrame* now) {
    if (!doc_asked) {
        doc_asked = 1;
        doc = op1f_picture(&op1f_card_looplanes, "looplanes.svg");
        if (doc) {
            sel_part = op1f_node(doc, "ll_sel");
            play_part[0] = op1f_node(doc, "ll_play0");
            play_part[1] = op1f_node(doc, "ll_play1");
            arrow_part[0] = op1f_node(doc, "ll_up");
            arrow_part[1] = op1f_node(doc, "ll_dn");
        }
    }
    // The stand-in holds until it is set again, so it is set once.
    if (now->mode == (unsigned)MODE_SEQUENCER && !stood && op1f_page_stand_in(&op1f_card_looplanes, (unsigned)ASK_SEQUENCER, doc)) stood = 1;

    screen_mode = (u8)now->mode;
    // On the sequencer page the lanes are always at their own pitch.
    if (now->mode == (unsigned)MODE_SEQUENCER)
        for (u32 hh = 0; hh < (u32)HOSTS; ++hh) hosts[hh].transpose = 0;
    {
        int (*option)(const Op1fCard*, unsigned) = looplanes_option_of;
        int v = option ? option(&op1f_card_looplanes, 0) : -1;
        rec_tap = v == 1 ? 1u : 0u;
        v = option ? option(&op1f_card_looplanes, 1) : -1;
        auto_double = v == 1 ? 1u : 0u;
    }
    u32 was_recording = recording;
    if (recording) {
        u32 host = rec_host & 1u;
        u32 long_first = rec_first && now_count[host] - rec_start_count >= most_take(now_tempo[host] ? now_tempo[host] : (u32)BPM_MIDDLE);
        u32 done;
        if (rec_tap) {
            // Tap: shift comes up after the first notes; its next press ends the take.
            if (!now->shift) rec_shift_up = 1;
            done = rec_shift_up && now->shift;
        } else {
            done = !now->shift;
        }
        if (done || now->mode != (unsigned)MODE_SEQUENCER || long_first) {
            finalise_recording(host);
            take_ended_grow(&hosts[host]);
        } else if (!rec_first && auto_double) {
            take_grows(&hosts[host], host);
        }
    } else {
        rec_shift_up = 0;
    }
    // Tap: shift pressed and let go alone (within SHIFT_TAP_MS, nothing done with
    // it) on the page with a loop there starts an overdub; the next press ends it.
    {
        u32 sh = now->shift ? 1u : 0u;
        if (sh && !shift_was) {
            shift_armed = rec_tap && !was_recording && !recording && page_active
                && now->mode == (unsigned)MODE_SEQUENCER;
            shift_used = 0;
            shift_down_ms = now->ms;
        } else if (!sh && shift_was) {
            u32 host = view_host & 1u;
            Host* th = &hosts[host];
            if (shift_armed && !shift_used && !recording && now->ms - shift_down_ms < (u32)SHIFT_TAP_MS
                && page_active && now->mode == (unsigned)MODE_SEQUENCER && th->loop_len && visible_count(th)) {
                u32 w = op1f_mask();
                start_take(host, now->ms);
                op1f_unmask(w);
                rec_shift_up = 1;
            }
            shift_armed = 0;
        }
        if (recording) shift_armed = 0;
        shift_was = (u8)sh;
    }

    if (recording && !rec_first) {
        // An overdub's held notes grow on the page as they are held.
        Host* rh = &hosts[rec_host & 1u];
        u32 w = op1f_mask();
        u32 nowc = now_count[rec_host & 1u];
        for (u32 i = 0; i < rec_count; ++i) {
            const Rec* r = &recs[i];
            if (!r->active) continue;
            Note* n = rec_note(rh, r, 0);
            if (!n) continue;
            u32 plen = udiv((nowc > r->down ? nowc - r->down : 1u) * r->delta, 256u);
            if (plen > rh->loop_len) plen = rh->loop_len;
            n->length = plen ? plen : 1u;
        }
        op1f_unmask(w);
    }

    for (u32 hh = 0; hh < (u32)HOSTS; ++hh)
        if (hosts[hh].commit_ready) commit_print(hh);

    apply_pending();

    if (now->page != &op1f_card_looplanes) return;
    ensure_host(view_host & 1u);
    Host* h = &hosts[view_host & 1u];
    say_knobs(h, now->shift);
    say_status(h, now->ms);
    say_tools(now->shift);
    show_playing(lanes_playing(h));
    if (!now->canvas) return;
    keep_selection(h);
    frame_held = op1f_frame_held(now) ? 1u : 0u;
    frame_picture = (u8)op1f_frame_picture(now);
    paint_staff(now->canvas, h);
    hold_page();
}
