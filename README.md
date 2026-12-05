# looplanes

A polyrhythmic piano-roll looper for the **OP-1 field** running open-field.

![looplanes playing seven lanes, some at their own speed and one offset](looplanes.gif)

`looplanes` records one lane per pitch. Hold **shift** on the sequencer page and
play an idea freely; release shift and it loops. Nothing is quantised: notes
keep the timing, length and velocity you played. From the first take's length
looplanes finds a tempo (50–180 bpm, nearest 120) at which the loop is 1/4,
1/2, 1, 2, 4, 8 or 16 bars, so you can set the tape to it and work
rhythmically around the idea. Every lane has its own speed, offset, trims,
pitch, mute and "reset every" length. A commit writes what is playing into the
lanes as plain notes from the left, every lane exactly the loop's length, ready
to play onto the tape. Shift + T1 / T2 halve or double the loop.

This is a level-6 pack. It changes no firmware addresses and needs `base.pack`
(base 32 or later for its setting; an older base runs it with the setting at
`hold`).

## Install

1. Put the OP-1 in disk mode and open its `packs/` folder.
2. Copy `looplanes.pack` there, beside the current `base.pack`.
3. Reboot.
4. Open the synth or drum sequencer list, choose **looplanes**, and enable it.

**Status:** tested in the OP-1 Field Emulator; check the latest notes in
`changes.json` for what has been tried on hardware.

## Record

Recording follows the **shift rec** setting (shift + COM, T1, PACKS,
LOOPLANES; the red knob changes it):

- `hold` (the start): a take lasts while shift is held. Every note is played
  with shift down.
- `tap`: shift and a key start a take. Let go of shift and keep playing: keys
  without shift are recorded too. The next press of shift ends the take. This
  works for overdubs as well, so you need not hold shift through one. With a
  loop on the page (at least one lane shown), a press of shift on its own (let go within half a second, with
  no key, knob or button used) starts an overdub too.
- `auto double` (off at the start): an overdub still going as the loop
  reaches its end doubles the loop (up to 16 bars: the hidden half comes back,
  else the loop is copied) and runs on into the new half, again at each end.

- **First take.** Hold shift and play (or, with `tap`, start it with shift and
  a key, and end it with shift). The take runs from your first note to
  the moment you let go of shift (at most 16 bars at 50 bpm, about 77 seconds).
  Its length becomes the loop for every lane. looplanes counts it as 1/4, 1/2,
  1, 2, 4, 8 or 16 bars, whichever gives a tempo between 50 and 180 bpm nearest
  120; a take shorter than a quarter bar at 180 is stretched to that. The lanes
  start looping.
- **Overdub.** With a loop there, hold shift and play again. The loop keeps
  its length (unless `auto double` is on). New notes are added; an old note is
  replaced only where a new note of its pitch is held across its start, or
  starts within a 32nd note of it. While a key is held, that lane's old notes
  under it are silent. Each note goes into its lane as it is played (growing
  while held) and sounds the next time the playhead passes it; a lane being
  overdubbed has a red dot beside its name. An overdub with no notes leaves no
  undo step. The selection follows the lane last played into, so the page
  scrolls to where you are playing, and stays there after the take. A new pitch gets a new lane, placed where the loop is. An overdubbed
  lane's trims go back to the whole loop.
- `shift` + `left arrow` undoes the last take (including what it recorded
  over); `shift` + `right arrow` redoes it.

## Play

| Control | What it does |
| --- | --- |
| `orange` press | Start or stop every lane, from the left. |
| key, no shift, **any screen but the sequencer page** | Play the lanes from the top while held, transposed by the key. The keyboard's lower C at the first take's octave is the true pitch; D is +2, the upper C +12, and the octave keys move it by 12. If the lanes were already running they keep running at the new transposition. On the sequencer page keys play the instrument as usual, and the lanes are back at their true pitch whenever that page is shown. |
| `grey` turn | Select a lane: left goes down the page, right goes up (as `shift` + `grey` moves pitch); it stops at the bottom and top lanes. |
| `blue` turn | The selected lane's reset every length, set by hand: off, 1/4, 1/2, 1, 2, 4, 8, 16 bars. |
| `blue` press | Back to the automatic reset every length. |
| `ochre` turn | Slide the selected lane in time. |
| `ochre` press | The selected lane's offset back to 0. |
| `orange` turn | Selected lane speed, 0.25x–2.00x. |
| `shift` + `blue` / `ochre` turn | Trim in / trim out of the selected lane. |
| `shift` + `grey` turn | Move the selected lane up or down in semitones; its row moves with it. |
| `shift` + `orange` turn | bpm, 40–220: the loops play faster or slower to match. |
| clear lane (T1) | Clear the selected lane. |
| mute lane (T2) | Mute the selected lane. |
| reset trim (T3) | Reset its trims. |
| reset speed (T4) | Lane back to 1.00x. |
| halve loop (`shift` + T1) | Halve the loop, down to 1/4 bar. The second half is hidden, not lost, until a commit. |
| erase (`shift` + T3, held) | The selected lane's playhead erases what it reads: the note it is in when pressed, then every note it reaches until T3 comes up, on a muted lane too. Tap it to clear a note hanging on at a trim, or tap it in time to cut rhythmic gaps. One undo step each press. |
| double loop (`shift` + T2) | Double the loop, up to 16 bars: first back to what halving hid, else the loop is copied into the new half. |
| commit (`shift` + T4) | From the selected lane's next note, write what every lane plays into it at 1.00x, untrimmed, so the loop from the left sounds as it did. Press again while it waits to call it off. |

Turned at an ordinary pace, every knob moves its finest step per detent (0.01x
speed, one pulse of offset or trim, 0.1 bpm). Only a quick spin (detents under
about 40 ms apart, averaged over the last few) takes bigger steps, and quick
speed and bpm turns land on round values.

The loop's speed follows only the bpm knob, not the tape's tempo. Set the tape
to the bpm shown and the loop is exactly its bars on the tape.

### Reset every

A lane at another speed, or trimmed, drifts against the loop. Its **reset every**
length brings its playhead back to its trim in every so often, counted from
when the lanes last started.

- Changing a lane's speed or trims sets it automatically (`auto reset`), always
  to half the loop or a whole number of loops (1, 2, 4 ... up to 16 bars), so
  the lane lines up with the loop: the shortest of those that holds a whole
  number of the lane's cycles (a cycle is its trimmed length at its speed), so
  nothing is cut; if none does, the shortest that holds one cycle. For example,
  0.75x on a 1-bar loop gives 4 bars, and 1.5x gives 2 bars. At 1.00x with full
  trims, it is off.
- A length set by hand (`reset every`) is one of 1/4, 1/2, 1, 2, 4, 8 or 16
  bars, and stays until `blue` is pressed.

### Commit

Shift + T4 waits for the selected lane's next audible note. From that note,
looplanes writes what each lane plays into the lane itself: speed back to 1.00x,
offset 0, trims at the loop's edges, no reset. Every lane is then exactly the
loop's length and starts with the others each time round. The lanes go on from
where the loop is, so nothing is heard to change at the commit, and a stop and
start (orange, or a tape key) plays the pattern from that note.

- The loop keeps its length, except that it doubles once (never past 16 bars)
  when a lane's reset every is longer than the loop. It never grows more.
- A lane whose pattern is longer than that (a slow lane's reset of 4 loops, say)
  is written as far as the loop goes and repeats from there: it sounds the same
  as before for that first time round, then repeats with the loop.
- What halving hid is let go.
- Lanes of the same pitch (after `shift` + `grey` moved one onto another's
  pitch) become one lane; notes on the same pulse are kept once. A muted lane
  joins only a muted one.
- A lane holds 64 notes; anything past that is not written.
- Undo starts again from the commit.

Checked in the emulator (not on hardware): with a 1-bar loop and a 0.75x lane
(auto reset 4 bars), a commit made a 2-bar loop with both lanes plain at 1.00x;
the onsets ran on through the commit, and a stop and start sounded like the
commit.

## Screen

- Top: what the four knobs do now, values in the knob colours. Shift shows the
  shifted set: trim in, trim out, pitch, bpm. At the top right, the unit's own
  play mark (from its `tbuttons.svg`) is a dim red while stopped and lit while
  the lanes play.
- A small white box with a blue triangle at the top or bottom of the name
  column says there are lanes above or below the rows shown (hidden during an
  overdub, where the red dots are).
- Rows: one lane each (a lane with no playable notes is not shown; undo or a
  doubling can bring it back, a commit removes it), note name at the left, speed at the right; `m` (muted)
  or a red dot (being overdubbed) beside the name. Notes are ochre bars,
  brighter for louder.
- Bottom right: `rec` and the take's time while the first take runs, `overdub`
  during an overdub; `commit at the next
  note` while a commit waits; otherwise the loop's length and bpm, the
  transposition, and `stopped` when stopped.
- Footer: the four keys under the screen. With shift, the second layer:
  `halve loop`, `double loop`, `erase`, `commit`.
- All text is in the unit's own font (the page is a picture, `looplanes.svg`,
  whose text parts the pack fills).

## Build

The source is in this repository: `looplanes.cpp`, `recipe.json` and
`picture.py` (which writes `looplanes.svg.make`). From an
[open-field](https://github.com/LaP0573/open-field) checkout with its Blackfin
toolchain, copy these files to `examples/looplanes/` and run:

```bash
python -I examples/looplanes/picture.py
```

```bash
python -I tools/pack_build.py pictures --recipe examples/looplanes/recipe.json --out examples/looplanes/looplanes_pictures.s
```

```bash
python -I tools/pack_build.py card --recipe examples/looplanes/recipe.json --out examples/looplanes/looplanes_card.s
```

```bash
python -I tools/pack_build.py build3 --recipe examples/looplanes/recipe.json --profile profiles/op1f-1.7.3.json --out out/looplanes.pack
```

`looplanes.svg.make`, `looplanes_pictures.s` and `looplanes_card.s` are generated.
Change the layout in `picture.py` and keep its numbers in step with the
`Layout` enum in `looplanes.cpp`. Tuning lives near the top of `looplanes.cpp`:
`BPM_LOW/MIDDLE/HIGH`, `LOOP_BEATS`, `MOST_BEATS`, `BPM_SET_LOW/HIGH`,
`RESET_MOST`, `RESET_SLACK_Q8`, `TRUE_PITCH_KEY`, and the knob curves
`SPEED_CURVE`, `PULSE_CURVE`, `BPM_CURVE` ({slower than ms, step}).

## Known limits

- Not saved across a power cycle.
- 24 lanes, 64 notes a lane (a full lane drops the oldest recorded-over notes,
  losing their undo).
- No per-note editing; ochre moves a whole lane.
- Undo does not go back past a commit, and does not cover a pitch move, a
  halving or doubling, or the reset every length. (Undoing a take after a
  doubling takes its copies away too.)
- A trim set on a lane is lost when the loop is halved past it.
- The page picture needs the unit's own `tempo.svg` and `tbuttons.svg` as in OS
  1.7.3 (checked by size and CRC-32 when it is made).
- The loop does not follow the tape's play position; start it with orange or a
  key.
- If another pack takes shift + left/right or T1–T4 first, those may not reach
  looplanes.

## Licence

MIT (see `LICENSE`), matching open-field; `NOTICE.md` carries open-field's notice for the
parts that are its own. Not made or endorsed by Teenage Engineering. Custom
firmware is used at your own risk; keep a known-good firmware file and use safe
boot (hold help while powering on) if a pack misbehaves.
