#!/usr/bin/env python3
"""Judge govulncheck's JSON on stdin against a list of accepted identifiers.

  proxy-findings.py ACCEPTED.txt < findings.json

Fails on a vulnerability whose code is in the binary and that is not accepted.
"""
import json
import sys


def messages(text):
    """govulncheck writes JSON objects one after another."""
    decoder, at = json.JSONDecoder(), 0
    while at < len(text):
        message, end = decoder.raw_decode(text, at)
        yield message
        at = end + len(text[end:]) - len(text[end:].lstrip())


def main(accepted_file):
    with open(accepted_file, encoding="utf-8") as lines:
        accepted = dict(line.strip().split(" ", 1) for line in lines if line.strip() and not line.startswith("#"))
    summaries, found, scanned = {}, {}, False
    for message in messages(sys.stdin.read().strip()):
        scanned = scanned or "config" in message
        if "osv" in message:
            summaries[message["osv"]["id"]] = message["osv"].get("summary", "")
        finding = message.get("finding")
        # A finding with a function is one whose code is in the binary.
        if finding and finding["trace"][0].get("function"):
            place = finding["trace"][0]
            found.setdefault(finding["osv"], (place["module"], place.get("version", "?"), finding.get("fixed_version", "no fix")))
    if not scanned:
        sys.exit("proxy-findings: the input is not govulncheck's output, so nothing was judged")
    for name, reason in accepted.items():
        print(f"  {'accepted ' if name in found else 'gone     '} {name}  {reason}")
    new = {name: place for name, place in found.items() if name not in accepted}
    for name, (module, version, fixed) in new.items():
        print(f"  NEW       {name}  {module}@{version}, fixed in {fixed}: {summaries.get(name, '')} https://pkg.go.dev/vuln/{name}")
    if new:
        sys.exit(f"proxy-findings: {len(new)} new. Add the fixed module to CADDY_PATCHED in build-release.sh, or, if the code is not used here, "
                 f"the identifier and the reason to {accepted_file}.")
    print("proxy-findings: nothing new")


if __name__ == "__main__":
    main(sys.argv[1])
