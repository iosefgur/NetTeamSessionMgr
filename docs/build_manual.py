"""Build docs/USER_MANUAL.html (single self-contained file) and docs/USER_MANUAL.pdf
from docs/USER_MANUAL.md.

    python docs/build_manual.py            # HTML + PDF
    python docs/build_manual.py --no-pdf   # HTML only

Needs:  pip install markdown
PDF:    Microsoft Edge or Google Chrome (headless "print to PDF").
"""
import base64
import html
import mimetypes
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import markdown

DOCS = Path(__file__).resolve().parent
SRC = DOCS / "USER_MANUAL.md"
OUT_HTML = DOCS / "USER_MANUAL.html"
OUT_PDF = DOCS / "USER_MANUAL.pdf"

BROWSERS = [
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    "msedge", "google-chrome", "chromium", "chromium-browser", "chrome",
]


def widen_indent(text: str) -> str:
    """The manual uses 2-space nested lists (GitHub style); Python-Markdown needs 4."""
    out, fence_extra, in_fence = [], 0, False
    for line in text.splitlines():
        stripped = line.lstrip(" ")
        n = len(line) - len(stripped)
        if stripped.startswith("```"):
            if not in_fence:
                in_fence, fence_extra = True, n
                out.append(" " * (2 * n) + stripped)
            else:
                in_fence = False
                out.append(" " * fence_extra + line)
            continue
        out.append(" " * fence_extra + line if in_fence else " " * (2 * n) + stripped)
    return "\n".join(out) + "\n"


def slugify(value: str, separator: str = "-") -> str:
    """GitHub-compatible anchors, so the manual's [..](#2-installation-from-github) links work."""
    value = re.sub(r"<[^>]+>", "", value).strip().lower()
    value = re.sub(r"[^\w\- ]", "", value)
    return value.replace(" ", separator)


def embed_images(body: str) -> str:
    def repl(m):
        src = m.group(2)
        path = (DOCS / src).resolve()
        if src.startswith(("http:", "https:", "data:")) or not path.is_file():
            return m.group(0)
        mime = mimetypes.guess_type(path.name)[0] or "image/png"
        data = base64.b64encode(path.read_bytes()).decode("ascii")
        return f'{m.group(1)}data:{mime};base64,{data}{m.group(3)}'
    return re.sub(r'(<img[^>]*?src=")([^"]+)(")', repl, body)


def figures(body: str) -> str:
    """A paragraph holding only an image becomes a captioned figure."""
    return re.sub(
        r'<p>(<img alt="([^"]*)"[^>]*>)</p>',
        lambda m: f'<figure>{m.group(1)}<figcaption>{m.group(2)}</figcaption></figure>',
        body)


CSS = r"""
:root {
  --bg: #ffffff; --fg: #1f2328; --muted: #59636e; --line: #d1d9e0;
  --soft: #f6f8fa; --accent: #0b62c4; --code-bg: #f3f4f6; --side: #f8fafc;
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
    --bg: #0f1419; --fg: #e6edf3; --muted: #9aa5b1; --line: #30363d;
    --soft: #161b22; --accent: #58a6ff; --code-bg: #1c2128; --side: #12171d;
  }
}
* { box-sizing: border-box; }
html { scroll-padding-top: 16px; }
body {
  margin: 0; background: var(--bg); color: var(--fg);
  font: 16px/1.6 "Segoe UI", system-ui, -apple-system, Roboto, Helvetica, Arial, sans-serif;
}
.layout { display: grid; grid-template-columns: 280px minmax(0, 1fr); }
nav.toc {
  position: sticky; top: 0; height: 100vh; overflow-y: auto;
  background: var(--side); border-right: 1px solid var(--line); padding: 24px 16px;
  font-size: 14px;
}
nav.toc .brand { font-weight: 600; margin-bottom: 12px; }
nav.toc ul { list-style: none; margin: 0; padding: 0; }
nav.toc ul ul { padding-left: 14px; margin-bottom: 4px; }
nav.toc li { margin: 2px 0; }
nav.toc a { color: var(--fg); text-decoration: none; display: block; padding: 2px 6px; border-radius: 4px; }
nav.toc a:hover { background: var(--soft); color: var(--accent); }
nav.toc ul ul a { color: var(--muted); }
main { max-width: 920px; padding: 32px 40px 80px; }
h1 { font-size: 2.1em; margin: 0 0 4px; }
h1 + p em { color: var(--muted); font-style: normal; font-size: 1.1em; }
h2 { font-size: 1.55em; margin-top: 2.2em; padding-bottom: 6px; border-bottom: 1px solid var(--line); }
h3 { font-size: 1.2em; margin-top: 1.6em; }
a { color: var(--accent); }
hr { border: 0; border-top: 1px solid var(--line); margin: 28px 0; }
code {
  font-family: Consolas, "Cascadia Mono", ui-monospace, monospace; font-size: 0.88em;
  background: var(--code-bg); padding: 1px 5px; border-radius: 4px;
}
pre {
  background: var(--code-bg); border: 1px solid var(--line); border-radius: 6px;
  padding: 12px 14px; overflow-x: auto; line-height: 1.45;
}
pre code { background: none; padding: 0; font-size: 0.85em; }
table { border-collapse: collapse; margin: 14px 0; display: block; overflow-x: auto; max-width: 100%; }
th, td { border: 1px solid var(--line); padding: 6px 10px; text-align: left; vertical-align: top; }
th { background: var(--soft); }
tr:nth-child(even) td { background: color-mix(in srgb, var(--soft) 55%, transparent); }
figure { margin: 18px 0 24px; }
figure img {
  max-width: 100%; height: auto; border: 1px solid var(--line); border-radius: 6px;
  box-shadow: 0 2px 10px rgba(0,0,0,.08); background: #fff;
}
figcaption { color: var(--muted); font-size: 0.9em; margin-top: 6px; }
img { max-width: 100%; }
li > p { margin: 4px 0; }
.toc-in-body { display: none; }
@media (max-width: 860px) {
  .layout { display: block; }
  nav.toc { position: static; height: auto; border-right: 0; border-bottom: 1px solid var(--line); }
  main { padding: 20px 16px 60px; }
}

/* ---------- print / PDF ---------- */
@page {
  size: A4; margin: 18mm 16mm 18mm 16mm;
  @bottom-center { content: counter(page) " / " counter(pages); font: 9pt "Segoe UI", sans-serif; color: #666; }
  @top-right { content: "Net Team Session Manager: User Manual"; font: 8.5pt "Segoe UI", sans-serif; color: #888; }
}
@page :first { @top-right { content: none; } @bottom-center { content: none; } }
@media print {
  :root { --bg: #fff; --fg: #111; --muted: #555; --line: #ccc; --soft: #f2f4f6; --accent: #0b62c4; --code-bg: #f4f5f7; }
  body { font-size: 10.5pt; }
  .layout { display: block; }
  nav.toc { display: none; }
  main { max-width: none; padding: 0; }
  .cover ~ h1, .cover ~ h1 + p, .cover ~ h1 + p + hr { display: none; }
  .cover { break-after: page; height: 245mm; display: flex; flex-direction: column; justify-content: center; }
  .cover h1 { font-size: 30pt; }
  .cover .sub { font-size: 14pt; color: #555; }
  .cover .meta { margin-top: 40mm; color: #666; font-size: 10pt; }
  .cover img { margin-top: 14mm; max-height: 110mm; border: 1px solid #ccc; }
  .toc-in-body { display: block; break-after: page; }
  h2 { break-before: page; margin-top: 0; }
  .toc-in-body h2 { break-before: auto; }
  h2, h3 { break-after: avoid; }
  figure, pre, tr, img { break-inside: avoid; }
  table { display: table; }
  a { color: inherit; text-decoration: none; }
  figure img { box-shadow: none; }
  pre { white-space: pre-wrap; }
}
@media screen { .cover { display: none; } }
"""


def build_html() -> str:
    md_text = SRC.read_text(encoding="utf-8")
    title_m = re.match(r"#\s+(.+)", md_text)
    title = title_m.group(1).strip() if title_m else "User Manual"

    md = markdown.Markdown(
        extensions=["extra", "sane_lists", "toc"],
        extension_configs={"toc": {"slugify": slugify, "toc_depth": "2-3"}},
    )
    body = md.convert(widen_indent(md_text))
    toc_html = md.toc  # nested <ul> of h2/h3

    # The manual's own "Contents" list: keep it for print, hide on screen (sidebar replaces it).
    body = re.sub(r'(<h2 id="contents">.*?</h2>\s*<ol>.*?</ol>)',
                  r'<div class="toc-in-body">\1</div>', body, count=1, flags=re.S)
    # Drop the Contents entry from the sidebar.
    toc_html = re.sub(r'<li><a href="#contents">Contents</a></li>\s*', "", toc_html)
    body = figures(embed_images(body))

    overview = DOCS / "images" / "overview.png"
    cover_img = ""
    if overview.is_file():
        cover_img = ('<img alt="" src="data:image/png;base64,'
                     + base64.b64encode(overview.read_bytes()).decode("ascii") + '">')
    cover = (f'<section class="cover"><h1>Net Team Session Manager</h1>'
             f'<div class="sub">User Manual: Network Designer, a shared, live network diagram for teams</div>'
             f'{cover_img}<div class="meta">Installation, operations, user scenarios and databases</div></section>')

    return f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{html.escape(title)}</title>
<style>{CSS}</style>
</head>
<body>
<div class="layout">
<nav class="toc"><div class="brand">User Manual</div>{toc_html}</nav>
<main>
{cover}
{body}
</main>
</div>
</body>
</html>
"""


def find_browser():
    for b in BROWSERS:
        if Path(b).is_file():
            return b
        w = shutil.which(b)
        if w:
            return w
    return None


def build_pdf():
    browser = find_browser()
    if not browser:
        print("No Edge/Chrome found; skipped the PDF.", file=sys.stderr)
        return False
    with tempfile.TemporaryDirectory() as profile:
        cmd = [browser, "--headless", "--disable-gpu", "--no-first-run",
               f"--user-data-dir={profile}", "--no-pdf-header-footer",
               f"--print-to-pdf={OUT_PDF}", OUT_HTML.as_uri()]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=180)
    if not OUT_PDF.is_file():
        print("The browser did not write the PDF.", file=sys.stderr)
        return False
    print(f"wrote {OUT_PDF} ({OUT_PDF.stat().st_size / 1e6:.1f} MB)")
    return True


def main():
    OUT_HTML.write_text(build_html(), encoding="utf-8")
    print(f"wrote {OUT_HTML} ({OUT_HTML.stat().st_size / 1e6:.1f} MB)")
    if "--no-pdf" not in sys.argv:
        if OUT_PDF.exists():
            OUT_PDF.unlink()
        if not build_pdf():
            sys.exit(1)


if __name__ == "__main__":
    main()
