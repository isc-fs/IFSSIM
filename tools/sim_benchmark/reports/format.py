"""The report format: what a report script writes, and the page that shows it locally.

A report script reads one run folder (or several) and writes one folder::

    report.json
        format    1
        id        the report's name in bench.yaml, e.g. perception-sanity
        subject   what was looked at, e.g. "autocross_x · scan 0" (comparisons pair reports by it)
        title     the finding, one sentence
        metrics   [{label, value, unit, note}]            numbers worth reading first
        sections  [{title, text, figure, table}]          figure: a file name under figures/
                                                          table: {columns: [...], rows: [[...]]}
    figures/
        <name>.json          an interactive chart: {data, layout, height, narrow}, Plotly's data and
                             layout; ``narrow`` is a Plotly.relayout for phones (with its own height)
        <name>.svg | .png    a picture

It is data, never a web page: the benchweb draws it, so nothing a run wrote runs there. Colours in a
chart are names, and the page fills in the team's colour for light or dark: any string that is exactly
``$name`` with a name of :data:`COLOURS` (``$s1`` to ``$s6`` are the series, in that order).

The same scripts run at the end of a benchweb job and on a local results folder
(``run_reports.py``). Standard library only: they run with the PC's own Python, outside the
pipeline's image.
"""

from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any

FORMAT = 1
FIGURE = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]{0,80}\.(json|svg|png)")
# only for the local pages: from the installed plotly package, written into the page so it opens with no
# internet; without the package, from the web. The benchweb serves its own copy.
PLOTLY_JS = "https://cdn.plot.ly/plotly-4.1.1.min.js"
PLOTLY_SRI = "sha384-AFNp2MtSm5/oZbEs/J19F/Ah57MEiVsoed8nE3fq2Wnccdl1u/EkyJ9XKKU8rt7+"

# The team's palette (the slide template), as in the benchweb's app.css: (light, dark)
COLOURS = {
    "bg": ("#f7f5f1", "#0e1110"), "card": ("#ffffff", "#171b19"), "soft": ("#efece5", "#1e2321"),
    "line": ("#dfdbd2", "#2e3532"), "edge": ("#8c8983", "#7d8a82"), "fg": ("#404040", "#efece5"),
    "title": ("#064229", "#ffffff"), "muted": ("#66635d", "#a9a69d"),
    "ok": ("#147a3b", "#5ccb7a"), "warn": ("#9a4a00", "#f0a35e"), "bad": ("#b3261e", "#ff8a80"),
    "s1": ("#1f7a4d", "#35a872"), "s2": ("#a63d8f", "#cf66b4"), "s3": ("#8a7a00", "#a8960f"),
    "s4": ("#2f6fd0", "#5b95ee"), "s5": ("#c2561a", "#e07a35"), "s6": ("#0091a8", "#1fa3b8"),
}
SERIES = ("$s1", "$s2", "$s3", "$s4", "$s5", "$s6")


class ReportError(ValueError):
    pass


class Report:
    """Builds one report; :meth:`write` checks it and writes report.json."""

    def __init__(self, out: Path | str, id: str, title: str, subject: str = ""):
        self.out = Path(out)
        self.doc: dict[str, Any] = {"format": FORMAT, "id": id, "title": title, "subject": subject,
                                    "metrics": [], "sections": []}

    def metric(self, label: str, value: Any, unit: str = "", note: str = "") -> None:
        self.doc["metrics"].append({"label": label, "value": value, "unit": unit, "note": note})

    def section(self, title: str, text: str = "", figure: str | None = None,
                table: dict[str, Any] | None = None) -> None:
        s: dict[str, Any] = {"title": title, "text": text}
        if figure:
            s["figure"] = figure
        if table:
            s["table"] = table
        self.doc["sections"].append(s)

    def chart(self, name: str, data: list[dict], layout: dict, height: int = 480,
              narrow: dict | None = None) -> str:
        """Write an interactive chart; returns the file name for :meth:`section`."""
        file = f"{name}.json"
        self._figures().joinpath(file).write_text(
            json.dumps({"data": data, "layout": layout, "height": height, "narrow": narrow or {}},
                       separators=(",", ":"), allow_nan=False), encoding="utf-8")
        return file

    def picture(self, name: str, content: bytes) -> str:
        self._figures().joinpath(name).write_bytes(content)
        return name

    def _figures(self) -> Path:
        d = self.out / "figures"
        d.mkdir(parents=True, exist_ok=True)
        return d

    def write(self) -> Path:
        self.out.mkdir(parents=True, exist_ok=True)
        path = self.out / "report.json"
        path.write_text(json.dumps(self.doc, indent=2, allow_nan=False), encoding="utf-8")
        check(self.out)
        return path


def check(folder: Path) -> dict[str, Any]:
    """The report in ``folder``, or ReportError saying what is wrong with it."""
    try:
        doc = json.loads((folder / "report.json").read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        raise ReportError(f"no readable report.json: {e}") from e
    if not isinstance(doc, dict) or doc.get("format") != FORMAT:
        raise ReportError(f"report.json: format must be {FORMAT}")
    for key in ("id", "title"):
        if not isinstance(doc.get(key), str) or not doc[key]:
            raise ReportError(f"report.json: {key} is missing")
    for key in ("metrics", "sections"):
        if not isinstance(doc.get(key), list) or not all(isinstance(x, dict) for x in doc[key]):
            raise ReportError(f"report.json: {key} must be a list of objects")
    for m in doc["metrics"]:
        if not isinstance(m.get("label"), str) or not isinstance(m.get("value"), (int, float, str)):
            raise ReportError("report.json: a metric needs a label and a value")
    for s in doc["sections"]:
        fig = s.get("figure")
        if fig is not None and (not isinstance(fig, str) or not FIGURE.fullmatch(fig)):
            raise ReportError(f"report.json: {fig!r} is not a figure's file name")
        if fig is not None and not (folder / "figures" / fig).is_file():
            raise ReportError(f"report.json: figures/{fig} is missing")
        t = s.get("table")
        if t is not None and not (isinstance(t, dict) and isinstance(t.get("columns"), list)
                                  and isinstance(t.get("rows"), list)
                                  and all(isinstance(r, list) and len(r) == len(t["columns"]) for r in t["rows"])):
            raise ReportError(f"report.json: the table of {s.get('title')!r} has rows that don't fit its columns")
    return doc


# ---------------------------------------------------------------------------- the local page
def page_data(folders: list[Path]) -> list[dict[str, Any]]:
    """Each report with its figures' data, for the local page."""
    import base64

    reports = []
    for folder in folders:
        doc = check(folder)
        figs: dict[str, Any] = {}
        for s in doc["sections"]:
            name = s.get("figure")
            if not name:
                continue
            raw = (folder / "figures" / name).read_bytes()
            if name.endswith(".json"):
                figs[name] = json.loads(raw)
                figs[name].get("layout", {}).pop("images", None)  # a chart loads nothing from elsewhere
            else:
                mime = "image/svg+xml" if name.endswith(".svg") else "image/png"
                figs[name] = f"data:{mime};base64,{base64.b64encode(raw).decode()}"
        reports.append({"doc": doc, "figures": figs})
    return reports


def installed_plotly() -> str | None:
    """plotly.min.js of the installed ``plotly`` package, or None."""
    try:
        from importlib.resources import files

        return (files("plotly") / "package_data" / "plotly.min.js").read_text(encoding="utf-8")
    except (ImportError, OSError):
        return None


# nothing on an inlined page may come from the network
CSP = ('<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; script-src \'unsafe-inline\' '
       '\'unsafe-eval\'; style-src \'unsafe-inline\'; img-src data: blob:; worker-src blob:">')


def render(data: dict[str, Any]) -> str:
    """local.html with ``data`` (reports, and a run's summary for run_page.py) in it."""
    charts = any(name.endswith(".json") for r in data["reports"] for name in r["figures"])
    js = installed_plotly() if charts else None
    if js is not None or not charts:
        csp, tag = CSP, f"<script>{js}</script>" if js else ""
    else:
        csp, tag = "", f'<script src="{PLOTLY_JS}" integrity="{PLOTLY_SRI}" crossorigin="anonymous"></script>'
    # "</script>" inside a string would end the script element
    text = json.dumps({**data, "colours": COLOURS}, separators=(",", ":")).replace("<", "\\u003c")
    page = (Path(__file__).parent / "local.html").read_text(encoding="utf-8")
    # the data last: nothing in it is taken for a placeholder
    return page.replace("__CSP__", csp).replace("__PLOTLY__", tag).replace("__DATA__", text)


def local_page(out: Path, folders: list[Path]) -> Path:
    """``<out>/index.html``: these reports on one page, side by side when there are several."""
    path = out / "index.html"
    path.write_text(render({"reports": page_data(folders)}), encoding="utf-8")
    return path
