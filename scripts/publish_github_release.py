#!/usr/bin/env python3
"""
Mirror SUM-1 release packages to a read-only GitHub Release via the GitHub REST API.

Designed to run as an optional step inside .gitea/workflows/release.yml so Gitea
remains the primary source of truth while GitHub Releases stays automatically
updated for The Firmware Hub (thefirmwarehub.com).
"""
import argparse
import json
import os
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request

from publish_gitea_release import generate_changelog_lines


API_VERSION = "2022-11-28"
USER_AGENT = "sum1-release-mirror"


def gh_request(url: str, token: str, method: str = "GET", payload=None):
    headers = {
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": API_VERSION,
        "User-Agent": USER_AGENT,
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


def upload_github_asset(upload_base: str, token: str, filepath: str, asset_name: str) -> None:
    qs = urllib.parse.urlencode({"name": asset_name})
    url = f"{upload_base}?{qs}"
    cmd = [
        "curl", "-fsS", "-X", "POST",
        "-H", f"Authorization: Bearer {token}",
        "-H", "Accept: application/vnd.github+json",
        "-H", f"X-GitHub-Api-Version: {API_VERSION}",
        "-H", f"User-Agent: {USER_AGENT}",
        "-H", "Content-Type: application/octet-stream",
        "--data-binary", f"@{filepath}",
        url,
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Failed uploading {asset_name}: {res.stderr.strip() or res.stdout.strip()}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Mirror release assets to a GitHub Release")
    ap.add_argument("--repo", required=True, help="GitHub owner/repo (e.g. user/sum-1)")
    ap.add_argument("--tag", required=True, help="Release tag (e.g. v1.0.0)")
    ap.add_argument("--commit", default="", help="Target commit SHA or branch")
    ap.add_argument("--prev-tag", default="", help="Optional previous tag override for changelog range")
    ap.add_argument("--name", default="", help="Release title")
    ap.add_argument("--checksums", default="", help="Optional path to SHA256SUMS.txt")
    ap.add_argument("--prerelease", action="store_true")
    ap.add_argument("--dry-run-notes", action="store_true", help="Print generated release notes and exit")
    ap.add_argument("assets", nargs="*", help="Files to attach, optionally as path:remote_name")
    args = ap.parse_args()

    repo = args.repo.strip().strip("/")
    api_base = f"https://api.github.com/repos/{repo}/releases"
    title = args.name or f"SUM-1 {args.tag}"

    body_lines = [f"## SUM-1 {args.tag}", ""]
    body_lines.extend(
        generate_changelog_lines("https://github.com", repo, args.tag, args.commit, args.prev_tag)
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

    token = (os.environ.get("GH_MIRROR_TOKEN") or os.environ.get("GITHUB_MIRROR_TOKEN") or "").strip()
    if not token:
        print("ERROR: GH_MIRROR_TOKEN environment variable is empty.", file=sys.stderr)
        return 1

    if not resolved_assets:
        print("ERROR: No valid asset files found to upload.", file=sys.stderr)
        return 1

    # 1. Lookup or create GitHub Release for tag
    tag_quoted = urllib.parse.quote(args.tag, safe="")
    status, data = gh_request(f"{api_base}/tags/{tag_quoted}", token, "GET")
    rel_id = None
    upload_url_tpl = ""
    existing_assets = []

    if status == 200 and isinstance(data, dict) and data.get("id"):
        rel_id = int(data["id"])
        upload_url_tpl = data.get("upload_url", "")
        existing_assets = data.get("assets") or []
        print(f"Found existing GitHub release id={rel_id} for tag {args.tag}; updating notes...")
        up_status, up_data = gh_request(
            f"{api_base}/{rel_id}",
            token,
            "PATCH",
            {"name": title, "body": body, "prerelease": args.prerelease},
        )
        if up_status not in (200, 201):
            print(f"WARNING: Could not update GitHub release notes (HTTP {up_status}): {up_data}", file=sys.stderr)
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
        cr_status, cr_data = gh_request(api_base, token, "POST", payload)
        if cr_status not in (200, 201) or not isinstance(cr_data, dict) or not cr_data.get("id"):
            print(f"ERROR: Failed creating GitHub release (HTTP {cr_status}): {cr_data}", file=sys.stderr)
            return 1
        rel_id = int(cr_data["id"])
        upload_url_tpl = cr_data.get("upload_url", "")
        print(f"Created GitHub release id={rel_id} for tag {args.tag}")
    else:
        print(f"ERROR: Failed querying GitHub releases API (HTTP {status}): {data}", file=sys.stderr)
        return 1

    upload_base = upload_url_tpl.split("{", 1)[0] if upload_url_tpl else f"https://uploads.github.com/repos/{repo}/releases/{rel_id}/assets"
    existing_by_name = {
        a["name"]: int(a["id"])
        for a in existing_assets
        if isinstance(a, dict) and a.get("name") and a.get("id")
    }

    # 2. Replace existing assets of matching filename and upload fresh ones
    for path, remote_name in resolved_assets:
        if remote_name in existing_by_name:
            old_id = existing_by_name[remote_name]
            gh_request(f"{api_base}/assets/{old_id}", token, "DELETE")
            print(f"Replaced existing GitHub asset: {remote_name}")
        upload_github_asset(upload_base, token, path, remote_name)
        print(f"Uploaded GitHub release asset: {remote_name}")

    print(f"Mirrored GitHub release: https://github.com/{repo}/releases/tag/{args.tag}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
