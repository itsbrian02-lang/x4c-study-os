#!/usr/bin/env python3
"""Zero-dependency deterministic Markdown -> EPUB builder for the built-in X4C OS User Manual.

Converts USER_MANUAL.md into dist/sd_assets/inkcards/docs/user_manual.epub
with chapter-split XHTML, fenced code blocks, tables, lists, links, NCX TOC,
RFC-4122 deterministic UUID, and cross-OS reproducible ZIP metadata.
"""

from __future__ import annotations

import argparse
from html import escape
import os
from pathlib import Path
import re
import uuid
import zipfile

MANUAL_UUID = str(uuid.uuid5(uuid.NAMESPACE_URL, "https://github.com/itsbrian02-lang/x4c-study-os/user-manual/v13"))


def inline_md(text: str) -> str:
    """Convert inline markdown (**bold**, *italic*, `code`, [label](url), <br>) to valid XHTML."""
    escaped = escape(text, quote=False)
    escaped = escaped.replace("&lt;br&gt;", "<br />").replace("&lt;br/&gt;", "<br />").replace("&lt;br /&gt;", "<br />")

    stashed: list[str] = []

    def stash(html_frag: str) -> str:
        idx = len(stashed)
        stashed.append(html_frag)
        return f"@@X4CSTASH{idx}@@"

    escaped = re.sub(r"`([^`]+)`", lambda m: stash(f"<code>{m.group(1)}</code>"), escaped)
    escaped = re.sub(
        r"\[([^\]]+)\]\((https?://[^)\s]+)\)",
        lambda m: stash(f'<a href="{escape(m.group(2), quote=True)}">{m.group(1)}</a>'),
        escaped,
    )
    escaped = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", escaped)
    escaped = re.sub(r"(?<!\*)\*(?!\s)([^*]+?)(?<!\s)\*(?!\*)", r"<em>\1</em>", escaped)
    for idx, frag in enumerate(stashed):
        escaped = escaped.replace(f"@@X4CSTASH{idx}@@", frag)
    return escaped


def md_block_to_xhtml(lines: list[str]) -> str:
    out: list[str] = []
    i = 0
    n = len(lines)

    while i < n:
        line = lines[i].rstrip()
        stripped = line.strip()
        if not stripped:
            i += 1
            continue
        if stripped.startswith("```"):
            i += 1
            code_lines: list[str] = []
            while i < n and not lines[i].strip().startswith("```"):
                code_lines.append(escape(lines[i], quote=False))
                i += 1
            if i < n:
                i += 1
            out.append("<pre><code>" + "\n".join(code_lines) + "</code></pre>")
            continue
        if stripped == "---":
            out.append("<hr />")
            i += 1
            continue
        heading_match = re.match(r"^(#{1,6})\s+(.*)$", line)
        if heading_match:
            lvl = len(heading_match.group(1))
            out.append(f"<h{lvl}>{inline_md(heading_match.group(2).strip())}</h{lvl}>")
            i += 1
            continue
        if stripped.startswith("> "):
            bq: list[str] = []
            while i < n and lines[i].lstrip().startswith("> "):
                bq.append(inline_md(lines[i].lstrip()[2:].strip()))
                i += 1
            out.append(f"<blockquote><p>{' '.join(bq)}</p></blockquote>")
            continue
        if stripped.startswith("|") and i + 1 < n and re.match(r"^\s*\|[\s:\-|]+\|\s*$", lines[i + 1]):
            headers = [c.strip() for c in stripped.strip("|").split("|")]
            i += 2
            rows: list[list[str]] = []
            while i < n and lines[i].lstrip().startswith("|"):
                rows.append([c.strip() for c in lines[i].strip().strip("|").split("|")])
                i += 1
            tbl = ["<table><thead><tr>"]
            for h in headers:
                tbl.append(f"<th>{inline_md(h)}</th>")
            tbl.append("</tr></thead><tbody>")
            for r in rows:
                tbl.append("<tr>")
                for c in r:
                    tbl.append(f"<td>{inline_md(c)}</td>")
                tbl.append("</tr>")
            tbl.append("</tbody></table>")
            out.append("".join(tbl))
            continue
        if re.match(r"^\s*[*+-]\s+", line):
            out.append("<ul>")
            while i < n and re.match(r"^\s*[*+-]\s+", lines[i]):
                item = re.sub(r"^\s*[*+-]\s+", "", lines[i]).strip()
                out.append(f"<li>{inline_md(item)}</li>")
                i += 1
            out.append("</ul>")
            continue
        if re.match(r"^\s*\d+\.\s+", line):
            out.append("<ol>")
            while i < n and re.match(r"^\s*\d+\.\s+", lines[i]):
                item = re.sub(r"^\s*\d+\.\s+", "", lines[i]).strip()
                out.append(f"<li>{inline_md(item)}</li>")
                i += 1
            out.append("</ol>")
            continue

        # Paragraph loop always consumes at least the current line (prevents infinite loops on "####" or standalone "|").
        para: list[str] = [inline_md(stripped)]
        i += 1
        while i < n:
            cur = lines[i].strip()
            if (
                not cur
                or cur == "---"
                or cur.startswith("```")
                or re.match(r"^#{1,6}\s+", cur)
                or cur.startswith("> ")
                or (cur.startswith("|") and i + 1 < n and re.match(r"^\s*\|[\s:\-|]+\|\s*$", lines[i + 1]))
                or re.match(r"^[*+-]\s+", cur)
                or re.match(r"^\d+\.\s+", cur)
            ):
                break
            para.append(inline_md(cur))
            i += 1
        out.append(f"<p>{' '.join(para)}</p>")

    return "\n".join(out)


def split_chapters(md_text: str) -> list[tuple[str, list[str]]]:
    lines = md_text.splitlines()
    chapters: list[tuple[str, list[str]]] = []
    cur_title = "Overview"
    cur_lines: list[str] = []
    for line in lines:
        if line.startswith("## "):
            if any(ln.strip() for ln in cur_lines):
                chapters.append((cur_title, cur_lines))
            cur_title = line[3:].strip()
            cur_lines = [line]
        else:
            cur_lines.append(line)
    if any(ln.strip() for ln in cur_lines):
        chapters.append((cur_title, cur_lines))
    return chapters


def build_epub(md_path: Path, out_path: Path) -> None:
    md_text = md_path.read_text(encoding="utf-8")
    chapters = split_chapters(md_text)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    css = (
        "body{font-family:serif;line-height:1.45;margin:0;padding:0;}\n"
        "h1,h2,h3,h4,h5,h6{font-family:sans-serif;margin:0.8em 0 0.35em 0;}\n"
        "table{border-collapse:collapse;width:100%;margin:0.6em 0;font-size:0.9em;}\n"
        "th,td{border:1px solid #000;padding:4px 6px;text-align:left;}\n"
        "blockquote{margin:0.5em 0.8em;padding-left:0.6em;border-left:2px solid #000;}\n"
        "pre{font-family:monospace;font-size:0.85em;white-space:pre-wrap;margin:0.5em 0;}\n"
        "code{font-family:monospace;}\n"
    )
    container_xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">\n'
        '  <rootfiles>\n'
        '    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>\n'
        '  </rootfiles>\n'
        '</container>\n'
    )

    manifest_items = [
        '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
        '<item id="css" href="style.css" media-type="text/css"/>',
    ]
    spine_items: list[str] = []
    nav_points: list[str] = []
    chap_docs: list[tuple[str, str]] = []

    for idx, (title, clines) in enumerate(chapters, start=1):
        plain_title = re.sub(r"`([^`]+)`", r"\1", title)
        fname = f"chap_{idx:02d}.xhtml"
        cid = f"chap{idx:02d}"
        body_html = md_block_to_xhtml(clines)
        xhtml = (
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            '<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">\n'
            '<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en">\n'
            f'<head><title>{escape(plain_title)}</title><link rel="stylesheet" type="text/css" href="style.css"/></head>\n'
            f'<body>\n{body_html}\n</body>\n</html>\n'
        )
        chap_docs.append((fname, xhtml))
        manifest_items.append(f'<item id="{cid}" href="{fname}" media-type="application/xhtml+xml"/>')
        spine_items.append(f'<itemref idref="{cid}"/>')
        nav_points.append(
            f'<navPoint id="navPoint-{idx}" playOrder="{idx}">'
            f'<navLabel><text>{escape(plain_title)}</text></navLabel>'
            f'<content src="{fname}"/></navPoint>'
        )

    manifest_block = "\n    ".join(manifest_items)
    spine_block = "\n    ".join(spine_items)
    nav_block = "\n    ".join(nav_points)

    opf = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<package xmlns="http://www.idpf.org/2007/opf" unique-identifier="BookId" version="2.0">\n'
        '  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
        "    <dc:title>X4C OS Owner's Guide</dc:title>\n"
        "    <dc:creator>X4C Study OS</dc:creator>\n"
        "    <dc:language>en</dc:language>\n"
        f'    <dc:identifier id="BookId">urn:uuid:{MANUAL_UUID}</dc:identifier>\n'
        "  </metadata>\n"
        f"  <manifest>\n    {manifest_block}\n  </manifest>\n"
        f'  <spine toc="ncx">\n    {spine_block}\n  </spine>\n'
        "</package>\n"
    )
    ncx = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
        f'  <head><meta name="dtb:uid" content="urn:uuid:{MANUAL_UUID}"/></head>\n'
        "  <docTitle><text>X4C OS Owner's Guide</text></docTitle>\n"
        f"  <navMap>\n    {nav_block}\n  </navMap>\n"
        "</ncx>\n"
    )

    fixed_dt = (2026, 1, 1, 0, 0, 0)

    def add_entry(zf: zipfile.ZipFile, name: str, data: bytes, compress_type: int) -> None:
        zinfo = zipfile.ZipInfo(name, date_time=fixed_dt)
        zinfo.create_system = 3
        zinfo.external_attr = 0o644 << 16
        zinfo.compress_type = compress_type
        zf.writestr(zinfo, data, compresslevel=9 if compress_type == zipfile.ZIP_DEFLATED else None)

    tmp_path = out_path.with_suffix(out_path.suffix + ".tmp")
    with zipfile.ZipFile(tmp_path, "w") as zf:
        add_entry(zf, "mimetype", b"application/epub+zip", zipfile.ZIP_STORED)
        add_entry(zf, "META-INF/container.xml", container_xml.encode("utf-8"), zipfile.ZIP_DEFLATED)
        add_entry(zf, "OEBPS/style.css", css.encode("utf-8"), zipfile.ZIP_DEFLATED)
        add_entry(zf, "OEBPS/content.opf", opf.encode("utf-8"), zipfile.ZIP_DEFLATED)
        add_entry(zf, "OEBPS/toc.ncx", ncx.encode("utf-8"), zipfile.ZIP_DEFLATED)
        for fname, xhtml in chap_docs:
            add_entry(zf, f"OEBPS/{fname}", xhtml.encode("utf-8"), zipfile.ZIP_DEFLATED)
    os.replace(tmp_path, out_path)


def main() -> int:
    parser = argparse.ArgumentParser(description="Build user_manual.epub from USER_MANUAL.md")
    parser.add_argument("--input", type=Path, default=Path("USER_MANUAL.md"))
    parser.add_argument("--output", type=Path, default=Path("dist/sd_assets/inkcards/docs/user_manual.epub"))
    args = parser.parse_args()
    build_epub(args.input, args.output)
    print(f"Built {args.output} ({args.output.stat().st_size} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
