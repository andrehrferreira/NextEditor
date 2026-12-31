"""Makes assets/icons/logos.ttf, the logos of the makers of the models as letters, from the SVG files of @lobehub/icons-static-svg
1.107.0 (MIT, assets/icons/LICENSE-logos).

    python scripts/logo_font.py <folder with the SVG files>
"""
from pathlib import Path
import re
import sys

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.areaPen import AreaPen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.pointInsidePen import PointInsidePen
from fontTools.pens.recordingPen import DecomposingRecordingPen, RecordingPen
from fontTools.pens.reverseContourPen import ReverseContourPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path

ROOT = Path(__file__).resolve().parent.parent
FIRST = 0xE900  # above those of Lucide, and as src/ui/icons.h has them
NAMES = "claude", "kimi", "openai", "grok", "antigravity", "gemini", "opencode"
SIDE, UNITS = 24, 1000


def contours(path):
    """The closed lines of one path, each as a recording."""
    whole, found = RecordingPen(), []
    parse_path(path, whole)
    for step in whole.value:
        if step[0] == "moveTo":
            found.append(DecomposingRecordingPen({}))
        found[-1].value.append(("closePath", ()) if step[0] == "endPath" else step)
    return found


def is_inside(inner, outer):
    pen = PointInsidePen({}, inner.value[0][1][0], evenOdd=True)
    outer.replay(pen)
    return pen.getResult()


def glyph(svg):
    pen = TTGlyphPen(None)
    scale = UNITS / SIDE
    for path in re.findall(r'<path[^>]*\sd="([^"]+)"', svg):
        lines = contours(path)
        for line in lines:
            # The files fill by even and odd, and a font by direction: each line goes against the one around it.
            depth = sum(is_inside(line, other) for other in lines if other is not line)
            area = AreaPen()
            line.replay(area)
            out = TransformPen(Cu2QuPen(pen, 1), (scale, 0, 0, -scale, 0, UNITS))
            line.replay(ReverseContourPen(out) if (area.value > 0) == (depth % 2 == 0) else out)
    return pen.glyph()


def main():
    folder = Path(sys.argv[1])
    glyphs = {".notdef": TTGlyphPen(None).glyph(), **{name: glyph((folder / f"{name}.svg").read_text(encoding="utf-8")) for name in NAMES}}
    font = FontBuilder(UNITS, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap({FIRST + i: name for i, name in enumerate(NAMES)})
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics({name: (UNITS, 0) for name in glyphs})
    font.setupHorizontalHeader(ascent=UNITS, descent=0)
    font.setupNameTable({"familyName": "NextEditor logos", "styleName": "Regular"})
    font.setupOS2(sTypoAscender=UNITS, usWinAscent=UNITS, usWinDescent=0)
    font.setupPost()
    font.save(ROOT / "assets/icons/logos.ttf")


if __name__ == "__main__":
    main()
