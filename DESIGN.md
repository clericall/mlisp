# MLESP iOS — design direction

## Audience and tone

One player running a jailbroken iPhone as a second-screen radar beside a PC
match. The app is field equipment: it should read at arm's length in a dark
room, never ask for setup, and never pretend a link is healthy when it is not.

## Reference

Braun control panels and a bench oscilloscope: flat graphite surfaces, hairline
rules, one signal colour, numeric readouts. Not a SaaS dashboard, not a game HUD.

## Type

| role | face | size / weight | use |
|---|---|---|---|
| display | Avenir Next Condensed Demi Bold | 32–44, tracking +1 | wordmark, screen title |
| label | Avenir Next Medium | 11–13, tracking +0.8 | captions, buttons |
| body | Avenir Next Regular | 13–15 | sentences, logs |
| data | SF Mono Regular / Medium | 10–18 | pid, port, counts, timestamps |

No italic. No all-caps body copy. Labels only are uppercase.

## Palette

| token | hex | use |
|---|---|---|
| ink | `#070A08` | app and page background |
| panel | `#0E1310` | radar surface, log strip |
| panel-2 | `#131B16` | controls, pills |
| line | `#26322B` | 1 px rules and borders |
| text | `#E9EFE6` | primary copy |
| dim | `#96A298` | secondary copy |
| faint | `#7C897E` | metadata (still ≥ 4.5:1 on ink) |
| signal | `#C9F75A` | healthy link, primary action |
| signal-dim | `#7E9C3C` | pressed action |
| ally | `#63B8FF` | camp 1 |
| threat | `#FF5D5D` | camp 2 |
| neutral | `#F3C94F` | unknown camp, warnings |

One accent. No purple, no glow, no glass.

## Spacing

4-based: 4, 8, 12, 16, 20, 24, 32, 48, 64. Screen gutter 18. Panel radius 3,
button radius 2, status pill radius 12. Only the pill is fully rounded.

## Motion

- Status dot: 1.6 s ease-in-out opacity pulse while scanning.
- Button press: scale 0.985, 120 ms.
- Nothing else animates. Radar redraws are instantaneous.
- `UIAccessibilityIsReduceMotionEnabled` disables the pulse and button scale.

## Structure

Single screen, no tabs: fixed header (wordmark, status pill) → square tactical
grid → 2 × 2 telemetry strip → event log → one full-width action. On short
screens the content scrolls; the header stays put. Real values only: port, pid,
entity count, daemon state.

## Web landing

Same tokens, Space Grotesk display + IBM Plex Mono for source URLs. Asymmetric
two-column install/source layout separated by hairlines; a package facts table
instead of feature cards. No stock imagery. Copy is specific about the
jailbreak requirement and unsigned feed.
