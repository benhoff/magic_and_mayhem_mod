# Systemd Deployment for Magic & Mayhem Multiplayer Servers

This directory contains hardened `systemd` service units for running:

- `mnm-dedicated-server` — persistent 2–8 player Hybrid TCP+UDP lockstep lobby & match server with JSON config, persistent `bans.json`, optional room password, and HTTP/JSON status endpoint.
- `mnm-relay-server` — standalone NAT-traversal room-code (`XXXX-XXXX`) relay server for players behind strict NAT/CGNAT.

## Quick Install (Linux)

1. Build `apps/lockstep-net` and install the binaries:
   ```bash
   sudo install -m 0755 working/build/lockstep-net/mnm-dedicated-server /usr/local/bin/
   sudo install -m 0755 working/build/lockstep-net/mnm-relay-server /usr/local/bin/
   ```
2. Install the configuration file (restrict permissions if you set `"password"`):
   ```bash
   sudo install -d -m 0750 /etc/mnm
   sudo install -m 0640 deploy/systemd/dedicated-server.example.json /etc/mnm/dedicated-server.json
   sudo $EDITOR /etc/mnm/dedicated-server.json
   ```
   Because the unit uses `DynamicUser=yes` with `ConfigurationDirectory=mnm` and `StateDirectory=mnm`, make sure `/etc/mnm/dedicated-server.json` is readable by the service user (or `chmod 0644` when no secret password is set; for password-protected rooms, bind a static `User=mnm` / `Group=mnm` override via `systemctl edit mnm-dedicated-server`).
3. Install and enable the systemd units:
   ```bash
   sudo install -m 0644 deploy/systemd/mnm-dedicated-server.service /etc/systemd/system/
   sudo install -m 0644 deploy/systemd/mnm-relay-server.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now mnm-dedicated-server.service
   # Optional: enable the NAT relay server
   sudo systemctl enable --now mnm-relay-server.service
   ```

## Firewall Ports

- `27960/tcp` and `27960/udp`: Dedicated lockstep server (TCP control — optionally TLS 1.2+ via `tls_cert`/`tls_key` — plus automatic UDP fast-path)
- `27961/udp`: Optional LAN discovery beacon (set `"discovery_port": 0` for pure Internet servers)
- `27962/tcp` and `27962/udp`: Optional NAT relay server (`mnm-relay-server`, supports `--tls-cert`/`--tls-key` and automatic UDP relay fast-path on the same port; pass `--no-udp` for TCP-only)
- `27965/tcp`: Optional HTTP/JSON status endpoint (binds `127.0.0.1` by default — put behind a reverse proxy or set `"status_host": "0.0.0.0"` if exposing publicly)

## Monitoring & Operations

```bash
# Live logs
journalctl -u mnm-dedicated-server -f

# Health & live JSON status (players, spectators, map, uptime, packet stats)
curl -s http://127.0.0.1:27965/health
curl -s http://127.0.0.1:27965/status | jq .
```

CLI flags passed to `mnm-dedicated-server` always override values from `--config`.
