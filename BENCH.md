# BENCHMARKING

How much memory and CPU moonchild uses, compared with other Wayland
compositors.

All runs were on an i7-4770HQ with foot as the client.

- Memory is PSS, which splits shared library pages fairly between the processes
  using them. RSS is in brackets.
- CPU is the share of one core.
- "Redrawing nonstop" means one full-screen window updating as fast as it can.
- Wakeups and CPU are summed over every thread of every process listed.

## MOONCHILD VS MINIMAL WLROOTS COMPOSITORS

Each compositor ran on its own, with one headless 1280x720 output and wlroots'
software renderer (pixman).

|                        | moonchild      | dwl            | tinywl         |
|------------------------|----------------|----------------|----------------|
| Binary (stripped)      | 78 KB          | 100 KB         | 28 KB          |
| Threads                | 1              | 1              | 1              |
| Memory, idle           | 8.6 MB (19 MB) | 7.1 MB (14 MB) | 5.9 MB (12 MB) |
| CPU, idle              | 0%             | 0%             | 0%             |
| Wakeups, idle          | 1 burst/min    | 0              | 0              |
| CPU, redrawing nonstop | 4.6%           | 4.5%           | n/a            |
| Built-in bar           | yes            | no             | no             |

## MOONCHILD VS NIRI AND NIRI+NOCTALIA

niri can't run headless, so for this comparison every compositor ran nested
inside the same headless host using the real GPU (wlroots' GLES2 renderer).

- Memory is higher than in the first table for every compositor, because the
  GPU driver (Mesa) is loaded.
- CPU includes the cost of nesting.
- niri used its own config. Noctalia 5.7 used its own config with three changes
  to keep it off the real session: no geolocation lookup, no polkit agent, and
  no idle lock or suspend. It also had a private D-Bus session.

|                        | moonchild       | niri           | niri + Noctalia                   |
|------------------------|-----------------|----------------|-----------------------------------|
| Binary (stripped)      | 78 KB           | 24 MB          | 24 MB + 25 MB                     |
| Threads                | 4 (3 are Mesa)  | 9              | 39 (niri 10, Noctalia 29)         |
| Memory, idle           | 42 MB (151 MB)  | 75 MB (187 MB) | 184 MB (431 MB)                   |
| CPU, idle              | 0%              | ~0%            | 0.4%                              |
| Wakeups, idle          | ~0.2/s          | ~3/s           | ~20/s                             |
| CPU, redrawing nonstop | 7%              | 11-13%         | 14%                               |
| Built-in bar           | yes             | no             | yes (Noctalia)                    |

## FINDINGS

1. **As light as they come.** moonchild is in the same class as dwl and tinywl,
   the barest wlroots compositors there are, while also shipping a bar, clock,
   battery display, icons and an alt-tab switcher.

2. **Same CPU as dwl.** With one full-screen window redrawing nonstop, both
   used about 4.5% of a core. That cost is wlroots compositing the screen in
   software. moonchild adds nothing measurable per frame.

3. **The extra ~1.5 MB over dwl is the bar's text rendering.** That's harfbuzz,
   freetype, fontconfig and its cache, the font file, and about 0.8 MB of
   cached glyphs. foot loads the same libraries, so in practice that memory is
   mostly shared. dwl users run a separate bar process, which loads its own
   copy of the same font stack.

4. **Idle is truly idle.** There's no CPU use and no wakeups except one burst
   on each minute's clock tick. That burst is the kernel asking the laptop's
   power-management chip for the battery level: 31 ms and about 54 context
   switches on the test machine. Every bar that shows a battery pays this, and
   once a minute is as rarely as it's worth polling.

5. **Memory with windows open depends on window size, not on moonchild.**
   moonchild's windows fill the screen, so their buffers are bigger than dwl's
   tiled ones: 27 MB vs 18 MB RSS with 4 windows. With identical window sizes
   the gap disappears.

6. **Against niri + Noctalia, the closest like-for-like desktop:**
   - **Memory:** moonchild, bar included, uses less than a quarter of it: 42 MB
     against 184 MB.
   - **Wakeups:** about 100 times fewer when idle, 0.2/s against 20/s.
   - **CPU:** about half when redrawing.
   - **Size:** 1 thread of its own against 39, and a 78 KB binary against 49
     MB.

   niri alone, with no bar at all, still uses nearly twice moonchild's memory
   and wakes up about 15 times as often.

## BOTTOM LINE

moonchild matches the lightest wlroots compositors on CPU and idle behaviour.
It's about 1.5 MB heavier than dwl in memory, all of it for the built-in bar,
and dwl would need a separate bar for the same features. Against a full desktop
like niri + Noctalia it's several times lighter on every measure.
