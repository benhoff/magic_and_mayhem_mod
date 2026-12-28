#!/usr/bin/env python3
"""True multi-process loopback lockstep match & chaos test over Qt6::Network.

Spawns real separate OS processes (1 host + 2..4 peers using mnm-lockstep-peer)
over real loopback UDP and TCP sockets and verifies:
  1. UDP 2-peer 40-frame match -> byte-identical World snapshot SHA-256 + chat sync.
  2. UDP packet drop (frame 15 dropped for peer 2) -> automatic opcode 19 resend
     recovery -> byte-identical World snapshot SHA-256.
  3. TCP 2-peer 40-frame match -> byte-identical World snapshot SHA-256.
  4. Negative control (1-bit PRNG corruption on frame 12, UDP) -> desync detected.
  5. TCP 4-peer 45-frame match (5 OS processes) -> byte-identical SHA-256 across all 4.
  6. TCP 4-peer mid-battle ABRUPT CRASH chaos (Peer 3 hard-closes TCP socket at frame 14
     without sending disconnect) -> Host synthesizes PlayerDrop(3) & flushes in-flight
     pending frames -> Peers 1, 2, 4 finish all 45 frames with identical SHA-256 & zero deadlock.
  7. TCP 3-peer clean mid-battle disconnect chaos (Peer 2 disconnects at frame 16 while
     turns are in flight) -> Peers 1, 3 finish all 40 frames with identical SHA-256.
  8. TCP 4-peer PRNG desync negative control (Peer 4 flips 1 bit at frame 18) ->
     exact PE32 diagnostic across all 4 processes.
  9. UDP 4-peer multi-drop chaos (frame 15->Peer 2 and frame 22->Peer 4 dropped) ->
     automatic opcode 19 resend recovery -> identical SHA-256 across all 4 peers.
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
    peer_count: int = 2,
    frames: int = 40,
    drop_frame: int = -1,
    drop_peer: int = 2,
    drop_spec: str = "",
    wan_latency_ms: int = 0,
    wan_jitter_ms: int = 0,
    wan_udp_loss_pct: float = 0.0,
    wan_udp_reorder_pct: float = 0.0,
    corrupt_by_slot: dict[int, int] | None = None,
    disconnect_by_slot: dict[int, int] | None = None,
    crash_by_slot: dict[int, int] | None = None,
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    corrupt_by_slot = corrupt_by_slot or {}
    disconnect_by_slot = disconnect_by_slot or {}
    crash_by_slot = crash_by_slot or {}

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
        str(peer_count),
        "--drop-frame",
        str(drop_frame),
        "--drop-peer",
        str(drop_peer),
        "--drop-spec",
        drop_spec,
        "--wan-latency-ms",
        str(wan_latency_ms),
        "--wan-jitter-ms",
        str(wan_jitter_ms),
        "--wan-udp-loss-pct",
        str(wan_udp_loss_pct),
        "--wan-udp-reorder-pct",
        str(wan_udp_reorder_pct),
        "--timeout-ms",
        "20000",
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

    peer_procs: list[subprocess.Popen[str]] = []
    for slot in range(1, peer_count + 1):
        peer_procs.append(
            subprocess.Popen(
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
                    "--peers",
                    str(peer_count),
                    "--slot",
                    str(slot),
                    "--frames",
                    str(frames),
                    "--resend-ms",
                    "100",
                    "--corrupt-prng-frame",
                    str(corrupt_by_slot.get(slot, -1)),
                    "--disconnect-frame",
                    str(disconnect_by_slot.get(slot, -1)),
                    "--crash-frame",
                    str(crash_by_slot.get(slot, -1)),
                    "--timeout-ms",
                    "15000",
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
        )

    peer_reports: list[dict[str, Any]] = []
    try:
        for idx, proc in enumerate(peer_procs, start=1):
            out, err = proc.communicate(timeout=20)
            assert proc.returncode == 0, f"peer{idx} rc={proc.returncode} out={out!r} err={err!r}"
            peer_reports.append(_parse_report(out, f"peer{idx}"))
        out_h, err_h = host_proc.communicate(timeout=20)
        assert host_proc.returncode == 0, f"host rc={host_proc.returncode} out={out_h!r} err={err_h!r}"
        host_report = _parse_report(out_h, "host")
    except Exception:
        for proc in [*peer_procs, host_proc]:
            proc.kill()
        raise

    return host_report, peer_reports


def main() -> int:
    if len(sys.argv) < 2:
        sys.stderr.write("usage: test-qt-lockstep-multiprocess.py <path/to/mnm-lockstep-peer>\n")
        return 2
    peer_bin = Path(sys.argv[1]).resolve()
    assert peer_bin.is_file(), f"Missing mnm-lockstep-peer binary: {peer_bin}"

    # 1. Clean 2-peer UDP match across 3 OS processes
    h_udp, [p1_udp, p2_udp] = _run_scenario(peer_bin, mode="udp", peer_count=2, frames=40)
    assert h_udp["session_started"] is True
    assert p1_udp["executed_frames"] == 40 and p2_udp["executed_frames"] == 40
    assert p1_udp["snapshot_sha256"] == p2_udp["snapshot_sha256"]
    assert p1_udp["spells_cast"] == 1 and p2_udp["spells_cast"] == 1
    assert p1_udp["chat_log"] == ["[Peer1]: gl hf"] and p2_udp["chat_log"] == ["[Peer1]: gl hf"]
    assert not p1_udp["desynced"] and not p2_udp["desynced"]

    # 2. UDP packet drop (frame 15) + opcode 19 resend recovery across 3 OS processes
    h_drop, [p1_drop, p2_drop] = _run_scenario(
        peer_bin, mode="udp", peer_count=2, frames=40, drop_frame=15, drop_peer=2
    )
    assert h_drop["dropped_injected"] == 1
    assert h_drop["resend_replies"] >= 1 and p2_drop["resend_requests"] >= 1
    assert p1_drop["executed_frames"] == 40 and p2_drop["executed_frames"] == 40
    assert p1_drop["snapshot_sha256"] == p2_drop["snapshot_sha256"]
    assert p1_drop["snapshot_sha256"] == p1_udp["snapshot_sha256"]

    # 3. Clean 2-peer TCP match across 3 OS processes
    h_tcp, [p1_tcp, p2_tcp] = _run_scenario(peer_bin, mode="tcp", peer_count=2, frames=40)
    assert h_tcp["session_started"] is True
    assert p1_tcp["executed_frames"] == 40 and p2_tcp["executed_frames"] == 40
    assert p1_tcp["snapshot_sha256"] == p2_tcp["snapshot_sha256"]
    assert p1_tcp["snapshot_sha256"] == p1_udp["snapshot_sha256"]

    # 4. Negative control: 1-bit PRNG corruption on frame 12 (UDP) -> desync detected
    _, [p1_bad, p2_bad] = _run_scenario(
        peer_bin, mode="udp", peer_count=2, frames=40, corrupt_by_slot={2: 12}
    )
    assert p1_bad["desynced"] and p2_bad["desynced"]
    assert p1_bad["diagnostic"] == "message validation: random numbers out of synch"
    assert p2_bad["diagnostic"] == "message validation: random numbers out of synch"

    # 5. Clean 4-peer TCP match across 5 OS processes
    h_tcp4, p_tcp4 = _run_scenario(peer_bin, mode="tcp", peer_count=4, frames=45)
    assert h_tcp4["session_started"] is True
    shas_4 = {p["snapshot_sha256"] for p in p_tcp4}
    assert len(shas_4) == 1, f"4-peer TCP SHA mismatch: {shas_4}"
    for p in p_tcp4:
        assert p["executed_frames"] == 45
        assert p["spells_cast"] == 3  # Peer1 f10, Peer3 f12, Peer4 f20
        assert p["chat_log"] == ["[Peer1]: gl hf"]
        assert not p["desynced"]

    # 6. 4-peer TCP ABRUPT CRASH chaos: Peer 3 kills socket at frame 14 without disconnect
    h_crash, p_crash = _run_scenario(
        peer_bin, mode="tcp", peer_count=4, frames=45, crash_by_slot={3: 14}
    )
    assert 3 in h_crash["disconnected_slots"]
    assert p_crash[2]["executed_frames"] == 14  # Peer 3 crashed at frame 14
    survivors_crash = [p_crash[0], p_crash[1], p_crash[3]]
    surv_shas = {p["snapshot_sha256"] for p in survivors_crash}
    assert len(surv_shas) == 1, f"4-peer crash survivors diverged: {surv_shas}"
    for p in survivors_crash:
        assert p["executed_frames"] == 45, f"survivor deadlocked: {p}"
        assert 3 in p["dropped_peers"], f"survivor missed PlayerDrop(3): {p}"
        assert not p["desynced"]

    # 7. 3-peer TCP clean mid-battle disconnect chaos (Peer 2 disconnects at frame 16)
    h_dc3, p_dc3 = _run_scenario(
        peer_bin, mode="tcp", peer_count=3, frames=40, disconnect_by_slot={2: 16}
    )
    assert 2 in h_dc3["disconnected_slots"]
    assert p_dc3[1]["executed_frames"] == 16
    assert p_dc3[0]["executed_frames"] == 40 and p_dc3[2]["executed_frames"] == 40
    assert p_dc3[0]["snapshot_sha256"] == p_dc3[2]["snapshot_sha256"]
    assert 2 in p_dc3[0]["dropped_peers"] and 2 in p_dc3[2]["dropped_peers"]

    # 8. 4-peer TCP PRNG desync negative control (Peer 4 flips 1 bit at frame 18)
    _, p_bad4 = _run_scenario(
        peer_bin, mode="tcp", peer_count=4, frames=45, corrupt_by_slot={4: 18}
    )
    for p in p_bad4:
        assert p["desynced"], f"4-peer TCP desync missed by slot {p['slot']}"
        assert p["diagnostic"] == "message validation: random numbers out of synch"

    # 9. 4-peer UDP multi-drop chaos (frame 15->Peer 2 and frame 22->Peer 4 dropped)
    h_udp4, p_udp4 = _run_scenario(
        peer_bin,
        mode="udp",
        peer_count=4,
        frames=45,
        drop_spec="15:2,22:4",
    )
    assert h_udp4["dropped_injected"] == 2
    assert h_udp4["resend_replies"] >= 2
    assert p_udp4[1]["resend_requests"] >= 1 and p_udp4[3]["resend_requests"] >= 1
    assert {p["snapshot_sha256"] for p in p_udp4} == shas_4

    # 10. 2-peer Hybrid (TCP control + automatic UDP fast-path) with frame 15 drop recovery
    h_hyb, [p1_hyb, p2_hyb] = _run_scenario(
        peer_bin, mode="hybrid", peer_count=2, frames=40, drop_frame=15, drop_peer=2
    )
    assert h_hyb["session_started"] is True
    assert h_hyb["dropped_injected"] == 1 and h_hyb["resend_replies"] >= 1
    assert h_hyb["udp_tx_packets"] > 0 and h_hyb["tcp_tx_packets"] > 0
    assert p1_hyb["executed_frames"] == 40 and p2_hyb["executed_frames"] == 40
    assert p1_hyb["active_data_mode"] == "udp" and p2_hyb["active_data_mode"] == "udp"
    assert p1_hyb["snapshot_sha256"] == p1_udp["snapshot_sha256"]
    assert p2_hyb["snapshot_sha256"] == p1_udp["snapshot_sha256"]
    assert p1_hyb["chat_log"] == ["[Peer1]: gl hf"] and p2_hyb["chat_log"] == ["[Peer1]: gl hf"]

    # 11. 2-peer Hybrid under simulated WAN (40ms latency, +/-15ms jitter, 8% UDP loss, 15% reorder)
    h_wan, [p1_wan, p2_wan] = _run_scenario(
        peer_bin,
        mode="hybrid",
        peer_count=2,
        frames=40,
        wan_latency_ms=40,
        wan_jitter_ms=15,
        wan_udp_loss_pct=8.0,
        wan_udp_reorder_pct=15.0,
    )
    assert h_wan["session_started"] is True
    assert h_wan["dropped_injected"] >= 1 and h_wan["resend_replies"] >= 1
    assert p1_wan["executed_frames"] == 40 and p2_wan["executed_frames"] == 40
    assert p1_wan["snapshot_sha256"] == p1_udp["snapshot_sha256"]
    assert p2_wan["snapshot_sha256"] == p1_udp["snapshot_sha256"]
    assert not p1_wan["desynced"] and not p2_wan["desynced"]

    print(
        "qt-lockstep-multiprocess PASS: "
        f"udp2={p1_udp['snapshot_sha256'][:10]} "
        f"tcp4={next(iter(shas_4))[:10]} "
        f"hybrid2={p1_hyb['snapshot_sha256'][:10]} "
        f"wan_hybrid2={p1_wan['snapshot_sha256'][:10]}(drops={h_wan['dropped_injected']},resends={h_wan['resend_replies']}) "
        f"crash4_survivors={next(iter(surv_shas))[:10]} "
        f"dc3_survivors={p_dc3[0]['snapshot_sha256'][:10]} "
        f"udp4_multidrop_resends={h_udp4['resend_replies']} "
        "desync_controls=PASS"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
