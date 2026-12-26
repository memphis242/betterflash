# Vultr deployment files

Used by the [deployment runbook](../../../docs/sync-deploy-vultr.md). Read that
first; nothing here is meant to be run on its own.

| Path | Runs on | Purpose |
|---|---|---|
| `scripts/vultr-provision.sh` | PC | Create and audit the instance, volume and firewall group |
| `scripts/deploy-tag.sh` | PC | Sign and push the tag that has a commit deployed |
| `scripts/bfs-deploy` | box | Build and install the newest signed tag; also the first installation |
| `scripts/build-release.sh` | both | Build the release tarball |
| `cloud-init.yaml` | box, first boot | Join NetBird, close the firewall |
| `scripts/bootstrap.sh` | box | Install packages, accounts, units and scripts |
| `scripts/bfs-*` | box | Unlock, deploy, accounts, backups, health; `bfs-check-jobs` proves the scheduled ones, `bfs-log` reads back what any of them printed |
| `scripts/lib/` | both | `common.sh` for the box scripts, `workstation.sh` for the two PC scripts: messages, and the record of each run |
| `systemd/`, `caddy/`, `env/` | box | Units, proxy configuration, configuration templates |

This repository is public. Filled-in copies of `cloud-init.yaml` and the
`env/` templates hold secrets and never belong in it.
