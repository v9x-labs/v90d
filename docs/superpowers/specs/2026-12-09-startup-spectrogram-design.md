# Start-up spectrogram on the call log page

Approved by George, 2026-12-09 23:15 UTC.

## Why

A member's WebTV failed to connect at V.FC and then at V.32bis. The only way we
could see what happened on the line was a phone video of their TV, its sound
turned into a spectrogram on our side. The box hears the line itself, and
better than the video: each direction on its own, at the line's level, with no
room noise. A member who can screenshot their call page saves us the guesswork.

## Goals

- Every answered or placed call keeps a spectrogram of its start-up: up to
  20 s from the answer, 0 to 4000 Hz, received and sent drawn as two strips.
- The call log page (`/calls/log?port=N&call=M`) draws them, with the call's
  negotiation events (`st_neg_t.events`: tone, train, data, and so on) marked
  on the time axis.
- Same picture on Netstalgia's call pages (nsdiald, their session).

## Non-goals and anti-goals

- No audio is kept. Only band levels, and only before data mode: the helper
  is frozen when data mode starts, so nothing a user sends is ever kept.
- No change to how calls negotiate; this only watches.
- Must not cost a live call: if the HT802's CPU can't afford it next to
  V.90, it is not shipped on that device.

## Approaches

1. **Library helper, browser draws (chosen).** libv90modem gets
   `v90m_spec_*`: 64 bands of 62.5 Hz, 50 slices a second, one byte per cell
   in 0.5 dB steps (64 KB per direction for 20 s). v90d and nsdiald share it.
   The browser draws the bytes on a canvas, so the device renders nothing.
2. Keep the start-up audio and let the browser or our tools compute the
   picture. More flexible, but it is call audio (the bench-only `/benchcap`
   path needs an admin password for that reason), 320 KB per direction, and
   members would have to send files instead of a screenshot.
3. v90d-only code. Faster to start, but nsdiald would build its own, and the
   two pictures would differ. Modem-side code belongs in the library.

## Design (v90d side)

- **Capture.** `srv` gives each call two `v90m_spec_t` instances through
  `v90m_spec_attach(m, rx, tx)`. The library feeds both from the modem's own
  tick and freezes both at the data-mode event, at hangup, or at 20 s; the
  host cannot keep anything past that point (agreed with the libv90modem
  session, 2026-12-09). 64 KB per instance, so 256 KB live for both HT802
  ports.
- **Storage.** On freeze, `srv` writes one file per call to tmpfs,
  `/tmp/v90d.spec/<port>-<call>.bin`, written with the library's
  `v90m_spec_write()` for each direction (received, then sent). Its versioned
  header (magic, version, rate, bands, slices, start ms) is the one nsdiald
  writes too; the page reads that, never the struct. Levels are 0.5 dB steps,
  0 = -100 dBm0, 200 = 0 dBm0.
  The last 4 calls per port are kept; older files are deleted. RAM cost at
  most 4 x 2 ports x 128 KB = 1 MB; measure free RAM on the HT802 and lower
  the count if needed.
- **Serving.** `GET /calls/spec?port=N&call=M` returns that file as
  `application/octet-stream`, behind the same login as the call pages.
  404 when it is gone.
- **Drawing.** The call log page gains a canvas block: two strips (caller,
  us), the same color scale as our desktop spectrograms (dark blue to red to
  white), a seconds axis, a Hz axis, and a vertical line at each negotiation
  event labelled with its stage and modulation. Plain JavaScript, no
  library; keep it small for flash.
- **HT813 dial-out.** The FXO line's calls get the same capture; "caller"
  and "us" swap labels for outgoing calls (`st_call_t.outgoing`).

## Order

After v0.18.1-rc1 (the WebTV V.FC fix). v90d starts with the page and the
storage against a stub of the helper's API. The helper ships in libv90modem
0.8.11 (George, 2026-12-09), so the v90d release that pins 0.8.11 carries
this page.

## Left to the builder

- Exact canvas sizes and label placement.
- How the stub is swapped for the real helper.

## Tests

- cfg: `/calls/spec` serves the file, 404s a missing one, refuses without a
  login, and rejects a bad port or call.
- srv: a synthetic call feeds known tones; the stored file has the right
  header and the tone in the right band; files beyond 4 per port are deleted;
  nothing is captured after data mode.
- Bench: Courier calls at V.90, V.FC and V.32bis; the page shows the
  expected start-up signals in each direction, and the CPU stays below the
  level that would hurt the call (blocks resent, download speed unchanged
  against 0.18.1-rc1).
