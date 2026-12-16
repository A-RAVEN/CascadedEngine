"""Check repository paths and the specific progress tables defined by the roadmap."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
DOC = Path("docs/ROADMAP.md")
ARCHIVE = "openspec/changes/archive/"
DATE = r"\d{4}-\d{2}-\d{2}"
SLUG = r"[a-z0-9]+(?:-[a-z0-9]+)*"


def prose(text):
    """Keep line numbers but exclude fenced examples from link and task counts."""
    fence = None
    for line in text.splitlines():
        if fence:
            if re.fullmatch(r" {0,3}" + fence[0] + "{" + str(len(fence)) + r",}\s*", line):
                fence = None
        else:
            start = re.match(r" {0,3}(\x60{3,}|~{3,})", line)
            if not start:
                yield line
                continue
            fence = start[1]
        yield ""


def check(root=ROOT):
    root = root.resolve()
    lines = list(prose((root / DOC).read_text("utf-8-sig")))
    errors = []
    counts = dict(paths=0, stage2=0, stage3=0, archived=0)

    def error(line, message):
        errors.append(f"{DOC.as_posix()}:{line}: {message}")

    def local(line, value):
        path = (root / value).resolve()
        if not path.is_relative_to(root) or not path.exists():
            error(line, f"路径不存在或超出仓库 {value}")
            return None
        return path

    def table(start, labels):
        for i in range(start + 1, len(lines)):
            if lines[i].startswith("#"):
                break
            if [s.strip() for s in lines[i].strip("|").split("|")] != labels:
                continue
            if i + 1 == len(lines) or not re.fullmatch(r"\|(?:\s*:?-{3,}:?\s*\|)+", lines[i + 1]):
                error(i + 1, "表格缺少分隔行")
                return
            if i + 2 >= len(lines) or not lines[i + 2].startswith("|"):
                error(i + 1, "表格没有记录")
                return
            for j in range(i + 2, len(lines)):
                if not lines[j].startswith("|"):
                    break
                cells = [s.strip() for s in lines[j].strip("|").split("|", len(labels) - 1)]
                if len(cells) != len(labels) or not all(cells):
                    error(j + 1, "表格缺少字段")
                else:
                    yield j + 1, cells
            return
        error(start + 1, f"找不到表格 {' / '.join(labels)}")

    def tasks(line, folder, status=None):
        path = local(line, folder.rstrip("/") + "/tasks.md")
        if not path:
            return
        boxes = [m[1].lower() for s in prose(path.read_text("utf-8-sig"))
                 if (m := re.match(r"^\s*[-+*]\s+\[([ xX])\](?:\s|$)", s))]
        actual = (boxes.count("x"), len(boxes))
        if status is None:
            expected = (len(boxes), len(boxes))
        else:
            fraction = re.match(r"(\d+)\s*/\s*(\d+)(?!\d)", status)
            if not fraction:
                error(line, f"缺少任务完成数/总数 {status}")
                return
            expected = tuple(map(int, fraction.groups()))
        if not boxes or actual != expected:
            error(line, f"{folder} 声明 {expected[0]}/{expected[1]}，实际 {actual[0]}/{actual[1]}")

    def archive(line, day, slug):
        if not re.fullmatch(DATE, day) or not re.fullmatch(r"\x60" + SLUG + r"\x60", slug):
            error(line, f"无效的归档日期或名称 {day} {slug}")
            return None
        value = f"{ARCHIVE}{day}-{slug[1:-1]}"
        path = local(line, value)
        if path and not path.is_dir():
            error(line, f"归档必须为目录 {value}")
            return None
        return value if path else None

    stages = {2: [], 3: []}
    for i, line in enumerate(lines):
        for value in re.findall(r"\x60([^\x60]+)\x60", line):
            if "<" in value or ">" in value:
                continue
            if value.startswith("openspec/changes/") or (value.startswith("docs/") and value.endswith(".md")):
                counts["paths"] += 1
                local(i + 1, value)
        if stage := re.match(r"^###\s+阶段\s*([23])(?=[：:\s]|$)", line):
            stages[int(stage[1])].append(i)
        if day := re.match(r"^####\s+(" + DATE + r")\s+工作顺序\s*$", line):
            for number, (_, slug, _, status) in table(i, ["编号", "OpenSpec change", "计划截止", "目标或结论"]):
                if status.startswith("已归档"):
                    counts["archived"] += 1
                    folder = archive(number, day[1], slug)
                    if folder:
                        tasks(number, folder)

    for stage, headings in stages.items():
        if len(headings) != 1:
            error(1, f"阶段 {stage} 应有一个标题，实际 {len(headings)} 个")
            continue
        if stage == 2:
            for number, (_, slug, date) in table(headings[0], ["顺序", "change", "归档"]):
                counts["stage2"] += 1
                archive(number, date[:10], slug)
        else:
            for number, (_, status, location) in table(headings[0], ["项", "状态", "位置"]):
                counts["stage3"] += 1
                match = re.fullmatch(r"\x60(" + ARCHIVE + DATE + "-" + SLUG + r"/?)\x60", location)
                if match:
                    tasks(number, match[1], status)
                else:
                    error(number, f"无效的任务归档位置 {location}")
    return errors, counts


def main():
    try:
        errors, counts = check()
    except (OSError, UnicodeError, RuntimeError, ValueError) as ex:
        print(f"路线图读取失败 {ex}", file=sys.stderr)
        return 1
    for message in errors:
        print(message, file=sys.stderr)
    print(" ".join(f"{key}={value}" for key, value in counts.items()), f"errors={len(errors)}")
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
