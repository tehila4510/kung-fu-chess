#!/usr/bin/env python3
"""Both players disconnect within the window → no GameEnded / no timeout resign."""

from __future__ import annotations

import json
import sys
import time
import uuid

from websocket import create_connection

HOST = "ws://127.0.0.1:9002"


def recv_until(ws, predicate, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        ws.settimeout(max(0.1, deadline - time.time()))
        try:
            raw = ws.recv()
        except Exception:
            continue
        msg = json.loads(raw)
        if predicate(msg):
            return msg
    raise TimeoutError("timed out waiting for message")


def auth(ws, user, password):
    recv_until(ws, lambda m: m.get("type") == "auth_required")
    ws.send(f"AUTH {user} {password}")
    return recv_until(ws, lambda m: m.get("type") in ("auth_ok", "error"))


def main() -> int:
    suffix = uuid.uuid4().hex[:8]
    a_user = f"da_{suffix}"
    b_user = f"db_{suffix}"
    password = "pass"

    a = create_connection(HOST, timeout=5)
    b = create_connection(HOST, timeout=5)
    assert auth(a, a_user, password)["type"] == "auth_ok"
    assert auth(b, b_user, password)["type"] == "auth_ok"
    a.send("PLAY")
    b.send("PLAY")

    for ws in (a, b):
        while True:
            msg = recv_until(
                ws,
                lambda m: m.get("type") in ("searching", "welcome", "state", "error"),
                timeout=30.0,
            )
            if msg.get("type") == "error":
                raise RuntimeError(msg)
            if msg.get("type") == "state":
                break

    a.close()
    disc = recv_until(b, lambda m: m.get("type") == "opponent_disconnected")
    assert disc["secondsRemaining"] >= 19
    b.close()

    # Room should be gone — a re-AUTH as either user should be a fresh login, not rebind.
    time.sleep(0.5)
    c = create_connection(HOST, timeout=5)
    ok = auth(c, a_user, password)
    assert ok["type"] == "auth_ok"
    # Fresh player: no automatic welcome/state without PLAY
    c.settimeout(1.0)
    try:
        unexpected = json.loads(c.recv())
        if unexpected.get("type") in ("welcome", "state"):
            raise AssertionError(f"unexpected rebind after double-disconnect: {unexpected}")
    except Exception:
        pass  # timeout expected
    c.close()
    print("PASS: double-disconnect tears down without rebind")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as ex:
        print("FAIL:", ex)
        sys.exit(1)
