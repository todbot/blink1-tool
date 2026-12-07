#!/usr/bin/env python3
#
# tests for blink1-tiny-server (also somewhat useful for blink1-lib)
# 21 Nov 2025 - @todbot / Tod Kurt
#

import subprocess
import time
import json
import sys
import signal
import urllib.request
import urllib.error
import urllib.parse

SERVER_CMD = ["./blink1-tiny-server", "--port", "8000", "--quiet"]
BASE_URL   = "http://localhost:8000"

#
# --- Minimal test harness ----------------------------------------------------
#

tests = []

def test(func):
    """Decorator to register tests."""
    tests.append(func)
    return func

def run_test(name, func):
    print(f"--- {name} ---")
    try:
        func()
        print("PASS\n")
    except Exception as e:
        print("FAIL:", e, "\n")
        raise

#
# --- http get helpers ------------------------------------------------------------
#

def http_get(path):
    """Return (status_code, body) from a GET request."""
    url = BASE_URL + path
    try:
        with urllib.request.urlopen(url) as resp:
            return resp.status, resp.read().decode().strip()
    except urllib.error.HTTPError as e:
        return e.code, ""
    except urllib.error.URLError:
        return 1, ""

def http_get_json(path):
    """GET JSON and parse it. Raises on HTTP errors or invalid JSON."""
    code, out = http_get(path)
    if code != 200:
        raise RuntimeError(f"request failed ({code}) for {path}")
    try:
        return json.loads(out)
    except json.JSONDecodeError as e:
        raise RuntimeError(f"Invalid JSON from {path}: {e}\nOutput was:\n{out}")

#
# --- Helpers for JSON tests --------------------------------------------------
#

def assert_json_field(data, path, expected):
    """
    Example:
        assert_json_field(json_data, ["patterns", 0, "name"], "red flash")
    """
    cur = data
    for p in path:
        cur = cur[p]
    if cur != expected:
        raise AssertionError(f"JSON field {path} was '{cur}', expected '{expected}'")


def assert_any_matches(items, expected_pairs):
    """
    Pass if ANY dict in `items` has ALL key/value pairs in `expected_pairs`.
    """
    for item in items:
        if all(item.get(k) == v for k, v in expected_pairs.items()):
            return  # success
    raise AssertionError(f"No entry matched expected key/value pairs: {expected_pairs}")


def assert_none_matches(items, forbidden_pairs):
    """
    Pass if NO dict in `items` has ALL key/value pairs in `forbidden_pairs`.
    """
    for item in items:
        if all(item.get(k) == v for k, v in forbidden_pairs.items()):
            raise AssertionError(f"Found an entry that should NOT exist: {forbidden_pairs}")


def assert_playing(js):
    status = js.get("status", "")
    if not status.startswith("pattern play: playing "):
        raise AssertionError(f"Pattern not playing, status was '{status}'")


#
# --- Test definitions --------------------------------------------------------
#

@test
def test_server_alive():
    code, out = http_get("/blink1/id")
    if code != 200:
        raise AssertionError("Server did not respond to /blink1/id")

@test
def test_blink1_id_json_valid():
    js = http_get_json("/blink1/id")
    assert_json_field(js, ["status"], "blink1 id")
    # only if blink1 is plugged in
    #if "blink1_id" not in js:
    #    raise AssertionError("JSON missing 'blink1_id'")

@test
def test_patterns_contains_red_flash():
    js = http_get_json("/blink1/patterns")
    if "patterns" not in js:
        raise AssertionError("Missing 'patterns' in JSON")
    assert_any_matches(js["patterns"], {"name": "red flash",
                                        "pattern": "9,#ff0000,0.5,0,#000000,0.5,0"})

@test
def test_patterns_contains_policecar():
    js = http_get_json("/blink1/pattern")
    if "patterns" not in js:
        raise AssertionError("Missing 'patterns' in JSON")
    assert_any_matches(js["patterns"], {"name": "policecar",
                                        "pattern": "6,#ff0000,0.3,1,#0000ff,0.3,2,#000000,0.1,0,#ff0000,0.3,2,#0000ff,0.3,1,#000000,0.1,0"})

@test
def test_pattern_play():
    js = http_get_json("/blink1/pattern/play?pname=red+flash&count=3")
    assert_json_field(js, ["status"], "pattern play: playing red flash")
    assert_json_field(js, ["pname"], "red flash")
    assert_json_field(js, ["count"], 3)
    assert_json_field(js, ["pattern"], "9,#ff0000,0.50,0,#000000,0.50,0")

@test
def test_add_pattern():
    js = http_get_json("/blink1/pattern/add?pname=todtest&pattern=3,%23FF00FF,0.5,0,%23000000,0.5,0")
    assert_json_field(js, ["status"], "pattern add: pattern 'todtest' added")
    assert_json_field(js, ["pname"], "todtest")
    assert_json_field(js, ["pattern"], {"name": "todtest", "id": "todtest",
                                        "pattern": "3,#FF00FF,0.5,0,#000000,0.5,0",
                                        "repeats": 3, "playing": False})
    #if js["pname"] != "todtest":
    #    raise AssertionError("Field 'pname' incorrect in JSON")

@test
def test_patterns_contain_test():
    js = http_get_json("/blink1/pattern")
    if "patterns" not in js:
        raise AssertionError("Missing 'patterns' in JSON")
    assert_any_matches(js["patterns"], {"name": "todtest",
                                        "pattern": "3,#FF00FF,0.5,0,#000000,0.5,0"})

@test
def test_patterns_del():
    js = http_get_json("/blink1/pattern/del?pname=todtest")
    assert_json_field(js, ["status"], "pattern 'todtest' deleted")
    assert_json_field(js, ["pname"], "todtest")
    # fetch pattern list again and look for deleted entry
    js = http_get_json("/blink1/patterns")
    assert_none_matches(js["patterns"], {"name": "todtest"})

@test
def test_common_response_shape():
    for path in ["/blink1/", "/blink1/red", "/blink1/off"]:
        js = http_get_json(path)
        for key in ("status", "version", "rgb", "millis"):
            if key not in js:
                raise AssertionError(f"Response from {path} missing field '{key}'")

@test
def test_fadeToRGB_rgb_echoed():
    js = http_get_json("/blink1/fadeToRGB?rgb=FF00FF")
    assert_json_field(js, ["rgb"], "#ff00ff")

@test
def test_lastColor_tracks_red():
    http_get_json("/blink1/red")
    js = http_get_json("/blink1/lastColor")
    assert_json_field(js, ["status"], "success")
    assert_json_field(js, ["lastColor"], "#ff0000")

@test
def test_pattern_play_unknown_pname():
    js = http_get_json("/blink1/pattern/play?pname=doesnotexist")
    assert_json_field(js, ["status"], "pattern play: no pattern with that name")

@test
def test_pattern_add_missing_pattern_arg():
    js = http_get_json("/blink1/pattern/add?pname=onlyname")
    assert_json_field(js, ["status"], "pattern add: no pattern added")
    assert_json_field(js, ["pattern"], "")
    js = http_get_json("/blink1/pattern/add")
    assert_json_field(js, ["status"], "must specify 'name' and 'pattern' string")

@test
def test_pattern_del_missing_pname():
    js = http_get_json("/blink1/pattern/del")
    assert_json_field(js, ["status"], "must specify 'name' or 'id'")

@test
def test_unknown_endpoint_404():
    code, _ = http_get("/blink1/doesnotexist")
    if code != 404:
        raise AssertionError(f"Expected 404, got {code}")

@test
def test_malformed_id_no_crash():
    http_get("/blink1/on?id=,")
    # server should still respond after malformed id
    code, _ = http_get("/blink1/id")
    if code != 200:
        raise AssertionError("Server stopped responding after malformed id= arg")
    
@test
def test_fadeToRGB_rgb_off():
    js = http_get_json("/blink1/off")
    assert_json_field(js, ["rgb"], "#000000")

@test
def test_pattern_play_inline_pattern():
    js = http_get_json("/blink1/pattern/play?pattern=3,%23ff00ff,0.5,0,%23000000,0.5,0")
    assert_json_field(js, ["status"], "pattern play: playing 3,#ff00ff,0.5,0,#000000,0.5,0")
    assert_json_field(js, ["pattern"], "3,#ff00ff,0.50,0,#000000,0.50,0")

@test
def test_patterns_count_stable_after_add_del():
    js = http_get_json("/blink1/patterns")
    count_before = len(js["patterns"])
    http_get_json("/blink1/pattern/add?pname=counttest&pattern=1,%23ff0000,0.5,0")
    http_get_json("/blink1/pattern/del?pname=counttest")
    js = http_get_json("/blink1/patterns")
    count_after = len(js["patterns"])
    if count_before != count_after:
        raise AssertionError(f"Pattern count changed: {count_before} → {count_after}")

@test
def test_pattern_play_overlong_no_crash():
    patt = "1" + ",%230,0,0" * 140
    js = http_get_json("/blink1/pattern/play?pattern=" + patt)
    assert_playing(js)
    if len(js["pattern"].split(",")) != 1 + 3*32:
        raise AssertionError("Overlong pattern not capped at 32 lines")
    code, _ = http_get("/blink1/id")
    if code != 200:
        raise AssertionError("Server stopped responding after overlong pattern")

@test
def test_pattern_play_bad_pattern():
    js = http_get_json("/blink1/pattern/play?pattern=1,%23ff0000")
    status = js.get("status", "")
    if "error" not in status:
        raise AssertionError(f"Expected error in status for bad pattern, got '{status}'")

@test
def test_id_at_max_devices_no_crash():
    js = http_get_json("/blink1/off?id=32")
    assert_json_field(js, ["rgb"], "#000000")

@test
def test_random_blocking_capped():
    start = time.time()
    http_get_json("/blink1/random?count=255&millis=60000")
    if time.time() - start > 15:
        raise AssertionError("/blink1/random blocked too long")

@test
def test_named_color_endpoints():
    named = {"on": "#ffffff", "off": "#000000", "red": "#ff0000",
             "green": "#00ff00", "blue": "#0000ff", "cyan": "#00ffff",
             "yellow": "#ffff00", "magenta": "#ff00ff"}
    for name, rgb in named.items():
        js = http_get_json("/blink1/" + name)
        assert_json_field(js, ["rgb"], rgb)

@test
def test_fadeToRGB_color_formats():
    # distinct channel values so r/g/b swaps get caught
    for arg in ["%23123456", "123456", "0x123456", "18,52,86", "0x12,0x34,0x56"]:
        js = http_get_json("/blink1/fadeToRGB?rgb=" + arg)
        assert_json_field(js, ["rgb"], "#123456")

@test
def test_fadeToRGB_uppercase_hex():
    js = http_get_json("/blink1/fadeToRGB?rgb=%23ABCDEF")
    assert_json_field(js, ["rgb"], "#abcdef")

@test
def test_lastColor_tracks_fadeToRGB():
    http_get_json("/blink1/fadeToRGB?rgb=%23123456")
    js = http_get_json("/blink1/lastColor")
    assert_json_field(js, ["lastColor"], "#123456")

@test
def test_time_arg_rounds_to_millis():
    for t, ms in [("0.3", 300), ("2.01", 2010), ("8.19", 8190), ("1", 1000)]:
        js = http_get_json("/blink1/fadeToRGB?rgb=ff0000&time=" + t)
        assert_json_field(js, ["millis"], ms)

@test
def test_pattern_play_normalizes():
    # uppercase hex, no '#', integer times, and spaces all normalize
    patt = urllib.parse.quote("2, #FF0000, 1, 1, 00FF00 ,0.25,2")
    js = http_get_json("/blink1/pattern/play?pattern=" + patt)
    assert_playing(js)
    assert_json_field(js, ["pattern"], "2,#ff0000,1.00,1,#00ff00,0.25,2")

@test
def test_pattern_play_channel_order():
    js = http_get_json("/blink1/pattern/play?pattern=1,%23123456,0.5,0")
    assert_json_field(js, ["pattern"], "1,#123456,0.50,0")

@test
def test_pattern_play_max_lines():
    patt = "1" + "".join(f",%23{i:02x}0000,0.1,0" for i in range(32))
    js = http_get_json("/blink1/pattern/play?pattern=" + patt)
    assert_playing(js)
    lines = js["pattern"].split(",")[1:]
    if len(lines) != 3*32:
        raise AssertionError(f"Expected 32 lines, got {len(lines)//3}")
    if lines[-3] != "#1f0000":
        raise AssertionError(f"Last line color was {lines[-3]}, expected #1f0000")

@test
def test_pattern_add_then_play_by_pname():
    http_get_json("/blink1/pattern/add?pname=colortest&pattern=4,%23ABCDEF,0.5,1")
    js = http_get_json("/blink1/pattern/play?pname=colortest")
    assert_playing(js)
    assert_json_field(js, ["pattern"], "4,#abcdef,0.50,1")
    http_get_json("/blink1/pattern/del?pname=colortest")

@test
def test_builtin_patterns_all_play():
    js = http_get_json("/blink1/patterns")
    for p in js["patterns"]:
        pjs = http_get_json("/blink1/pattern/play?pname=" + urllib.parse.quote(p["name"]))
        assert_playing(pjs)

@test
def test_lastColor_tracks_off():
    http_get_json("/blink1/off")
    js = http_get_json("/blink1/lastColor")
    assert_json_field(js, ["lastColor"], "#000000")

@test
def test_percent_in_args_no_crash():
    for pname in ["%s", "%s%s%s%s", "%M", "50%"]:
        arg = urllib.parse.quote(pname)
        js = http_get_json("/blink1/pattern/add?pname=" + arg + "&pattern=1,%23ff0000,0.5,0")
        assert_json_field(js, ["pname"], pname)
        http_get_json("/blink1/patterns")
        http_get_json("/blink1/pattern/del?pname=" + arg)

@test
def test_status_matches_blink1control():
    for path, status in [("/blink1", "blink1 id"),
                         ("/blink1/", "blink1 id"),
                         ("/blink1/enumerate", "blink1 enumerate"),
                         ("/blink1/patterns", "pattern results")]:
        js = http_get_json(path)
        assert_json_field(js, ["status"], status)
    # these also have an error if no blink(1)
    for path, status in [("/blink1/red", "blink1 red"), ("/blink1/off", "blink1 off")]:
        js = http_get_json(path)
        if js["status"] not in (status, status + ": error: no blink1 found"):
            raise AssertionError(f"Bad status for {path}: '{js['status']}'")

@test
def test_blink1_same_as_id():
    js = http_get_json("/blink1")
    js_id = http_get_json("/blink1/id")
    assert_json_field(js, ["blink1_serialnums"], js_id["blink1_serialnums"])
    for serial in js["blink1_serialnums"]:
        if serial != serial.upper():
            raise AssertionError(f"Serial number '{serial}' not uppercase")

@test
def test_fadeToRGB_response_fields():
    js = http_get_json("/blink1/fadeToRGB?rgb=%23FF00FF&time=2.7&ledn=1")
    for key, val in {"lastColor": "#ff00ff", "lastTime": 2.7, "lastMillis": 2700,
                     "lastLedn": 1, "cmd": "fadeToRGB"}.items():
        assert_json_field(js, [key], val)
    js = http_get_json("/blink1/lastColor?ledn=1")
    for key, val in {"lastColor": "#ff00ff", "lastLedn": 1, "cmd": "lastColor"}.items():
        assert_json_field(js, [key], val)
    for j in (js, http_get_json("/blink1/fadeToRGB?rgb=ff0000")):
        if not isinstance(j.get("blink1_serialnums"), list):
            raise AssertionError("Missing 'blink1_serialnums' in JSON")

@test
def test_lastColor_per_led():
    http_get_json("/blink1/fadeToRGB?rgb=112233&ledn=1")
    http_get_json("/blink1/fadeToRGB?rgb=445566&ledn=2")
    for ledn, color in [(0, "#112233"), (1, "#112233"), (2, "#445566")]:
        js = http_get_json(f"/blink1/lastColor?ledn={ledn}")
        assert_json_field(js, ["lastColor"], color)

@test
def test_random_rgb_is_lastColor():
    colors = set()
    for i in range(3):
        js = http_get_json("/blink1/random?millis=20")
        colors.add(js["rgb"])
        assert_json_field(http_get_json("/blink1/lastColor"), ["lastColor"], js["rgb"])
    if len(colors) == 1:
        raise AssertionError(f"Random color always {colors}")

@test
def test_fadeToRGB_names_and_short_hex():
    for arg, rgb in [("orange", "#ffa500"), ("RED", "#ff0000"), ("rebeccapurple", "#663399"),
                     ("%23f0f", "#ff00ff"), ("f0f", "#ff00ff"), ("200", "#220000")]:
        js = http_get_json("/blink1/fadeToRGB?rgb=" + arg)
        assert_json_field(js, ["lastColor"], rgb)

@test
def test_fadeToRGB_bad_color_ignored():
    http_get_json("/blink1/fadeToRGB?rgb=123456")
    for arg in ["garbage", "%23ff00f", "%23gg0000", "zzzzzz", "rgb(1,2,3)", ""]:
        js = http_get_json("/blink1/fadeToRGB?rgb=" + urllib.parse.quote(arg, safe="%"))
        if not js["status"].startswith("bad hex color specified"):
            raise AssertionError(f"Bad color '{arg}' got status '{js['status']}'")
        assert_json_field(http_get_json("/blink1/lastColor"), ["lastColor"], "#123456")
    js = http_get_json("/blink1/fadeToRGB")
    if not js["status"].startswith("bad hex color specified"):
        raise AssertionError(f"Missing color got status '{js['status']}'")

@test
def test_patterns_fields_and_order():
    for name in ["One", "Two Words", "three"]:
        http_get_json("/blink1/pattern/add?pattern=5,%23ff0000,0.5,0&pname=" + urllib.parse.quote(name))
    http_get_json("/blink1/pattern/del?pname=One")
    http_get_json("/blink1/pattern/add?pattern=5,%23ff0000,0.5,0&pname=four")
    js = http_get_json("/blink1/patterns")
    names = [p["name"] for p in js["patterns"]]
    if names[:4] != ["four", "three", "Two Words", "red flash"]:
        raise AssertionError(f"Wrong pattern order: {names[:4]}")
    assert_json_field(js, ["patterns", 2], {"name": "Two Words", "id": "twowords", "repeats": 5,
                                            "pattern": "5,#ff0000,0.5,0", "playing": False})
    assert_json_field(js, ["patterns", 3], {"name": "red flash", "id": "redflash", "repeats": 9,
                                            "pattern": "9,#ff0000,0.5,0,#000000,0.5,0",
                                            "playing": False, "locked": True})
    for name in ["Two Words", "three", "four"]:
        http_get_json("/blink1/pattern/del?pname=" + urllib.parse.quote(name))

@test
def test_pattern_name_arg_and_id():
    js = http_get_json("/blink1/pattern/add?name=By+Name&pattern=1,%23ff0000,0.1,0")
    assert_json_field(js, ["pattern", "name"], "By Name")
    for arg in ["name=By+Name", "pname=By+Name", "pname=byname", "name=byname"]:
        assert_playing(http_get_json("/blink1/pattern/play?" + arg))
    js = http_get_json("/blink1/pattern/del?name=byname")
    assert_json_field(js, ["status"], "pattern 'byname' deleted")
    js = http_get_json("/blink1/pattern/del?name=byname")
    assert_json_field(js, ["status"], "pattern del: no pattern deleted")

@test
def test_big_numbers_capped():
    js = http_get_json("/blink1/blink?count=300&time=0.01")
    assert_json_field(js, ["count"], 255)
    js = http_get_json("/blink1/fadeToRGB?rgb=ff0000&time=120")
    assert_json_field(js, ["lastMillis"], 65535)
    js = http_get_json("/blink1/fadeToRGB?rgb=ff0000&time=-1")
    assert_json_field(js, ["lastMillis"], 200)
    js = http_get_json("/blink1/pattern/play?pattern=1,%23ff0000,120,0")
    assert_json_field(js, ["pattern"], "1,#ff0000,65.54,0")  # 65.535, rounded

@test
def test_cors():
    for method in ["GET", "OPTIONS"]:
        req = urllib.request.Request(BASE_URL + "/blink1/id", method=method)
        with urllib.request.urlopen(req) as resp:
            if resp.headers.get("Access-Control-Allow-Origin") != "*":
                raise AssertionError(f"No CORS header for {method}")
    # preflight shouldn't do anything
    http_get_json("/blink1/red")
    req = urllib.request.Request(BASE_URL + "/blink1/blue", method="OPTIONS")
    urllib.request.urlopen(req).close()
    assert_json_field(http_get_json("/blink1/lastColor"), ["lastColor"], "#ff0000")

@test
def test_tilde_in_url():
    js = http_get_json("/blink1/pattern/play?pname=~blink:red-3&millis=5")
    assert_json_field(js, ["pname"], "~blink:red-3")
    assert_json_field(js, ["millis"], 5)

#
# --- Main runner -------------------------------------------------------------
#

def main():
    # Start server
    print("Starting server:", " ".join(SERVER_CMD))
    server = subprocess.Popen(SERVER_CMD)

    # give it time to start
    time.sleep(0.5)

    # run tests
    failed = False
    for t in tests:
        try:
            run_test(t.__name__, t)
        except Exception:
            failed = True

    # shut down server
    server.send_signal(signal.SIGINT)
    try:
        server.wait(timeout=2)
    except subprocess.TimeoutExpired:
        server.kill()

    if failed:
        print("Some tests FAILED.")
        sys.exit(1)
    else:
        print("All tests PASSED.")
        sys.exit(0)

if __name__ == "__main__":
    main()
