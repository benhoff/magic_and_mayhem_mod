#!/usr/bin/env python3
"""True multi-process loopback lockstep match test over cross-platform Qt6::Network.

Spawns 3 separate OS processes (1 host + 2 peers using mnm-lockstep-peer) over
real loopback UDP and TCP sockets and verifies:
  1. UDP 2-peer 40-frame match -> byte-identical World snapshot SHA-256 + chat sync.
  2. UDP packet drop (frame 15 dropped for peer 2) -> automatic opcode 19 resend
     recovery -> byte-identical World snapshot SHA-256.
  3. TCP 2-peer 40-frame match -> byte-identical World snapshot SHA-256.
  4. Negative control (1-bit PRNG corruption on frame 12) -> desync detected with
     exact PE32 diagnostic across separate OS processes.
"""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
from typing import Any


def _parse_report(stdout: str, label: str) -> dict[str, Any]:
    for line in stdout.splitlines():
        if line.startswith("REPORT "):
            return json.loads(line[len("REPORT ") :])
    raise AssertionError(f"No REPORT line from {label}; stdout={stdout!r}")


def _run_scenario(
    peer_bin: Path,
    *,
    mode: str,
    frames: int = 40,
    drop_frame: int = -1,
    corrupt_prng_frame: int = -1,
) -> tuple[dict[str, Any], dict[str, Any], dict[str, Any]]:
    host_cmd = [
        str(peer_bin),
        "--role",
        "host",
        "--mode",
        mode,
        "--host",
        "127.0.0.1",
        "--port",
        "0",
        "--peers",
        "2",
        "--drop-frame",
        str(drop_frame),
        "--drop-peer",
        "2",
        "--timeout-ms",
        "15000",
    ]
    host_proc = subprocess.Popen(
        host_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    assert host_proc.stdout is not None
    ready_line = host_proc.stdout.readline().strip()
    if not ready_line.startswith("READY port="):
        host_proc.kill()
        _, err = host_proc.communicate(timeout=5)
        raise AssertionError(f"Host failed to become ready: line={ready_line!r} stderr={err!r}")
    port = int(ready_line.split("=", 1)[1])
    assert port > 0

    def _spawn_peer(slot: int, corrupt_frame: int) -> subprocess.Popen[str]:
        return subprocess.Popen(
            [
                str(peer_bin),
                "--role",
                "peer",
                "--mode",
                mode,
                "--host",
                "127.0.0.1",
                "--port",
                str(port),
                "--slot",
                str(slot),
                "--frames",
                str(frames),
                "--resend-ms",
                "100",
                "--corrupt-prng-frame",
                str(corrupt_frame),
                "--timeout-ms",
                "15000",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )

    p1 = _spawn_peer(1, -1)
    p2 = _spawn_peer(2, corrupt_prng_frame)
    try:
        out1, err1 = p1.communicate(timeout=20)
        out2, err2 = p2.communicate(timeout=20)
        out_h, err_h = host_proc.communicate(timeout=20)
    except Exception:
        for proc in (p1, p2, host_proc):
            proc.kill()
        raise

    assert p1.returncode == 0, f"peer1 rc={p1.returncode} out={out1!r} err={err1!r}"
    assert p2.returncode == 0, f"peer2 rc={p2.returncode} out={out2!r} err={err2!r}"
    assert host_proc.returncode == 0, f"host rc={host_proc.returncode} out={out_h!r} err={err_h!r}"

    return (
        _parse_report(out_h, "host"),
        _parse_report(out1, "peer1"),
        _parse_report(out2, "peer2"),
    )


def main() -> int:
    if len(sys.argv) < 2:
        sys.stderr.write("usage: test-qt-lockstep-multiprocess.py <path/to/mnm-lockstep-peer>\n")
        return 2
    peer_bin = Path(sys.argv[1]).resolve()
    assert peer_bin.is_file(), f"Missing mnm-lockstep-peer binary: {peer_bin}"

    # 1. Clean 2-peer UDP match across 3 OS processes
    h_udp, p1_udp, p2_udp = _run_scenario(peer_bin, mode="udp", frames=40)
    assert h_udp["session_started"] is True
    assert p1_udp["executed_frames"] == 40 and p2_udp["executed_frames"] == 40
    assert p1_udp["snapshot_sha256"] == p2_udp["snapshot_sha256"]
    assert p1_udp["spells_cast"] == 1 and p2_udp["spells_cast"] == 1
    assert p1_udp["chat_log"] == ["[Peer1]: gl hf"] and p2_udp["chat_log"] == ["[Peer1]: gl hf"]
    assert not p1_udp["desynced"] and not p2_udp["desynced"]

    # 2. UDP packet drop (frame 15) + opcode 19 resend recovery across 3 OS processes
    h_drop, p1_drop, p2_drop = _run_scenario(peer_bin, mode="udp", frames=40, drop_frame=15)
    assert h_drop["dropped_injected"] == 1
    assert h_drop["resend_replies"] >= 1 and p2_drop["resend_requests"] >= 1
    assert p1_drop["executed_frames"] == 40 and p2_drop["executed_frames"] == 40
    assert p1_drop["snapshot_sha256"] == p2_drop["snapshot_sha256"]
    assert p1_drop["snapshot_sha256"] == p1_udp["snapshot_sha256"]

    # 3. Clean 2-peer TCP match across 3 OS processes
    h_tcp, p1_tcp, p2_tcp = _run_scenario(peer_bin, mode="tcp", frames=40)
    assert h_tcp["session_started"] is True
    assert p1_tcp["executed_frames"] == 40 and p2_tcp["executed_frames"] == 40
    assert p1_tcp["snapshot_sha256"] == p2_tcp["snapshot_sha256"]
    assert p1_tcp["snapshot_sha256"] == p1_udp["snapshot_sha256"]

    # 4. Negative control: 1-bit PRNG corruption on frame 12 -> desync detected
    _, p1_bad, p2_bad = _run_scenario(peer_bin, mode="udp", frames=40, corrupt_prng_frame=12)
    assert p1_bad["desynced"] and p2_bad["desynced"]
    assert p1_bad["diagnostic"] == "message validation: random numbers out of synch"
    assert p2_bad["diagnostic"] == "message validation: random numbers out of synch"

    print(
        "qt-lockstep-multiprocess PASS: "
        f"udp_sha={p1_udp['snapshot_sha256'][:12]} "
        f"drop_resends={p2_drop['resend_requests']}/{h_drop['resend_replies']} "
        f"tcp_sha={p1_tcp['snapshot_sha256'][:12]} "
        "desync_negative_control=PASS"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
