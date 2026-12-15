#!/usr/bin/env python3
"""
Packs the SUM-1 Browser-Based "Sister" (BBS) web app + end-user guide (docs/USER_GUIDE.md)
into a single self-contained gzipped HTML file (build/bbs.html.gz) and generates a
C byte-array header (src/net/bbs_assets.h) for FM-1 XIP SPI flash HTTP serving.
"""
import gzip
import html as html_lib
import os
import re
import shutil
import subprocess
import sys
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BBS_DIR = os.path.join(ROOT, "bbs")
SRC_DIR = os.path.join(BBS_DIR, "src")
DOCS_MD = os.path.join(ROOT, "docs", "USER_GUIDE.md")
OUT_GZ = os.path.join(ROOT, "build", "bbs.html.gz")
OUT_HTML = os.path.join(ROOT, "build", "bbs.html")
OUT_H = os.path.join(ROOT, "src", "net", "bbs_assets.h")

MODULES = [
    "protocol.js",
    "io.js",
    "app.js",
]


def render_inline_md(text: str) -> str:
    s = html_lib.escape(text, quote=False)
    s = re.sub(r"`([^`]+)`", r"<code>\1</code>", s)
    s = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", s)
    s = re.sub(r"\*([^*]+)\*", r"<em>\1</em>", s)
    return s


def markdown_to_sections_html(md: str) -> str:
    """Convert docs/USER_GUIDE.md into searchable <section> HTML blocks."""
    lines = md.splitlines()
    out = ["<section>"]
    in_ul = False
    in_ol = False
    in_table = False

    def close_blocks():
        nonlocal in_ul, in_ol, in_table
        if in_ul:
            out.append("</ul>")
            in_ul = False
        if in_ol:
            out.append("</ol>")
            in_ol = False
        if in_table:
            out.append("</tbody></table>")
            in_table = False

    i = 0
    while i < len(lines):
        s = lines[i].strip()
        if not s:
            close_blocks()
            i += 1
            continue
        if s == "---":
            close_blocks()
            out.append("<hr>")
            i += 1
            continue
        if s.startswith("## "):
            close_blocks()
            out.append("</section><section>")
            out.append(f"<h2>{render_inline_md(s[3:])}</h2>")
            i += 1
            continue
        if s.startswith("# "):
            close_blocks()
            out.append(f"<h1>{render_inline_md(s[2:])}</h1>")
            i += 1
            continue
        if s.startswith("### "):
            close_blocks()
            out.append(f"<h3>{render_inline_md(s[4:])}</h3>")
            i += 1
            continue
        if s.startswith("|") and s.endswith("|"):
            cells = [c.strip() for c in s.strip("|").split("|")]
            if not in_table:
                close_blocks()
                out.append(
                    "<table><thead><tr>"
                    + "".join(f"<th>{render_inline_md(c)}</th>" for c in cells)
                    + "</tr></thead><tbody>"
                )
                in_table = True
                if i + 1 < len(lines) and re.match(r"^\|\s*:?-+", lines[i + 1].strip()):
                    i += 1
            else:
                out.append("<tr>" + "".join(f"<td>{render_inline_md(c)}</td>" for c in cells) + "</tr>")
            i += 1
            continue
        m_ol = re.match(r"^\d+\.\s+(.*)$", s)
        if m_ol:
            if in_ul or in_table:
                close_blocks()
            if not in_ol:
                out.append("<ol>")
                in_ol = True
            out.append(f"<li>{render_inline_md(m_ol.group(1))}</li>")
            i += 1
            continue
        if s.startswith("* ") or s.startswith("- "):
            if in_ol or in_table:
                close_blocks()
            if not in_ul:
                out.append("<ul>")
                in_ul = True
            out.append(f"<li>{render_inline_md(s[2:])}</li>")
            i += 1
            continue

        close_blocks()
        out.append(f"<p>{render_inline_md(s)}</p>")
        i += 1

    close_blocks()
    out.append("</section>")
    return "".join(out)


def strip_module_syntax(src: str) -> str:
    lines = []
    for line in src.splitlines():
        if line.strip().startswith("//"):
            continue
        lines.append(line)
    src = "\n".join(lines)
    src = re.sub(r"^\s*import\s+[\s\S]*?from\s+['\"][^'\"]+['\"];?\s*$", "", src, flags=re.MULTILINE)
    src = re.sub(r"^\s*export\s+", "", src, flags=re.MULTILINE)
    return src


def strip_inline_js_comments(line: str) -> str:
    """Safely strip trailing // comments without touching strings or regex/URLs."""
    in_q = None
    esc = False
    i = 0
    n = len(line)
    while i < n:
        ch = line[i]
        if esc:
            esc = False
            i += 1
            continue
        if in_q:
            if ch == "\\":
                esc = True
            elif ch == in_q:
                in_q = None
            i += 1
            continue
        if ch in ("'", '"', "`"):
            in_q = ch
            i += 1
            continue
        if ch == "/" and i + 1 < n and line[i + 1] == "/":
            if i == 0 or line[i - 1] in " \t;})],":
                return line[:i].rstrip()
        i += 1
    return line


def minify_js_line(line: str) -> str:
    if re.search(r"[=(,\[!?:&|]\s*/[^/*]", line):
        return line
    out = []
    in_q = None
    esc = False
    i = 0
    n = len(line)
    while i < n:
        ch = line[i]
        if in_q:
            out.append(ch)
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == in_q:
                in_q = None
            i += 1
            continue
        if ch in ("'", '"', "`"):
            in_q = ch
            out.append(ch)
            i += 1
            continue
        if ch in (" ", "\t"):
            while i < n and line[i] in (" ", "\t"):
                i += 1
            prev = out[-1] if out else ""
            nxt = line[i] if i < n else ""
            if prev and nxt and (prev.isalnum() or prev in "_$") and (nxt.isalnum() or nxt in "_$"):
                out.append(" ")
            elif prev in ("+", "-") and nxt == prev:
                out.append(" ")
            elif prev == "/" or nxt == "/":
                out.append(" ")
            continue
        if ch == "0" and i + 2 < n and line[i + 1] == "." and line[i + 2].isdigit():
            prev = out[-1] if out else ""
            if not (prev.isalnum() or prev in "_$."):
                i += 1
                continue
        out.append(ch)
        i += 1
    return "".join(out)


def minify_js(src: str) -> str:
    out = []
    buf = ""
    in_tmpl = False
    for raw_line in src.splitlines():
        if in_tmpl:
            out.append(raw_line)
            esc = False
            for ch in raw_line:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == "`":
                    in_tmpl = not in_tmpl
            continue
        s = strip_inline_js_comments(raw_line.strip()).strip()
        if not s:
            continue
        opens_tmpl = False
        q = None
        esc = False
        for ch in s:
            if q:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == q:
                    q = None
            elif ch in ("'", '"', "`"):
                q = ch
        if q == "`":
            opens_tmpl = True
        if opens_tmpl:
            if buf:
                out.append(buf)
                buf = ""
            out.append(s)
            in_tmpl = True
        else:
            ml = minify_js_line(s)
            if buf and buf[-1] in ";{},([" and "`" not in buf and "`" not in ml and not ml.startswith(("//", "/*")):
                buf += ml
            else:
                if buf:
                    out.append(buf)
                buf = ml
    if buf:
        out.append(buf)
    return "\n".join(out)


def mangle_bundle_js(js: str) -> str:
    """Zero-dependency scope-safe identifier mangler for the IIFE bundle."""
    decls = set(re.findall(r"\b(?:function|class|const|let|var)\s+([A-Za-z_][A-Za-z0-9_]{3,})\b", js))
    prop_names = set(re.findall(r"\.\s*([A-Za-z_][A-Za-z0-9_]*)", js))
    key_names = set(re.findall(r"(?<![A-Za-z0-9_$])([A-Za-z_][A-Za-z0-9_]*)\s*:(?!:)", js))
    short_obj = set(re.findall(r"[{,]\s*([A-Za-z_][A-Za-z0-9_]*)\s*(?=[,}=])", js))
    str_words = set()
    for m in re.finditer(r"(['\"`])(?:\\.|(?!\1).)*\1", js):
        str_words.update(re.findall(r"\b[A-Za-z_][A-Za-z0-9_]{3,}\b", m.group(0)))

    keep = {
        "Math", "Date", "JSON", "Array", "Object", "Number", "String", "Boolean",
        "Uint8Array", "Uint16Array", "Uint32Array", "Int8Array", "Int16Array", "Float32Array",
        "DataView", "ArrayBuffer", "Promise", "Map", "Set", "RegExp", "Error", "URL",
        "WebSocket", "Blob", "TextEncoder", "TextDecoder",
        "window", "document", "navigator", "location", "performance",
        "console", "requestAnimationFrame", "setTimeout", "clearTimeout",
        "true", "false", "null", "undefined",
    }
    safe_vars = {
        d for d in decls
        if d not in keep and d not in prop_names and d not in key_names
        and d not in short_obj and d not in str_words
    }

    counts = Counter(re.findall(r"\b[A-Za-z_][A-Za-z0-9_]+\b", js))
    cands = sorted(safe_vars, key=lambda k: (-counts[k] * len(k), k))
    used = set(counts.keys())
    alnum = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"

    def gen_names():
        for p in ("_", "$"):
            for ch in alnum:
                nm = p + ch
                if nm not in used:
                    yield nm
        for p in ("_", "$"):
            for a1 in alnum[:52]:
                for a2 in alnum:
                    nm = p + a1 + a2
                    if nm not in used:
                        yield nm

    g = gen_names()
    mp = {k: next(g) for k in cands}

    out = []
    i = 0
    n = len(js)
    q = None
    esc = False
    tmpl_stack = []
    while i < n:
        ch = js[i]
        if q:
            out.append(ch)
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif q == "`" and ch == "$" and i + 1 < n and js[i + 1] == "{":
                out.append("{")
                i += 2
                q = None
                tmpl_stack.append(1)
                continue
            elif ch == q:
                q = None
            i += 1
            continue
        if tmpl_stack:
            if ch == "{":
                tmpl_stack[-1] += 1
                out.append(ch)
                i += 1
                continue
            if ch == "}":
                tmpl_stack[-1] -= 1
                out.append(ch)
                i += 1
                if tmpl_stack[-1] == 0:
                    tmpl_stack.pop()
                    q = "`"
                continue
        if ch in ("'", '"', "`"):
            q = ch
            out.append(ch)
            i += 1
            continue
        if ch == "/" and i + 1 < n and js[i + 1] not in "/*":
            prev_ns = ""
            for k in range(len(out) - 1, -1, -1):
                s2 = out[k].rstrip()
                if s2:
                    prev_ns = s2[-1]
                    break
            if prev_ns in "=(,[!&|?:;{}\n":
                out.append(ch)
                i += 1
                in_cc = False
                while i < n:
                    rc = js[i]
                    out.append(rc)
                    i += 1
                    if rc == "\\" and i < n:
                        out.append(js[i])
                        i += 1
                        continue
                    if rc == "[":
                        in_cc = True
                    elif rc == "]":
                        in_cc = False
                    elif rc == "/" and not in_cc:
                        break
                continue
        if ch.isalpha() or ch in "_$":
            j = i + 1
            while j < n and (js[j].isalnum() or js[j] in "_$"):
                j += 1
            tok = js[i:j]
            out.append(mp.get(tok, tok))
            i = j
            continue
        out.append(ch)
        i += 1

    return "".join(out)


def optimize_bundle_js(js: str) -> tuple[str, str]:
    esbuild = shutil.which("esbuild")
    if esbuild:
        p = subprocess.run(
            [esbuild, "--loader=js", "--minify", "--target=es2020"],
            input=js.encode("utf-8"),
            capture_output=True,
        )
        if p.returncode == 0 and p.stdout:
            return p.stdout.decode("utf-8").strip(), "esbuild"
    return mangle_bundle_js(js), "builtin"


def minify_html_chrome(html: str) -> str:
    html = re.sub(r"<!--(?!BBS_USER_GUIDE_HTML)[\s\S]*?-->", "", html)

    def min_css(m):
        c = re.sub(r"/\*[\s\S]*?\*/", "", m.group(1))
        c = re.sub(r"\s*([{}:;,>+~])\s*", r"\1", c)
        c = re.sub(r"\s+", " ", c)
        return "<style>" + c.strip() + "</style>"

    html = re.sub(r"<style>([\s\S]*?)</style>", min_css, html)
    html = "\n".join(line.strip() for line in html.splitlines() if line.strip())
    html = re.sub(r">\s+<", "><", html)
    return html


def detect_version() -> str:
    for env_key in ("SUM1_VERSION", "GITHUB_REF_NAME", "GITEA_REF_NAME"):
        val = os.environ.get(env_key, "").strip()
        if env_key == "SUM1_VERSION" and val:
            val = val[1:] if val.startswith("v") else val
            if re.match(r"^[0-9A-Za-z._-]{1,12}$", val):
                return val
        elif re.match(r"^v[0-9][0-9A-Za-z._-]{0,11}$", val):
            return val[1:]
    try:
        out = subprocess.check_output(
            ["git", "-c", "safe.directory=*", "describe", "--tags", "--abbrev=0"],
            cwd=ROOT, stderr=subprocess.DEVNULL, text=True,
        ).strip()
        if out.startswith("v"):
            out = out[1:]
        if re.match(r"^[0-9A-Za-z._-]{1,12}$", out):
            return out
    except Exception:
        pass
    return "0.4.0"


def main() -> int:
    version = detect_version()
    with open(os.path.join(BBS_DIR, "index.html"), "r", encoding="utf-8") as f:
        html = minify_html_chrome(f.read())
    html = re.sub(r"((?:SUM-1 Browser-Based Sister|BBS)\s*·\s*)v[0-9A-Za-z._-]+", rf"\1v{version}", html, count=1)

    if os.path.exists(DOCS_MD):
        with open(DOCS_MD, "r", encoding="utf-8") as f:
            docs_html = markdown_to_sections_html(f.read())
        html = html.replace("<!--BBS_USER_GUIDE_HTML-->", docs_html)

    bundled_parts = ["(function(){'use strict';"]
    for mod in MODULES:
        with open(os.path.join(SRC_DIR, mod), "r", encoding="utf-8") as f:
            raw = f.read()
        bundled_parts.append(minify_js(strip_module_syntax(raw)))
    bundled_parts.append("})();")
    bundle_js, minifier_used = optimize_bundle_js("\n".join(bundled_parts))

    tag = '<script type="module" src="./src/app.js"></script>'
    if tag not in html:
        print("ERROR: Could not find app.js script tag in bbs/index.html", file=sys.stderr)
        return 1
    packed_html = html.replace(tag, f"<script>\n{bundle_js}\n</script>")

    os.makedirs(os.path.dirname(OUT_GZ), exist_ok=True)
    os.makedirs(os.path.dirname(OUT_H), exist_ok=True)

    raw_bytes = packed_html.encode("utf-8")
    with open(OUT_HTML, "wb") as f:
        f.write(raw_bytes)

    gz_bytes = gzip.compress(raw_bytes, compresslevel=9, mtime=0)
    gz_bytes = gz_bytes[:9] + b"\xff" + gz_bytes[10:]
    with open(OUT_GZ, "wb") as f:
        f.write(gz_bytes)

    hex_lines = []
    for i in range(0, len(gz_bytes), 16):
        chunk = gz_bytes[i:i+16]
        hex_lines.append("    " + ", ".join(f"0x{b:02X}u" for b in chunk) + ",")

    header = (
        "#ifndef SUM1_BBS_ASSETS_H\n"
        "#define SUM1_BBS_ASSETS_H\n\n"
        "#include <stdint.h>\n"
        "#include <stddef.h>\n\n"
        f"/* Auto-generated from bbs/ + docs/USER_GUIDE.md ({len(raw_bytes)} B raw -> {len(gz_bytes)} B gzip) */\n"
        f"static const size_t g_bbs_html_gz_len = {len(gz_bytes)}u;\n"
        "static const uint8_t g_bbs_html_gz[] = {\n"
        + "\n".join(hex_lines)
        + "\n};\n\n"
        "#endif /* SUM1_BBS_ASSETS_H */\n"
    )
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write(header)

    print(f"Packed BBS (+User Guide, {minifier_used}): {len(raw_bytes)} B raw -> {len(gz_bytes)} B gzipped ({len(gz_bytes)/1024:.1f} kB)")
    if len(gz_bytes) > 64 * 1024:
        print("ERROR: Gzipped BBS exceeds 64 kB target!", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
