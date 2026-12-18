# SUM-1 Development Guide

How to build, flash, test and release SUM-1. For architecture see
[DESIGN.md](DESIGN.md); for the test procedures see [TESTING.md](TESTING.md).

**Contents:** [Prerequisites](#prerequisites) · [Host tests](#host-tests) ·
[Building the firmware](#building-the-firmware) · [Versioning](#versioning) ·
[Flashing during development](#flashing-during-development) ·
[Packaging](#packaging) · [CI and releases](#ci-and-releases) ·
[Repository conventions](#repository-conventions)

## Prerequisites

| For | You need |
| --- | --- |
| Host unit tests | Any Linux/macOS with a C11 compiler (`cc`) and `make` |
| Firmware build | Docker (the WL82 cross-compile image) |
| USB flashing | Linux with ALSA raw-MIDI (`scripts/fm1_flash.py`), or `fm1_install.py` / The Firmware Hub elsewhere |
| Wi-Fi flashing / debugging | Python 3 on the same LAN as the FM-1 |

## Host tests

```sh
make test      # builds build/test_spike with -std=c11 -Wall -Wextra -Werror and runs it
```

Covers every portable module: UAC1/USB-MIDI descriptor parsing, hub-port→channel
scheduler, PCM peaks, bus budget, stats, text/icon rendering, Wi-Fi config and mDNS,
diagnostics/capture, RPC/OTA staging, the 4-channel multi-rate mixer, FX, Anti-Feedback
and limiter, and the UI/GLO/LED state machine.

## Display palette

All firmware displays use the shared semantic colors in
[`src/ui/s1_palette.h`](../src/ui/s1_palette.h). The HOME display uses literal RGB565 black (0x0000) for the screen, header and
panel interiors because dark blue/green values rendered noticeably brighter on
the real FM-1 display than in the simulator. Meter tracks and inactive FX use
neutral grays; teal, amber, cyan, green and red retain their semantic roles. GLO, USB Tech, MIDI and the OTA screen use the
same color roles; FX cells and shared status-bar icons have their own deliberate
semantic shades. Meter gradient endpoints and the distinct animated boot-logo
and fault-screen colors are also defined here. New UI code should reuse these
roles rather than declaring new local RGB literals.

## Building the firmware

The firmware is cross-compiled with JieLi's `pi32v2` Clang inside a Docker image
that pins felucca-bsp and fetches the three Apache-2.0 boot/config blobs from the AC79
SDK ([`docker/Dockerfile.wl82`](../docker/Dockerfile.wl82)).

```sh
docker build -f docker/Dockerfile.wl82 -t sum1-wl82:local .      # once (downloads the toolchain + SDK)
docker run --rm -u $(id -u):$(id -g) -v $PWD:/work -w /work sum1-wl82:local make firmware
```

Outputs in `build/fm1/`:

| File | Purpose |
| --- | --- |
| `sum1.fwsc` | Flashable package (identity `FM-1_8915`) |
| `sum1.bin` | Raw application image |
| `fm1_install.py` | Official FM-1 installer, copied from felucca-bsp |
| `LICENSE-*`, `NOTICE-*` | Third-party notices to redistribute |

The build fails if `.bss` ends past `0x01c74000` or the image overlaps another section.
Current headroom: ~27 KiB RAM, `sum1.bin` ≈ 97 kB of the 581 kB slot.

To bake Wi-Fi credentials into a development build, pass
`-e S1_WIFI_SSID=… -e S1_WIFI_PASS=…` to `docker run` (otherwise the FM-1's stored
config or the `SUM1-DBG` hotspot is used).

## Versioning

The version shown in the GLO header, on the USB Tech screen and in RPC `ping` is
injected at build time, in this order:

1. `SUM1_VERSION` environment/make variable
2. `GITHUB_REF_NAME` / `GITEA_REF_NAME` when it looks like `v…` (CI tag builds)
3. `git describe --tags --abbrev=0`
4. fallback `0.4.0`

The leading `v` is stripped. So tagging `v1.0.1` and building shows `SUM-1 v1.0.1`.

## Flashing during development

| Method | Command | Notes |
| --- | --- | --- |
| **USB** (FM-1 connected to the computer) | `python3 scripts/fm1_flash.py build/fm1/sum1.fwsc --yes` | Linux ALSA raw-MIDI; or `build/fm1/fm1_install.py` |
| **Wi-Fi OTA** (FM-1 in the hub setup) | `python3 scripts/s1_debug.py ota build/fm1/sum1.fwsc` | Add `--host <IP>` if mDNS discovery fails; `--dry-run` stages and verifies in RAM only |

OTA stages the image in RAM, verifies CRCs, and commits from `.ram_text` — see
[DESIGN §8](DESIGN.md#8-networking-debug-and-ota). After an OTA the FM-1 reboots and may
take ~30 s to re-join Wi-Fi (its IP can change).

## Packaging

```sh
make dist          # runs tests, then builds build/dist/ and build/sum1-dist.tar.gz
make docker-build  # the exact CI container flow: make clean && make all && make dist
```

`build/dist/` contains `sum1.fwsc`, `sum1.bin`, `fm1_install.py`, `fm1_flash.py`,
`s1_debug.py`, `README.md`, `LICENSE`, third-party notices and `SHA256SUMS.txt`
(firmware files appear only if `make firmware` was run first).

## CI and releases

Gitea Actions workflows live in [`.gitea/workflows/`](../.gitea/workflows/):

| Workflow | Trigger | What it does |
| --- | --- | --- |
| `ci.yml` | push to `main`/`master`/`dev`, PRs, manual | Host tests, firmware build (when the WL82 variables below are set), `make dist`, uploads artifacts (14 days) |
| `release.yml` | tag `v*`, or manual dispatch (tag + prerelease input) | Builds with `SUM1_VERSION` set from the tag, creates `sum1-<tag>.fwsc`, `sum1-<tag>-app.bin`, `fm1_install.py`, `fm1_flash.py`, `sum1-<tag>.tar.gz`, `SHA256SUMS.txt`, publishes them to the Gitea release with generated notes, and optionally mirrors `main`, the release tag, and release assets to GitHub when `GH_MIRROR_REPO` and `GH_MIRROR_TOKEN` are set |

Release notes come from `scripts/publish_gitea_release.py` (and `scripts/publish_github_release.py` for the GitHub mirror): commits since the previous
`v*` tag are grouped into **New Features**, **Improvements** and **Fixes** (Conventional
Commit prefixes such as `feat:` / `fix(scope):` are honoured), followed by a compare link,
the asset list and SHA-256 checksums. Preview locally with
`python3 scripts/publish_gitea_release.py --server-url … --repo … --tag vX.Y.Z --dry-run-notes`.

Repository **variables** (Settings → Actions → Variables) for firmware builds — one of:

- `WL82_DOCKER_IMAGE` — a prebuilt WL82 image (refreshed with the pinned felucca-bsp if stale), or
- `WL82_TOOLCHAIN_URL` + `WL82_SDK_REPO` (+ optional `WL82_SDK_REF`) — build the image in CI.

**Secrets & optional GitHub mirror** (Settings → Actions → Secrets / Variables):

- `RELEASE_TOKEN` (secret, scope `write:repository`) if the built-in `GITHUB_TOKEN` cannot create releases on your Gitea version.
- `GH_MIRROR_REPO` (variable or secret) — target `owner/repo` on GitHub (uses the `GH_` prefix because Gitea reserves `GITHUB_*`).
- `GH_MIRROR_TOKEN` (secret) — GitHub fine-grained PAT with `Contents: Read and write` permission on the mirror repository.

To publish a release:

```sh
git tag v1.0.0
git push origin v1.0.0       # triggers release.yml
```

## Website (`site/` & Cloudflare Pages)

The static project homepage for `https://sum-1.io` lives in [`site/`](../site/)
with zero build step required for hosting.

To regenerate the FM-1 screen renders (`sim-*.png`), BBS screenshots
(`bbs-*.png`), Open Graph card (`og-card.png`), and staged firmware artifact
(`site/firmware/sum1-latest.fwsc` + `latest.json`):

```sh
python3 scripts/gen_site_assets.py
```

Two deployment options are supported for Cloudflare Pages:

- **Cloudflare Pages Git integration (GitHub mirror):** connect the repository
  with **Build command** left empty, **Build output directory** set to `site`,
  and custom domain `sum-1.io`.
- **Gitea Actions (`.gitea/workflows/pages.yml` and `release.yml`):** automatically
  deploys `site/` via Wrangler on pushes to `main` (and stages the tagged
  `.fwsc` release in `release.yml`) when `CLOUDFLARE_API_TOKEN` and
  `CLOUDFLARE_ACCOUNT_ID` are set (plus optional `CF_PAGES_PROJECT`, defaulting
  to `sum-1`); otherwise the deploy step skips cleanly. GitHub release
  mirroring in `release.yml` likewise skips automatically unless both
  `GH_MIRROR_REPO` and `GH_MIRROR_TOKEN` are configured.

## Repository conventions

- Commit sensibly as you go, using Conventional Commit prefixes (`feat:`, `fix:`,
  `ci:`, `docs:`, `usb-host:` …) so release notes sort themselves.
- Keep portable logic in `src/mix`, `src/ui`, `src/usb`, `src/debug` with host tests;
  hardware-specific code stays in `src/platform/fm1`.
- **Safety rules** for any flash-touching change: never write flash `[0, 0x4000)`,
  keep the 2-failed-boot guard and the USB M-UPGRADE path intact, and check
  `objdump` that `s1_ota_commit_ram` calls nothing outside `.ram_text` before pushing OTA.
- Keep the product identity `FM-1_8915` (compatible with M-UPGRADE/`fm1_install.py`).
