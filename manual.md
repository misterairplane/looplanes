# looplanes manual

Choose **looplanes** in the synth or drum sequencer list and open its page.

## Record a loop

Hold `shift` and play an idea, as freely as you like. Let go of `shift` and it
loops. (With the setting **shift rec** at `tap`, in shift + COM, T1, PACKS,
LOOPLANES: press `shift` with your first note, let go and play on, and press
`shift` again to close the loop. Overdubs work the same way, and can also be
started by a press of `shift` alone.) The loop runs from your first note to the moment you let go (up to 16
bars at 50 bpm, about 77 seconds). looplanes counts it as 1/4, 1/2, 1, 2, 4, 8
or 16 bars, whichever gives a bpm between 50 and 180 nearest 120. Set the tape
to that bpm to play along in time.

- `shift` + T1: halve the loop (down to 1/4 bar). The second half is hidden,
  not lost.
- `shift` + T2: double the loop (up to 16 bars). After a halving it brings back
  what was hidden; otherwise the loop is copied into the new half.

## Overdub

Hold `shift` and play again over the loop. New notes are added to what is
there. An old note goes only where you play over it: a new note held across
its start, or a new note played on it (within a 32nd note either side). While
you hold a key, that lane's old notes under it are silent. Notes appear in
their lanes as you play them (a red dot marks a lane being overdubbed) and are
heard the next time the playhead reaches them. A new pitch gets a new lane at
once. The loop keeps its length. With the setting **tap**, a press of
`shift` on its own (nothing else with it) starts an overdub: play without
`shift`, and press `shift` again to end it.

With the setting **auto double** on (it starts off), a take still going when
the loop reaches its end doubles the loop (up to 16 bars; copied into the new
half, or the hidden half brought back) and carries on into it, again at each
end.

`shift` + `left` undoes the take, `shift` + `right` redoes it.

## Play it

- `orange` press: start or stop every lane. The red play mark at the top right
  is lit while the lanes play.
- On any screen but the sequencer page (tape, a synth, …), a key without
  `shift` plays the lanes from the top while held, transposed. The lower C is
  the true pitch. On the sequencer page keys play the instrument as usual, so
  you can try ideas over the loop, and the lanes are always at their true
  pitch there.

## Shape it

- `grey` turn: choose a lane; left goes down, right goes up, stopping at the
  bottom and top lanes. `shift` +
  `grey`: move that lane down (left) or up (right) in semitones; its row moves
  with it. Two lanes may share a pitch; a commit makes them one.
- `ochre` turn: slide the lane in time. `ochre` press: back to no offset.
- `orange` turn: lane speed. `shift` + `orange`: bpm (40–220). The loops speed
  up or slow down to match.
- `shift` + `blue` / `ochre`: trim in / out.
- `blue`: the lane's **reset every** length (see below).
- T1 clear lane, T2 mute lane, T3 reset trim, T4 reset speed.
- `shift` + T3, held: erase what the selected lane's playhead reads (the note
  under it, then each note it reaches until you let go), muted lane or not. Tap it to remove a
  note hanging on at a trim, or tap in time to cut gaps. Undo brings it back.

More lanes than fit on the page: a white box with a blue arrow at the top or
bottom says there are lanes that way. During an overdub the selection follows
the lane you play into, so the page scrolls to it.

A lane with no notes left (all erased or recorded over) leaves the page;
undo brings it back, and a commit removes it for good. With no lane left on
the page, the next take starts a new loop (and the emptied lanes go).

Turn slowly for fine steps; spin for big ones.

## Reset every

A lane at another speed, or trimmed, drifts against the loop. **Reset every**
brings its playhead back to its trim in every so often, counted from when the
lanes started, so the pattern repeats.

- Change a lane's speed or trims and looplanes sets it for you (`auto reset`),
  only ever to half the loop or a whole number of loops (up to 16 bars), so it
  lines up with the loop: the shortest that holds whole cycles of the lane, else
  the shortest that holds one. Back at 1.00x and full trims, it is off.
- Turn `blue` to set it by hand (`reset every`): off, 1/4, 1/2, 1, 2, 4, 8, 16
  bars.
- Press `blue` to go back to the automatic length.

## Commit

`shift` + T4 (**commit**) waits for the selected lane's next note. From that
note, what every lane plays is written into it as notes: at 1.00x, no offset,
trims at the edges, no reset. Every lane is then exactly the loop's length and
they all start together each time round. Nothing changes at the commit, and
`orange` (or a tape key) plays it from the left as you heard it, ready to play
onto the tape.

- The loop stays the same length, or doubles once (not past 16 bars) if a
  lane's reset every was longer than the loop.
- A lane whose pattern is longer still is written as far as the loop goes and
  then repeats with the loop.
- What a halving hid is let go.
- Lanes of the same pitch become one; a note on the same pulse is kept once.
- A lane holds at most 64 notes; a lane that played more is cut off there.

Press `shift` + T4 again while it waits to call it off. Undo does not go back
past a commit.
