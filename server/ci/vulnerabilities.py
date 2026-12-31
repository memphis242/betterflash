#!/usr/bin/env python3
"""Judge what the audits found, and keep a GitHub issue for each open finding.

  vulnerabilities.py judge pip-audit|govulncheck FINDINGS.json OPEN.json
      Fail on a vulnerability that accepted-vulnerabilities.txt does not name.
      OPEN.json gets every open one, accepted or not.

  vulnerabilities.py track [--dry-run]
      Read the open ones from $OPEN_PIP_AUDIT and $OPEN_GOVULNCHECK, the text
      of the two OPEN.json files, and bring the repository's issues in line:
        - a vulnerability without an issue gets one, labelled "vulnerability"
        - "no-app-impact" is on the issues of accepted ones, and on no others
        - a fix, or a newer Pillow or Caddy, updates the issue and adds a
          comment, which notifies whoever watches the repository
        - an issue whose vulnerability is gone from the release is closed
      An issue closed by hand as "not planned" is left alone. A variable that
      is empty means that audit did not finish, and its issues stay as they are.
"""
import http.client
import json
import os
from pathlib import Path
import re
import sys

HERE = Path(__file__).resolve().parent
ACCEPTED = HERE / "accepted-vulnerabilities.txt"
BUILD_RELEASE = HERE.parent / "deploy/vultr/scripts/build-release.sh"
LABEL = "vulnerability"
# On the issues of vulnerabilities that accepted-vulnerabilities.txt names.
NO_IMPACT = "no-app-impact"
# What each audit looks at, as its issues name it.
SOURCES = {"pip-audit": "Pillow", "govulncheck": "Caddy"}
NAME = re.compile(r"(?:GO|CVE|PYSEC)-[0-9]{4}-[0-9]+|GHSA(?:-[0-9a-z]{4}){3}")
PLAIN = re.compile(r"[A-Za-z0-9][A-Za-z0-9._/+-]{0,199}")


def accepted():
    lines = (line.strip() for line in ACCEPTED.read_text(encoding="utf-8").splitlines())
    return dict(line.split(" ", 1) for line in lines if line and not line.startswith("#"))


def finding(name, module, version, fixed, summary):
    return {"id": name, "module": module, "version": version, "fixed": fixed, "summary": " ".join(summary.split())[:300]}


def from_pip_audit(text):
    found, reasons = [], accepted()
    dependencies = json.loads(text)["dependencies"]
    if not dependencies or any("skip_reason" in item for item in dependencies):
        raise ValueError("pip-audit did not check every dependency")
    for item in dependencies:
        for flaw in item["vulns"]:
            # The same flaw has several names; use the one the list knows, or a
            # CVE number, so that its issue does not change its name.
            names = [flaw["id"], *flaw.get("aliases", [])]
            name = next((n for n in names if n in reasons), None) or next((n for n in names if n.startswith("CVE-")), names[0])
            fixed = flaw.get("fix_versions") or [""]
            # The description is a document; its first sentence is the summary.
            text = re.sub(r"^#+\s*(Summary|Impact)\b", "", (flaw.get("description") or "").strip())
            found.append(finding(name, item["name"], item["version"], fixed[0], re.split(r"(?<=\.)\s", text.strip(), maxsplit=1)[0]))
    return found


def from_govulncheck(text):
    decoder, at, text = json.JSONDecoder(), 0, text.strip()
    summaries, found, present, scanned = {}, {}, set(), False
    # The output is one JSON object after another.
    while at < len(text):
        message, at = decoder.raw_decode(text, at)
        while at < len(text) and text[at].isspace():
            at += 1
        scanned = scanned or "config" in message
        if "osv" in message:
            summaries[message["osv"]["id"]] = message["osv"].get("summary", "")
        if hit := message.get("finding"):
            place = hit["trace"][0]
            # One finding that names a function means the code is in the
            # binary. The fix may be stated only on another module's finding.
            if place.get("function"):
                present.add(hit["osv"])
            found.setdefault(hit["osv"], set()).add((place["module"], place.get("version", ""), hit.get("fixed_version", "")))
    if not scanned:
        raise ValueError("this is not govulncheck's output")
    # One vulnerability can be in several modules, listed in any order. Always
    # name the same one, a module with a fix if there is one, so that an issue
    # changes only when something did.
    return [finding(name, *min(places, key=lambda place: (not place[2], place)), summaries.get(name, ""))
            for name, places in sorted(found.items()) if name in present]


def judge(source, findings_file, open_file):
    read = {"pip-audit": from_pip_audit, "govulncheck": from_govulncheck}[source]
    try:
        found = read(Path(findings_file).read_text(encoding="utf-8"))
    except (OSError, ValueError, KeyError, TypeError) as failure:
        sys.exit(f"vulnerabilities: cannot read what {source} found, so nothing was judged: {failure}")
    Path(open_file).write_text(json.dumps(found, separators=(",", ":")), encoding="utf-8")
    reasons = accepted()
    new = [item for item in found if item["id"] not in reasons]
    for item in found:
        why = reasons.get(item["id"], item["summary"])
        print(f"  {'accepted' if item['id'] in reasons else 'NEW     '}  {item['id']}  {item['module']} {item['version']}, "
              f"{'fixed in ' + item['fixed'] if item['fixed'] else 'no fix yet'}: {why}")
    if new:
        sys.exit(f"vulnerabilities: {len(new)} new in {SOURCES[source]}. Take the fixed version (requirements.txt for Pillow, CADDY_VERSION or "
                 f"CADDY_PATCHED in build-release.sh for Caddy), or, if the code is not used here, add the identifier and the reason to {ACCEPTED.name}.")
    print(f"vulnerabilities: nothing new in {SOURCES[source]}")


def request(host, method, path, body=None, headers=None):
    link = http.client.HTTPSConnection(host, timeout=30)
    try:
        link.request(method, path, json.dumps(body) if body is not None else None,
                     {"User-Agent": "sync-server-audit", "Accept": "application/json", **(headers or {})})
        answer = link.getresponse()
        data = answer.read()
    finally:
        link.close()
    if not 200 <= answer.status < 300:
        raise OSError(f"{method} https://{host}{path} answered {answer.status}: {data[:300]!r}")
    return json.loads(data) if data else None


class Issues:
    def __init__(self, repository, token, dry_run):
        self.root, self.dry_run = f"/repos/{repository}", dry_run
        self.headers = {"X-GitHub-Api-Version": "2022-11-28", **({"Authorization": f"Bearer {token}"} if token else {})}

    def read(self, path):
        return request("api.github.com", "GET", self.root + path, headers=self.headers)

    def write(self, what, method, path, body):
        print(f"  {'would ' if self.dry_run else ''}{what}")
        if not self.dry_run:
            return request("api.github.com", method, self.root + path, body, self.headers)

    def tracked(self):
        """The newest issue for each vulnerability, by identifier. Only people
        with rights on the repository can set a label, so nobody else's issue
        is taken for one of these."""
        found, page = {}, 1
        while batch := self.read(f"/issues?labels={LABEL}&state=all&per_page=100&page={page}"):
            for issue in batch:
                name = issue["title"].split(":", 1)[0]
                if NAME.fullmatch(name) and "pull_request" not in issue:
                    found.setdefault(name, issue)
            page += 1
        return found


def newest_releases(github_headers):
    """The version each source is pinned to and the newest one published.

    GitHub limits anonymous requests by address, and hosted runners share theirs."""
    pinned = re.search(r"^readonly CADDY_VERSION=(v[0-9.]+)$", BUILD_RELEASE.read_text(encoding="utf-8"), re.M)
    if not pinned:
        sys.exit(f"vulnerabilities: no CADDY_VERSION in {BUILD_RELEASE}")
    caddy = request("api.github.com", "GET", "/repos/caddyserver/caddy/releases/latest", headers=github_headers)["tag_name"]
    pillow = request("pypi.org", "GET", "/pypi/pillow/json")["info"]["version"]
    return {"govulncheck": (pinned[1], caddy), "pip-audit": (None, pillow)}


def describe(source, item, releases):
    product = SOURCES[source]
    pinned, newest = releases[source]
    pinned = pinned or item["version"]
    state = [
        f"- In use: `{item['module']}` {item['version']}, in {product} {pinned}",
        f"- Fixed in: {item['module']} {item['fixed']}" if item["fixed"] else "- Fixed in: no fixed version is published",
        f"- Newest {product}: {newest}" + ("" if newest == pinned else ", **newer than the one in use**"),
    ]
    link = f"https://pkg.go.dev/vuln/{item['id']}" if item["id"].startswith("GO-") else f"https://osv.dev/vulnerability/{item['id']}"
    reason = accepted().get(item["id"])
    text = [
        item["summary"], "", link, "", "### State", "", *state, "", "### Why it is open", "",
        f"Accepted for now: {reason}" if reason else "**Not assessed yet.** The nightly audit fails until it is fixed or accepted.", "",
        "The nightly \"Sync server audit\" workflow keeps this text current, comments when the state changes, "
        "and closes the issue when the release no longer carries the vulnerability.",
    ]
    return "\n".join(text), "\n".join(state)


def track(dry_run):
    reports = {}
    for source, variable in (("pip-audit", "OPEN_PIP_AUDIT"), ("govulncheck", "OPEN_GOVULNCHECK")):
        if text := os.environ.get(variable, "").strip():
            reports[source] = json.loads(text)
            for item in reports[source]:
                # These come from the job that runs the newest outside tools.
                if not (NAME.fullmatch(item["id"]) and PLAIN.fullmatch(item["module"]) and PLAIN.fullmatch(item["version"])
                        and (not item["fixed"] or PLAIN.fullmatch(item["fixed"]))):
                    sys.exit(f"vulnerabilities: unexpected text in a finding of {source}: {item!r}")
    issues = Issues(os.environ["GITHUB_REPOSITORY"], os.environ.get("GH_TOKEN"), dry_run)
    releases, known = newest_releases(issues.headers), issues.tracked()
    if reports and not known and not any(label["name"] == LABEL for label in issues.read("/labels?per_page=100")):
        issues.write(f"create the label {LABEL}", "POST", "/labels",
                     {"name": LABEL, "color": "b60205", "description": "Published vulnerability in what a release carries"})
    reasons = accepted()
    for source, found in reports.items():
        for item in found:
            body, state = describe(source, item, releases)
            title = f"{item['id']}: {item['summary'] if 0 < len(item['summary']) <= 120 else 'vulnerability in ' + item['module']}"
            issue, harmless = known.get(item["id"]), item["id"] in reasons
            if issue is None:
                issues.write(f"open an issue for {item['id']}", "POST", "/issues", {"title": title, "body": body, "labels": [LABEL, SOURCES[source], *([NO_IMPACT] if harmless else [])]})
                continue
            number, closed = issue["number"], issue["state"] == "closed"
            if closed and issue.get("state_reason") == "not_planned":
                print(f"  #{number} {item['id']} was closed as not planned; left alone")
                continue
            before = (issue["body"] or "").replace("\r\n", "\n")
            if closed or before != body:
                issues.write(f"update #{number} {item['id']}", "PATCH", f"/issues/{number}", {"body": body, "state": "open"})
            marked = NO_IMPACT in {label["name"] for label in issue["labels"]}
            if harmless and not marked:
                issues.write(f"label #{number} {NO_IMPACT}", "POST", f"/issues/{number}/labels", {"labels": [NO_IMPACT]})
            elif marked and not harmless:
                issues.write(f"remove {NO_IMPACT} from #{number}", "DELETE", f"/issues/{number}/labels/{NO_IMPACT}", None)
            if closed or state not in before:
                issues.write(f"comment on #{number}", "POST", f"/issues/{number}/comments",
                             {"body": ("The vulnerability is in the release again.\n\n" if closed else "The state changed:\n\n") + state})
        # Only issues of an audit that finished can be closed by it.
        names = {item["id"] for item in found}
        for name, issue in known.items():
            mine = SOURCES[source] in {label["name"] for label in issue["labels"]}
            if mine and issue["state"] == "open" and name not in names:
                number = issue["number"]
                issues.write(f"comment on #{number}", "POST", f"/issues/{number}/comments",
                             {"body": "The release built from `main` no longer carries this vulnerability."})
                issues.write(f"close #{number} {name}", "PATCH", f"/issues/{number}", {"state": "closed", "state_reason": "completed"})
    missing = [SOURCES[source] for source in SOURCES if source not in reports]
    if missing:
        sys.exit(f"vulnerabilities: no result for {', '.join(missing)}, so those issues were not touched; see that audit's job")
    print("vulnerabilities: the issues match what the audits found")


if __name__ == "__main__":
    match sys.argv[1:]:
        case ["judge", ("pip-audit" | "govulncheck") as chosen, findings_path, open_path]:
            judge(chosen, findings_path, open_path)
        case ["track"]:
            track(False)
        case ["track", "--dry-run"]:
            track(True)
        case _:
            sys.exit(__doc__)
