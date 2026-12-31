#!/usr/bin/env python3
"""Offline Swiss-editorial HTML dashboard generator for X4C Study OS (stdlib only).

Reads sync/study_status.json (or builds it from sync/state/*.rev via sync_x4)
covering RDST v3, BKLD v2, INKR v2, and STLG v1, and writes a single
self-contained HTML5 report with inline SVG charts, Paper/Night theme toggle,
and interactive Book Ledger sorting and search.
"""

from __future__ import annotations

import argparse
import html
import json
from pathlib import Path
import sys
import tempfile

_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

import sync_x4  # noqa: E402


def _esc(value: object) -> str:
    return html.escape(str(value if value is not None else ""), quote=True)


def _format_duration(minutes: int) -> str:
    mins = max(0, int(minutes))
    hours, rem = divmod(mins, 60)
    if hours and rem:
        return f"{hours}h {rem}m"
    if hours:
        return f"{hours}h"
    return f"{rem}m"


def _safe_int(val: object, default: int = 0) -> int:
    try:
        return int(val)  # type: ignore[arg-type]
    except (TypeError, ValueError):
        return default


def _svg_bar_chart(
    values: list[int],
    labels: list[str] | None = None,
    width: int = 640,
    height: int = 160,
    goal_value: int = 0,
    aria_label: str = "Bar chart",
) -> str:
    n = len(values)
    if n == 0:
        return '<div class="empty-chart">No data yet</div>'
    clean_vals = [max(0, _safe_int(v)) for v in values]
    peak = max([1, goal_value, *clean_vals])
    pad_l, pad_r, pad_t, pad_b = 14, 14, 18, 26
    plot_w = width - pad_l - pad_r
    plot_h = height - pad_t - pad_b
    slot_w = plot_w / n
    bar_w = max(4.0, slot_w * 0.68)
    parts = [
        f'<svg viewBox="0 0 {width} {height}" class="chart" role="img" aria-label="{_esc(aria_label)}">',
        f'<line x1="{pad_l}" y1="{pad_t + plot_h}" x2="{width - pad_r}" y2="{pad_t + plot_h}" class="axis"/>',
    ]
    if 0 < goal_value <= peak:
        gy = pad_t + plot_h - (goal_value / peak) * plot_h
        parts.append(
            f'<line x1="{pad_l}" y1="{gy:.1f}" x2="{width - pad_r}" y2="{gy:.1f}" '
            f'class="goal-line" stroke-dasharray="5,5"/>'
        )
    for i, val in enumerate(clean_vals):
        bh = (val / peak) * plot_h if val > 0 else 0.0
        bx = pad_l + i * slot_w + (slot_w - bar_w) / 2.0
        by = pad_t + plot_h - bh
        if bh > 0:
            parts.append(
                f'<rect x="{bx:.1f}" y="{by:.1f}" width="{bar_w:.1f}" height="{max(2.0, bh):.1f}" class="bar">'
                f"<title>{_esc(labels[i] if labels and i < len(labels) else f'#{i + 1}')}: {val}</title></rect>"
            )
        if labels and i < len(labels):
            lx = pad_l + i * slot_w + slot_w / 2.0
            parts.append(
                f'<text x="{lx:.1f}" y="{height - 8}" text-anchor="middle" class="lbl">{_esc(labels[i])}</text>'
            )
    parts.append("</svg>")
    return "".join(parts)


def _svg_grade_bar(grades: list[int], width: int = 640, height: int = 72) -> str:
    clean = [max(0, _safe_int(grades[i] if i < len(grades) else 0)) for i in range(4)]
    names = ("Again", "Hard", "Good", "Easy")
    classes = ("g-again", "g-hard", "g-good", "g-easy")
    total = sum(clean)
    if total == 0:
        return '<div class="empty-chart">No graded reviews logged yet (STLG v1)</div>'
    bar_x, bar_y, bar_w, bar_h = 0, 8, width, 24
    parts = [
        f'<svg viewBox="0 0 {width} {height}" class="chart" role="img" aria-label="Grade distribution">',
        f'<rect x="{bar_x}" y="{bar_y}" width="{bar_w}" height="{bar_h}" class="axis-box"/>',
    ]
    cx = 0.0
    for i, cnt in enumerate(clean):
        if cnt <= 0:
            continue
        seg_w = (cnt / total) * bar_w
        parts.append(
            f'<rect x="{cx:.1f}" y="{bar_y + 1}" width="{seg_w:.1f}" height="{bar_h - 2}" class="{classes[i]}">'
            f"<title>{names[i]}: {cnt}</title></rect>"
        )
        cx += seg_w
    lx = 0
    step = width / 4.0
    for i, cnt in enumerate(clean):
        pct = round((cnt * 100.0) / total, 1)
        parts.append(
            f'<text x="{lx:.1f}" y="58" class="lbl-strong">{names[i]}: {cnt} ({pct}%)</text>'
        )
        lx += step
    parts.append("</svg>")
    return "".join(parts)


def _align_reading_mins_30d(reading: dict) -> list[int]:
    raw = reading.get("minsPerDay30") or []
    if not isinstance(raw, list) or len(raw) != 30:
        return [0] * 30
    last_day = _safe_int(reading.get("lastReadDay"))
    if last_day <= 0:
        return [max(0, _safe_int(x)) for x in raw]
    # In RDST v3, minsPerDay30 is a ring buffer indexed by epochDay % 30.
    return [max(0, _safe_int(raw[(last_day - (29 - i)) % 30])) for i in range(30)]


def render_dashboard_html(status: dict) -> str:
    generated_at = _esc(status.get("generatedAt", "unknown"))
    reading = status.get("reading") if isinstance(status.get("reading"), dict) else {}
    book_ledger = status.get("bookLedger") if isinstance(status.get("bookLedger"), dict) else {}
    study_log = status.get("studyLog") if isinstance(status.get("studyLog"), dict) else {}
    decks = status.get("decks") if isinstance(status.get("decks"), list) else []

    read_streak = _safe_int(reading.get("streakDays"))
    read_best = max(read_streak, _safe_int(reading.get("bestStreakDays")))
    today_min = _safe_int(reading.get("todayMinutes"))
    goal_min = max(15, _safe_int(reading.get("dailyGoalMinutes"), 60))
    total_read_min = _safe_int(reading.get("totalMinutes"))
    total_pages = _safe_int(reading.get("totalPages"))
    books_finished = _safe_int(reading.get("booksFinished"))
    last_book_title = str(reading.get("lastBookTitle") or "")

    stlg_ok = bool(study_log and "error" not in study_log)
    fc_streak = _safe_int(study_log.get("streakDays")) if stlg_ok else _safe_int(status.get("maxStreakDays"))
    fc_best = _safe_int(study_log.get("bestStreakDays")) if stlg_ok else fc_streak
    fc_reviews = _safe_int(study_log.get("totalReviews")) if stlg_ok else 0
    fc_study_min = _safe_int(study_log.get("totalStudySeconds")) // 60 if stlg_ok else 0
    grades = study_log.get("gradeCounts") if (stlg_ok and isinstance(study_log.get("gradeCounts"), list)) else [0, 0, 0, 0]
    if stlg_ok and fc_reviews > 0:
        passed = sum(max(0, _safe_int(grades[i] if i < len(grades) else 0)) for i in (1, 2, 3))
        retention_str = f"{(passed * 100.0) / fc_reviews:.1f}%"
    else:
        total_reps = sum(_safe_int(d.get("totalReps")) for d in decks if isinstance(d, dict) and "error" not in d)
        total_lapses = sum(_safe_int(d.get("totalLapses")) for d in decks if isinstance(d, dict) and "error" not in d)
        rev_sum = total_reps + total_lapses
        retention_str = f"{(total_reps * 100.0) / rev_sum:.1f}%" if rev_sum > 0 else "--"
        if not fc_reviews:
            fc_reviews = rev_sum

    raw_books = book_ledger.get("books") if isinstance(book_ledger.get("books"), list) else []
    books = [b for b in raw_books if isinstance(b, dict) and not b.get("omniPart")]
    rated_vals = [min(5, _safe_int(b.get("rating"))) for b in books if _safe_int(b.get("rating")) >= 1]
    avg_rating = f"{(sum(rated_vals) / len(rated_vals)):.1f}*" if rated_vals else "--"
    if books_finished == 0 and books:
        books_finished = sum(1 for b in books if b.get("finished"))

    mins_30d = _align_reading_mins_30d(reading)
    labels_30d = ["-29d"] + [""] * 13 + ["-15d"] + [""] * 14 + ["Today"]
    rev_30d = (
        [max(0, _safe_int(x)) for x in study_log.get("reviewsPerDay30", [])]
        if stlg_ok and isinstance(study_log.get("reviewsPerDay30"), list)
        else [0] * 30
    )
    if len(rev_30d) != 30:
        rev_30d = [0] * 30
    yr_mins = reading.get("yearlyMinutes") if isinstance(reading.get("yearlyMinutes"), list) else [0] * 12
    if len(yr_mins) != 12:
        yr_mins = [0] * 12
    month_labels = ["J", "F", "M", "A", "M", "J", "J", "A", "S", "O", "N", "D"]

    book_rows_html: list[str] = []
    for b in sorted(books, key=lambda x: (-_safe_int(x.get("totalSeconds")), str(x.get("title", "")).lower())):
        title = str(b.get("title") or "Untitled")
        secs = _safe_int(b.get("totalSeconds"))
        mins = secs // 60
        pages = _safe_int(b.get("pagesRead"))
        last_day = _safe_int(b.get("lastReadDay"))
        rating = max(0, min(5, _safe_int(b.get("rating"))))
        pct = max(0, min(100, _safe_int(b.get("progressPercent"))))
        sub_cnt = _safe_int(b.get("omnibusSubCount"))
        done_mask = _safe_int(b.get("omnibusDoneMask"))
        if sub_cnt >= 2:
            done_cnt = bin(done_mask & ((1 << sub_cnt) - 1)).count("1")
            prog_txt = f"{done_cnt}/{sub_cnt} vols ({pct}%)"
            stat_txt = "DONE" if done_cnt >= sub_cnt else "OMNIBUS"
        else:
            prog_txt = f"{pct}%"
            stat_txt = "DONE" if b.get("finished") else "READING"
        rate_txt = f"{rating}*" if rating > 0 else "--"
        book_rows_html.append(
            f'<tr data-title="{_esc(title.lower())}" data-secs="{secs}" data-rating="{rating}" data-day="{last_day}">'
            f'<td class="title-cell">{_esc(title)}</td>'
            f"<td>{_esc(rate_txt)}</td>"
            f"<td>{_esc(prog_txt)}</td>"
            f"<td>{_esc(_format_duration(mins) if mins else '<1m')}</td>"
            f"<td>{pages:,}</td>"
            f'<td><span class="pill">{_esc(stat_txt)}</span></td>'
            f"</tr>"
        )
    if not book_rows_html:
        book_rows_html.append('<tr><td colspan="6" class="empty-row">No books in ledger yet.</td></tr>')

    deck_rows_html: list[str] = []
    for d in decks:
        if not isinstance(d, dict):
            continue
        name = str(d.get("file") or "unknown.deck")
        if "error" in d:
            deck_rows_html.append(
                f'<tr><td class="title-cell">{_esc(name)}</td><td colspan="5">{_esc(d["error"])}</td></tr>'
            )
            continue
        due = _safe_int(d.get("dueCount"))
        tracked = _safe_int(d.get("cardsTracked"))
        mastered = _safe_int(d.get("mastered"))
        flagged = _safe_int(d.get("flagged"))
        streak = _safe_int(d.get("streakDays"))
        deck_rows_html.append(
            f'<tr><td class="title-cell">{_esc(name)}</td>'
            f"<td>{due}</td><td>{tracked}</td><td>{mastered}</td><td>{flagged}</td><td>{streak}d</td></tr>"
        )
    if not deck_rows_html:
        deck_rows_html.append('<tr><td colspan="6" class="empty-row">No flashcard state files pulled yet.</td></tr>')

    goal_pct = min(100, round((today_min * 100) / goal_min))
    now_reading = _esc(last_book_title) if last_book_title else "No active book"

    return f"""<!DOCTYPE html>
<html lang="en" data-theme="paper">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>X4C Study OS — Dashboard</title>
<style>
  :root {{
    --bg: #f6f5f1;
    --card: #ffffff;
    --ink: #111111;
    --muted: #555550;
    --line: #111111;
    --soft: #d4d2c8;
  }}
  [data-theme="night"] {{
    --bg: #0c0c0c;
    --card: #151515;
    --ink: #f3f2ed;
    --muted: #b0afa8;
    --line: #f3f2ed;
    --soft: #3a3a36;
  }}
  * {{ box-sizing: border-box; }}
  body {{
    margin: 0; padding: 24px;
    background: var(--bg); color: var(--ink);
    font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
    line-height: 1.4;
  }}
  .wrap {{ max-width: 1080px; margin: 0 auto; }}
  header {{
    display: flex; flex-wrap: wrap; gap: 12px; align-items: center; justify-content: space-between;
    border-bottom: 3px solid var(--line); padding-bottom: 14px; margin-bottom: 22px;
  }}
  h1 {{ margin: 0; font-size: 20px; letter-spacing: 0.08em; text-transform: uppercase; }}
  .meta {{ color: var(--muted); font-size: 12px; }}
  button, input {{
    font: inherit; color: var(--ink); background: var(--card);
    border: 2px solid var(--line); padding: 6px 10px;
  }}
  button {{ cursor: pointer; text-transform: uppercase; font-size: 12px; font-weight: 700; }}
  button:hover, button.active {{ background: var(--ink); color: var(--bg); }}
  .kpis {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(190px, 1fr)); gap: 14px; margin-bottom: 22px; }}
  .card {{ background: var(--card); border: 2px solid var(--line); padding: 14px 16px; }}
  .kpi-lbl {{ font-size: 11px; color: var(--muted); text-transform: uppercase; letter-spacing: 0.08em; }}
  .kpi-val {{ font-size: 24px; font-weight: 700; margin: 4px 0; }}
  .kpi-sub {{ font-size: 12px; color: var(--muted); }}
  .charts {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(360px, 1fr)); gap: 14px; margin-bottom: 22px; }}
  .card h2 {{ margin: 0 0 10px; font-size: 13px; text-transform: uppercase; letter-spacing: 0.08em; }}
  .chart {{ width: 100%; height: auto; display: block; }}
  .axis {{ stroke: var(--line); stroke-width: 1.5; }}
  .axis-box {{ fill: none; stroke: var(--line); stroke-width: 1.5; }}
  .goal-line {{ stroke: var(--muted); stroke-width: 1.25; }}
  .bar {{ fill: var(--ink); }}
  .g-again {{ fill: var(--ink); opacity: 1; }}
  .g-hard {{ fill: var(--ink); opacity: 0.7; }}
  .g-good {{ fill: var(--ink); opacity: 0.42; }}
  .g-easy {{ fill: var(--ink); opacity: 0.2; }}
  .lbl {{ fill: var(--muted); font-size: 10px; }}
  .lbl-strong {{ fill: var(--ink); font-size: 11px; font-weight: 700; }}
  .empty-chart, .empty-row {{ color: var(--muted); font-size: 12px; padding: 18px 0; text-align: center; }}
  .toolbar {{ display: flex; flex-wrap: wrap; gap: 8px; align-items: center; justify-content: space-between; margin-bottom: 10px; }}
  .toolbar .btns {{ display: flex; flex-wrap: wrap; gap: 6px; }}
  .table-wrap {{ overflow-x: auto; }}
  table {{ width: 100%; border-collapse: collapse; font-size: 13px; }}
  th, td {{ text-align: left; padding: 8px 10px; border-bottom: 1px solid var(--soft); }}
  th {{ border-bottom: 2px solid var(--line); text-transform: uppercase; font-size: 11px; letter-spacing: 0.06em; }}
  .title-cell {{ font-weight: 700; }}
  .pill {{
    display: inline-block; padding: 2px 6px; font-size: 10px; font-weight: 700;
    border: 1.5px solid var(--line); text-transform: uppercase;
  }}
  section {{ margin-bottom: 22px; }}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1>X4C Study OS // Dashboard</h1>
      <div class="meta">Generated {generated_at} &middot; Active book: {now_reading}</div>
    </div>
    <button id="themeBtn" type="button">Night Ink</button>
  </header>

  <div class="kpis">
    <div class="card">
      <div class="kpi-lbl">Reading Goal Today</div>
      <div class="kpi-val">{today_min}/{goal_min}m</div>
      <div class="kpi-sub">{goal_pct}% &middot; Streak {read_streak}d (Best {read_best}d)</div>
    </div>
    <div class="card">
      <div class="kpi-lbl">Lifetime Reading</div>
      <div class="kpi-val">{_esc(_format_duration(total_read_min))}</div>
      <div class="kpi-sub">{total_pages:,} pages &middot; {books_finished} finished</div>
    </div>
    <div class="card">
      <div class="kpi-lbl">Flashcard Retention</div>
      <div class="kpi-val">{_esc(retention_str)}</div>
      <div class="kpi-sub">{fc_reviews:,} reviews &middot; Streak {fc_streak}d (Best {fc_best}d)</div>
    </div>
    <div class="card">
      <div class="kpi-lbl">Study Time &amp; Ratings</div>
      <div class="kpi-val">{_esc(_format_duration(fc_study_min))}</div>
      <div class="kpi-sub">Book avg rating: {_esc(avg_rating)} ({len(rated_vals)} rated)</div>
    </div>
  </div>

  <div class="charts">
    <div class="card">
      <h2>30-Day Reading Activity (Min)</h2>
      {_svg_bar_chart(mins_30d, labels_30d, goal_value=goal_min, aria_label="30-day reading minutes")}
    </div>
    <div class="card">
      <h2>30-Day Flashcard Reviews (STLG v1)</h2>
      {_svg_bar_chart(rev_30d, labels_30d, aria_label="30-day flashcard reviews")}
    </div>
    <div class="card">
      <h2>12-Month Yearly Reading (Min)</h2>
      {_svg_bar_chart(yr_mins, month_labels, aria_label="12-month yearly reading minutes")}
    </div>
    <div class="card">
      <h2>Grade Distribution (Again / Hard / Good / Easy)</h2>
      {_svg_grade_bar(grades)}
    </div>
  </div>

  <section class="card">
    <div class="toolbar">
      <h2>Book Ledger ({len(books)})</h2>
      <div class="btns">
        <input id="bookSearch" type="search" placeholder="Filter books...">
        <button type="button" data-sort="secs" class="active">Time</button>
        <button type="button" data-sort="rating">Rating</button>
        <button type="button" data-sort="day">Recent</button>
        <button type="button" data-sort="title">Title</button>
      </div>
    </div>
    <div class="table-wrap">
      <table id="bookTable">
        <thead>
          <tr><th>Title</th><th>Rate</th><th>Progress</th><th>Time</th><th>Pages</th><th>Status</th></tr>
        </thead>
        <tbody>{"".join(book_rows_html)}</tbody>
      </table>
    </div>
  </section>

  <section class="card">
    <h2>Flashcard Decks ({len(decks)})</h2>
    <div class="table-wrap">
      <table>
        <thead>
          <tr><th>Deck File</th><th>Due</th><th>Tracked</th><th>Mastered</th><th>Flagged</th><th>Streak</th></tr>
        </thead>
        <tbody>{"".join(deck_rows_html)}</tbody>
      </table>
    </div>
  </section>
</div>
<script>
(function() {{
  var root = document.documentElement;
  var themeBtn = document.getElementById("themeBtn");
  themeBtn.addEventListener("click", function() {{
    var next = root.getAttribute("data-theme") === "night" ? "paper" : "night";
    root.setAttribute("data-theme", next);
    themeBtn.textContent = next === "night" ? "Paper Classic" : "Night Ink";
  }});
  var tbody = document.querySelector("#bookTable tbody");
  var search = document.getElementById("bookSearch");
  var sortBtns = Array.prototype.slice.call(document.querySelectorAll("[data-sort]"));
  var mode = "secs";
  function apply() {{
    var q = (search.value || "").toLowerCase().trim();
    var rows = Array.prototype.slice.call(tbody.querySelectorAll("tr[data-title]"));
    rows.sort(function(a, b) {{
      if (mode === "title") return a.dataset.title.localeCompare(b.dataset.title);
      var av = Number(a.dataset[mode] || 0), bv = Number(b.dataset[mode] || 0);
      if (bv !== av) return bv - av;
      return Number(b.dataset.secs || 0) - Number(a.dataset.secs || 0);
    }});
    rows.forEach(function(r) {{
      r.hidden = q.length > 0 && r.dataset.title.indexOf(q) === -1;
      tbody.appendChild(r);
    }});
  }}
  search.addEventListener("input", apply);
  sortBtns.forEach(function(btn) {{
    btn.addEventListener("click", function() {{
      mode = btn.dataset.sort;
      sortBtns.forEach(function(b) {{ b.classList.toggle("active", b === btn); }});
      apply();
    }});
  }});
}})();
</script>
</body>
</html>
"""


def generate_dashboard(
    status_path: Path | None = None,
    state_dir: Path | None = None,
    out_path: Path = Path("sync/dashboard.html"),
) -> Path:
    if status_path is not None and status_path.is_file():
        status = json.loads(status_path.read_text(encoding="utf-8"))
    elif state_dir is not None and state_dir.is_dir():
        tmp_status = out_path.parent / "study_status.json"
        status = sync_x4.write_study_status(state_dir, tmp_status)
    else:
        status = {"schema": "x4c.study_status.v1", "generatedAt": "no-state-found", "decks": []}
    rendered = render_dashboard_html(status)
    sync_x4.atomic_write_text(out_path, rendered)
    return out_path


def run_self_test() -> int:
    sample = {
        "schema": "x4c.study_status.v1",
        "generatedAt": "2026-12-30T12:00:00+00:00",
        "maxStreakDays": 9,
        "reading": {
            "version": 3,
            "streakDays": 12,
            "bestStreakDays": 21,
            "todayMinutes": 45,
            "dailyGoalMinutes": 60,
            "totalMinutes": 1420,
            "totalPages": 680,
            "booksFinished": 4,
            "lastReadDay": 20815,
            "minsPerDay30": [i * 3 for i in range(30)],
            "yearlyMinutes": [120, 90, 180, 210, 60, 0, 140, 200, 150, 95, 80, 95],
            "lastBookTitle": "Dune",
        },
        "studyLog": {
            "format": "STLG v1",
            "crcOk": True,
            "totalReviews": 250,
            "totalStudySeconds": 5400,
            "streakDays": 9,
            "bestStreakDays": 14,
            "gradeCounts": [25, 50, 125, 50],
            "reviewsPerDay30": [(i % 10) * 4 for i in range(30)],
        },
        "bookLedger": {
            "version": 2,
            "books": [
                {
                    "title": '<script>alert("xss")</script>',
                    "totalSeconds": 7200,
                    "pagesRead": 210,
                    "lastReadDay": 20815,
                    "finished": True,
                    "omniPart": False,
                    "progressPercent": 100,
                    "rating": 5,
                    "omnibusSubCount": 0,
                    "omnibusDoneMask": 0,
                },
                {
                    "title": "Hitchhiker Omnibus",
                    "totalSeconds": 10800,
                    "pagesRead": 340,
                    "lastReadDay": 20814,
                    "finished": False,
                    "omniPart": False,
                    "progressPercent": 42,
                    "rating": 4,
                    "omnibusSubCount": 5,
                    "omnibusDoneMask": 3,
                },
                {
                    "title": "Part Should Be Hidden",
                    "totalSeconds": 3600,
                    "pagesRead": 100,
                    "lastReadDay": 20814,
                    "finished": False,
                    "omniPart": True,
                    "progressPercent": 100,
                    "rating": 5,
                },
            ],
        },
        "decks": [
            {"file": "trivia.deck", "dueCount": 8, "cardsTracked": 60, "mastered": 22, "flagged": 3, "streakDays": 9}
        ],
    }

    doc1 = render_dashboard_html(sample)
    doc2 = render_dashboard_html(sample)
    assert doc1 == doc2, "dashboard render must be deterministic"
    assert '<script>alert("xss")</script>' not in doc1, "XSS payload must be escaped"
    assert "&lt;script&gt;alert(&quot;xss&quot;)&lt;/script&gt;" in doc1
    assert "Part Should Be Hidden" not in doc1, "omniPart synthetic records must be hidden"
    assert "2/5 vols (42%)" in doc1
    assert "90.0%" in doc1  # (50+125+50)/250
    assert "45/60m" in doc1
    assert "trivia.deck" in doc1
    assert doc1.count("<svg ") == 4

    with tempfile.TemporaryDirectory() as td:
        st_path = Path(td) / "study_status.json"
        out_path = Path(td) / "dashboard.html"
        st_path.write_text(json.dumps(sample), encoding="utf-8")
        res = generate_dashboard(status_path=st_path, out_path=out_path)
        assert res == out_path and out_path.is_file()
        assert out_path.read_text(encoding="utf-8") == doc1

    print("STUDY DASHBOARD SELF-TEST OK: XSS-escaped, omniPart-filtered, 4 SVG charts, deterministic HTML")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate offline HTML study & reading dashboard for X4C Study OS.")
    parser.add_argument("--status", type=Path, default=Path("sync/study_status.json"))
    parser.add_argument("--state-dir", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=Path("sync/dashboard.html"))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    out = generate_dashboard(status_path=args.status, state_dir=args.state_dir, out_path=args.out)
    print(f"Wrote {out} ({out.stat().st_size:,} B)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise SystemExit(1)
