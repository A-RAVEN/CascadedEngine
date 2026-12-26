"""Cross-check the standalone report against the independently verified capture summaries."""
import argparse
from collections import Counter
from html.parser import HTMLParser
import json
from pathlib import Path


class Report(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.anchors = set()
        self.collect_payload = False
        self.payload = []
        self.row = None
        self.cell = None
        self.rows = Counter()

    def handle_starttag(self, tag, attrs):
        values = dict(attrs)
        element = values.get("id")
        if element:
            if element in self.ids:
                raise ValueError(f"duplicate report anchor {element}")
            self.ids.add(element)
        for key in ("src", "href"):
            if key in values:
                ref = values[key]
                if tag != "a" or key != "href" or not ref.startswith("#"):
                    raise ValueError(f"external dependency {tag} {ref}")
                self.anchors.add(ref[1:])
        if tag == "script":
            self.collect_payload = element == "transient-audit-data" and values.get("type") == "application/json"
        elif tag == "tr":
            self.row = []
        elif tag == "td":
            self.cell = []

    def handle_data(self, data):
        if self.collect_payload:
            self.payload.append(data)
        if self.cell is not None:
            self.cell.append(data)

    def handle_endtag(self, tag):
        if tag == "script":
            self.collect_payload = False
        elif tag == "td" and self.cell is not None:
            self.row.append("".join(self.cell).strip())
            self.cell = None
        elif tag == "tr" and self.row is not None:
            self.rows[tuple(self.row)] += 1
            self.row = None


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def check(page, matrix_file, history_file, detail_file, lifetime_file):
    document = Report()
    document.feed(page.read_text(encoding="utf8"))
    document.close()
    missing = document.anchors - document.ids
    if missing:
        raise ValueError(f"missing report anchor targets {sorted(missing)}")
    data = json.loads("".join(document.payload))
    matrix, history, detail, lifetimes = map(read, (matrix_file, history_file, detail_file, lifetime_file))
    if data["matrix"] != matrix or data["history"] != history or data["paired"] != detail["paired"]:
        raise ValueError("embedded matrix, historical inputs or native synchronization results differ")
    if data["detailPlanned"] != detail["planned"] or data["detailAttempted"] != detail["attempted"]:
        raise ValueError("native capture denominator differs")
    if not detail.get("operandSupplement") or data.get("lifetimes") != lifetimes:
        raise ValueError("missing operand supplement or different lifetime outcomes")
    records = matrix["results"].values()
    if set(data["caseInputs"]) != {r["case"] for r in records}:
        raise ValueError("visible workload inventory differs")
    fields = ("rep", "graph", "status", "error", "queue", "submissions", "uploadBytes", "draws", "dispatches",
              "words", "sum", "weighted", "buildNs", "submitNs", "waitNs", "readNs")
    checked = 0
    for record in records:
        for graph in record["graphs"]:
            row = (record["id"], *(str(graph[k]) for k in fields), str(graph.get("witnessNs", "—")))
            if document.rows[row] != 1:
                raise ValueError(f"rendered graph row differs: {row[:5]}")
            checked += 1
    print(f"{len(document.anchors)} valid local anchors, {len(matrix['results'])} processes, "
          f"{checked} rendered graph rows, {len(history)} historical runs, "
          f"{detail['attempted']} detailed runs and {lifetimes['completed']} lifetime runs reconciled")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("page", "matrix", "history", "detail", "lifetimes"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    check(args.page, args.matrix, args.history, args.detail, args.lifetimes)
