#!/usr/bin/env python3
"""Wire-level checks for soft-disconnect / rebind / freeze / timeout."""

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


def play_until_welcome(ws):
    ws.send("PLAY")
    color = None
    while True:
        msg = recv_until(
            ws,
            lambda m: m.get("type") in ("searching", "welcome", "state", "error"),
            timeout=30.0,
        )
        if msg.get("type") == "error":
            raise RuntimeError(msg)
        if msg.get("type") == "welcome":
            color = msg.get("color")
        if msg.get("type") == "state" and color:
            return color


def drain(ws, seconds=0.3):
    end = time.time() + seconds
    msgs = []
    while time.time() < end:
        ws.settimeout(0.05)
        try:
            msgs.append(json.loads(ws.recv()))
        except Exception:
            pass
    return msgs


def main() -> int:
    suffix = uuid.uuid4().hex[:8]
    alice = f"alice_{suffix}"
    bob = f"bob_{suffix}"
    password = "pass"

    print("Connecting Alice/Bob...")
    a = create_connection(HOST, timeout=5)
    b = create_connection(HOST, timeout=5)
    assert auth(a, alice, password)["type"] == "auth_ok"
    assert auth(b, bob, password)["type"] == "auth_ok"

    print("Matchmaking...")
    # Start both PLAY roughly together
    a.send("PLAY")
    b.send("PLAY")
    color_a = None
    color_b = None
    for ws, slot in ((a, "a"), (b, "b")):
        while True:
            msg = recv_until(
                ws,
                lambda m: m.get("type") in ("searching", "welcome", "state", "error"),
                timeout=30.0,
            )
            if msg.get("type") == "error":
                raise RuntimeError(msg)
            if msg.get("type") == "welcome":
                if slot == "a":
                    color_a = msg.get("color")
                else:
                    color_b = msg.get("color")
            if msg.get("type") == "state" and (
                (slot == "a" and color_a) or (slot == "b" and color_b)
            ):
                break

    print(f"Seated Alice={color_a} Bob={color_b}")
    assert color_a in ("W", "B") and color_b in ("W", "B") and color_a != color_b

    # Soft-disconnect Alice
    print("Alice disconnects (soft)...")
    a.close()
    disc = recv_until(b, lambda m: m.get("type") == "opponent_disconnected")
    print("Bob got", disc)
    assert disc["secondsRemaining"] >= 19

    # Freeze: Bob tries a move (raw wire) — must be rejected
    move = f"{color_b}Me2e4" if color_b == "W" else f"{color_b}Me7e5"
    # Use a legal-looking pawn push from start; server may reject for rules OR freeze.
    b.send(move)
    # Also try STATE is blocked too — awaiting_reconnect via error path
    # handleSeatedCommand returns errorReason -> serializeErrorJson
    # Wait: for move, does it go through serializeErrorJson or state rejected?
    # RoomManager returns errorReason awaiting_reconnect -> WebSocketServer sendJson error
    err = recv_until(b, lambda m: m.get("type") == "error" and m.get("reason") == "awaiting_reconnect")
    print("Freeze reject:", err)

    # Rebind Alice
    print("Alice reconnects...")
    a2 = create_connection(HOST, timeout=5)
    ok = auth(a2, alice, password)
    assert ok["type"] == "auth_ok", ok
    welcome = recv_until(a2, lambda m: m.get("type") == "welcome")
    state = recv_until(a2, lambda m: m.get("type") == "state")
    print("Alice rebound", welcome, "gameOver=", state.get("gameOver"))
    assert welcome.get("color") == color_a

    recon = recv_until(b, lambda m: m.get("type") == "opponent_reconnected")
    print("Bob got", recon)

    # Move should work again for Bob (may still be rejected by rules, but not awaiting_reconnect)
    b.send(move)
    msgs = drain(b, 0.5)
    for m in msgs:
        if m.get("type") == "error" and m.get("reason") == "awaiting_reconnect":
            raise AssertionError("still frozen after rebind")
        if m.get("type") == "state":
            print("Post-rebind state reason:", m.get("reason"), "status:", m.get("status"))

    print("PASS: soft-disconnect, freeze, rebind")

    # Second disconnect + timeout resign (abbreviated: wait full 20s)
    print("Alice disconnects again; waiting 21s for auto-resign...")
    a2.close()
    disc2 = recv_until(b, lambda m: m.get("type") == "opponent_disconnected")
    assert disc2["secondsRemaining"] >= 19
    ended = recv_until(
        b,
        lambda m: m.get("type") == "state"
        and m.get("gameOver") is True
        and m.get("reason") == "disconnect_timeout",
        timeout=25.0,
    )
    print("Timeout resign state:", ended.get("reason"), "gameOver=", ended.get("gameOver"))
    print("PASS: disconnect_timeout auto-resign")

    b.close()
    print("ALL WIRE CHECKS PASSED")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as ex:
        print("FAIL:", ex)
        sys.exit(1)
