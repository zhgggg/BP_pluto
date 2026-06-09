from __future__ import annotations

import argparse
import re
import textwrap
from pathlib import Path

import fitz


PAGE_W = 595
PAGE_H = 842
MARGIN_X = 54
MARGIN_TOP = 52
MARGIN_BOTTOM = 54
BODY_SIZE = 10.5
LINE_H = 17
CODE_SIZE = 8.5
CODE_LINE_H = 13
TITLE_SIZE = 22
H2_SIZE = 15
H3_SIZE = 12


def find_font() -> str | None:
    candidates = [
        Path(r"C:\Windows\Fonts\msyh.ttc"),
        Path(r"C:\Windows\Fonts\simsun.ttc"),
        Path(r"C:\Windows\Fonts\simhei.ttf"),
        Path(r"C:\Windows\Fonts\arialuni.ttf"),
    ]
    for path in candidates:
        if path.exists():
            return str(path)
    return None


def visual_width(ch: str) -> int:
    return 2 if ord(ch) > 0x7F else 1


def wrap_mixed(text: str, width: int) -> list[str]:
    if not text:
        return [""]
    lines: list[str] = []
    current = ""
    current_w = 0
    for token in re.findall(r"`[^`]+`|\S+|\s+", text):
        if token.isspace():
            if current and not current.endswith(" "):
                current += " "
                current_w += 1
            continue
        token_w = sum(visual_width(c) for c in token)
        if current and current_w + token_w > width:
            lines.append(current.rstrip())
            current = ""
            current_w = 0
        if token_w > width:
            for ch in token:
                ch_w = visual_width(ch)
                if current and current_w + ch_w > width:
                    lines.append(current.rstrip())
                    current = ""
                    current_w = 0
                current += ch
                current_w += ch_w
        else:
            current += token
            current_w += token_w
    if current:
        lines.append(current.rstrip())
    return lines or [""]


def clean_inline(text: str) -> str:
    text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", text)
    text = text.replace("`", "")
    text = text.replace("**", "")
    return text


class PdfWriter:
    def __init__(self, output: Path):
        self.doc = fitz.open()
        self.output = output
        self.fontfile = find_font()
        self.page = None
        self.y = 0.0
        self.new_page()

    def new_page(self) -> None:
        self.page = self.doc.new_page(width=PAGE_W, height=PAGE_H)
        self.y = MARGIN_TOP
        self.footer()

    def footer(self) -> None:
        assert self.page is not None
        number = len(self.doc)
        rect = fitz.Rect(MARGIN_X, PAGE_H - 36, PAGE_W - MARGIN_X, PAGE_H - 20)
        self.page.insert_textbox(
            rect,
            f"大顾问型哔哔机使用说明  |  {number}",
            fontsize=8,
            fontfile=self.fontfile,
            color=(0.35, 0.35, 0.35),
            align=fitz.TEXT_ALIGN_CENTER,
        )

    def ensure(self, height: float) -> None:
        if self.y + height > PAGE_H - MARGIN_BOTTOM:
            self.new_page()

    def text(self, text: str, size: float = BODY_SIZE, line_h: float = LINE_H, indent: float = 0, bold: bool = False) -> None:
        assert self.page is not None
        max_chars = max(18, int((PAGE_W - MARGIN_X * 2 - indent) / (size * 0.56)))
        lines = wrap_mixed(clean_inline(text), max_chars)
        height = max(line_h, len(lines) * line_h)
        self.ensure(height)
        rect = fitz.Rect(MARGIN_X + indent, self.y, PAGE_W - MARGIN_X, self.y + height + 4)
        self.page.insert_textbox(
            rect,
            "\n".join(lines),
            fontsize=size,
            fontfile=self.fontfile,
            color=(0.08, 0.08, 0.08),
            lineheight=line_h / size,
        )
        self.y += height
        if bold:
            self.y += 2

    def code(self, lines: list[str]) -> None:
        assert self.page is not None
        wrapped: list[str] = []
        for line in lines:
            chunks = textwrap.wrap(line, width=82, replace_whitespace=False, drop_whitespace=False)
            wrapped.extend(chunks or [""])
        height = len(wrapped) * CODE_LINE_H + 14
        self.ensure(height)
        rect = fitz.Rect(MARGIN_X, self.y, PAGE_W - MARGIN_X, self.y + height)
        self.page.draw_rect(rect, color=(0.78, 0.80, 0.82), fill=(0.96, 0.97, 0.98), width=0.5)
        self.page.insert_textbox(
            rect + (8, 7, -8, -7),
            "\n".join(wrapped),
            fontsize=CODE_SIZE,
            fontfile=self.fontfile,
            color=(0.05, 0.06, 0.07),
            lineheight=CODE_LINE_H / CODE_SIZE,
        )
        self.y += height + 7

    def table(self, rows: list[str]) -> None:
        for row in rows:
            if set(row.strip()) <= {"|", "-", ":", " "}:
                continue
            cells = [clean_inline(c.strip()) for c in row.strip().strip("|").split("|")]
            self.text("  |  ".join(cells), size=9.5, line_h=15)
        self.y += 4

    def save(self) -> None:
        self.output.parent.mkdir(parents=True, exist_ok=True)
        self.doc.save(self.output)
        self.doc.close()


def render(md_path: Path, pdf_path: Path) -> None:
    writer = PdfWriter(pdf_path)
    lines = md_path.read_text(encoding="utf-8").splitlines()
    i = 0
    in_code = False
    code_lines: list[str] = []

    while i < len(lines):
        line = lines[i]
        stripped = line.strip()

        if stripped.startswith("```"):
            if in_code:
                writer.code(code_lines)
                code_lines = []
                in_code = False
            else:
                in_code = True
            i += 1
            continue

        if in_code:
            code_lines.append(line)
            i += 1
            continue

        if not stripped:
            writer.y += 5
            i += 1
            continue

        if stripped.startswith("|"):
            rows = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                rows.append(lines[i])
                i += 1
            writer.table(rows)
            continue

        if stripped.startswith("# "):
            writer.text(stripped[2:], size=TITLE_SIZE, line_h=29, bold=True)
            writer.y += 10
        elif stripped.startswith("## "):
            writer.y += 8
            writer.text(stripped[3:], size=H2_SIZE, line_h=21, bold=True)
            writer.y += 4
        elif stripped.startswith("### "):
            writer.y += 5
            writer.text(stripped[4:], size=H3_SIZE, line_h=18, bold=True)
        elif stripped.startswith(">"):
            writer.text("提示：" + stripped.lstrip("> "), size=9.5, line_h=15, indent=12)
        elif stripped.startswith("- "):
            writer.text("• " + stripped[2:], indent=10)
        elif re.match(r"^\d+\.\s+", stripped):
            writer.text(stripped, indent=10)
        else:
            writer.text(stripped)
        i += 1

    if in_code and code_lines:
        writer.code(code_lines)

    writer.save()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("markdown", type=Path)
    parser.add_argument("pdf", type=Path)
    args = parser.parse_args()
    render(args.markdown, args.pdf)


if __name__ == "__main__":
    main()
