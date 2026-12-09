#!/usr/bin/env python3
"""
Publish SUM-1 release packages to a Gitea Release via the Gitea REST API.

Features:
- Generates categorized release notes from git history since the previous v* tag:
  New Features, Improvements, and Fixes (plus a compare link).
- Creates the release (and git tag at target_commitish if triggered via workflow_dispatch)
  or updates the existing release for the tag.
- Deletes any prior attachment with the same filename so re-runs are idempotent.
- Uploads every provided file path as a release asset using stdlib + curl/urllib.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request


CONVENTIONAL_RE = re.compile(
    r"^(?P<type>[a-zA-Z]+)(?:\((?P<scope>[^)]+)\))?(?P<breaking>!)?:\s*(?P<desc>.+)$"
)

FIX_TYPES = {"fix", "bugfix", "hotfix"}
FEAT_TYPES = {"feat", "feature"}

FIX_LEAD_RE = re.compile(
    r"^(?:fix(?:es|ed)?|bugfix|hotfix|resolve[ds]?|prevent(?:s|ed)?|repair(?:s|ed)?|"
    r"correct(?:s|ed)?|guard(?:s|ed)?|keep\b.*\bvisible|track\b.*\bhover|pace\b)\b",
    re.IGNORECASE,
)
FEAT_LEAD_RE = re.compile(
    r"^(?:add(?:s|ed)?|implement(?:s|ed)?|introduce[ds]?|create[ds]?|support(?:s|ed)?|enable[ds]?)\b",
    re.IGNORECASE,
)


def run_git(git_args):
    cmd = ["git", "-c", "safe.directory=*", *git_args]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        return None
    return res.stdout.strip()


def find_previous_tag(target_ref: str, current_tag: str) -> str:
    """Find the most recent v* release tag reachable from target_ref other than current_tag."""
    out = run_git(["tag", "--merged", target_ref, "--list", "v*", "--sort=-v:refname"])
    if not out:
        return ""
    for line in out.splitlines():
        t = line.strip()
        if t and t != current_tag:
            return t
    return ""


def clean_subject(subject: str):
    """Return (category, formatted_text) for a commit subject."""
    s = subject.strip()
    m = CONVENTIONAL_RE.match(s)
    if m:
        ctype = m.group("type").lower()
        scope = (m.group("scope") or "").strip()
        desc = m.group("desc").strip()
        if desc:
            desc = desc[0].upper() + desc[1:]
        text = f"**{scope}:** {desc}" if scope else desc
        if ctype in FEAT_TYPES:
            return "features", text
        if ctype in FIX_TYPES:
            return "fixes", text
        return "improvements", text

    text = (s[0].upper() + s[1:]) if s else s
    if FIX_LEAD_RE.search(s):
        return "fixes", text
    if FEAT_LEAD_RE.search(s):
        return "features", text
    return "improvements", text


def generate_changelog_lines(
    server: str, repo: str, tag: str, target_ref: str, prev_tag: str = ""
):
    """Build categorized Markdown changelog lines from git commits."""
    ref = target_ref or tag or "HEAD"
    if run_git(["rev-parse", "--verify", f"{ref}^{{commit}}"]) is None:
        ref = "HEAD"

    if not prev_tag:
        prev_tag = find_previous_tag(ref, tag)

    rev_range = f"{prev_tag}..{ref}" if prev_tag else ref
    raw = run_git(["log", "--no-merges", "--pretty=format:%h%x1f%s", rev_range])

    buckets = {"features": [], "improvements": [], "fixes": []}
    if raw:
        for line in raw.splitlines():
            if "\x1f" not in line:
                continue
            sha, subj = line.split("\x1f", 1)
            subj = subj.strip()
            if not subj:
                continue
            cat, text = clean_subject(subj)
            commit_ref = f"[`{sha}`]({server}/{repo}/commit/{sha})" if server and repo else f"`{sha}`"
            buckets[cat].append(f"- {text} ({commit_ref})")

    lines = []
    sections = [
        ("New Features", buckets["features"]),
        ("Improvements", buckets["improvements"]),
        ("Fixes", buckets["fixes"]),
    ]
    any_changes = False
    for heading, items in sections:
        if not items:
            continue
        any_changes = True
        lines.append(f"### {heading}")
        lines.extend(items)
        lines.append("")

    if not any_changes:
        lines.extend(["### Changes", f"- Release `{tag}`.", ""])

    if prev_tag and server and repo:
        lines.append(
            f"**Full Changelog:** [{prev_tag}...{tag}]({server}/{repo}/compare/{prev_tag}...{tag})"
        )
        lines.append("")

    return lines


def api_request(url: str, token: str, method: str = "GET", payload=None):
    headers = {
        "Authorization": f"token {token}",
        "Accept": "application/json",
    }
    data = None
    if payload is not None:
        headers["Content-Type"] = "application/json"
        data = json.dumps(payload).encode("utf-8")

    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            raw = resp.read()
            return resp.status, (json.loads(raw.decode("utf-8")) if raw else None)
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8", errors="replace")
        return e.code, raw


def upload_asset(api_base: str, rel_id: int, token: str, filepath: str, asset_name: str) -> None:
    qs = urllib.parse.urlencode({"name": asset_name})
    url = f"{api_base}/{rel_id}/assets?{qs}"
    cmd = [
        "curl", "-fsS", "-X", "POST",
        "-H", f"Authorization: token {token}",
        "-F", f"attachment=@{filepath}",
        url,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Failed uploading {asset_name}: {res.stderr.strip() or res.stdout.strip()}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Publish SUM-1 build packages to a Gitea Release")
    ap.add_argument("--server-url", required=True, help="Gitea base URL (e.g. https://git.devqube.io)")
    ap.add_argument("--repo", required=True, help="owner/repo")
    ap.add_argument("--tag", required=True, help="Release tag (e.g. v1.0.0)")
    ap.add_argument("--commit", default="", help="Target commit SHA or branch")
    ap.add_argument("--prev-tag", default="", help="Optional previous tag override for changelog range")
    ap.add_argument("--notes-file", default="", help="Optional markdown file to prepend to release notes")
    ap.add_argument("--name", default="", help="Release title")
    ap.add_argument("--checksums", default="", help="Optional path to SHA256SUMS.txt for release notes")
    ap.add_argument("--prerelease", action="store_true")
    ap.add_argument("--dry-run-notes", action="store_true", help="Print generated release notes and exit")
    ap.add_argument("assets", nargs="*", help="Files to attach, optionally as path:remote_name")
    args = ap.parse_args()

    server = args.server_url.rstrip("/")
    api_base = f"{server}/api/v1/repos/{args.repo}/releases"
    title = args.name or f"SUM-1 {args.tag}"

    body_lines = [f"## SUM-1 {args.tag}", ""]

    if args.notes_file and os.path.isfile(args.notes_file):
        with open(args.notes_file, "r", encoding="utf-8") as f:
            extra = f.read().strip()
        if extra:
            body_lines.extend([extra, ""])

    body_lines.extend(
        generate_changelog_lines(server, args.repo, args.tag, args.commit, args.prev_tag)
    )

    resolved_assets = []
    asset_lines = []
    for spec in args.assets:
        if ":" in spec:
            path, remote_name = spec.split(":", 1)
        else:
            path, remote_name = spec, os.path.basename(spec)
        if not os.path.isfile(path):
            print(f"Skipping missing optional asset: {path}")
            continue
        size_kb = os.path.getsize(path) / 1024.0
        resolved_assets.append((path, remote_name))
        asset_lines.append(f"- `{remote_name}` ({size_kb:.1f} KiB)")

    if asset_lines:
        body_lines.extend(["### Included Packages", *asset_lines])

    if args.checksums and os.path.isfile(args.checksums):
        with open(args.checksums, "r", encoding="utf-8") as f:
            sums = f.read().strip()
        if sums:
            body_lines.extend(["", "### SHA256 Checksums", "```", sums, "```"])

    body = "\n".join(body_lines).strip() + "\n"

    if args.dry_run_notes:
        print(body)
        return 0

    token = os.environ.get("GITEA_TOKEN", "").strip()
    if not token:
        print("ERROR: GITEA_TOKEN environment variable is empty.", file=sys.stderr)
        return 1

    if not resolved_assets:
        print("ERROR: No valid asset files found to upload.", file=sys.stderr)
        return 1

    # 1. Lookup existing release for tag
    tag_quoted = urllib.parse.quote(args.tag, safe="")
    status, data = api_request(f"{api_base}/tags/{tag_quoted}", token, "GET")
    rel_id = None
    if status == 200 and isinstance(data, dict) and data.get("id"):
        rel_id = int(data["id"])
        print(f"Found existing Gitea release id={rel_id} for tag {args.tag}; updating notes...")
        up_status, up_data = api_request(
            f"{api_base}/{rel_id}",
            token,
            "PATCH",
            {"name": title, "body": body, "prerelease": args.prerelease},
        )
        if up_status not in (200, 201):
            print(f"WARNING: Could not update release notes (HTTP {up_status}): {up_data}", file=sys.stderr)
    elif status == 404:
        payload = {
            "tag_name": args.tag,
            "name": title,
            "body": body,
            "draft": False,
            "prerelease": args.prerelease,
        }
        if args.commit:
            payload["target_commitish"] = args.commit
        cr_status, cr_data = api_request(api_base, token, "POST", payload)
        if cr_status not in (200, 201) or not isinstance(cr_data, dict) or not cr_data.get("id"):
            print(
                f"ERROR: Failed creating Gitea release (HTTP {cr_status}): {cr_data}\n"
                "Hint: If GITHUB_TOKEN lacks release write permission on this Gitea version, "
                "add a repo secret named RELEASE_TOKEN with write:repository scope.",
                file=sys.stderr,
            )
            return 1
        rel_id = int(cr_data["id"])
        print(f"Created Gitea release id={rel_id} for tag {args.tag}")
    else:
        print(f"ERROR: Failed querying Gitea releases API (HTTP {status}): {data}", file=sys.stderr)
        return 1

    # 2. Remove existing assets with matching names so re-runs stay clean/idempotent
    a_status, existing_assets = api_request(f"{api_base}/{rel_id}/assets", token, "GET")
    existing_by_name = {}
    if a_status == 200 and isinstance(existing_assets, list):
        for a in existing_assets:
            if isinstance(a, dict) and a.get("name") and a.get("id"):
                existing_by_name[a["name"]] = int(a["id"])

    # 3. Upload each package
    for path, remote_name in resolved_assets:
        if remote_name in existing_by_name:
            old_id = existing_by_name[remote_name]
            api_request(f"{api_base}/{rel_id}/assets/{old_id}", token, "DELETE")
            print(f"Replaced existing asset: {remote_name}")
        upload_asset(api_base, rel_id, token, path, remote_name)
        print(f"Uploaded release asset: {remote_name}")

    print(f"Published Gitea release: {server}/{args.repo}/releases/tag/{args.tag}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
