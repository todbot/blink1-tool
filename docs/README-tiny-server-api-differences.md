# blink1-tiny-server vs node-blink1-server

Differences between the HTTP APIs of `blink1-tiny-server` ("tiny") and
`node-blink1-server` ("node"), as of 7 Dec 2026. The API docs are
[app-url-api.md](https://github.com/todbot/blink1/blob/main/docs/app-url-api.md).

Differences marked **FIXED** were fixed in tiny after this was written,
so their descriptions are how it used to be.

Found by sending the same requests to both, with an mk2 and an mk3 plugged in.
node was the unreleased version after 2.1.0. They were run one at a time, as
they can't share blink(1)s on MacOS. Unplugging a blink(1) wasn't tested.

For each difference:

- **Breaks** — would it break a program written for node? (For the reverse,
  see #30)
- **Fix** — how hard it'd be to fix in tiny. Easy is a few lines. Medium is up
  to about 50 lines, or changes blink1-lib, which blink1-tool also uses
- `*` — fixing it could break a program written for tiny


## Already known

- tiny doesn't have meta-patterns, like `~blink:red-3`.
  Fix: Medium, but needs #15 first
- tiny doesn't have `/blink1/pattern/queue`.
  Fix: Easy. node's is always empty when run from its `cli.js`, so tiny could
  just return an empty list
- tiny plays patterns on the blink(1), so they're limited to its memory.
  On purpose


## Crash

1. **FIXED** `pattern/play?pname=%25s` crashes tiny, as it uses the JSON
   response as a printf format. Any web page could trigger it.
   Fix: Easy


## Likely to break programs

2. **FIXED** Most `status` text is different.
   - tiny: e.g. `blink1 set color #ff0000`
   - node: e.g. `blink1 red`, or `success` for `fadeToRGB`
   - Breaks: if it checks `status`. Fix: Easy`*`, but changes many tests

3. **FIXED** `fadeToRGB` and `lastColor` responses are missing fields.
   - tiny: neither has `blink1_serialnums`, `lastLedn`, or `cmd`. `fadeToRGB`
     also doesn't have `lastColor`, `lastTime`, or `lastMillis`
   - node: has them
   - Breaks: yes. Fix: Easy

4. **FIXED** `lastColor` is often wrong.
   - tiny: ignores `id` and `ledn`, and doesn't know about `random`, `blink`,
     or patterns
   - node: knows about all of those
   - Breaks: yes. Fix: Medium, patterns are the hardest part
   - Still different: during a pattern, tiny returns the blink(1)'s current
     color, even if it's fading. After one, an mk3's `ledn=2` returns LED 1's
     color

5. **FIXED** `/blink1/patterns` is missing fields.
   - tiny: only has `name` and `pattern`. New patterns are last
   - node: also has `id`, `repeats`, `playing`, and `locked`. New patterns are
     first
   - Breaks: yes. Fix: Easy for `id` and `repeats`, Medium for the others

6. **FIXED** `pattern/add` returns `pattern` differently.
   - tiny: a string
   - node: an object
   - Breaks: yes. Fix: Easy`*`

7. **FIXED** A bad or missing `rgb` in `fadeToRGB`.
   - tiny: turns off the LED
   - node: leaves it alone, and gives an error in `status`
   - Breaks: yes. Fix: Easy

8. **FIXED** Color names and short hex codes.
   - tiny: `orange` turns off the LED, `#f0f` becomes `#000f0f`
   - node: both work
   - Breaks: yes. Fix: Medium`*` (blink1-lib)

9. **FIXED** Pattern names and ids.
   - tiny: ignores `name`, only knows `pname`. Can't play by id, like `redflash`
   - node: both work
   - Breaks: yes. Fix: Easy

10. **FIXED** No CORS header, so web pages on other sites can't read responses.
    - tiny: doesn't have one
    - node: allows any site
    - Breaks: only web pages. Fix: Easy

11. **FIXED** `/blink1`
    - tiny: returns a status and the current color
    - node: same as `/blink1/id`
    - Breaks: yes. Fix: Easy

12. **FIXED** `random` returns the wrong color.
    - tiny: `rgb` is always `#000000`
    - node: `rgb` is the random color
    - Breaks: yes. Fix: Easy

13. **FIXED** Stopping patterns with `pattern/stop`, `off`, or colors.
    - tiny: only stops them on one blink(1)
    - node: stops them on all
    - Breaks: if more than one blink(1). Fix: Easy`*`

14. `pattern/stop?pname=x`
    - tiny: stops any pattern, even if `x` doesn't exist
    - node: only stops `x`
    - Breaks: sometimes. Fix: Medium

15. URLs with `~` in them.
    - tiny: everything from the `~` on is ignored, because of a bug in Mongoose
      before 7.19 (tiny uses 7.12)
    - node: works
    - Breaks: yes, and it stops meta-patterns from working
    - Fix, without changing Mongoose's source:
      - Easy: have tiny find the real end of the query string, as Mongoose keeps
        the whole request
      - Medium: update Mongoose to 7.19 or newer


## Might break programs

16. Which blink(1) is first, if there's more than one.
    - tiny: lowest serial number, same as blink1-tool
    - node: highest serial number
    - Breaks: if it doesn't use serial numbers. Fix: Medium`*`

17. **FIXED** Serial numbers.
    - tiny: can be lowercase
    - node: always uppercase
    - Breaks: if it compares them. Fix: Easy`*`

18. Unknown `id`, or no blink(1).
    - tiny: usually an error in `status`
    - node: uses the first blink(1), or acts like there is one
    - Breaks: rarely. Fix: Easy, but errors seem better

19. `blink1_id`
    - tiny: serial number and zeros. Missing if there's no blink(1)
    - node: host id and serial number
    - Breaks: only IFTTT. Fix: Easy

20. Deleting or replacing built-in patterns.
    - tiny: can
    - node: can't
    - Breaks: rarely. Fix: Medium

21. Deleting a pattern while it's playing.
    - tiny: keeps playing
    - node: stops
    - Breaks: rarely. Fix: Medium, easier after #14

22. Pattern steps with no time or `ledn`.
    - tiny: "bad pattern" error when played
    - node: works
    - Breaks: rarely. Fix: Medium (blink1-lib)
    - Color names in patterns didn't work either. Fixing #8 fixed that

23. **FIXED** Big numbers.
    - tiny: wrap around. 256 repeats is forever, `count=300` is 44, and a
      120 second step is 54 seconds
    - node: can go higher
    - Breaks: rarely. Fix: Easy to limit to the max, which is 255 times and
      65.5 seconds

24. Default times.
    - tiny: 0.3 seconds for `blink`, 0.2 for colors. `time` overrides `millis`
    - node: 0.5 seconds for `blink`, 0.1 for colors. `millis` overrides `time`
    - Breaks: only timing. Fix: Easy`*`

25. `/blink1/red/` (with a slash at the end) and `/blink1/input`
    - tiny: 404 error
    - node: both work
    - Breaks: rarely. Fix: Easy


## Probably keep

These change how it looks, but shouldn't break programs, except #30.

26. Gamma correction: tiny sends `#808080` to the blink(1) as `#373737`, node
    sends it as-is. Fix: Easy`*`

27. Pattern fades: tiny fades for the whole step. node fades for half of it.
    Fixing it would use twice as much of the blink(1)'s pattern memory

28. `fadeToRGB` and `random` while a pattern is playing: tiny stops the pattern,
    because blink(1) firmware does. node keeps playing it. Fix: Hard

29. Playing a pattern while another is playing: tiny replaces it. node plays
    both at once, so they fight

30. Extras in tiny that would break a program if used with node: `bright`,
    `/blink1/servertickle`, `pattern/play?pattern=`, `255,0,255` colors,
    `/blink1/list`, `pattern/dump`, `blinkserver`, and POST


## Found later

31. Small missing fields. `blink` doesn't return `count` if it wasn't given.
    `pattern/play` and `pattern/stop` don't return `blink1_id`, or `pname` if it
    wasn't given. Breaks: rarely. Fix: Easy


## Bugs in node-blink1-server

tiny shouldn't copy these:

- `ledn=3` or a negative time returns `success`, but the blink(1) can't be used
  for at least 5 seconds
- Stopping a pattern by name, or deleting it while it's playing, can send its
  last color to the wrong blink(1)
- `/blink1/RED`, or playing a pattern added as `foo`, gives a 500 error
- On this Mac it only listens on IPv6, so `127.0.0.1` doesn't work.
  `localhost` does
- Fades take half as long as `time`. The docs say all of it, like tiny does
