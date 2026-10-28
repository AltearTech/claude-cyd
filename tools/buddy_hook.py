#!/usr/bin/env python3
"""Claude Code hook -> CYD buddy.

Reads the hook event JSON on stdin and pushes a status + usage snapshot to the
local bridge (buddy_bridge.py, spawned on demand), which relays it to the
CYD over the USB cable or WiFi. The device is a passive stats dashboard (the orange
Clawd mascot reacts to what Claude is doing); status events are non-blocking
and never affect Claude's own permission flow.

Per event it sends: current activity, project name, and today's usage rollup
(tokens, all-time tokens, tool calls, assistant turns, session count).

Config: ~/.claude/buddy.json  ->  {"token": "....", "port": 8787 (optional)}
Fail-open: any bridge/device error is swallowed (never blocks the session).
"""
import json
import os
import socket
import sys
import time
import unicodedata

CFG = os.path.join(os.path.expanduser("~"), ".claude", "buddy.json")
TOK_STATE = os.path.join(os.path.expanduser("~"), ".claude", "buddy_tokens.json")
RT_STATE = os.path.join(os.path.expanduser("~"), ".claude", "buddy_rt.json")
Q_STATE = os.path.join(os.path.expanduser("~"), ".claude", "buddy_queue.json")


def _cfg():
    """Bridge endpoint, device token, whether the bridge is ours to spawn, and
    the optional daily token budget ("budget": 2000000 -> on-device gauge;
    0/absent -> none) -- one read of buddy.json per event.
    The device no longer has an IP — the on-demand local bridge relays
    everything over USB or WiFi. An explicit "host" instead points at a bridge running
    on another machine (tools/HOOKS.md §4); we never try to spawn that one."""
    with open(CFG, "r", encoding="utf-8") as f:
        c = json.load(f)
    host = c.get("host") or "127.0.0.1:%d" % int(c.get("port", 8787) or 8787)
    try:
        budget = int(c.get("budget", 0) or 0)
    except (TypeError, ValueError):
        budget = 0  # a bad budget must not cost the event
    return host, c["token"], not c.get("host"), budget


def _http(method, host, path, tok, body=b"", timeout=5):
    """Minimal HTTP/1.0 client for the bridge -> (status, body bytes).
    urllib.request alone costs ~60-90 ms to import, paid on EVERY hook event;
    the bridge speaks HTTP/1.0 and closes after each response, so a raw socket
    is all this needs (and, talking to the host directly, it never goes
    through a system proxy). Raises OSError -- ConnectionRefusedError when no
    bridge is listening."""
    name, _, port = host.rpartition(":")
    if not name or not port.isdigit():  # no explicit port
        name, port = host, "80"
    name = name.strip("[]")  # "[::1]:8787"
    head = ("%s %s HTTP/1.0\r\nHost: %s\r\nX-Buddy-Token: %s\r\n"
            "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n"
            % (method, path, host, tok, len(body)))
    with socket.create_connection((name, int(port)), timeout=timeout) as s:
        s.sendall(head.encode("utf-8") + body)
        chunks = []
        while True:
            b = s.recv(4096)
            if not b:
                break
            chunks.append(b)
    raw = b"".join(chunks)
    status_line, _, rest = raw.partition(b"\r\n")
    parts = status_line.split(b" ", 2)
    if len(parts) < 2 or not parts[1].isdigit():
        raise OSError("bad HTTP response from bridge")
    return int(parts[1]), rest.partition(b"\r\n\r\n")[2]


DEBUG_LOG = os.path.join(os.path.expanduser("~"), ".claude", "buddy_hook_debug.jsonl")


def _debug_log(data):
    """buddy.json "debug_hooks": true -> each hook's raw input, strings cut to
    300 chars, appended to DEBUG_LOG (local only; for checking what Claude Code
    sends). shortcut: stops at 2 MB instead of rotating, delete it to resume."""
    def cut(v):
        if isinstance(v, str):
            return v[:300]
        if isinstance(v, dict):
            return {k: cut(x) for k, x in v.items()}
        if isinstance(v, list):
            return [cut(x) for x in v[:20]]
        return v
    try:
        if os.path.exists(DEBUG_LOG) and os.path.getsize(DEBUG_LOG) > 2_000_000:
            return
        with open(DEBUG_LOG, "a", encoding="utf-8") as f:
            f.write(json.dumps({"t": round(time.time(), 3), "argv": sys.argv[1:],
                                "in": cut(data)}, ensure_ascii=False) + "\n")
    except Exception:
        pass


def _cfg_value(key, default=None):
    try:
        with open(CFG, "r", encoding="utf-8") as f:
            return json.load(f).get(key, default)
    except Exception:
        return default


def _windowless(exe):
    """A console python.exe started without a console gets a terminal window of
    its own (a venv's python.exe is only a launcher that starts the real one
    as a child): use the pythonw.exe beside it when there is one."""
    w = os.path.join(os.path.dirname(exe), "pythonw.exe")
    if os.path.basename(exe).lower() == "python.exe" and os.path.isfile(w):
        return w
    return exe


def _bridge_python():
    """The interpreter that runs the bridge: buddy.json "python" when set (the
    USB link needs `pyserial`, which the Python running the hooks may not
    have), else this one -- either way its windowless twin."""
    p = _cfg_value("python")
    return _windowless(p if isinstance(p, str) and os.path.isfile(p) else sys.executable)


def _spawn_bridge():
    """Fire-and-forget: start the bridge headless, and the tray app beside it
    (buddy_tray.py, Windows or a Linux desktop: it keeps the bridge up and
    shows its state; a second copy exits at once). The current event is dropped (snapshot
    semantics — the next one heals the display); the bridge's port-bind makes
    concurrent spawns collapse to one instance."""
    import subprocess  # rare path: keep its import cost off every event
    here = os.path.dirname(os.path.abspath(__file__))
    kw = {"stdin": subprocess.DEVNULL, "stdout": subprocess.DEVNULL,
          "stderr": subprocess.DEVNULL, "close_fds": True}
    cmds = [[_bridge_python(), os.path.join(here, "buddy_bridge.py")]]
    if sys.platform == "win32":
        # DETACHED_PROCESS | CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP
        kw["creationflags"] = 0x00000008 | 0x08000000 | 0x00000200
    else:
        kw["start_new_session"] = True  # outlive the hook's process group
    tray = os.path.join(here, "buddy_tray.py")
    desktop = sys.platform == "win32" or bool(
        os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
    if desktop and os.path.isfile(tray) and _cfg_value("tray", True) is not False:
        cmds.append([_bridge_python(), tray])
    for cmd in cmds:
        try:
            subprocess.Popen(cmd, **kw)
        except Exception:
            pass


def _intensity(evt, tool):
    """Rolling-window session intensity: tool calls in the last 60s (burst) and
    distinct subagent spawns in the last 120s (agents). Persisted so the values
    decay between events instead of only reflecting this one call."""
    now = time.time()
    try:
        with open(RT_STATE, "r", encoding="utf-8") as f:
            st = json.load(f)
    except Exception:
        st = {}
    calls = [t for t in st.get("calls", []) if isinstance(t, (int, float))
             and now - t < 60]
    tasks = [t for t in st.get("tasks", []) if isinstance(t, (int, float))
             and now - t < 120]
    if evt == "PreToolUse":
        calls.append(now)
        if tool in ("Task", "Agent"):  # the subagent tool (renamed Agent)
            tasks.append(now)
    try:
        with open(RT_STATE, "w", encoding="utf-8") as f:
            json.dump({"calls": calls[-200:], "tasks": tasks[-50:]}, f)
    except Exception:
        pass
    return len(calls), len(tasks)


PAYLOAD_MAX = 1400    # event JSON budget (device ENVELOPE_MAX 1536 - token/kind)
QUEUE_IDLE_S = 900    # a session silent this long drops off the run queue
QUEUE_AGENT_S = 1800  # a subagent whose PostToolUse never came expires
ACT_PT = {"typing": "editando", "building": "executando", "reading": "lendo",
          "searching": "buscando", "planning": "planejando",
          "tooling": "ferramentas", "juggling": "delegando",
          "thinking": "pensando", "sweeping": "compactando"}


def _run_queue(data, evt, act, running, waiting, per=None):
    """The device's run-queue panel: every live session (most recent first)
    with what it's doing, and under it the subagents it is running. Shared by
    all sessions' hooks through Q_STATE. Returns up to 6 lines "<kind>|<text>"
    (s = session at work, i = idle session, a = subagent; home shows 3, or a
    picked project's own) and the projects page list (`per`: _today_stats)."""
    now = time.time()
    try:
        with open(Q_STATE, "r", encoding="utf-8") as f:
            st = json.load(f)
    except Exception:
        st = {}
    sessions = {k: v for k, v in (st.get("sessions") or {}).items()
                if isinstance(v, dict) and now - v.get("t", 0) < QUEUE_IDLE_S}
    agents = {k: v for k, v in (st.get("agents") or {}).items()
              if isinstance(v, dict) and now - v.get("t", 0) < QUEUE_AGENT_S}
    sid = str(data.get("session_id") or "")[:12]
    tool = str(data.get("tool_name", ""))
    if evt == "SessionEnd":
        sessions.pop(sid, None)
        agents = {k: v for k, v in agents.items() if v.get("sid") != sid}
    else:
        # short enough for a 111 px tile on the device (11 letters of VT323)
        label = (ACT_PT.get(act) or "trabalhando") if running else (
            "sua vez" if waiting else "ocioso")
        s0 = (sessions.get(sid) or {}).get("s0", now)  # first seen (the "Tempo" cell)
        # "id" (whole): the bridge opens this session in Claude Desktop on a tap
        sessions[sid] = {"p": _project(data), "a": label, "run": bool(running),
                         "k": act if running else "", "w": bool(waiting),
                         "t": now, "s0": s0, "id": str(data.get("session_id") or "")}
        if tool in ("Agent", "Task") and evt in ("PreToolUse", "PostToolUse",
                                                 "PostToolUseFailure"):
            key = str(data.get("tool_use_id") or "")
            if evt == "PreToolUse" and key:
                ti = data.get("tool_input") or {}
                desc = ti.get("description") or ti.get("subagent_type") or "subagente"
                agents[key] = {"sid": sid, "d": str(desc), "t": now}
            else:
                agents.pop(key, None)
    try:
        with open(Q_STATE, "w", encoding="utf-8") as f:
            json.dump({"sessions": sessions, "agents": agents}, f)
    except Exception:
        pass
    lines = []
    recent = sorted(sessions.items(), key=lambda kv: -kv[1].get("t", 0))
    for k, s in recent:
        kind = "s" if s.get("run") else "i"
        lines.append("%s|%s" % (kind, _screen_text("%s · %s" % (s.get("p"), s.get("a")), 40)))
        lines += ["a|" + _screen_text(a.get("d"), 40)
                  for a in agents.values() if a.get("sid") == k]
    return lines[:6], _projects(recent, agents, per or {}, now)


def _projects(recent, agents, per, now):
    """The device's projects page (Stream Deck style) and the per-project home
    a tile opens: sessions consolidated per project, the ones waiting for you
    first, then the busiest (Claude Code's Agent View order) ->
    [[name, sessions, working, subagents, activity, tokens today, tokens
    (session lifetimes), tools, turns, activity clip, waiting, age s]]
    (at most 12: two pages of six tiles). `recent` is newest-first; `per` maps
    a session id[:12] to its [tokens today, lifetime tokens, tools, turns]."""
    by = {}
    for k, s in recent:
        p = by.setdefault(s.get("p") or "?", {"n": 0, "run": 0, "ag": 0, "a": "", "k": "",
                                              "w": False, "t": 0, "s0": now,
                                              "st": [0, 0, 0, 0]})
        p["n"] += 1
        p["run"] += 1 if s.get("run") else 0
        p["ag"] += sum(1 for a in agents.values() if a.get("sid") == k)
        if not p["a"] or (s.get("run") and not p.get("ra")):
            # newest working session sets the label and the mascot's clip
            p["a"], p["k"], p["ra"] = s.get("a", ""), s.get("k", ""), bool(s.get("run"))
        p["w"] = p["w"] or bool(s.get("w"))
        p["t"] = max(p["t"], s.get("t", 0))
        p["s0"] = min(p["s0"], s.get("s0", now))
        p["st"] = [a + _int(b) for a, b in zip(p["st"], per.get(k) or [0, 0, 0, 0])]
    order = sorted(by.items(), key=lambda kv: (-(kv[1]["w"] and not kv[1]["run"]),
                                               -kv[1]["run"], -kv[1]["t"]))
    return [[_screen_text(name, 24), p["n"], p["run"], p["ag"], _screen_text(p["a"], 18)]
            + p["st"] + [p["k"], int(p["w"] and not p["run"]), int(now - p["s0"])]
            for name, p in order[:12]]


def _post_event(host, tok, payload, spawn):
    try:
        _http("POST", host, "/event", tok, json.dumps(payload).encode("utf-8"))
    except ConnectionRefusedError:
        if spawn:
            _spawn_bridge()  # bridge wasn't running; this event is dropped
        raise


def _ask_decision(host, tok, tool, spawn, timeout=26, detail=""):
    """Show an Allow/Deny prompt on the device, then poll the bridge for the
    tap. Returns "allow"/"deny", or "" on timeout/unreachable so the caller
    FAILS OPEN to Claude's normal permission prompt."""
    payload = dict({"tool": tool}, **({"c": detail} if detail else {}))
    d = _ask(host, tok, payload, spawn, timeout).get("decision", "")
    return d if d in ("allow", "deny") else ""


def _ask_detail(tool_input):
    """The one line of a tool call worth reading before allowing it (the
    command, file or URL), cut to what the device's command box holds."""
    ti = tool_input if isinstance(tool_input, dict) else {}
    for k in ("command", "file_path", "url", "pattern", "path"):
        if ti.get(k):
            return _screen_text(ti[k], 90)
    return ""


def _screen_text(s, n):
    """The device fonts cover Latin-1: keep those characters (accents and all),
    fold anything else to ASCII ("ő" -> "o"), drop what can't be folded,
    squeeze whitespace, cap the length."""
    out = []
    for ch in unicodedata.normalize("NFC", str(s or "")):
        if ord(ch) <= 0xFF:
            out.append(ch)
        else:
            out.append(unicodedata.normalize("NFKD", ch).encode("ascii", "ignore")
                       .decode("ascii"))
    return " ".join("".join(out).split())[:n]


def _answer_questions(host, tok, questions, spawn, timeout=120, project=""):
    """Ask each AskUserQuestion question on the device, one prompt at a time,
    with the asking project's name. Returns the tool's `answers` ({question:
    chosen label(s)}), or None as soon as one isn't answered there (Terminal
    tap / timeout / no device), so the whole prompt falls back to Claude's own
    picker."""
    answers = {}
    for i, q in enumerate(questions):
        opts = [str(o.get("label", "")) for o in q.get("options", [])][:4]
        head = _screen_text(q.get("header"), 16)
        if len(questions) > 1:
            # the device's header note shows ~10 chars: keep the step, cut the chip
            step = "%d/%d" % (i + 1, len(questions))
            head = ("%s %s" % (head[:9 - len(step)], step)).strip()
        # the device pages a long question in smaller type, so send it whole
        prompt = {"q": _screen_text(q.get("question"), 600), "h": head,
                  "o": [_screen_text(o, 40) for o in opts],
                  "m": bool(q.get("multiSelect")), "p": project}
        # accents travel as é escapes (6 B each): shorten the labels to what
        # their button shows (~18 chars), then the question, then the labels
        # again, until the envelope fits the device's line (the full text is
        # still in the terminal).
        while len(json.dumps(prompt)) > PAYLOAD_MAX:
            longest = max(map(len, prompt["o"]), default=0)
            if longest > 20 or (longest > 8 and len(prompt["q"]) <= 20):
                cut = 20 if longest > 20 else 8
                prompt["o"] = [o[:-4] if len(o) > cut else o for o in prompt["o"]]
            elif len(prompt["q"]) > 20:
                prompt["q"] = prompt["q"][:-10]
            else:
                break
        r = _ask(host, tok, prompt, spawn, timeout)
        pick = r.get("pick", 0) if r.get("decision") == "answer" else 0
        chosen = [o for j, o in enumerate(opts)
                  if isinstance(pick, int) and pick >> j & 1]
        if not chosen:
            return None
        answers[str(q.get("question", ""))] = ", ".join(chosen)
    return answers


def _ask(host, tok, payload, spawn, timeout):
    """Put a prompt on the device ("ask" envelope), then poll the bridge for
    the tap. Returns the bridge's decision ({"decision": ..., "pick": ...}),
    or {} on timeout/unreachable."""
    body = json.dumps(payload).encode("utf-8")
    for attempt in (0, 1):
        try:
            status, _ = _http("POST", host, "/ask", tok, body, timeout=4)
        except ConnectionRefusedError:
            if attempt == 0 and spawn:
                _spawn_bridge()
                time.sleep(1.5)  # bridge boots fast; its link races the poll
                continue
            return {}  # no bridge -> normal prompt
        except Exception:
            return {}
        if status != 200:
            # device not connected (502) / another prompt pending (409)
            return {}
        break
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            status, raw = _http("GET", host, "/decision", tok, timeout=3)
            r = json.loads(raw.decode("utf-8"))
            if status == 200 and r.get("decision"):
                return r
        except Exception:
            pass
        time.sleep(0.4)
    return {}


def _project(data):
    # screen-safe here, so it matches the projects page names byte for byte (the
    # device filters its per-project home by it)
    cwd = data.get("cwd") or os.getcwd()
    return _screen_text(os.path.basename(os.path.normpath(cwd)), 24)


def _int(x):
    """Tolerant int for values read back from the state file: a hand-edited or
    half-written field reads as 0 instead of crashing every later event (the
    next successful write repairs the file)."""
    try:
        return int(x or 0)
    except (TypeError, ValueError):
        return 0


# A dormant session stays parked (compacted scan state + its carry) this many
# days after it was last active; see _today_stats.
PARK_DAYS = 14


def _age(day, today):
    """Whole days from `day` to `today` (YYYY-MM-DD); 0 if unparseable."""
    import datetime  # rollover-only: keep the import off the per-event path
    try:
        return (datetime.date.fromisoformat(today)
                - datetime.date.fromisoformat(day)).days
    except (TypeError, ValueError):
        return 0


def _park(v, day):
    """Compact a session's scan state for parking: fold the recent-id window
    into the base (a day on, no streaming re-log of those ids is coming), so
    only the offset + totals stay in the state file, stamped with the last
    day the session was active."""
    b = v.get("base") if isinstance(v.get("base"), dict) else {}
    base = {k: _int(b.get(k)) for k in ("tok", "tools", "turns")}
    for t in v.get("tail") if isinstance(v.get("tail"), list) else []:
        if isinstance(t, list) and len(t) == 3:
            base["tok"] += _int(t[1])
            base["tools"] += _int(t[2])
            base["turns"] += 1
    return dict(base, off=_int(v.get("off")), base=base, tail=[], day=day)


# Dedupe window for the incremental scan: streaming re-logs the same assistant
# message id in bursts of nearby lines, so a bounded recent-id window catches
# the duplicates without keeping every id of a huge session in the state file.
TAIL_MAX = 150


def _scan_transcript(path, st=None):
    """Incremental rollup of a session log -> {tok, tools, turns, off, base,
    tail}, or None if unreadable.

    `st` is this session's previous result (or None): the scan resumes at its
    byte offset and only parses appended lines, so hooks stay O(new data) even
    on a transcript that has grown to tens of MB (a full re-read per event blew
    past the hook timeout late in long sessions and the device froze). A
    missing/legacy/invalid `st` -- or a file that shrank (replaced) -- falls
    back to a full scan. A trailing line without a newline is left unconsumed
    (Claude Code may still be writing it).

    Totals = `base` (retired ids + id-less lines) + the `tail` window of recent
    ids. Two correctness points learned from real transcripts:
    * The same assistant message id is re-logged several times (streaming /
      updates). Counting every line double-counts tokens, turns and tools
      (~2x), so recent ids dedupe via `tail` (last occurrence wins). An id
      re-logged more than TAIL_MAX unique ids later would double-count; in
      practice duplicates arrive in adjacent bursts.
    * tokens = input + output + cache_creation. We deliberately EXCLUDE
      cache_read_input_tokens: that's the cached context re-read on every turn
      and on a long session it's >95% of the raw total, which balloons the
      count without reflecting real usage."""
    try:
        size = os.path.getsize(path)
    except OSError:
        return None
    off = 0
    base = {"tok": 0, "tools": 0, "turns": 0}
    tail = []  # [id, tok, tools], oldest first
    if (isinstance(st, dict) and isinstance(st.get("base"), dict)
            and isinstance(st.get("tail"), list)
            and isinstance(st.get("off"), int) and 0 <= st["off"] <= size):
        off = st["off"]
        base = {k: _int(st["base"].get(k)) for k in ("tok", "tools", "turns")}
        tail = [t for t in st["tail"]
                if isinstance(t, list) and len(t) == 3 and t[0]]
    try:
        with open(path, "rb") as f:
            f.seek(off)
            data = f.read()
    except OSError:
        return None
    end = data.rfind(b"\n")
    if end >= 0:
        idx = {t[0]: t for t in tail}  # id -> tail entry (shared refs)
        for raw in data[:end].split(b"\n"):
            raw = raw.strip()
            if not raw:
                continue
            try:
                o = json.loads(raw)
            except Exception:
                continue
            if not isinstance(o, dict) or o.get("type") != "assistant":
                continue
            msg = o.get("message") or {}
            if not isinstance(msg, dict):
                msg = {}
            u = msg.get("usage")
            tok = 0
            if isinstance(u, dict):
                tok = (int(u.get("input_tokens", 0) or 0)
                       + int(u.get("output_tokens", 0) or 0)
                       + int(u.get("cache_creation_input_tokens", 0) or 0))
            tools = 0
            content = msg.get("content")
            if isinstance(content, list):
                for b in content:
                    if isinstance(b, dict) and b.get("type") == "tool_use":
                        tools += 1
            mid = msg.get("id")
            if mid:
                e = idx.get(mid)
                if e:  # streaming update of a recent message: last wins
                    e[1], e[2] = tok, tools
                else:
                    e = [mid, tok, tools]
                    idx[mid] = e
                    tail.append(e)
            else:
                base["tok"] += tok
                base["tools"] += tools
                base["turns"] += 1
        while len(tail) > TAIL_MAX:  # retire settled ids into the base rollup
            old = tail.pop(0)
            idx.pop(old[0], None)
            base["tok"] += _int(old[1])
            base["tools"] += _int(old[2])
            base["turns"] += 1
        off += end + 1
    return {
        "tok": base["tok"] + sum(_int(t[1]) for t in tail),
        "tools": base["tools"] + sum(_int(t[2]) for t in tail),
        "turns": base["turns"] + len(tail),
        "off": off,
        "base": base,
        "tail": tail,
    }


def _today_stats(data):
    """Today's tokens/tools/turns/session-count (persisted, resets at local
    midnight) plus an all-time token counter. Returns a dict or None."""
    tp, sid = data.get("transcript_path"), data.get("session_id")
    if not tp or not sid:
        return None
    today = time.strftime("%Y-%m-%d", time.localtime())
    try:
        with open(TOK_STATE, "r", encoding="utf-8") as f:
            st = json.load(f)
    except Exception:
        st = {}
    if not isinstance(st, dict):
        st = {}
    base = _int(st.get("allTokBase"))
    sessions = st.get("sessions")

    def _dict(k):
        v = st.get(k)
        return v if isinstance(v, dict) else {}

    carry, carry_n, scan = _dict("carry"), _dict("carryN"), _dict("scan")
    if st.get("date") != today or not isinstance(sessions, dict):
        # New local day (or first run / legacy format): roll the prior day's
        # tokens into the all-time base, and remember each session's rolled
        # totals in `carry` (tokens) / `carryN` ([tools, turns]) so a session
        # that continues PAST midnight isn't counted again today. Only the part
        # not already rolled at an earlier midnight joins base.
        # Every session then goes dormant ("parked" in `scan`, compacted) with
        # its carry for PARK_DAYS, so one that resumes -- tomorrow, or after
        # skipping several midnights while other sessions rolled the day --
        # continues at its byte offset (no re-read of a tens-of-MB transcript)
        # and never has its already-rolled tokens counted twice.
        last_day = st.get("date") if isinstance(st.get("date"), str) else today
        new_scan, new_carry, new_carry_n = {}, {}, {}
        for k, v in scan.items():  # still dormant from earlier days
            if not isinstance(v, dict):
                continue
            v.setdefault("day", last_day)
            if _age(v["day"], today) > PARK_DAYS:
                continue  # long gone: forget it (and its carry)
            new_scan[k] = v
            if k in carry:
                new_carry[k] = carry[k]
            if k in carry_n:
                new_carry_n[k] = carry_n[k]
        if isinstance(sessions, dict):
            for k, v in sessions.items():
                if isinstance(v, dict):
                    t = _int(v.get("tok"))
                    base += max(0, t - _int(carry.get(k)))
                    new_carry[k] = t
                    new_carry_n[k] = [_int(v.get("tools")),
                                      _int(v.get("turns"))]
                    new_scan[k] = _park(v, last_day)
        sessions = {}
        scan, carry, carry_n = new_scan, new_carry, new_carry_n
    prior = sessions.get(sid) or scan.pop(sid, None)
    sess = _scan_transcript(tp, prior if isinstance(prior, dict) else None)
    if sess is None:
        return None
    sessions[sid] = sess
    st = {"date": today, "sessions": sessions, "allTokBase": base,
          "carry": carry, "carryN": carry_n, "scan": scan}
    # atomic swap through a per-process temp: overlapping hooks each write
    # their own file, so two writers can never interleave into one torn JSON
    # (which reset allTokBase and forced a full rescan of every session)
    tmp = "%s.%d.tmp" % (TOK_STATE, os.getpid())
    try:
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(st, f, separators=(",", ":"))
        os.replace(tmp, TOK_STATE)
    except Exception:
        try:  # e.g. a reader holds the target open on Windows
            os.remove(tmp)
        except OSError:
            pass

    # today = each session's lifetime totals minus whatever already rolled over
    # at an earlier midnight (nothing for sessions that started today)
    tok = tools = turns = 0
    per = {}  # session id[:12] (the run queue's key) -> its own numbers
    for k, v in sessions.items():
        if not isinstance(v, dict):
            continue
        cn = carry_n.get(k)
        ct, cu = cn if isinstance(cn, list) and len(cn) == 2 else (0, 0)
        one = [max(0, _int(v.get("tok")) - _int(carry.get(k))), _int(v.get("tok")),
               max(0, _int(v.get("tools")) - _int(ct)),
               max(0, _int(v.get("turns")) - _int(cu))]
        per[str(k)[:12]] = one
        tok += one[0]
        tools += one[2]
        turns += one[3]

    return {
        "tokens": tok,
        "tokensAll": base + tok,
        "tools": tools,
        "turns": turns,
        "sessions": len(sessions),
        "per": per,  # not sent as is: feeds the projects list
    }


def main():
    try:
        data = json.load(sys.stdin)
    except Exception:
        return 0
    # host timestamp (ms) stamped at hook entry. Claude Code invokes hooks in
    # event order, but they run async and their HTTP posts can arrive reordered,
    # so the device uses this to drop a stale arrival (e.g. a late PostToolUse
    # that would otherwise re-assert "running" after the Stop that ended a turn).
    ev_ts = int(time.time() * 1000)
    evt = data.get("hook_event_name", "")
    if _cfg_value("debug_hooks") is True:
        _debug_log(data)
    if evt in ("SubagentStart", "SubagentStop"):
        return 0  # registered for the subagents screen; not a session state
    try:
        host, tok, spawn, bud = _cfg()
    except Exception:
        return 0  # not configured -> do nothing

    # AskUserQuestion answered on the device: registered as a SYNCHRONOUS
    # PreToolUse hook (`buddy_hook.py ask`, matcher AskUserQuestion). The picked
    # labels go back as updatedInput.answers, so Claude skips its own picker;
    # no answer -> no output -> the normal picker (fail open, like approvals).
    if sys.argv[1:2] == ["ask"]:
        ti = data.get("tool_input") or {}
        qs = ti.get("questions") or []
        if evt == "PreToolUse" and data.get("tool_name") == "AskUserQuestion" and qs:
            answers = _answer_questions(host, tok, qs, spawn, project=_project(data))
            if answers:
                print(json.dumps({"hookSpecificOutput": {
                    "hookEventName": "PreToolUse",
                    "permissionDecision": "allow",
                    "updatedInput": dict(ti, answers=answers),
                }}))
        return 0

    # PermissionRequest: synchronous on-device approval. Output the user's tap as
    # a permission decision; fail OPEN (no output -> normal prompt) on timeout or
    # an unreachable device. Skips the stats/animation path below.
    if evt == "PermissionRequest":
        d = _ask_decision(host, tok, data.get("tool_name", "this tool"), spawn,
                          detail=_ask_detail(data.get("tool_input")))
        if d:
            # PermissionRequest contract: decision.behavior is "allow"|"block".
            print(json.dumps({"hookSpecificOutput": {
                "hookEventName": "PermissionRequest",
                "decision": {
                    "behavior": "allow" if d == "allow" else "block",
                    "message": ("Approved" if d == "allow" else "Denied") +
                               " on the Claude Buddy device",
                },
            }}))
        return 0

    extra = {"project": _project(data)}
    try:
        stats = _today_stats(data)
    except Exception:
        stats = None  # never let the usage rollup cost the activity update
    per = {}
    if stats:
        per = stats.pop("per", {})
        extra.update(stats)

    # Map the live tool to an activity clip the device shows while running. The
    # device animates `act` (typing/building/thinking/juggling); empty -> its own
    # random busy carousel. `fx` is a one-shot reaction (error/notification/...).
    # NOTE: the device resets running=0 on any event missing the field, so EVERY
    # event sends running explicitly.
    TOOL_ACT = {
        "Edit": "typing", "Write": "typing", "MultiEdit": "typing",
        "NotebookEdit": "typing", "Bash": "building", "BashOutput": "building",
        "KillShell": "building", "Read": "reading", "Grep": "reading",
        "Glob": "reading", "LS": "reading", "WebFetch": "searching",
        "WebSearch": "searching", "TodoWrite": "planning",
        "ExitPlanMode": "planning", "Task": "juggling", "Agent": "juggling",
    }
    act = fx = ""
    if evt in ("PreToolUse", "PostToolUse", "PostToolUseFailure"):
        running, total = 1, 1
        tool = str(data.get("tool_name", ""))
        # MCP server tools (mcp__<server>__<tool>) get the plug-in clip
        act = TOOL_ACT.get(tool) or ("tooling" if tool.startswith("mcp__")
                                     else "")
        msg = act or "working"
        if evt == "PostToolUseFailure":
            fx = "error"  # a tool failed -> brief wince (running stays 1)
        elif evt == "PostToolUse":
            tr = data.get("tool_response")
            if isinstance(tr, dict) and (tr.get("is_error") or tr.get("error")):
                fx = "error"
    elif evt == "UserPromptSubmit":
        running, total, act, msg = 1, 1, "thinking", "thinking"
    elif evt == "SessionStart":
        running, total, msg, fx = 0, 1, "session started", "heart"
    elif evt == "Stop":
        running, total, msg, fx = 0, 1, "done", "celebrate"
    elif evt == "PreCompact":
        running, total, msg, fx = 1, 1, "compacting", "sweeping"
    elif evt == "Notification":
        note = data.get("message") or data.get("notification") or "notice"
        running, total, msg, fx = 0, 1, str(note), "notification"
    elif evt == "SessionEnd":
        running, total, msg = 0, 0, "bye"
    else:
        running, total, msg = 0, 1, evt

    # waiting = Claude has handed the turn back to you (finished, or asking) and
    # nothing is running -> the device escalates a "your turn" nudge over time.
    waiting = evt in ("Stop", "Notification")
    burst, agents = _intensity(evt, data.get("tool_name", ""))

    try:
        # local calendar date: the device keys its usage-history ring by this,
        # so it needs no clock/NTP/timezone of its own (PC stays source of truth)
        payload = dict(extra, total=total, running=running, msg=msg[:24],
                       waiting=waiting, burst=burst, agents=agents, ts=ev_ts,
                       date=time.strftime("%Y-%m-%d", time.localtime()))
        if bud:
            payload["budget"] = bud
        if act:
            payload["act"] = act
        if fx:
            payload["fx"] = fx
        try:
            payload["q"], payload["pj"] = _run_queue(data, evt, act, running, waiting, per)
        except Exception:
            pass  # the queue panel / projects page just keep their last lists
        # keep the envelope inside the device's 1536 B (USB/WiFi lines): shed the
        # queue's extra lines first, then the last projects, then the rest.
        while len(json.dumps(payload)) > PAYLOAD_MAX:
            q, pj = payload.get("q") or [], payload.get("pj") or []
            if len(q) > 3 or (q and not pj):
                q.pop()
            elif pj:
                pj.pop()
            else:
                break
        _post_event(host, tok, payload, spawn)
    except Exception:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
