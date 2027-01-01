#!/usr/bin/env bash
#
# The part of accept-release.sh that runs inside the container.
set -Eeuo pipefail
trap 'printf "accept: failed at line %s: %s\n" "$LINENO" "$BASH_COMMAND" >&2; tail -n 30 /work/*.log >&2 || true' ERR
step() { printf 'accept: %s\n' "$*"; }

step "installing the box's Python"
dnf -y -q install python3 tar gzip >/work/dnf.log 2>&1
mkdir /work/release
mkdir -m 700 /work/state /work/tmp
tar -xzf /release.tar.gz -C /work/release
cd /work

step "the release's parts agree with its RELEASE file"
[[ $(sed -n 's/^caddy_sha256=//p' release/RELEASE) == "$(sha256sum release/caddy/caddy | cut -d' ' -f1)" ]]
pillow=$(cd release/server && python3 -s -B -c 'import PIL; print(PIL.__version__, PIL.__file__)')
[[ $pillow == "$(sed -n 's/^pillow=//p' release/RELEASE) /work/release/server/PIL/"* ]]

token=acceptance-token-0123456789abcdef
other=acceptance-other-0123456789abcdef
python3 - "$token" "$other" >registry.json <<'PY'
import hashlib, json, sys, uuid
print(json.dumps({"accounts": [{"id": str(uuid.uuid4()), "tokenSha256": [hashlib.sha256(t.encode()).hexdigest()]} for t in sys.argv[1:]]}))
PY
chmod 600 registry.json
export SQLITE_TMPDIR=/work/tmp PYTHONDONTWRITEBYTECODE=1
serve=(python3 -s release/server/main.py --accounts-file registry.json --data-dir state)

step "starting the server"
"${serve[@]}" --initialize-storage >init.log 2>&1
"${serve[@]}" >server.log 2>&1 &
for _ in $(seq 1 50); do curl -fsS -o /dev/null http://127.0.0.1:8765/health 2>/dev/null && break; sleep 0.2; done
curl -fsS http://127.0.0.1:8765/health >/dev/null

step "the patched modules are in the Caddy"
read -ra patched < <(sed -n 's/^caddy_patched=//p' release/RELEASE)
(( ${#patched[@]} > 0 ))
for module in "${patched[@]}"; do
  release/caddy/caddy build-info | grep -F "${module%@*}" | grep -F "${module#*@}" >/dev/null
done

step "the release's Caddyfile is valid with the release's Caddy"
export BFS_HOSTNAME=sync.test BFS_BIND_IP=127.0.0.1 PORKBUN_API_KEY=pk1_x PORKBUN_API_SECRET_KEY=sk1_x
release/caddy/caddy validate --config release/deploy/caddy/Caddyfile --adapter caddyfile >validate.log 2>&1

step "a device syncs through Caddy"
# The same file, with the certificate and its storage swapped for local ones.
python3 - <<'PY'
import pathlib, re
text = pathlib.Path("release/deploy/caddy/Caddyfile").read_text()
text, blocks = re.subn(r"\n\ttls \{.*?\n\t\}", "\n\ttls internal", text, flags=re.S)
text, stores = re.subn(r"storage file_system \S+", "storage file_system /work/caddy\n\tskip_install_trust", text)
assert (blocks, stores) == (1, 1), "the Caddyfile's tls or storage setting has another form than this check expects"
pathlib.Path("Caddyfile").write_text(text)
PY
release/caddy/caddy run --config Caddyfile --adapter caddyfile >caddy.log 2>&1 &
for _ in $(seq 1 50); do curl -ksS -o /dev/null --resolve sync.test:443:127.0.0.1 https://sync.test/health 2>/dev/null && break; sleep 0.2; done
python3 - "$token" "$other" <<'PY'
import hashlib, http.client, io, json, socket, ssl, sys, uuid
sys.path.insert(0, "release/server")
from PIL import Image
context = ssl._create_unverified_context()  # Caddy's own certificate
class Device(http.client.HTTPSConnection):
    def connect(self):
        self.sock = context.wrap_socket(socket.create_connection(("127.0.0.1", 443), 10), server_hostname="sync.test")
def ask(method, path, token=None, body=None, collection=None):
    headers = {"X-BetterFlash-Protocol": "5"}
    if isinstance(body, dict):
        headers["Content-Type"] = "application/json"
        body = json.dumps(body)
    if collection: headers["X-BetterFlash-Collection"] = collection
    if token: headers["Authorization"] = "Bearer " + token
    link = Device("sync.test")
    link.request(method, path, body, headers)
    answer = link.getresponse()
    data = answer.read()
    link.close()
    return answer.status, json.loads(data) if data else None
def expect(what, actual, wanted):
    if actual != wanted: sys.exit(f"{what}: got {actual!r}, expected {wanted!r}")
release = dict(line.rstrip("\n").split("=", 1) for line in open("release/RELEASE"))
expect("health", ask("GET", "/health"), (200, {"ok": True, "tag": release["tag"] or None, "commit": release["commit"]}))
expect("no token", ask("GET", "/v1/info")[0], 401)
expect("wrong token", ask("GET", "/v1/info", "x" * 40)[0], 401)
status, info = ask("GET", "/v1/info", sys.argv[1])
expect("info", status, 200)
print("accept: protocol", info["protocolVersion"])
expect("ready", ask("GET", "/ready", sys.argv[1]), (200, {"ok": True}))
status, stranger = ask("GET", "/v1/info", sys.argv[2])
expect("second account", (status, stranger["collectionId"] != info["collectionId"]), (200, True))

# An attachment, which the server decodes with the release's Pillow.
picture = io.BytesIO()
Image.new("RGB", (8, 8), "red").save(picture, "PNG")
name = hashlib.sha256(picture.getvalue()).hexdigest() + ".png"
expect("upload", ask("PUT", f"/v1/media/{name}", sys.argv[1], picture.getvalue(), info["collectionId"])[0], 201)
expect("damaged upload", ask("PUT", f"/v1/media/{name}", sys.argv[1], b"not a picture", info["collectionId"])[0], 422)

device, when = str(uuid.uuid4()), "2026-01-01T00:00:00Z"
event = {"id": str(uuid.uuid4()), "deviceId": device, "type": "deck.upsert", "createdAt": when,
         "payload": {"deck": {"id": str(uuid.uuid4()), "name": "A deck", "description": "", "createdAt": when}}}
status, sent = ask("POST", "/v1/sync", sys.argv[1], {"deviceId": device, "cursor": 0, "events": [event]})
expect("push", (status, sent and sent.get("acceptedIds")), (200, [event["id"]]))
status, pulled = ask("POST", "/v1/sync", sys.argv[1], {"deviceId": str(uuid.uuid4()), "cursor": 0, "events": []})
expect("pull by another device", (status, [e["event"]["id"] for e in pulled["events"]]), (200, [event["id"]]))
status, pulled = ask("POST", "/v1/sync", sys.argv[2], {"deviceId": str(uuid.uuid4()), "cursor": 0, "events": []})
expect("pull by another account", (status, pulled["events"]), (200, []))
PY
step "passed"
