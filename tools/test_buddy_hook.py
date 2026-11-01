"""Unit tests for the hook: usage rollup (transcript scan + day state) and
its HTTP client against the real bridge Handler on a loopback port.
Everything runs against temp files -- ~/.claude is never touched.
Run: cd tools && python -m unittest test_buddy_hook -v"""
import asyncio
import io
import json
import sys
import os
import shutil
import socket
import tempfile
import threading
import time
import unittest
from unittest import mock

import buddy_bridge as bb
import buddy_hook as bh


def _line(mid, inp=0, out=0, cc=0, cr=0, tools=0):
    return json.dumps({"type": "assistant", "message": {
        "id": mid,
        "usage": {"input_tokens": inp, "output_tokens": out,
                  "cache_creation_input_tokens": cc,
                  "cache_read_input_tokens": cr},
        "content": [{"type": "tool_use"}] * tools,
    }}) + "\n"


class _TmpDir(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)

    def path(self, name):
        return os.path.join(self.dir, name)

    def append(self, name, text):
        with open(self.path(name), "a", encoding="utf-8") as f:
            f.write(text)


class TestScanTranscript(_TmpDir):
    def test_counts_and_excludes_cache_read(self):
        self.append("t", _line("a", 10, 5, 2, cr=9999, tools=2))
        r = bh._scan_transcript(self.path("t"))
        self.assertEqual((r["tok"], r["tools"], r["turns"]), (17, 2, 1))

    def test_streaming_relog_is_deduped_last_wins(self):
        self.append("t", _line("a", 10) + _line("a", 30, tools=1))
        r = bh._scan_transcript(self.path("t"))
        self.assertEqual((r["tok"], r["tools"], r["turns"]), (30, 1, 1))

    def test_incremental_matches_full_scan(self):
        self.append("t", _line("a", 10) + _line("b", 20))
        st = bh._scan_transcript(self.path("t"))
        self.append("t", _line("b", 25) + _line("c", 5, tools=1))
        inc = bh._scan_transcript(self.path("t"), st)
        full = bh._scan_transcript(self.path("t"))
        for k in ("tok", "tools", "turns", "off"):
            self.assertEqual(inc[k], full[k])

    def test_unterminated_last_line_left_for_later(self):
        self.append("t", _line("a", 10) + _line("b", 20).rstrip("\n"))
        r = bh._scan_transcript(self.path("t"))
        self.assertEqual(r["tok"], 10)
        self.append("t", "\n")
        self.assertEqual(bh._scan_transcript(self.path("t"), r)["tok"], 30)


class TestTodayStats(_TmpDir):
    def setUp(self):
        super().setUp()
        p = mock.patch.object(bh, "TOK_STATE", self.path("state.json"))
        p.start()
        self.addCleanup(p.stop)
        self.day = "2026-09-26"
        real = time.strftime
        d = mock.patch.object(
            bh.time, "strftime",
            lambda fmt, *a: self.day if fmt == "%Y-%m-%d" else real(fmt, *a))
        d.start()
        self.addCleanup(d.stop)

    def stats(self, sid):
        return bh._today_stats({"session_id": sid,
                                "transcript_path": self.path(sid)})

    def state(self):
        with open(self.path("state.json"), encoding="utf-8") as f:
            return json.load(f)

    def test_sums_sessions_within_a_day(self):
        self.append("s1", _line("a", 100, tools=1))
        self.append("s2", _line("b", 50, tools=2))
        self.stats("s1")
        r = self.stats("s2")
        self.assertEqual((r["tokens"], r["tokensAll"], r["tools"],
                          r["turns"], r["sessions"]), (150, 150, 3, 2, 2))

    def test_session_across_midnight_counts_only_today(self):
        self.append("s1", _line("a", 100, tools=3))
        self.stats("s1")
        self.day = "2026-09-27"
        self.append("s1", _line("b", 40, tools=1))
        r = self.stats("s1")
        self.assertEqual((r["tokens"], r["tokensAll"], r["tools"], r["turns"]),
                         (40, 140, 1, 1))

    def test_rollover_resumes_at_saved_offset(self):
        self.append("s1", _line("a", 100))
        self.stats("s1")
        off = self.state()["sessions"]["s1"]["off"]
        self.day = "2026-09-27"
        seen = []
        real = bh._scan_transcript
        with mock.patch.object(bh, "_scan_transcript",
                               lambda p, st=None: seen.append(st) or real(p, st)):
            self.stats("s1")
        self.assertIsNotNone(seen[0])  # no full re-read after midnight
        self.assertEqual(seen[0]["off"], off)
        self.assertNotIn("s1", self.state()["scan"])  # moved back to sessions

    def test_two_midnights_do_not_inflate_all_time(self):
        self.append("s1", _line("a", 100))
        self.stats("s1")
        self.day = "2026-09-27"
        self.append("s1", _line("b", 50))
        self.stats("s1")
        self.day = "2026-09-28"
        self.append("s1", _line("c", 7))
        r = self.stats("s1")
        self.assertEqual((r["tokens"], r["tokensAll"]), (7, 157))

    def test_session_dormant_across_midnights_keeps_its_carry(self):
        # A is active day 1, sits out day 2 (C rolls the day) and the next
        # midnight (B rolls it again), then resumes: its day-1 tokens must not
        # come back as "today" nor be re-added to the all-time base.
        self.append("A", _line("a1", 100))
        self.stats("A")
        self.day = "2026-09-27"
        self.append("C", _line("c1", 30))
        self.stats("C")
        self.day = "2026-09-28"
        self.append("B", _line("b1", 50))
        self.stats("B")
        self.append("A", _line("a2", 30))
        r = self.stats("A")
        self.assertEqual((r["tokens"], r["tokensAll"]), (80, 210))
        self.day = "2026-09-29"
        self.append("A", _line("a3", 10))
        r = self.stats("A")
        self.assertEqual((r["tokens"], r["tokensAll"]), (10, 220))

    def test_parked_sessions_are_compact_and_expire(self):
        for i in range(bh.TAIL_MAX // 2):
            self.append("A", _line("m%d" % i, 1))
        self.stats("A")
        self.day = "2026-09-27"
        self.append("B", _line("b", 1))
        self.stats("B")
        parked = self.state()["scan"]["A"]
        self.assertEqual((parked["tail"], parked["tok"], parked["day"]),
                         ([], bh.TAIL_MAX // 2, "2026-09-26"))
        self.day = "2026-10-12"  # 16 days after A was last active
        self.stats("B")
        st = self.state()
        self.assertNotIn("A", st["scan"])
        self.assertNotIn("A", st["carry"])

    def test_corrupt_values_do_not_crash(self):
        with open(self.path("state.json"), "w", encoding="utf-8") as f:
            json.dump({"date": "2026-09-25", "allTokBase": "junk",
                       "sessions": {"s0": {"tok": "x"}}, "carry": {"s0": None}},
                      f)
        self.append("s1", _line("a", 10))
        r = self.stats("s1")
        self.assertEqual((r["tokens"], r["tokensAll"]), (10, 10))

    def test_legacy_state_without_new_keys(self):
        self.append("s1", _line("a", 100))
        with open(self.path("state.json"), "w", encoding="utf-8") as f:
            json.dump({"date": "2026-09-25", "allTokBase": 1000,
                       "sessions": {"old": {"tok": 5, "tools": 1, "turns": 1}},
                       "carry": {}}, f)
        r = self.stats("s1")
        self.assertEqual((r["tokens"], r["tokensAll"]), (100, 1105))

    def test_leaves_no_temp_files(self):
        self.append("s1", _line("a", 1))
        self.stats("s1")
        self.assertEqual([n for n in os.listdir(self.dir) if n.endswith(".tmp")],
                         [])


class _Worker:
    def __init__(self):
        self.sent = []

    async def send_ask(self, envelope):
        self.sent.append(json.loads(envelope))


class TestHookToBridge(_TmpDir):
    """main() / the notices through the socket client into the real
    bridge Handler (device side faked)."""

    def setUp(self):
        super().setUp()
        self.link = bb.Link()
        bb.Handler.link = self.link
        self.httpd = bb.ThreadingHTTPServer(("127.0.0.1", 0), bb.Handler)
        self.host = "127.0.0.1:%d" % self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()
        self.addCleanup(self.httpd.server_close)
        self.addCleanup(self.httpd.shutdown)
        for name, val in (("CFG", self.path("buddy.json")),
                          ("TOK_STATE", self.path("tokens.json")),
                          ("RT_STATE", self.path("rt.json")),
                          ("Q_STATE", self.path("queue.json"))):
            p = mock.patch.object(bh, name, val)
            p.start()
            self.addCleanup(p.stop)

    def _cfg(self, **kw):
        c = {"token": "sekrit", "host": self.host}
        c.update(kw)
        with open(bh.CFG, "w", encoding="utf-8") as f:
            json.dump(c, f)

    def _run(self, evt):
        with mock.patch.object(bh.sys, "stdin", io.StringIO(json.dumps(evt))):
            return bh.main()

    def _connect(self):
        loop = asyncio.new_event_loop()
        threading.Thread(target=loop.run_forever, daemon=True).start()
        self.addCleanup(loop.call_soon_threadsafe, loop.stop)
        self.link.worker, self.link.loop, self.link.connected = \
            _Worker(), loop, True

    def test_tools_map_to_activity_clips(self):
        self._cfg()
        for tool, act in (("mcp__github__search_issues", "tooling"),
                          ("WebSearch", "searching"), ("TodoWrite", "planning"),
                          ("Edit", "typing"), ("SomethingNew", None)):
            self._run({"hook_event_name": "PreToolUse", "tool_name": tool})
            d = json.loads(self.link.slot.take())["d"]
            self.assertEqual(d.get("act"), act, tool)

    def _subs_sent(self, n):
        for _ in range(100):  # push_subs schedules the send on the worker loop
            subs = [e for e in self.link.worker.sent if e["k"] == "subs"]
            if len(subs) >= n:
                return subs[n - 1]["d"]
            time.sleep(0.02)
        self.fail("no subs envelope #%d" % n)

    def test_subagents_flow_as_claude_code_sends_it(self):
        # the shapes logged from a real session (docs/superpowers/plans/...-subagentes.md)
        self._cfg(debug_hooks=True)
        self._connect()
        proj = bh._project({"cwd": self.dir})
        base = {"session_id": "s1", "cwd": self.dir}
        ev = lambda **kw: self._run(dict(base, **kw)) or json.loads(self.link.slot.take())["d"]
        with mock.patch.object(bh, "DEBUG_LOG", self.path("debug.jsonl")):
            ev(hook_event_name="UserPromptSubmit")
            self.link.on_message({"t": "view", "p": proj})
            ev(hook_event_name="PreToolUse", tool_name="Agent", tool_use_id="tu1",
               tool_input={"description": "achar hooks", "subagent_type": "Explore"})
            ev(hook_event_name="SubagentStart", agent_id="A1", agent_type="Explore")
            ev(hook_event_name="PostToolUse", tool_name="Agent", tool_use_id="tu1",
               tool_response={"status": "async_launched", "isAsync": True, "agentId": "A1"})
            d = ev(hook_event_name="Stop")  # the session's turn ends, its subagent works on
            self.assertEqual((d["running"], d["waiting"], d["act"]), (1, False, "juggling"))
            ev(hook_event_name="PreToolUse", tool_name="Bash", tool_use_id="b1",
               agent_id="A1", agent_type="Explore", tool_input={"command": "pytest -q"})
            ev(hook_event_name="PostToolUseFailure", tool_name="Bash", tool_use_id="b1",
               agent_id="A1", agent_type="Explore", error="Exit code 1")
            sent = [e["d"] for e in self.link.worker.sent if e["k"] == "subs"]
            tiles = self._subs_sent(len(sent))["t"]
            self.assertEqual([t[:5] for t in tiles], [["m", 1, "principal", "delegando", 1],
                                                     ["s", 1, "Explore", "achar hooks", 1]])
            self.assertEqual([r[:3] for r in tiles[1][8]], [["Bash", "pytest -q", 2]])
            self.assertEqual(tiles[1][6], 1)  # tool calls
            self.assertEqual(tiles[0][8][0][:3], ["Agent", "achar hooks", 1])
            d = ev(hook_event_name="SubagentStop", agent_id="A1", agent_type="Explore")
            self.assertEqual((d["running"], d["waiting"]), (0, True))  # now it's your turn
            self.assertEqual(len(self._subs_sent(len(sent) + 1)["t"]), 1)
            with open(bh.DEBUG_LOG, encoding="utf-8") as f:
                self.assertEqual(len(f.readlines()), 8)
        self._run({"hook_event_name": "PostToolUseFailure", "tool_name": "Bash"})
        d = json.loads(self.link.slot.take())["d"]
        self.assertEqual((d["running"], d["fx"]), (1, "error"))

    def test_foreground_subagent_ends_with_its_call(self):
        self._cfg()
        base = {"session_id": "s1", "cwd": self.dir}
        for e in ({"hook_event_name": "PreToolUse", "tool_name": "Agent", "tool_use_id": "t",
                   "tool_input": {"description": "x", "subagent_type": "Plan"}},
                  {"hook_event_name": "SubagentStart", "agent_id": "A", "agent_type": "Plan"},
                  {"hook_event_name": "PostToolUse", "tool_name": "Agent", "tool_use_id": "t",
                   "tool_response": {"status": "completed", "agentId": "A"}}):
            self._run(dict(base, **e))
        with open(bh.Q_STATE, encoding="utf-8") as f:
            self.assertEqual(json.load(f)["agents"], {})

    def test_parallel_hooks_lose_no_subagent(self):
        # Claude Code runs async hooks at once; each rewrites Q_STATE
        import subprocess
        code = ("import sys; sys.path.insert(0, %r); import buddy_hook as bh; bh.Q_STATE = %r; "
                "i = sys.argv[1]; bh._run_queue({'session_id': 's1', 'cwd': '/x/p', "
                "'tool_name': 'Agent', 'tool_use_id': 't' + i, 'tool_input': "
                "{'description': 'd' + i}}, 'PreToolUse', 'juggling', 1, False)"
                % (os.path.dirname(os.path.abspath(bh.__file__)), bh.Q_STATE))
        ps = [subprocess.Popen([sys.executable, "-c", code, str(i)]) for i in range(12)]
        for p in ps:
            p.wait()
        with open(bh.Q_STATE, encoding="utf-8") as f:
            self.assertEqual(len(json.load(f)["agents"]), 12)

    def test_project_colors_stay_and_free_up(self):
        col = bh._colors({}, ["a", "b", "c"])
        self.assertEqual(col, {"a": 0, "b": 1, "c": 2})
        col = bh._colors(col, ["c", "d"])  # b left: d takes the lowest free one
        self.assertEqual(col, {"c": 2, "d": 0})
        many = bh._colors({}, list("abcdefgh"))
        self.assertEqual(sorted(many.values()), [0, 0, 1, 1, 2, 3, 4, 5])

    def test_event_reaches_bridge_with_token_and_budget(self):
        self._cfg(budget=123)
        self.append("s1", _line("a", 42, tools=1))
        self.assertEqual(self._run({"hook_event_name": "PreToolUse",
                                    "tool_name": "Bash", "session_id": "s1",
                                    "transcript_path": self.path("s1"),
                                    "cwd": self.dir}), 0)
        env = json.loads(self.link.slot.take())
        self.assertEqual((env["k"], env["tok"]), ("event", "sekrit"))
        d = env["d"]
        self.assertEqual((d["running"], d["act"], d["tokens"], d["tools"],
                          d["budget"]), (1, "building", 42, 1, 123))

    def test_bash_results_get_their_own_reaction(self):
        R = lambda cmd, evt="PostToolUse", **tr: bh._reaction(
            {"tool_name": "Bash", "tool_input": {"command": cmd}, "tool_response": tr}, evt)
        self.assertEqual(R("pytest -q", stdout="5 passed"), ("celebrate", "TESTES OK"))
        self.assertEqual(R("pytest -q | tail -3", stdout="2 failed, 3 passed"),
                         ("error", "TESTE FALHOU"))  # the pipe exits 0
        self.assertEqual(R("npm test", "PostToolUseFailure"), ("error", "TESTE FALHOU"))
        self.assertEqual(R("git push origin main"), ("celebrate", "PUSH FEITO"))
        self.assertEqual(R("git push", "PostToolUseFailure"), ("error", "PUSH FALHOU"))
        self.assertEqual(R('git commit -m "x"'), ("heart", "COMMIT"))
        self.assertIsNone(R("ls -la"))
        self.assertIsNone(bh._reaction({"tool_name": "Read"}, "PostToolUse"))

    def test_push_reaction_rides_the_event(self):
        self._cfg()
        self._run({"hook_event_name": "PostToolUse", "tool_name": "Bash",
                   "tool_input": {"command": "git push"}, "tool_response": {"stdout": ""},
                   "session_id": "s1", "cwd": self.dir})
        d = json.loads(self.link.slot.take())["d"]
        self.assertEqual((d["fx"], d["fxl"]), ("celebrate", "PUSH FEITO"))

    def test_stop_sends_claudes_last_answer(self):
        self._cfg()
        tp = self.path("t.jsonl")
        with open(tp, "w", encoding="utf-8") as f:
            for text in ("antes", "## Pronto\n**Tudo** certo com `x`"):
                f.write(json.dumps({"type": "assistant", "message": {
                    "content": [{"type": "text", "text": text}]}}) + "\n")
            f.write(json.dumps({"type": "user", "message": {"content": "ok"}}) + "\n")
        self._connect()
        self._run({"hook_event_name": "Stop", "session_id": "s1",
                   "transcript_path": tp, "cwd": self.dir})
        env = json.loads(self.link.last_reply)
        self.assertEqual(env["k"], "reply")
        self.assertEqual(env["d"]["t"], "Pronto Tudo certo com x")
        self.assertEqual(env["d"]["p"], bh._project({"cwd": self.dir}))

    def test_reply_prefers_the_stop_inputs_copy_and_fits(self):
        self.assertEqual(bh._last_reply({"last_assistant_message": "oi"}), "oi")
        self.assertEqual(bh._last_reply({"transcript_path": self.path("none")}), "")
        body = bh._reply_body("p", "ação " * 400)
        self.assertLessEqual(len(json.dumps(body)), bh.PAYLOAD_MAX)
        self.assertTrue(body["t"].endswith("..."))

    def test_bad_budget_still_sends_the_event(self):
        self._cfg(budget="lots")
        self._run({"hook_event_name": "Stop"})
        d = json.loads(self.link.slot.take())["d"]
        self.assertNotIn("budget", d)
        self.assertEqual(d.get("fx"), "celebrate")

    QS = [{"question": "Qual é a opção?", "header": "Decisão",
           "options": [{"label": "Sim"}, {"label": "Não"}, {"label": "Talvez"}]}]

    def _hook(self, evt, *argv):
        out = io.StringIO()
        with mock.patch.object(bh.sys, "argv", ["buddy_hook.py"] + list(argv)), \
                mock.patch.object(bh.sys, "stdout", out):
            self.assertEqual(self._run(evt), 0)
        return out.getvalue()

    def test_permission_is_a_notice_and_claude_asks_at_once(self):
        self._cfg()
        self._connect()
        t0 = time.time()
        out = self._hook({"hook_event_name": "PermissionRequest", "tool_name": "Bash"})
        self.assertEqual(out, "")  # no decision: Claude shows its own prompt
        self.assertLess(time.time() - t0, 1.0)  # no waiting on a tap
        d = self.link.worker.sent[0]["d"]
        self.assertEqual(d["tool"], "Bash")
        self.assertEqual(d["c"], "")  # no tool_input: no command line
        self.assertIsInstance(d["ts"], int)  # lets the device close it later

    def test_ask_detail_is_the_line_worth_reading(self):
        self.assertEqual(bh._ask_detail({"command": "git  push\norigin main"}),
                         "git push origin main")
        self.assertEqual(bh._ask_detail({"file_path": "/a/b.py", "content": "x"}), "/a/b.py")
        self.assertEqual(bh._ask_detail({"url": "https://x.dev"}), "https://x.dev")
        self.assertEqual(len(bh._ask_detail({"command": "y" * 500})), 90)
        self.assertEqual(bh._ask_detail({"todos": []}), "")
        self.assertEqual(bh._ask_detail(None), "")

    def test_notice_without_device_is_harmless(self):
        self._cfg()
        self.assertEqual(self._hook({"hook_event_name": "PermissionRequest",
                                     "tool_name": "Bash"}), "")

    def test_screen_text_keeps_latin1_and_folds_the_rest(self):
        self.assertEqual(bh._screen_text("  Qual é   a opção? ✓ ", 150), "Qual é a opção?")
        self.assertEqual(bh._screen_text("Erdős – ok", 150), "Erdos ok")  # ő folds, – drops
        self.assertEqual(bh._screen_text(None, 10), "")
        self.assertEqual(len(bh._screen_text("x" * 99, 40)), 40)

    def test_long_accented_question_fits_the_envelope(self):
        qs = [{"question": "ção " * 150, "options": [{"label": "é" * 40}] * 4}]
        d = bh._question_prompt(qs)
        self.assertLessEqual(len(json.dumps(d)), bh.PAYLOAD_MAX)
        self.assertGreater(len(d["q"]), 150)  # long questions go (mostly) whole

    def test_step_survives_a_long_header(self):
        qs = [dict(self.QS[0], header="Métricas de uso")] * 2
        self.assertEqual(bh._question_prompt(qs)["h"], "Métric 1/2")

    def test_ask_mode_shows_the_question_and_prints_nothing(self):
        self._cfg()
        self._connect()
        out = self._hook({"hook_event_name": "PreToolUse",
                          "tool_name": "AskUserQuestion",
                          "tool_input": {"questions": self.QS}}, "ask")
        self.assertEqual(out, "")  # Claude's own picker takes the answer
        d = self.link.worker.sent[0]["d"]
        self.assertEqual((d["q"], d["h"], d["o"], d["tool"]),
                         ("Qual é a opção?", "Decisão", ["Sim", "Não", "Talvez"],
                          "AskUserQuestion"))
        self.assertEqual(d["p"], bh._project({"cwd": os.getcwd()}))
        self.assertIsNone(self.link.slot.take())  # ask mode sends no status event

    def test_tool_events_name_the_event_and_tool(self):
        self._cfg()
        self._run({"hook_event_name": "PostToolUse", "tool_name": "Bash"})
        d = json.loads(self.link.slot.take())["d"]
        self.assertEqual((d["ev"], d["tl"]), ("PostToolUse", "Bash"))
        self._run({"hook_event_name": "Stop"})
        d = json.loads(self.link.slot.take())["d"]
        self.assertEqual(d["ev"], "Stop")
        self.assertNotIn("tl", d)

    def test_ask_mode_ignores_other_tools(self):
        self._cfg()
        out = io.StringIO()
        with mock.patch.object(bh.sys, "argv", ["buddy_hook.py", "ask"]), \
                mock.patch.object(bh.sys, "stdout", out):
            self._run({"hook_event_name": "PreToolUse", "tool_name": "Bash"})
        self.assertEqual(out.getvalue(), "")

    def _queue_after(self, *events):
        self._cfg()
        for e in events:
            self._run(dict({"cwd": self.dir}, **e))
        return json.loads(self.link.slot.take())["d"]["q"]

    def test_queue_lists_sessions_and_their_subagents(self):
        proj = os.path.basename(self.dir)[:24]
        q = self._queue_after(
            {"hook_event_name": "UserPromptSubmit", "session_id": "s1"},
            {"hook_event_name": "Stop", "session_id": "s2"},
            {"hook_event_name": "PreToolUse", "session_id": "s1", "tool_name": "Agent",
             "tool_use_id": "t1", "tool_input": {"description": "Revisar fontes"}})
        self.assertEqual(q, ["s|%s · delegando" % proj, "a|Revisar fontes",
                             "i|%s · sua vez" % proj])

    def test_queue_keeps_the_whole_session_id_for_the_bridge(self):
        sid = "5c48ec19-a486-4e4a-8ba2-166dd12fb458"
        self._queue_after({"hook_event_name": "Stop", "session_id": sid})
        with open(bh.Q_STATE, "r", encoding="utf-8") as f:
            self.assertEqual(json.load(f)["sessions"][sid[:12]]["id"], sid)

    def test_subagent_leaves_on_post_tool_use_and_session_on_end(self):
        q = self._queue_after(
            {"hook_event_name": "PreToolUse", "session_id": "s1", "tool_name": "Agent",
             "tool_use_id": "t1", "tool_input": {"subagent_type": "Explore"}},
            {"hook_event_name": "PostToolUse", "session_id": "s1", "tool_name": "Agent",
             "tool_use_id": "t1"},
            {"hook_event_name": "SessionStart", "session_id": "s2"},
            {"hook_event_name": "SessionEnd", "session_id": "s2"})
        self.assertEqual(len(q), 1)
        self.assertTrue(q[0].startswith("s|") and q[0].endswith("delegando"), q)

    def test_projects_consolidate_sessions_per_project(self):
        proj = os.path.basename(self.dir)[:24]
        self._cfg()
        other = os.path.join(self.dir, "outro")
        for e in ({"hook_event_name": "UserPromptSubmit", "session_id": "s1", "cwd": self.dir},
                  {"hook_event_name": "Stop", "session_id": "s2", "cwd": self.dir},
                  {"hook_event_name": "SessionStart", "session_id": "s3", "cwd": other},
                  {"hook_event_name": "PreToolUse", "session_id": "s1", "cwd": self.dir,
                   "tool_name": "Agent", "tool_use_id": "t1", "tool_input": {}}):
            self._run(e)
        pj = json.loads(self.link.slot.take())["d"]["pj"]
        self.assertEqual([p[:5] for p in pj],
                         [[proj, 2, 1, 1, "delegando"], ["outro", 1, 0, 0, "ocioso"]])
        # the clip of the working session; s2 waits but s1 runs -> not waiting
        self.assertEqual([p[9:11] for p in pj], [["juggling", 0], ["", 0]])

    def test_project_waiting_for_you_comes_first(self):
        self._cfg()
        for sid, cwd, evt in (("s1", os.path.join(self.dir, "espera"), "Stop"),
                              ("s2", os.path.join(self.dir, "ativo"), "UserPromptSubmit")):
            self._run({"hook_event_name": evt, "session_id": sid, "cwd": cwd})
        pj = json.loads(self.link.slot.take())["d"]["pj"]
        self.assertEqual([(p[0], p[4], p[10]) for p in pj],
                         [("espera", "sua vez", 1), ("ativo", "pensando", 0)])

    def test_project_numbers_come_from_its_own_sessions(self):
        self._cfg()
        with mock.patch.object(bh, "_today_stats", side_effect=lambda d: {
                "tokens": 30, "tokensAll": 90, "tools": 3, "turns": 6, "sessions": 2,
                "per": {"s1": [10, 40, 1, 2], "s2": [20, 50, 2, 4]}}):
            for sid, cwd in (("s1", self.dir), ("s2", os.path.join(self.dir, "b"))):
                self._run({"hook_event_name": "Stop", "session_id": sid, "cwd": cwd})
        d = json.loads(self.link.slot.take())["d"]
        self.assertEqual({p[0]: p[5:9] for p in d["pj"]},
                         {os.path.basename(self.dir)[:24]: [10, 40, 1, 2], "b": [20, 50, 2, 4]})
        self.assertNotIn("per", d)
        self.assertEqual([p[10] for p in d["pj"]], [1, 1])  # both handed the turn back

    def test_many_projects_stay_inside_the_envelope(self):
        self._cfg()
        for i in range(30):
            self._run({"hook_event_name": "UserPromptSubmit", "session_id": "s%d" % i,
                       "cwd": os.path.join(self.dir, "projeto-com-nome-longo-%02d" % i)})
        d = json.loads(self.link.slot.take())["d"]
        self.assertLessEqual(len(d["pj"]), 12)
        self.assertLessEqual(len(json.dumps(d)), bh.PAYLOAD_MAX)

    def test_stale_sessions_expire(self):
        with open(bh.Q_STATE, "w", encoding="utf-8") as f:
            json.dump({"sessions": {"old": {"p": "x", "a": "lendo", "run": True,
                                            "t": time.time() - bh.QUEUE_IDLE_S - 1}},
                       "agents": {}}, f)
        q = self._queue_after({"hook_event_name": "Stop", "session_id": "new"})
        self.assertEqual(len(q), 1)
        self.assertFalse(any("x ·" in line for line in q))

    def test_refused_spawns_bridge_then_fails_open(self):
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        dead = "127.0.0.1:%d" % s.getsockname()[1]
        s.close()  # nothing listens there now
        spawned = []
        with mock.patch.object(bh, "_spawn_bridge", lambda: spawned.append(1)), \
                mock.patch.object(bh.time, "sleep", lambda _s: None):
            self.assertFalse(bh._notify(dead, "t", {"tool": "Bash"}, True))
            with self.assertRaises(ConnectionRefusedError):
                bh._post_event(dead, "t", {}, True)
        self.assertEqual(len(spawned), 2)

    def test_bridge_runs_on_the_configured_python(self):
        exe = os.path.join(self.dir, "python-com-bleak.exe")
        open(exe, "w").close()
        with open(bh.CFG, "w", encoding="utf-8") as f:
            json.dump({"token": "t", "python": exe}, f)
        self.assertEqual(bh._bridge_python(), exe)
        with open(bh.CFG, "w", encoding="utf-8") as f:  # gone / not a file
            json.dump({"token": "t", "python": exe + ".nao"}, f)
        self.assertEqual(bh._bridge_python(), bh._windowless(bh.sys.executable))

    def test_console_python_swaps_for_its_windowless_twin(self):
        exe = os.path.join(self.dir, "python.exe")
        open(exe, "w").close()
        self.assertEqual(bh._windowless(exe), exe)  # no pythonw.exe beside it
        w = os.path.join(self.dir, "pythonw.exe")
        open(w, "w").close()
        self.assertEqual(bh._windowless(exe), w)
        with open(bh.CFG, "w", encoding="utf-8") as f:
            json.dump({"token": "t", "python": exe}, f)
        self.assertEqual(bh._bridge_python(), w)


if __name__ == "__main__":
    unittest.main()
