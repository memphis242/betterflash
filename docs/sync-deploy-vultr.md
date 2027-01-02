# Deploying the sync server on a Vultr VPS

This runbook puts the BetterFlash sync server on one small Vultr instance that
nobody on the public internet can reach. Your PC and phone reach it only over
the NetBird VPN. Collection data lives on a LUKS-encrypted volume that you
unlock by hand after every reboot. While the box is locked or down, every
device keeps working offline and catches up later.

For the protocol and conflict rules see [sync.md](sync.md). For server limits,
logs and error codes see [sync-operations.md](sync-operations.md). The files
used here are in [`server/deploy/vultr`](../server/deploy/vultr/README.md).

| Marker | Meaning |
|---|---|
| **[YOU]** | A web console action, or a secret only you can type |
| **[PC]** | A command on your workstation, in this repository |
| **[BOX]** | A command on the VPS as root, over `ssh root@bfs-host.netbird.cloud` |
| **Verify** | A check that must pass before you move on |
| **If it fails** | What to look at when a step or its check does not go as written |

Every script here ends a failed run by saying what failed, what state it
left, and what to run next. Every run is also recorded, so a session can be
read again after its terminal is gone. [Section 9](#9-records-checks-and-troubleshooting)
lists where each record is and what the usual failures mean.

Placeholders: `flashcards.example.com` is the sync hostname, `100.x.y.z` the
box's NetBird address, `<public-ipv4>` its public IPv4, `<id>` a release id.
This repository is public: never commit real values.

## Contents

1. [Keeping this runbook true](#1-keeping-this-runbook-true)
2. [What you are building](#2-what-you-are-building)
3. [Before you start](#3-before-you-start)
4. [Provisioning, step by step](#4-provisioning-step-by-step)
5. [Unlock after a reboot](#5-unlock-after-a-reboot)
6. [Deploying a new version](#6-deploying-a-new-version)
7. [Backups and restore](#7-backups-and-restore)
8. [Secrets, devices and configuration](#8-secrets-devices-and-configuration)
9. [Records, checks and troubleshooting](#9-records-checks-and-troubleshooting)
10. [What will bite](#10-what-will-bite)

## 1. Keeping this runbook true

Anything a real deployment teaches that this file does not say goes into this
file, at the step it belongs to, in the same sitting: an unexpected form
field, a different default, a command that failed and its fix. Write how things
are; git holds the history.

## 2. What you are building

```
 PC app ─────┐                       Vultr instance "bfs-host" (AlmaLinux 10, SELinux enforcing)
 Android app ┤  NetBird (WireGuard)  ┌──────────────────────────────────────────────────────┐
             └──────── wt0 ─────────►│ Caddy :443 on 100.x.y.z only (TLS, cert via DNS-01)  │
                                     │   └─► bfs-sync 127.0.0.1:8765                        │
 public internet ──► eth0: dropped   │ /srv/bfs = LUKS volume: accounts, secrets, snapshots │
                                     └──────────────────────────────────────────────────────┘
 DNS: flashcards.example.com  A  100.x.y.z   (public record, private address)
 Backups: restic, encrypted on the box ──► Backblaze B2
```

Two firewalls keep the public internet out: the Vultr firewall group, and
firewalld, which puts every interface but `wt0` in its `drop` zone. Behind
them Caddy binds only the NetBird address and the server only loopback. sshd
is the exception: it listens on every address, so for port 22 the two
firewalls are the whole barrier, with key-only login behind them. NetBird
dials out, so no inbound port is open.

On the VPN side the box admits SSH and HTTPS and rejects everything else,
pings included (firewalld's `bfs-vpn` policy), and Caddy asks the server about
the device token before it reads a request. `bfs-health` checks the host
firewall daily and after every boot.

| Path | On | Holds |
|---|---|---|
| `/srv/bfs/state` | LUKS | one directory per account UUID, `logs/`, and `tmp/` for SQLite's temporary files |
| `/srv/bfs/secrets` | LUKS | `accounts.json` (token digests), `account-names.json`, `caddy.env`, `backup.env`, `restic-password` |
| `/srv/bfs/caddy` | LUKS | TLS certificate and ACME account |
| `/srv/bfs/backup` | LUKS | nightly and pre-deploy snapshots, replaced accounts |
| `/srv/bfs/restore`, `/srv/bfs/swapfile` | LUKS | restore scratch space, 2 GiB swap |
| `/etc/bfs` | boot disk | `host.env`, `limits.conf`, `healthchecks.env` |
| `/opt/bfs/releases/<id>` | boot disk | server code and the Pillow it decodes attachments with; `/opt/bfs/current` links to the live release |
| `/usr/local/sbin/bfs-*` | boot disk | operations commands |

The boot disk can be rebuilt from this repository. Everything else is on the
LUKS volume and in the restic backups. The boot disk is not encrypted, so
nothing from a collection is written to it: swap, SQLite's temporary files and
restic's cache are on the volume.

## 3. Before you start

### Decisions

| Decision | Recommendation | Why |
|---|---|---|
| **Region** | The nearest of ams, atl, blr, ewr, lax, lhr, mxp, nrt, ord, sea, sgp, syd | The data volume needs NVMe Block Storage, sold only in these (2026-12). `plan` confirms that your region also has the instance type. |
| **Plan** | `vhp-1c-2gb-amd`: 1 vCPU, 2 GB, 50 GB, $12/month | Validating large images can briefly take several hundred MB. The $6 plan has 1 GB, which leaves too little beside the OS. |
| **Data volume** | 20 GB NVMe, about $2/month | See `env/limits.conf` for how the space is budgeted. |
| **Hostname** | `flashcards.<a domain you own>` | The DNS API key on the box can rewrite every DNS record of this domain. Limit the key to this domain (below), and prefer a domain used for little else. |

### Accounts and credentials [YOU]

Put every credential in your password manager as you create it.

1. **Vultr.** Turn on 2FA and maintenance emails. Create an API key under
   Account > API, and under Access Control allow your PC's public IPv4 `/32`
   and your home IPv6 `/64` (`curl -4 ifconfig.me`, `curl -6 ifconfig.me`; the
   `/64` is the first four groups). A valid key needs no second factor and
   can destroy everything on the account, or boot the box from another image
   and wait for you to type the LUKS passphrase into it. Keep it only in the
   password manager, and delete it when provisioning is done (step 7); create
   another whenever `vultr-provision.sh` is needed again. The script prompts
   for it with hidden input. Never type it on a command line or put it in
   `~/.vultr-cli.yaml`, which must exist and stay empty.
2. **NetBird.** Account with a second factor, peer approval on, PC joined
   (`netbird status` shows `Connected`). If other people's devices are in the
   same network, the default "all to all" policy lets them reach this box's
   SSH and HTTPS ports, and nothing else on it. They still need an SSH key or
   a device token to get in. Step 7 closes that too, and is not optional on a
   shared network.
3. **Domain on Porkbun**, using Porkbun's own nameservers. Turn on 2FA. Under
   Account > API Access create an API key named `bfs-host` with these limits:

   | Setting | Choose | Why |
   |---|---|---|
   | Permissions | **Custom**, with only DNS (`dns`) ticked; `read` is always included | Caddy only adds and removes the TXT record that proves the domain is yours. "Manage, but no purchases" could also change nameservers and mail. |
   | Domains | The registered domain, such as `example.com`, not `flashcards.example.com` | The match is exact, and Porkbun checks the parent domain of a record. |
   | IP addresses | Empty for now; step 11 sets the box's address | The box does not exist yet. |

   Note the API key (`pk1_...`) and the secret key (`sk1_...`, shown once).
   Then in Domain Management > Details for this one domain, switch **API
   Access** on; leave it off on every other domain. Put the domain's renewal
   date in your calendar.
4. **Backblaze B2.** 2FA on. A **private** bucket with lifecycle "Keep prior
   versions for this number of days: 30". Then an application key for this
   bucket only that can list, read and upload, and nothing else. The web form
   cannot make one, because its "Read and Write" includes deleting. Use the
   `b2` command-line tool, signed in with the master application key or any
   key that has `writeKeys` **[PC]**:

   ```bash
   b2 account authorize        # asks for a keyID and its key
   b2 key create --bucket <bucket> bfs-host listAllBucketNames,listBuckets,listFiles,readFiles,writeFiles
   b2 account clear
   ```

   It prints the keyID and the applicationKey once. Note them and the bucket's
   S3 endpoint. With this key, what restic removes is only hidden, and the
   lifecycle rule deletes it 30 days later. Someone who takes over the box can
   therefore not erase the backups any faster, and the backup checks alert
   long before the 30 days are up. `bfs-backup-verify` fails while the key on
   the box can do more than this.
5. **Healthchecks.io.** Seven checks with an email or push integration:

   | Check | Period | Grace |
   |---|---|---|
   | `bfs-health` | 1 day | 2 hours |
   | `bfs-backup` | 1 day | 2 hours |
   | `bfs-cert` | 1 day | 1 day |
   | `bfs-verify` | 7 days | 6 hours |
   | `bfs-drill` | 31 days | 1 day |
   | `bfs-updates` | 1 day | 1 day |
   | `bfs-deploy` | 1 day | 1 day |

6. **Generate two secrets** in the password manager:
   - the **LUKS passphrase**: six or more random lowercase words joined with
     hyphens. Also write it on paper, two copies in two places. You may have to
     type it into Vultr's web console, which assumes a US keyboard.
   - the **restic password**: long and random. Without it the backups are
     unreadable, including by you.

### Workstation tools [PC]

`vultr-cli` 3.8 or newer but below 4, `jq`, `flock`, `podman`, `python3` with
`pip`, `b2` 4 or newer for the backup key, and an SSH key
(`~/.ssh/id_ed25519.pub`). That key is all
that stands between a device on your VPN and root on the box: give it a
passphrase, or use a hardware-backed one (`ssh-keygen -t ed25519-sk`).

**Export a backup of your collection** from the desktop app (Settings, "Export
collection") before connecting it to anything.

## 4. Provisioning, step by step

| Step | Who | What |
|---|---|---|
| 1 | YOU | Accounts ready |
| 2-3 | PC | `plan`; the SSH key and firewall group are created by step 6 |
| 4 | PC | Tag the commit to deploy |
| 5 | YOU, PC | NetBird setup key and user-data |
| 6 | PC | Create the instance and volume. **Billing starts here** |
| 7 | YOU, PC | Approve the peer, prove the public address is closed |
| 8 | PC, BOX | Build the release and install the host |
| 9 | YOU, BOX | Encrypt the volume |
| 10 | YOU | DNS record |
| 11 | BOX | Secrets |
| 12 | BOX | Install the server, create accounts |
| 13 | BOX | Prove every scheduled job |
| 14 | YOU | Rehearse with a disposable account, then connect real devices |
| 15 | BOX | Rehearse a reboot |

### Step 1. Accounts [YOU]

Finish section 3. **Verify:** signing in to Vultr asks for the second factor.

### Step 2. Check the region and plan [PC]

```bash
server/deploy/vultr/scripts/vultr-provision.sh plan --region <region>
```

Read-only. **Verify:** it ends with "All pre-checks passed".

**If it fails:** each `FAIL` line says what to change. An authorization error
means the key's Access Control does not list the address you have today; the
message names it. Allow both the IPv4 (`curl -4 ifconfig.me`, as `/32`) and the
IPv6 (`curl -6 ifconfig.me`, its first four groups followed by `::`, as `/64`)
of the network you are on now. The PC usually connects over IPv6, and a single
IPv6 address stops matching when the PC picks a new one. "Error Reading in file" means `~/.vultr-cli.yaml` does
not exist: `(umask 077; : > ~/.vultr-cli.yaml)`. The last line of every run
names the file that recorded it.

### Step 3. The firewall group

Step 6 creates the group `bfs` with exactly one rule that can never match real
traffic: accept TCP 9 from `192.0.2.1/32`, a documentation address. A Vultr
group with **no** rules filters nothing; one rule turns the default drop on.
Never add other rules.

### Step 4. Tag the commit to deploy [PC]

Once, in this clone, set your SSH key as the one git signs with:

```bash
git config --local gpg.format ssh
git config --local user.signingkey ~/.ssh/id_ed25519.pub
```

Then sign a tag on the commit and push it. Any name that starts with `deploy-`
works, and each deploy needs a new one:

```bash
git fetch origin
git tag -s deploy-2026-12-31 -m "First deployment" origin/main
git push origin deploy-2026-12-31
```

The box deploys only commits tagged this way (section 6 explains what it
checks). **Verify:** `git cat-file tag deploy-2026-12-31` names the commit and
ends with an `SSH SIGNATURE` block, and the tag's "Sync server" run on the
repository's Actions page turns green. Step 8 needs that result.

**If it fails:** "Couldn't load public key" means that `user.signingkey` names
no key. A key with a passphrase asks for it, or is used from the agent
(`ssh-add`). Without `-s` the tag is not signed and the box refuses it. Delete
a wrong tag in both places: `git push origin :refs/tags/<tag>` and
`git tag -d <tag>`.

To build on the PC instead and use no tag, see "Building and installing by
hand" in section 6.

### Step 5. NetBird setup key and user-data [YOU, PC]

**[YOU]** NetBird > Setup Keys > Create: name `bfs-host`, **reusable off**,
**usage limit 1**, **expires in 1 day**, **ephemeral off**.

**[PC]** Make a private copy of the cloud-init file outside the repository and
replace `REPLACE_WITH_ONE_OFF_SETUP_KEY` with the key:

```bash
mkdir -p ~/.cache/bfs-deploy
(umask 077; cp server/deploy/vultr/cloud-init.yaml ~/.cache/bfs-deploy/user-data.yaml)
${EDITOR:-vi} ~/.cache/bfs-deploy/user-data.yaml
```

The key stays visible in the Vultr account and to processes on the box, which
is why it works once and expires in a day.

### Step 6. Create the instance and volume [PC]

```bash
server/deploy/vultr/scripts/vultr-provision.sh apply --region <region> \
  --user-data ~/.cache/bfs-deploy/user-data.yaml --ssh-pubkey ~/.ssh/id_ed25519.pub
```

It repeats the checks and asks before each billable item: the instance
(`bfs-host`, AlmaLinux 10, no auto backups, IPv6 or VPC) and the volume
(`bfs-data`). It never deletes anything. If it stops or is interrupted, its
message says what exists and how to resume; running the same `apply` again
also says so.

**Verify:** it ends with "All verification checks passed". Note the public
IPv4. Within five minutes `bfs-host` appears on NetBird's Peers page.

**If the peer does not appear:** open the instance's View Console and log in
as root with the password on its Overview page (the console assumes a US
keyboard). Then, in this order:

1. `cloud-init status --long`. `status: running` means first boot is still at
   work: wait. `error` names the step that failed, and
   `/var/log/cloud-init-output.log` holds what it printed.
2. `command -v netbird`. No answer means the package did not install, usually
   because the box had no network yet:
   `dnf -y install netbird; netbird service install; netbird service start`,
   then the command of the next line.
3. `cat /root/netbird-up.log`. The usual cause is a mistyped, expired or
   already used key: create another and run `netbird up --setup-key <key>`.

Whatever first boot managed, the Vultr firewall group keeps the public side
closed, and step 8 rebuilds the host firewall and checks it.

### Step 7. Reach the box over NetBird, close the loop [YOU, PC]

1. **[YOU]** Approve the peer if it is pending. Note its address, `100.x.y.z`.
   **Revoke** the setup key.
2. **[PC]** Connect, then check first boot:

   ```bash
   ssh root@bfs-host.netbird.cloud      # or root@100.x.y.z
   ```

   ```bash
   cloud-init status --wait
   tail -1 /root/netbird-up.log         # netbird up exit status 0
   ls /root/netbird-setup-key           # No such file
   firewall-cmd --get-active-zones      # public interface in drop, wt0 in trusted
   firewall-cmd --info-policy=bfs-vpn   # target REJECT, services https ssh
   ```

   **If `ssh` does not connect:** `netbird status` on the PC must say
   `Connected`, and `netbird status -d` must list `bfs-host`; a peer that
   waits for approval is not reachable. Try the address in place of the name.
   `Permission denied (publickey)` means ssh offers another key than the one
   `apply` was given: `ssh -i ~/.ssh/id_ed25519 root@100.x.y.z`. **If a check
   prints something else:** `cloud-init status --long` names a failed step
   (step 6 has the remedies), and step 8 rebuilds the firewall and the SSH
   settings and stops with the difference if they do not take.

3. **[PC]** Probe the box's public address. Put the IPv4 that `apply` printed
   in place of `<public-ipv4>` (`vultr-provision.sh verify` prints it again),
   not the NetBird address. The first line must **connect** twice, which shows
   that your network lets such probes out. The other two lines must **time out**:

   ```bash
   nc -vz -w 5 github.com 22; nc -vz -w 5 github.com 443
   nc -vz -w 5 <public-ipv4> 22
   nc -vz -w 5 <public-ipv4> 443
   ```

   A wrong address times out too, so check it before you trust the result. If
   the first line fails, probe from another network. "Connection refused"
   from the box means a packet reached it. Find the missing
   firewall layer before going on.
4. **[PC]** Delete the filled-in user-data:
   `shred -u ~/.cache/bfs-deploy/user-data.yaml`.
5. **[YOU]** Delete the Vultr API key (Account > API). Nothing needs it again
   until `vultr-provision.sh` does.
6. **[YOU] If others share your NetBird network.** The box already admits only
   SSH and HTTPS from the VPN, but every peer can still knock on those two.
   NetBird policies only allow; they never deny. Limiting access therefore
   means replacing the default "all to all" policy: put your PC and phone in
   one group and the box in another, allow the first to reach the second on
   TCP 22 and 443, and give the other peers policies for whatever they use
   today. Check that nobody else loses access. **Verify:** from a peer outside
   your group, `nc -vz -w 5 bfs-host.netbird.cloud 22` fails.

### Step 8. Build the release and install the host [PC, BOX]

**[PC]** Tell the box whose deploy tags to trust, and copy over the scripts
that carry out the first deployment. `/etc/bfs/deploy-signers` lists the public
keys that may approve a BetterFlash release: the box installs or upgrades to a
commit only if its `deploy-*` tag is signed by the matching private key.

```bash
printf 'deploy namespaces="git" %s\n' "$(cut -d' ' -f1,2 ~/.ssh/id_ed25519.pub)" \
  | ssh root@bfs-host.netbird.cloud 'install -D -m 644 /dev/stdin /etc/bfs/deploy-signers'
scp -r server/deploy/vultr/scripts root@bfs-host.netbird.cloud:/root/bfs-setup
```

BetterFlash itself does not run as root:

| Part | Runs as | Privileges |
|---|---|---|
| Sync server (`bfs-sync`) | `bfs`, no login shell | No capabilities; writes only to `/srv/bfs/state` |
| Caddy (`caddy`) | `caddy`, no login shell | Only the capability to listen on port 443; writes only to `/srv/bfs/caddy` |
| Deployment (`bfs-deploy`) | root, only while it deploys | Installs packages, systemd units and firewall rules, and restarts the services |

The deployment runs scripts from the tagged commit, so whoever holds a listed
signing key can change anything on the box. Guard that key as you guard root's
SSH key.

**[BOX]**

```bash
/root/bfs-setup/bfs-deploy            # builds the tagged release, then sets up the host
rm -r /root/bfs-setup                 # bfs-deploy is now an installed command
passwd                                # new diceware password; only for the web console
dnf -y upgrade
dnf needs-restarting -r || reboot     # reboots only if an update needs it
```

The first line compiles Caddy on the box, which takes the longest and prints
nothing meanwhile. It names the tag and the commit first: check that they are
yours. It ends with `the host is set up and the release is built`, and leaves
the release unpacked in `/opt/bfs/builds/unpacked`. It runs that release's
`bootstrap.sh host`.

`bootstrap.sh host` is safe to rerun. It installs packages, rebuilds the
firewall and SSH settings and stops if either did not take effect, turns off
core dumps, has updates that carry a security advisory installed daily without
automatic reboots, and installs the commands, units and Caddy. It warns that
`host.env` and `healthchecks.env` need editing; steps 9 and 11 do that.

**If it fails:** before it builds anything, `bfs-deploy` says which check the
tag did not pass (section 6). `bootstrap.sh host` announces each stage, so
when it stops it has said where; its last message names the command that
failed and what to check. Fix that and run the same line again. After the
`reboot`, reconnect in about a minute; nothing needs unlocking yet.

From here on, whatever a `bfs-*` command or `bootstrap.sh` prints is kept in
the journal, and `bfs-log` reads it back (section 9).

**Verify:**

```bash
getenforce                                   # Enforcing
systemctl list-timers 'bfs-*' --no-pager     # seven timers
```

Then prove from the PC that the VPN reaches SSH and nothing else. **[BOX]**
Listen for one minute on a port the policy does not admit:

```bash
timeout 60 python3 -c 'import socket; socket.create_server(("", 9999)).accept()'
```

**[PC]** While it listens:

```bash
nc -vz -w 5 bfs-host.netbird.cloud 22        # succeeds
nc -vz -w 5 bfs-host.netbird.cloud 9999      # Connection refused
```

If the second command connects, the `bfs-vpn` policy is not in force: run
`bfs-health` on the box and read what it says about the firewall.

The health timer reports "encrypted volume is locked" until step 9.

### Step 9. Encrypt the data volume [YOU, BOX]

Select the empty 20 GB disk by its size, so that no command below has a disk
name to mistype. The system disk is 50 GB and never matches:

```bash
disk=$(lsblk -bdnpo NAME,SIZE,TYPE | awk '$3 == "disk" && $2 > 19 * 1024^3 && $2 < 21 * 1024^3 { print $1 }')
lsblk -o NAME,SIZE,TYPE,MOUNTPOINTS "${disk:?no 20 GB disk found}"   # one line: 20G, no mount point
wipefs -n "${disk:?}"      # only looks, changes nothing; must print nothing
```

If the `lsblk` line shows anything else, stop. `$disk` lasts as long as this
shell: after a reconnect, run the first line again. Until then `${disk:?}`
stops each command that needs it.

**If `wipefs` prints anything, stop.** A `crypto_LUKS` line means the volume
holds an existing collection, and formatting destroys it. Go to section 7,
Restore C.

**If `lsblk` shows no 20 GB disk,** the volume is not attached. Vultr's
Block Storage page shows whether `bfs-data` is attached to `bfs-host`, and
attaches it. With an API key at hand, `vultr-provision.sh verify` prints the
command instead.

```bash
cryptsetup luksFormat --type luks2 "${disk:?}"   # erases the disk it names: check, type YES, then the passphrase twice
uuid=$(cryptsetup luksUUID "${disk:?}"); echo "$uuid"
cryptsetup open "/dev/disk/by-uuid/$uuid" bfs-data
mkfs.ext4 -L bfs-data /dev/mapper/bfs-data
cryptsetup luksHeaderBackup "${disk:?}" --header-backup-file /root/luks-header-bfs-data.img
```

**[PC]** Fetch the header backup and attach it to the password manager entry. A
damaged header makes the volume unreadable even with the right passphrase.

```bash
scp root@bfs-host.netbird.cloud:/root/luks-header-bfs-data.img ~/.cache/bfs-deploy/
# after storing it in the password manager:
shred -u ~/.cache/bfs-deploy/luks-header-bfs-data.img
```

**[BOX]**

```bash
shred -u /root/luks-header-bfs-data.img
ip -4 -o addr show wt0        # the address for BFS_BIND_IP
vi /etc/bfs/host.env          # BFS_HOSTNAME, BFS_BIND_IP, BFS_LUKS_DEVICE=/dev/disk/by-uuid/<uuid>
bfs-unlock --no-start         # already open, so it only mounts
/opt/bfs/builds/unpacked/deploy/scripts/bootstrap.sh volume
```

**Verify:** `findmnt /srv/bfs` shows `/dev/mapper/bfs-data`, and
`swapon --show` lists `/srv/bfs/swapfile`. Then prove the paper copy by typing
the passphrase from it:

```bash
bfs-lock && bfs-unlock --no-start
```

**If it fails:** `bfs-unlock` and `bootstrap.sh volume` skip what is already
done, so fix what the last message names and run the same command again.
`bfs-unlock` refuses a `host.env` whose `BFS_LUKS_DEVICE` is still the
example, and says how to find the UUID. `No key available with this
passphrase` is a mistyped passphrase; nothing is lost by trying again.

### Step 10. Point the hostname at the box [YOU]

Porkbun > Domain Management > Details > DNS Records: **type A**, host
`flashcards`, answer `100.x.y.z`, TTL 600 (the minimum). A private address in
public DNS is harmless, because it only routes over the VPN. If the domain
serves nothing else, delete the parking records Porkbun added by default (the
`ALIAS` and `*` `CNAME` to `pixie.porkbun.com`).

**Verify [PC]:** `dig +short flashcards.example.com` prints exactly `100.x.y.z`.

**If it prints nothing,** ask a public resolver:
`dig +short flashcards.example.com @1.1.1.1`. An answer there means the record
is right and your own resolver drops private addresses (section 10); the box
asks public resolvers, so go on, and allow the domain in that resolver before
step 14. No answer there either: check the host field and that the domain
uses Porkbun's nameservers, and wait out the TTL.

### Step 11. Write the secrets [BOX]

`read -rs` keeps pasted values off the screen and out of the shell history.

```bash
umask 077; cd /srv/bfs/secrets
read -rs -p 'Porkbun API key: ' v && printf 'PORKBUN_API_KEY=%s\n' "$v" > caddy.env; echo
read -rs -p 'Porkbun secret key: ' v && printf 'PORKBUN_API_SECRET_KEY=%s\n' "$v" >> caddy.env; echo
read -rs -p 'restic password: ' v && printf '%s\n' "$v" > restic-password; echo; unset v
cp /opt/bfs/builds/unpacked/deploy/env/backup.env.example backup.env
vi backup.env                       # bucket URL, B2 keyID and applicationKey
vi /etc/bfs/healthchecks.env        # the seven ping URLs
( set -a; . ./backup.env; restic init )
cd /root; umask 022
```

Then run `curl -4 ifconfig.me` on the box, and enter the address it prints as
the only allowed IP address of the `bfs-host` key (Porkbun > Account > API
Access) **[YOU]**. The box has no IPv6. A rebuilt box has a new address:
change it there too, or the certificate stops renewing.

**Verify:** "created restic repository", and `ls -l /srv/bfs/secrets` shows
every file as `-rw-------` root.

**If it fails:** to correct a pasted Porkbun value, repeat both Porkbun lines:
the first one starts `caddy.env` again. If Caddy's journal later shows a
Porkbun 403, its code names the limit to correct on the key:
`IP_NOT_ALLOWED`, `DOMAIN_NOT_ALLOWED` or `INSUFFICIENT_SCOPE`. For
`restic init`:

| restic says | Meaning | Do |
|---|---|---|
| `config file already exists` | This bucket path already holds a repository | Nothing, if you are repeating this step. Otherwise choose another path in `RESTIC_REPOSITORY`. |
| an access, signature or `InvalidAccessKeyId` error | The keyID, the applicationKey or the endpoint is not this bucket's | Compare `backup.env` with the bucket's details in the B2 console, where the endpoint is shown. |
| `no such host`, a timeout | The endpoint is mistyped, or the box has no route out | `curl -sI https://api.backblazeb2.com` |

The backup commands refuse a `backup.env` that still holds an example value,
and every job warns while its line in `healthchecks.env` does.

Every line of these files is a plain `NAME=value`: no spaces around the `=`,
no `export`, and a value with a space in it inside one pair of quotes. A
command that meets another kind of line stops and names it by its number
only, because the line may hold a secret and every message is recorded.

### Step 12. Install the server and create the accounts [BOX]

```bash
bfs-deploy                            # installs the release step 8 built
bfs-account create rehearsal
bfs-account add-device rehearsal pc
bfs-account add-device rehearsal phone
bfs-account create main
bfs-account add-device main pc
bfs-account add-device main phone
```

Each `add-device` prints a token **once**. Store the four under clear names.
One token per device lets you revoke a lost phone on its own. Give every
further device its own in the same way, now or later:
`bfs-account add-device main laptop`.

Each account has its own collection. Use disposable local collections for
`rehearsal` so test data stays separate from daily use. The first successful
sync binds a local collection to its account. [Reset sync connection](sync.md#reset-the-sync-connection)
moves existing data to an empty account, so avoid using it to switch from
rehearsal to daily use.

**Verify [BOX]:** `systemctl is-active caddy bfs-sync` prints `active` twice.

**Verify [PC]:** this one check covers DNS, VPN, certificate, Caddy and server:

```bash
curl https://flashcards.example.com/health      # {"ok":true,"tag":"deploy-...","commit":"..."}
```

`bfs-deploy` waits for the first certificate, which takes a minute
or two, and ends with the health checks. **If it fails:**

- Before it switches anything it says "Nothing was switched": fix what it
  names and run the same line again.
- If the checks at its end fail, it says that the release `is live and answers
  on this box`: the release is installed and each line says
  what to look at. On a new box that is nearly always the proxy: read
  `journalctl -u caddy -n 50`. The usual causes are API Access left off for
  the domain, a mistyped key in `caddy.env`, or a typo in `BFS_HOSTNAME`.
  Correct it, `systemctl restart caddy`, and `bfs-health` confirms.
- If `curl` from the PC fails while `bfs-health` on the box passes, the fault
  is between the two: section 9 lists what each `curl` error means.

**Verify [PC]:** repeat the probe of step 7 now that Caddy is listening. Both
`nc` commands against the public address must still time out.

### Step 13. Prove every scheduled job [BOX]

```bash
bfs-check-jobs
```

It starts each job through its unit, as the timers do, and prints one line
for each. The weekly check and the drill read from B2 and take a few minutes.

**Verify:** it ends with `all 7 job(s) passed`. The drill's line reads
`restore OK: 2 account(s) verified and served`, the weekly check's ends with
`the storage key can only read and upload`, the update check's says
`nothing overdue`, the health check's `all checks passed`, and all seven
Healthchecks.io checks are green.

**If a job fails:** its whole output is printed under `FAILED`, and the last
lines say why and what to do. Fix that and run the one job again:
`bfs-check-jobs backup`. A job that passes while its Healthchecks.io check
stays grey did not get its ping out: its output then holds a warning that
says so. Either the URL in `/etc/bfs/healthchecks.env` is wrong, or the box
could not reach `hc-ping.com` (`curl -sI https://hc-ping.com`).

### Step 14. Connect the devices [YOU, PC]

Install the desktop app and the Android app from the same commit as the server,
or a compatible one: every device and the server must speak the same protocol
version.

**First, the rehearsal.** One computer and one phone are enough, and any
computer can take the PC's part. The desktop app stores one token per server address,
shared by all collections on the PC. Pass the rehearsal token through the
environment instead, so it is never saved:

```bash
printf 'rehearsal pc token: '; read -rs BETTERFLASH_SYNC_TOKEN; export BETTERFLASH_SYNC_TOKEN; echo
BETTERFLASH_SYNC_ENDPOINT=https://flashcards.example.com \
  scripts/run-desktop.sh --data-dir ~/.cache/bfs-rehearsal
unset BETTERFLASH_SYNC_TOKEN
```

1. In that window, open Settings > Sync, enter the server address, and choose
   Save connection. Leave the token field alone.
2. Create a deck with a numbered cloze and a card with an image. Choose
   Synchronize now.
3. On the phone, install the NetBird app, sign in and approve the phone as a
   peer. Install **BetterFlash Preview** (the debug build, which has its own
   storage; see [android.md](android.md)). Save the server address and tap
   **Receive token**. On the Linux PC, run `scripts/send-sync-token.sh` from
   the project root and paste the `rehearsal phone` token at the hidden
   prompt. Verify **BetterFlash Preview**, the server and all four code
   groups. Type `SEND`, confirm on the phone, then synchronize. See
   [USB setup and transfer](sync.md#send-a-phone-token-over-usb) for details.
   You can also enter the token manually.
4. Put the phone in airplane mode and review. Meanwhile edit one of the same
   cards on the PC and sync it. Reconnect the phone, sync it, then sync the PC.

**Verify:** both devices show the edited text, the image, the same due dates and
one review per review. Syncing again changes nothing. It also works on mobile
data with Wi-Fi off.

**If a device does not sync:** the app's error carries a code and, when the
server refused the request, a request ID. Section 9 lists what the usual ones
mean, starting with the three checks that tell a device, VPN, DNS or server
fault apart.

**Then, the real collection.**

1. Export a fresh backup of the PC collection.
2. In your normal desktop app: Settings > Sync, enter the address, Save
   connection, enter the `main pc` token, Save token, Synchronize now.
3. Only when that finishes, connect the phone's normal BetterFlash app, with an
   **empty** collection, using the `main phone` token. For USB transfer,
   verify the CLI shows **BetterFlash** before approving. Synchronize to
   download the collection.
4. Connect each further device the same way as the phone: an **empty**
   collection, and its own `main` token.
5. Compare deck and card counts, then turn on "Sync automatically" on all.

Last, retire the rehearsal tokens. The account's few files can stay:

```bash
bfs-account revoke-device rehearsal pc && bfs-account revoke-device rehearsal phone
```

### Step 15. Rehearse a reboot [BOX]

```bash
bfs-lock && reboot
```

Reconnect after about a minute and run `bfs-unlock`. **Verify:** it ends with
`sync is up`. Also log in once through Vultr's View Console: it is the way in
when NetBird is down.

**If it fails:** section 5 covers every way `bfs-unlock` stops. If SSH does
not come back within a few minutes, use the View Console and run
`netbird status` there.

## 5. Unlock after a reboot

After any reboot, including Vultr maintenance, sync is down until you unlock
the volume. `bfs-health` alerts 10 minutes after the boot if it is still
locked, and daily until you unlock it. Devices keep working offline.

```bash
ssh root@bfs-host.netbird.cloud      # or root@100.x.y.z
bfs-unlock                           # type the LUKS passphrase
```

It mounts the volume, starts the services, checks health and starts a catch-up
backup. If the box was down on a Sunday or the 1st, also start
`bfs-backup-verify` or `bfs-restore-drill` by hand.

If NetBird is down, use View Console, log in as root and run `bfs-unlock`
there. Never store the passphrase on the box.

**If it fails:** `bfs-unlock` skips what is already done, so after any of
these, fix it and run `bfs-unlock` again.

| It says | Meaning | Do |
|---|---|---|
| `No key available with this passphrase` | The passphrase was mistyped | Try again. In the View Console the keyboard is a US one, so a passphrase typed on another layout comes out different. |
| `... does not exist` for the device | The volume is not attached, or `BFS_LUKS_DEVICE` is wrong | The Block Storage page in Vultr; `lsblk -o NAME,SIZE,FSTYPE,UUID` against `/etc/bfs/host.env` |
| `mounting it at /srv/bfs failed` | The filesystem is damaged | Change nothing. The message gives the read-only checks; then section 7. |
| `bfs-sync did not answer within 60s` | The server does not start | `journalctl -u bfs-sync -n 50`; after a deploy, `bfs-release rollback` |
| `the checks above fail` | Unlocked and started, but a device could not sync | Each line names its own remedy; `bfs-health` shows them again |

LUKS protects a detached volume, a leaked snapshot and a discarded disk. It
does not protect a running, unlocked machine from its host.

## 6. Deploying a new version

**[PC]** Sign a new tag on the commit and push it (step 4 sets up the key).
Nothing else is needed:

```bash
git fetch origin
git tag -s deploy-<name> -m "<what is new>" origin/main     # or another commit
git push origin deploy-<name>
```

Every day at 10:30 UTC `bfs-deploy.timer` looks for a new deploy tag, and
builds and installs its commit. To deploy right away, **[BOX]** run
`bfs-deploy`; `bfs-deploy --check` says what it would do. **Verify:**
`deploy-... is live`, a green `bfs-deploy` check, and `/health` from the PC
names the new tag and commit.

What the box requires before it runs anything from the repository:

| Check | Otherwise |
|---|---|
| Every `deploy-*` tag in the repository is signed by a key in `/etc/bfs/deploy-signers`, under the name it was signed with | It deploys nothing and alerts. Delete a tag you forgot to sign, `git push origin :refs/tags/<tag>`, and make a new one. A tag you did not make means that someone else can push. |
| The newest tag, by its signed time, is newer than the last one handled | `nothing new`. Deleting a tag never brings an older one back. |
| The commit's "Sync server" workflow succeeded in a push run | It waits for the next day while the run is unfinished, and alerts if it failed. `bfs-deploy --without-ci` skips this check. |

GitHub, and whoever can push to the repository without your key, can therefore
delay a deploy but not cause one. To change the key, write
`/etc/bfs/deploy-signers` again as in step 8, then delete the tags that the old
key signed.

What happens when a step fails:

| Where it stops | State | Next |
|---|---|---|
| Checks, build, or `bootstrap.sh host` | The old release still serves | Tried again the next day, or now with `bfs-deploy` |
| The new release does not start on this box | The old release still serves | The same |
| It starts but does not answer | It is rolled back at once, and sync works | That tag is not tried again. Fix the cause and tag the corrected commit. |
| It answers, but the closing health checks fail | The new release is live | `bfs-health` names what to fix, usually outside the release |
| The volume is locked | Nothing was touched | `bfs-unlock`, then `bfs-deploy` |

The release is built on the box. Caddy is compiled only when its version
changed, with a memory limit that keeps the compiler from crowding out the
server, and is taken from the live release otherwise. The clone is in
`/opt/bfs/source`, the last build in `/opt/bfs/builds`, and the last tag
handled in `/var/lib/bfs/deployed`. To try a tag again that was rolled back:
`rm /var/lib/bfs/deployed`, then `bfs-deploy`. To stop automatic deploys:
`systemctl disable --now bfs-deploy.timer`; the next `bootstrap.sh host`
turns them on again.

### Building and installing by hand

This path needs no tag, no CI and no access from the box to GitHub.

**[PC]** On an up-to-date `main`:

```bash
server/deploy/vultr/scripts/build-release.sh
scp /workspace/build/betterflash-releases/bfs-release-<id>.tar.gz root@bfs-host.netbird.cloud:/root/
```

It packs the server from the current commit, the deployment files, the Pillow
wheel that `server/deploy/vultr/requirements.txt` pins by SHA-256, and a Caddy
binary with the Porkbun DNS module, built from the versions pinned at the top
of the script. Uncommitted changes are not included. Fetching the wheel and
building Caddy take a few minutes and print nothing meanwhile. **Verify:** it
prints the tarball path under `/workspace/build/betterflash-releases/`, its
sha256, and the commands for the box with the release id and the sha256
filled in.

**[BOX]** `build-release.sh` prints these four lines with the id and the
sha256 filled in. The first must answer `OK` before anything is unpacked.

```bash
echo '<sha256>  /root/bfs-release-<id>.tar.gz' | sha256sum -c -
mkdir -p /root/rel/<id> && tar -xzf /root/bfs-release-<id>.tar.gz -C /root/rel/<id>
/root/rel/<id>/deploy/scripts/bootstrap.sh host
bfs-release install /root/bfs-release-<id>.tar.gz <sha256>
```

`bootstrap.sh host` puts the new release's commands, units and proxy
configuration in place and restarts Caddy if its files changed. The proxy
configuration works in front of any release, so devices keep syncing until
`install` switches the server. `bootstrap.sh host` also restarts sync once,
for a few seconds, if the service account's home directory has to change. If
it stops partway, fix what it names and run it again. `install`
refuses a tarball that does not match the sha256, checks that the new code
starts on this box, pauses sync, snapshots every account, switches and waits
for health, then runs the health checks. **Verify:** `release <id> is live`,
then `all checks passed`, and `/health` answers from the PC.

On a new box, run the first three lines at step 8, use `/root/rel/<id>` where
steps 9 and 11 say `/opt/bfs/builds/unpacked`, and run the last line at step 12.
A newer deploy tag still replaces a release installed by hand; an older one
that the box has not handled yet does too, so deploy or delete it first.

**If it fails:**

| Where it stops | State | Do |
|---|---|---|
| `sha256sum` answers `FAILED` | Nothing was unpacked | `scp` the tarball again |
| `bootstrap.sh host` | The old release still serves | Fix what its last message names and run it again |
| `install`, saying "Nothing was switched" | The old release still serves; sync was restarted if it had been paused | Fix what it names and run the same line again |
| `install`, after `is now the live one` | The new release is live but does not answer | `bfs-release rollback` |
| The health checks at the end | The new release is live and answers on the box | Lines about caddy, the certificate, DNS, NetBird or the firewall are not about the release: fix what they name. Lines about `bfs-sync`: `bfs-release rollback`. |
| The SSH session drops | The command ended with the session, and sync was restarted | Reconnect. `bfs-log release -n 40` shows how far it came and the state it left; then run the same line again. If it answers `is already live`, the switch had happened: `bfs-health` confirms. |

A failed `install` or `rollback` ends with a line that names the live release
and says whether `bfs-sync` runs.

When the new release has served for a few days, remove what the previous
deploy left on the boot disk: `rm -rf /root/rel/<old id>
/root/bfs-release-<old id>.tar.gz`. `rollback` does not need them; installing
that release again would need the tarball, which the workstation still has.

### Protocol changes, rollback and host updates

If the protocol version changed, sync every device before you push the tag,
then upgrade the server and all devices together. Older clients are refused, not corrupted.

**Rolling back:** `bfs-release rollback` returns to the previous code and leaves
account data alone. It is not safe after a release that changed the stored
data format; check the release's notes first. It changes the server only. If
the previous release does not start on this box, it refuses and changes
nothing.

**Host updates.** `dnf-automatic` installs, every morning, the updates that
carry a security advisory. It installs nothing else and never reboots. That
leaves out NetBird, whose repository publishes no advisories, any fix that was
not filed as a security advisory, and Caddy and Pillow, which come in the
release tarball. `bfs-update-check` reports daily what is left: a package
that has had a security update pending for 3 days, or any other update for 14,
a reboot that installed updates need, services that still run code an update
replaced, and a Caddy or Pillow release newer than the one in use. The check
counts from the day it first finds a package behind, so its first run on a box
starts every clock. Clear it with:

```bash
dnf upgrade
dnf needs-restarting -r || { bfs-lock && reboot; }     # then section 5
dnf needs-restarting -s                                # restart each one it names, or reboot
bfs-update-check                                       # nothing overdue
```

A NetBird upgrade can drop the SSH session for a moment. If the box does not
come back on the VPN, use the View Console. For Caddy, set `CADDY_VERSION` and
`CADDY_BUILDER` at the top of `build-release.sh` as its comment describes,
commit, then build and deploy. For Pillow, set the new version and hash in
`server/deploy/vultr/requirements.txt` as its comment describes, commit, then
build and deploy.

**Pillow comes with the release, not from the box's repositories.** The
server checks every attachment by decoding it, so an outdated decoder lets a
device that holds a token exhaust the box's memory or processor with one small
file. EPEL's Pillow package gets no updates, so each release carries its own
Pillow beside the server's files, and the server imports that one whatever
the box has installed. **Verify** which one the live release imports; it must
name the version in `RELEASE` and a path under `/opt/bfs/releases`:

```bash
grep '^pillow=' /opt/bfs/current/RELEASE
(cd /opt/bfs/current/server && /usr/bin/python3 -s -B -c 'import PIL; print(PIL.__version__, PIL.__file__)')
```

The repository's audit workflow checks the pinned Pillow against published
advisories every night. A box installed before releases carried Pillow still
has EPEL's package; remove it with `dnf remove python3-pillow` once no release
without a `pillow=` line in its `RELEASE` is one you would roll back to.

## 7. Backups and restore

| Job | When (UTC) | What |
|---|---|---|
| `bfs-backup` | daily 03:30 | Pause sync for a few seconds, snapshot and verify every account, resume, upload with restic |
| `bfs-backup-verify` | Sundays 05:00 | Keep 14 daily, 8 weekly, 12 monthly; read back a quarter of the data |
| `bfs-restore-drill` | 1st, 06:00 | Restore the latest backup to scratch, verify it, and start the server on it |

Each backup holds the accounts, the registry, the secrets and `/etc/bfs`. The
restic password is only on the volume and in your password manager.

### Read this before restoring

Every device holds a full copy of the collection, and remembers its position in
the server's master ledger. A restored server is at an **older** position. If a
device synced after the backup was taken:

- its delivered changes are missing from the server and will not be resent;
- the server refuses it with `INVALID_CURSOR`; or, worse, once other devices
  push the log past its position, it continues and **silently misses** the
  changes in between.

So look at "Last sync" in Settings on every device:

- **Every device last synced before the snapshot:** restore it and carry on.
- **Any device synced later:** do not reconnect that device to the restored
  account. Use "Rebuild from a device" below, starting from the most complete
  one.

`bfs-restore` leaves sync stopped so that you can make this check. Turn off
"Sync automatically" on the devices first.

### Restore A: a bad deploy

`bfs-release rollback` (section 6).

### Restore B: replace account data from a backup [BOX]

```bash
( set -a; . /srv/bfs/secrets/backup.env; restic snapshots --tag bfs )
bfs-restore                    # or: bfs-restore <snapshot id>
```

It verifies the snapshot before touching live data, and moves the current
accounts to `/srv/bfs/backup/replaced-<time>`. After the check above:
`systemctl start bfs.target && bfs-health`. Delete the `replaced-` directory
once you are sure; it takes space.

**If it stops:** its last message says whether live data was touched. Until
it prints `stopping sync and replacing the accounts`, nothing was, and sync
still runs. After that line sync is stopped, and every copy it replaced is
kept under `/srv/bfs/backup/replaced-<time>`: fix what it names and run
`bfs-restore` again, with the same snapshot or another, and do not start sync
in between. A failure of restic itself comes with its usual causes. The whole
session is in `bfs-log restore`.

**Only the registry is lost or damaged** (`accounts.json`): run
`bfs-restore --registry-only`. It leaves account data alone and restarts sync.
Tokens go back to how they were at the backup, so every token you revoked
since then works again, and sync is running. Compare `bfs-account list` with
your devices straight away and revoke those again.

### Restore C: the instance is gone

Run `vultr-provision.sh inventory` and look for the volume `bfs-data`.

In both cases, first remove the old box's identity. **[YOU]** Delete the old
`bfs-host` peer in NetBird, or the new box gets a different name. **[PC]**
Forget its SSH host key, and the old address if you used it:

```bash
ssh-keygen -R bfs-host.netbird.cloud
```

**Instance gone, volume intact.** Nothing needs restoring, and no device is
affected.

1. Steps 4 to 8, with `--reuse-volume` added to `apply`.
2. In step 9, **skip `luksFormat`, `mkfs` and the header backup**. Open the
   volume with
   `cryptsetup open /dev/disk/by-uuid/$(cryptsetup luksUUID /dev/vdb) bfs-data`,
   write `host.env` with the new address, run `bfs-unlock --no-start`, then
   correct the owners, because the new box may number its accounts differently:

   ```bash
   chown -R bfs:bfs /srv/bfs/state && chown -R caddy:caddy /srv/bfs/caddy
   chown -R root:root /srv/bfs/secrets /srv/bfs/restic-cache /srv/bfs/restore
   rm -rf /srv/bfs/backup/{nightly,nightly.new,pre-deploy}
   /opt/bfs/builds/unpacked/deploy/scripts/bootstrap.sh volume
   ```

3. Step 10 with the new address, `healthchecks.env` from step 11, the
   `bfs-deploy` line of step 12, then steps 13 and 15.

**Volume gone.** Steps 2 to 10 with a new volume. In step 11 write only
`restic-password`, `backup.env` and `healthchecks.env`, and do **not** run
`restic init`. Then:

```bash
t=$(ls /opt/bfs/builds/bfs-release-*.tar.gz)         # what step 8 built
bfs-release install "$t" "$(sha256sum "$t" | cut -d' ' -f1)"    # Caddy cannot start yet
bfs-restore                                          # brings back accounts, registry and caddy.env
```

Here `install` ends with failed health checks that name caddy and its
missing `caddy.env`. That is expected: the restore brings the file back.

Device tokens are as they were at that backup: the ones still in use stay
valid, and every token you revoked since then is valid again. While sync is
still stopped, run `bfs-account list` and revoke those devices again. Read the
warning above, then `systemctl start bfs.target` and steps 13 and 15.

### Rebuild from a device

Use this when a restore would leave a device ahead of the server. This path has
not been rehearsed end to end; keep every device's data until it is finished.

1. Turn off automatic sync everywhere. Export a collection backup from
   **every** device.
2. **[BOX]** `bfs-account create main-2`, and add its devices.
3. On the most complete device, start from a fresh, empty collection, import
   that device's backup, and sync it to the new account.
4. Join the other devices with empty collections. Compare them with the exports
   and re-add anything only they had.

A collection cannot change accounts, which is why fresh ones are needed. See
"Protocol and compatibility" in [sync.md](sync.md).

## 8. Secrets, devices and configuration

```bash
bfs-account list
bfs-account add-device main tablet
bfs-account revoke-device main phone      # effective immediately
```

To replace a token, revoke the device and add it again. Each change restarts
the server, which takes about a second.

**A lost or stolen device.** In this order:

1. `bfs-account revoke-device <account> <device>`. Its token stops working at
   once.
2. **[YOU]** Delete the device's peer in NetBird, and end its session in the
   identity provider NetBird signs in with.
3. `systemctl start bfs-backup`, so that the newest backup no longer lists the
   token. Older backups still do: after any restore of the registry, revoke
   the device again (section 7).
4. If it was the PC, its SSH key and saved tokens went with it: replace the
   SSH key as below, and revoke and re-add the PC's device token.

| To change | Edit | Then |
|---|---|---|
| Porkbun API key | `/srv/bfs/secrets/caddy.env` | `systemctl restart caddy` |
| B2 key | create one as in section 3, then `/srv/bfs/secrets/backup.env` | `systemctl start bfs-backup && systemctl start bfs-backup-verify`, then delete the old key in the B2 console |
| Storage limits, log level | `/etc/bfs/limits.conf` | `systemctl restart bfs-sync` |
| Hostname or NetBird address | `/etc/bfs/host.env` and the DNS record | `systemctl restart caddy` |
| restic password | `restic key add`, then `restic key remove` | update the file and the password manager |
| Healthchecks.io ping URL | `/etc/bfs/healthchecks.env` | nothing; the next run uses it |
| Web console password | `passwd` | update the password manager |
| Vultr API key | delete it under Account > API | create one when `vultr-provision.sh` is next needed |

**The SSH key.** Add the new public key as a line of
`/root/.ssh/authorized_keys`, log in with it from a second terminal, and only
then delete the old line. The key registered in the Vultr account is used
only when an instance is created: replace it there before the next `apply`.

**The LUKS passphrase.** The volume can stay unlocked:

```bash
. /etc/bfs/host.env
cryptsetup luksChangeKey "$BFS_LUKS_DEVICE"      # the old passphrase, then the new one twice
cryptsetup luksHeaderBackup "$BFS_LUKS_DEVICE" --header-backup-file /root/luks-header-bfs-data.img
```

Fetch and shred the header backup as in step 9. A header backup taken before
the change still opens the volume with the old passphrase, so replace every
copy of it, and the paper copies of the passphrase. **Verify:**
`bfs-lock && bfs-unlock` with the new passphrase.

**Another DNS provider:** change the module in `build-release.sh` and its check
in `bootstrap.sh`, the `dns` block in the Caddyfile and the variables in
`caddy.env`.

## 9. Records, checks and troubleshooting

### What is recorded, and where

| What | Where | Read it with |
|---|---|---|
| Each run of `vultr-provision.sh` and `build-release.sh` **[PC]** | One private file for each run under `~/.local/state/bfs-deploy/`, every line with its UTC time. The run's last line names the file. | `ls -lt ~/.local/state/bfs-deploy \| head` |
| The Caddy build of a release **[PC]** | `caddy-build-<id>.log` beside the tarball | |
| First boot **[BOX]** | `/var/log/cloud-init-output.log`, `/root/netbird-up.log` | `cloud-init status --long` |
| Every `bfs-*` command and `bootstrap.sh`, typed or started by a timer **[BOX]** | The journal, under the command's name. A typed command has a line for who started it and one for how it ended. | `bfs-log` |
| Account and token changes **[BOX]** | The journal: the names and the start of the token's digest, never the token | `bfs-log account` |
| The server and the proxy **[BOX]** | The journal | `journalctl -u bfs-sync -u caddy` |
| Each request **[BOX]** | `/srv/bfs/state/logs/sync.log` and its numbered archives, on the encrypted volume | `grep <request id> /srv/bfs/state/logs/sync.log*` |
| Installed updates **[BOX]** | `dnf history`, `journalctl -u dnf-automatic` | |
| Alerts | Healthchecks.io keeps every ping of a check, with the text the job sent | |

`bfs-log` takes command names, then any `journalctl` option:

```bash
bfs-log                              # everything, oldest first
bfs-log release unlock --since -2d   # two commands, the last two days
bfs-log backup -n 200                # the end of the backup job's record
bfs-log -f                           # follow what runs now
```

The journal is on the boot disk, readable by root, and keeps its newest
500 MB, which is years of these lines. It does not survive the instance. To
keep a session on the workstation **[PC]**:

```bash
(umask 077; ssh root@bfs-host.netbird.cloud bfs-log --since today --no-pager \
  > ~/.local/state/bfs-deploy/box-$(date +%F).log)
```

Not recorded: what you type between the scripts, such as the `cryptsetup`
lines of step 9 and the secrets of step 11. The shell history on the box
holds those commands, and a value typed at `read -rs` is in neither. Do not
record these steps with `script` or a terminal logger: it would keep the
device tokens that `bfs-account` prints and every key an editor shows.

### Scheduled checks

| Check | Fails when |
|---|---|
| `bfs-health` (daily, and 10 minutes after a boot) | the firewall is not as `bootstrap.sh` set it up, the volume is locked, swap or a service is down, no release is installed, the server fails on loopback or through Caddy, a request without a device token is not refused, `host.env` holds an example value, DNS or the NetBird address changed, or a disk is 85% full |
| `bfs-backup` | an account fails verification, or the upload fails |
| `bfs-verify` | pruning or the repository check fails, or the B2 key on the box can do more than read and upload |
| `bfs-drill` | a restored account fails verification, or the server cannot start on it |
| `bfs-cert` | the certificate does not verify, or has under 21 days left |
| `bfs-deploy` | a deploy tag is not trusted or its CI failed, the release could not be built or installed, or it was rolled back |
| `bfs-updates` | an update has stayed pending too long, a reboot or a service restart is due, or a newer Caddy or Pillow is released (section 6, Host updates) |

A job that stops running looks like silence, and silence also alerts. The
alert text says what failed and what to run, and ends with the `bfs-log`
command that shows the whole run.

### When something fails

Start with the last lines the failing command printed: they name what
failed, the state it left, and the next step. Then, on the box:

```bash
bfs-health                # every layer, each failure with what to look at
bfs-log <command> -n 200  # the whole run, also one a timer started
bfs-check-jobs            # start every scheduled job now; a failing one prints its output
```

**A device or `curl` cannot reach the server.** Three checks on the PC tell
the layers apart:

```bash
netbird status                                     # Connected, or the VPN is the fault
dig +short flashcards.example.com                  # 100.x.y.z, or DNS is
curl -sS https://flashcards.example.com/health     # {"ok":true,...}, or read the error below
```

| `curl` or the app says | Meaning | Do |
|---|---|---|
| `Could not resolve host` | No DNS answer on this network | `dig +short flashcards.example.com @1.1.1.1`. An answer there: your resolver drops private addresses (section 10). None: the record (step 10), or a lapsed domain. |
| A timeout, `Connection refused`, `No route to host` | Nothing listens on the box's NetBird address, or the VPN does not reach it | On the box, `bfs-health`. Most often the volume is locked after a reboot (section 5). Otherwise Caddy is down, or `BFS_BIND_IP` no longer matches. |
| `SSL certificate problem`, `tlsv1 alert internal error` | Caddy has no valid certificate for the name | `journalctl -u caddy -n 50`: API Access off for the domain, a wrong key in `caddy.env`, a wrong `BFS_HOSTNAME`. Then `systemctl restart caddy`. |
| `502` | Caddy runs, the server does not. A backup or a deploy pauses it for a few seconds. | If it lasts: `journalctl -u bfs-sync -n 50`; after a deploy, `bfs-release rollback` |
| `401`, `UNAUTHORIZED` | The token is not in the registry | `bfs-account list`; the token was mistyped, or the device revoked. Revoke the device and add it again for a new token. |
| `CLIENT_UPGRADE_REQUIRED` | The app and the server are from versions that do not match | Section 6: upgrade the server and every device together |
| `INVALID_CURSOR` | The device is ahead of the server, as after a restore | Section 7, "Read this before restoring". Never clear the device's data to get past it. |
| `COLLECTION_MISMATCH` | This collection first synced with another account, for example `rehearsal` | Use the token of that account. A collection cannot change accounts (section 7, "Rebuild from a device"). |
| `SERVER_BUSY`, `ACCOUNT_BUSY`, `429`, `503` | The server is busy with other requests of this account | Wait and retry. If it lasts minutes: `bfs-health`. |
| `STORAGE_FULL`, a quota error | The volume or the account's limit is full | `bfs-health` shows the disks; the limits are in `/etc/bfs/limits.conf` ([sync-operations.md](sync-operations.md)) |
| Any other error with a request ID | The server refused this one request | `grep <request id> /srv/bfs/state/logs/sync.log*`; the codes are in [sync-operations.md](sync-operations.md) |

Each log record of a request names its `client`, the peer's NetBird address,
and, once the token is accepted, `token`: the first 12 characters that
`bfs-account list` prints after `sha256:`. A burst of rejected requests is
therefore traceable to one peer or one device
([sync-operations.md](sync-operations.md)).

**`ssh` cannot reach the box.**

| It says | Do |
|---|---|
| `Could not resolve hostname`, or it hangs | `netbird status` on the PC. Try `ssh root@100.x.y.z`. If the box is off the VPN: View Console, `netbird status`, `systemctl restart netbird`. |
| `Permission denied (publickey)` | Name the key: `ssh -i ~/.ssh/id_ed25519 root@...`. If the key is lost: View Console, and add a new public key to `/root/.ssh/authorized_keys`. |
| `REMOTE HOST IDENTIFICATION HAS CHANGED` | Expected only after the box was rebuilt: `ssh-keygen -R bfs-host.netbird.cloud`. Otherwise stop and find out why. |

**An alert arrived.** Its text is the job's last message. `bfs-health`
alerts say everything that is wrong at once; the others name one failure and
the command that retries the job. **A check went silent:** the box is down or
was rebooted and waits for `bfs-unlock`, or the timer is off
(`systemctl list-timers 'bfs-*'`; `bootstrap.sh host` enables them again), or
the ping URL in `/etc/bfs/healthchecks.env` is wrong, which the job says in
its record.

To check the Caddy configuration by hand:

```bash
( set -a; . /etc/bfs/host.env; . /srv/bfs/secrets/caddy.env; set +a
  caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile )
```

## 10. What will bite

- **Every reboot stops sync until you unlock.** Keep maintenance emails on.
- **Vultr bills stopped instances**, and a volume outlives its instance. Run
  `vultr-provision.sh inventory` after any teardown.
- **`vultr-provision.sh` needs a new API key each time**, because step 7
  deletes it. Allow your current home addresses under its Access Control.
- **The box does not answer pings over the VPN.** Test reachability with
  `nc -vz bfs-host.netbird.cloud 22`.
- **NetBird puts `wt0` in firewalld's `trusted` zone every time it starts.**
  A zone of your own for `wt0` would be undone. That is why the limit on what
  the VPN reaches is the `bfs-vpn` policy on the `trusted` zone.
- **Re-enrolling the NetBird peer changes its address.** Update the DNS record
  and `host.env`, then restart Caddy.
- **Some networks drop private addresses from DNS answers** (rebinding
  protection on routers and some Android Private DNS providers). The name then
  fails on that network only. Allow the domain in that resolver.
- **Android runs one VPN at a time.** Another VPN app disconnects NetBird, and
  sync fails until it is back.
- **SELinux denials look like "permission denied".** Check
  `ausearch -m AVC -ts recent`, fix labels with `restorecon -Rv <path>`, and
  never turn SELinux off. A service that ends with `243/CREDENTIALS` or
  cannot load `caddy.env` has a secret that systemd may not read:
  `ls -Z /srv/bfs/secrets` must show `etc_t`, which `bootstrap.sh host` sets.
- **The bundled Pillow fits one Python.** It is built for CPython 3.12, the
  system Python of AlmaLinux 10. On another Python the release does not start,
  `bfs-release install` says so and leaves the live release alone; set
  `BOX_PYTHON` in `build-release.sh` and the matching wheel's hash in
  `requirements.txt`.
- **`SYNC_SQLITE ... DELETE journaling` in the log is normal** on AlmaLinux 10.
  Its SQLite 3.46 lacks a WAL fix, so the server chooses the safe mode.
- **Never start `betterflash-sync-init` or `--initialize-storage` to fix a
  missing database.** That is data loss to restore, not a new account.
- **Lapsed domain, revoked DNS API key:** both break the certificate. The daily
  check warns three weeks ahead.

### What has and has not been exercised

Rehearsed in an AlmaLinux 10 systemd container with a real release: both
bootstrap stages, install, upgrade, rollback, a release that fails to start,
accounts and tokens, an 18 MB attachment through Caddy, backup during live use,
a corrupted attachment, the weekly check, the drill, and `bfs-restore` onto both
live data and an empty volume. The registry credential and the public
certificate needed stand-ins there.

Also rehearsed there, with a second network namespace standing in for a VPN
peer: the `bfs-vpn` policy (the peer reaches ports 22 and 443 and no other,
before and after the interface is moved in and out of `trusted` the way the
NetBird client does it), the firewall check in `bfs-health`, Caddy refusing a
request without a token before reading its body, a 36-second upload through
it, `bootstrap.sh host` on a box whose service account still had its home in
the state directory while sync was running, the checksum that `bfs-release`
demands, `bfs-update-check` with late security updates, a pending reboot and
an outdated Pillow, a release serving attachments with its own Pillow after
`python3-pillow` was removed from the box, `bootstrap.sh host` stopped
partway and run again, the proxy in front of a release from before it asked
about tokens, and the firewall check with the tunnel interface in the `drop`
zone and with a second policy that accepts everything.

Rehearsed there for the records and the failure guidance, with a release
assembled from a real build's staged files: `bfs-unlock` with no `host.env`,
with the example one and with a device that does not exist; `bfs-release
install` with a wrong checksum, with a server that cannot start, and as an
upgrade and a rollback whose closing health checks fail; `bfs-check-jobs`
with jobs that pass and jobs that fail; the lines `bfs-account` records;
`bfs-restore` without `backup.env`; `bfs-log` reading each of these back;
and an install whose terminal goes away after the switch, which leaves the
new release serving and a record that ends with the state and the status. On
the PC: `vultr-provision.sh` against a stand-in `vultr-cli`, for the record
file, the hidden key prompt with the output sent to a file, and Ctrl-C.
systemd credentials needed a stand-in there, and Caddy, firewalld and restic
were absent, so the messages about them were read, not provoked.

Rehearsed by CI on every commit to `main` (`server/ci/rehearse-deploy.sh`), in
an AlmaLinux 10 container with systemd and a real LUKS volume: `bfs-deploy`
from an empty box to the first release, an upgrade, the rollback of a release
that does not serve, a locked volume, and tags that are unsigned, signed by
another key, renamed, older, or without a CI result. SELinux and NetBird have
stand-ins there, and no public certificate can be had.

First exercised on the real box: LUKS, SELinux enforcement, NetBird enrolment,
certificate issuance, swap, systemd credentials, and B2.

Not yet exercised on the real box: the `bfs-vpn` policy beside a running
NetBird client, `bfs-health` asking firewalld about it under SELinux
enforcement, the storage key check against a real B2 key, `bfs-update-check`
against the NetBird repository, and the bundled Pillow's libraries loading
under SELinux enforcement. Also not yet exercised there: the journal record
of each command and `bfs-log`, `bfs-check-jobs` against the seven real units,
the health checks that now close `bfs-unlock` and `bfs-release`, and the
remedies printed for restic, LUKS, swap and Caddy failures. After the first
deploy that brings them, run step 13 and the probes of steps 7 and 12 again.
